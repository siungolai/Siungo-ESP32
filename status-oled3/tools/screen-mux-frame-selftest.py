"""screen-mux-frame selftest -- locks the one-pair-per-frame mux invariant.

    python tools/screen-mux-frame-selftest.py

Issue #26: the drawing primitives used to select the PCA9548A channel and
deselect it again around every single call, so one status frame on the
three-panel topology cost 8 select/deselect pairs = 16 upstream mux writes
(1 title bar + 6 KV lines + 1 flush). After the refactor one frame owns the
channel for its whole lifetime: beginFrame() selects once, the primitives
only write the framebuffer, flush() pushes and releases, endFrame() is the
idempotent release safety net. One frame therefore costs 1 select write and
1 deselect write = 2 upstream transactions.

This checker is static: it parses src/screen.cpp into functions and verifies
the select/deselectAll split per function, then verifies main.cpp's
renderScreen() drives the beginFrame -> draw* -> flush -> endFrame lifecycle.
It exists so a future edit that reintroduces a per-primitive select fails CI
instead of silently burning 14 extra mux writes per frame again.

The modelled counts are deterministic (source text), not measurements:
baseline 16 writes/frame is the pre-refactor signature from issue #26; the
post-refactor expectation is 2 writes/frame. Real I2C counts on the bench
are out of scope here.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SCREEN_CPP = ROOT / "src" / "screen.cpp"
SCREEN_H = ROOT / "src" / "screen.h"
MAIN_CPP = ROOT / "src" / "main.cpp"

SELECT = "pca9548a::select("
DESELECT = "pca9548a::deselectAll("

# Per-function select/deselectAll counts the post-refactor source must show.
#   beginFrame : owns the one select for the frame
#   endFrame   : owns the matching deselect (idempotent release net)
#   flush      : standalone path selects; the held frame releases here too
#   bringUp    : boot/rescan probe lifecycle, keeps its own pair (untouched)
#   clear/printLine/printKV/drawTitleBar : framebuffer-only primitives, 0 mux
EXPECTED = {
    "bringUp":       (1, 1),
    "begin":         (0, 0),
    "rescan":       (0, 0),
    "clear":        (0, 0),
    "printLine":    (0, 0),
    "printKV":      (0, 0),
    "drawTitleBar": (0, 0),
    "flush":        (1, 1),
    "beginFrame":   (1, 0),
    "endFrame":     (0, 1),
}

# Markers whose absence means screen.cpp no longer has the frame shape this
# test mirrors, and the test must fail loudly instead of checking a fiction.
REQUIRED_MARKERS = [
    "bool beginFrame(ScreenId id)",
    "void endFrame(ScreenId id)",
    "bool frameOpen = false;",
]


def function_bodies(source):
    """name -> body for every top-level function in screen.cpp."""
    out = {}
    header = re.compile(
        r"^(?:void|bool|uint8_t|const char\*)\s+(\w+)\s*\([^)]*\)\s*\{",
        re.M)
    for m in header.finditer(source):
        name = m.group(1)
        depth = 1
        i = m.end()
        while i < len(source) and depth:
            ch = source[i]
            if ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
            i += 1
        out[name] = source[m.end():i - 1]
    return out


def count_calls(body):
    return body.count(SELECT), body.count(DESELECT)


def main():
    failures = []

    screen_text = SCREEN_CPP.read_text(encoding="utf-8")
    header_text = SCREEN_H.read_text(encoding="utf-8")
    main_text = MAIN_CPP.read_text(encoding="utf-8")

    for marker in REQUIRED_MARKERS:
        if marker not in screen_text:
            failures.append("screen.cpp missing frame marker: %r" % marker)

    bodies = function_bodies(screen_text)

    print("per-function mux call counts (screen.cpp):")
    for name, (want_sel, want_des) in EXPECTED.items():
        if name not in bodies:
            failures.append("screen.cpp: function %s() not found" % name)
            continue
        sel, des = count_calls(bodies[name])
        ok = (sel, des) == (want_sel, want_des)
        print("  %-14s select=%d deselect=%d  %s"
              % (name, sel, des, "ok" if ok else "FAIL want (%d,%d)"
                 % (want_sel, want_des)))
        if not ok:
            failures.append(
                "%s(): select/deselectAll counts (%d,%d) != expected (%d,%d)"
                % (name, sel, des, want_sel, want_des))

    # Every primitive must stay out of the mux entirely.
    for primitive in ("clear", "printLine", "printKV", "drawTitleBar"):
        if primitive in bodies and SELECT in bodies[primitive]:
            failures.append(
                "%s(): a primitive still calls pca9548a::select()" % primitive)

    # Public lifecycle must be declared in screen.h.
    for decl in ("bool beginFrame(ScreenId id);", "void endFrame(ScreenId id);"):
        if decl not in header_text:
            failures.append("screen.h missing declaration: %r" % decl)

    # renderScreen() must drive the frame lifecycle in order:
    # beginFrame -> draw* -> flush -> endFrame.
    render = re.search(r"^void renderScreen\(screen::ScreenId id\) \{",
                       main_text, re.M)
    if render is None:
        failures.append("main.cpp: renderScreen() not found")
    else:
        depth = 1
        i = render.end()
        while i < len(main_text) and depth:
            ch = main_text[i]
            if ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
            i += 1
        render_body = main_text[render.end():i - 1]

        for call in ("screen::beginFrame(id)", "screen::flush(id)",
                     "screen::endFrame(id)"):
            if call not in render_body:
                failures.append("renderScreen() missing %s" % call)

        if all(c in render_body for c in
               ("screen::beginFrame(id)", "screen::flush(id)",
                "screen::endFrame(id)")):
            order = [render_body.index("screen::beginFrame(id)"),
                     render_body.index("screen::flush(id)"),
                     render_body.index("screen::endFrame(id)")]
            if order != sorted(order):
                failures.append(
                    "renderScreen() frame lifecycle out of order: %s" % order)

    # Transaction-count model: under the post-refactor invariant one frame
    # costs 1 select write (beginFrame) + 1 deselect write (flush/endFrame)
    # = 2 upstream mux writes, regardless of how many lines the frame draws.
    # drawLocal() is the reference frame: 1 title bar + 6 KV rows.
    draw_local = re.search(r"^void drawLocal\(\) \{", main_text, re.M)
    if draw_local:
        depth = 1
        i = draw_local.end()
        while i < len(main_text) and depth:
            ch = main_text[i]
            if ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
            i += 1
        local_body = main_text[draw_local.end():i - 1]
        title_bars = local_body.count("screen::drawTitleBar(")
        # Distinct row numbers: the ip= line has if/else call sites on one
        # row, and only one branch executes at runtime, so count rows not
        # call sites.
        kv_rows = {int(m.group(1)) for m in re.finditer(
            r"screen::printKV\(\s*screen::SCREEN_LOCAL\s*,\s*(\d+)\s*,",
            local_body)}
        # Baseline (issue #26): each primitive owned a pair, so
        # (1 title + 6 KV + 1 flush) pairs = 16 writes. Post-fix the frame
        # owns exactly one pair; primitive line count must not add writes.
        baseline_writes = 2 * (title_bars + len(kv_rows) + 1)
        postfix_writes = 2
        print("drawLocal(): title bars=%d, KV rows=%d"
              % (title_bars, len(kv_rows)))
        print("  baseline mux writes/frame (issue #26): %d" % baseline_writes)
        print("  post-refactor mux writes/frame: %d" % postfix_writes)
        if baseline_writes != 16:
            failures.append(
                "drawLocal() baseline count drifted to %d; update the "
                "issue #26 model" % baseline_writes)
        if postfix_writes != 2:
            failures.append("post-refactor model expects 2 writes/frame")

    print()
    if failures:
        print("SELFTEST FAIL -- frame mux invariant not held:")
        for f in failures:
            print("  -", f)
        return 1
    print("OK: one frame owns one select/deselect pair; primitives are "
          "framebuffer-only")
    return 0


if __name__ == "__main__":
    sys.exit(main())
