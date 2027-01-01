"""Offline regression selftest for analyze.py drift caliber and wording (issue #55).

Drives the real analyze.py load()/report() functions with fixed synthetic CSV
samples instead of re-deriving the model, so any regression of the A2 in-arm
drift caliber or the printed wording is caught by scripts/ci/test.sh.

Coverage:
  1. drift == |A2 last value - A2 first value| (rising and falling scenarios).
  2. A1 first value differs from A2 first value on purpose: the old caliber
     |A1 first - A2 first| yields a different number, so reverting to it
     makes the assertions fail.
  3. The drift line carries the corrected 「A2 档」 wording; the old-caliber
     number must not appear on the drift line.

    python loop-yield-probe/tools/analyze-selftest.py

Exit 0 = drift caliber and wording still match issue #45 / #53 订正口径.
"""
import contextlib
import importlib.util
import io
import os
import re
import sys
import tempfile

_HERE = os.path.dirname(os.path.abspath(__file__))
_ANALYZE = os.path.join(_HERE, "analyze.py")


def _load_analyze():
    spec = importlib.util.spec_from_file_location("analyze", _ANALYZE)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def _write_csv(arms):
    """arms: {arm: [idle, ...]}; return a temp path readable by analyze.load."""
    rows = []
    for arm, idle_values in arms.items():
        for idx, idle in enumerate(idle_values):
            rows.append("window,%s,%d,1000,%d,120,1.5,180" % (arm, idx, idle))
    fd, path = tempfile.mkstemp(suffix=".csv")
    with os.fdopen(fd, "w", encoding="utf-8") as f:
        f.write("\n".join(rows) + "\n")
    return path


def _run_scenario(analyze, arms):
    path = _write_csv(arms)
    try:
        captured = io.StringIO()
        with contextlib.redirect_stdout(captured):
            loaded = analyze.load(path)
            analyze.report(loaded, "idle", "selftest")
    finally:
        os.remove(path)
    return captured.getvalue()


_DRIFT_RE = re.compile(r"漂移[^\n]*=\s*(-?\d+(?:\.\d+)?)")


def _drift_line(output):
    for line in output.splitlines():
        if "漂移" in line:
            return line
    return None


def main():
    analyze = _load_analyze()
    failures = []

    # Scenario 1: A2 rises. A1 first (100) deliberately differs from A2 first (10),
    # so the old caliber |A1 first - A2 first| = 90 cannot be confused with the
    # new caliber |A2 last - A2 first| = 6.
    rising = {
        "A1": [100, 101, 102],
        "B": [50, 51, 50],
        "A2": [10, 13, 16],
    }
    exp_new = abs(rising["A2"][-1] - rising["A2"][0])   # 6
    exp_old = abs(rising["A1"][0] - rising["A2"][0])    # 90
    out = _run_scenario(analyze, rising)
    line = _drift_line(out)
    if line is None:
        failures.append("rising: no drift line printed")
    else:
        m = _DRIFT_RE.search(line)
        if not m:
            failures.append("rising: drift line value not parsed: %r" % line)
        else:
            got = float(m.group(1))
            if got != float(exp_new):
                failures.append(
                    "rising: drift=%s, want |A2 last - A2 first|=%d"
                    % (got, exp_new))
            if exp_old != exp_new and got == float(exp_old):
                failures.append(
                    "rising: drift uses old caliber |A1 first - A2 first|")
        if "A2 档" not in line:
            failures.append(
                "rising: drift line missing 「A2 档」 wording: %r" % line)

    # Scenario 2: A2 falls. The absolute value must hold in both directions.
    falling = {
        "A1": [40, 39, 38],
        "B": [70, 69, 71],
        "A2": [25, 18, 13],
    }
    exp_new = abs(falling["A2"][-1] - falling["A2"][0])   # 12
    exp_old = abs(falling["A1"][0] - falling["A2"][0])    # 15
    out = _run_scenario(analyze, falling)
    line = _drift_line(out)
    if line is None:
        failures.append("falling: no drift line printed")
    else:
        m = _DRIFT_RE.search(line)
        if not m:
            failures.append("falling: drift line value not parsed: %r" % line)
        else:
            got = float(m.group(1))
            if got != float(exp_new):
                failures.append(
                    "falling: drift=%s, want |A2 last - A2 first|=%d"
                    % (got, exp_new))
            if exp_old != exp_new and got == float(exp_old):
                failures.append(
                    "falling: drift uses old caliber |A1 first - A2 first|")
        if "A2 档" not in line:
            failures.append(
                "falling: drift line missing 「A2 档」 wording: %r" % line)

    print("rising A2  :",
          "drift = |A2 last - A2 first| = %d"
          % abs(rising["A2"][-1] - rising["A2"][0]))
    print("falling A2 :",
          "drift = |A2 last - A2 first| = %d"
          % abs(falling["A2"][-1] - falling["A2"][0]))
    print()
    if failures:
        print("SELFTEST FAIL -- analyze.py drift caliber/wording has regressed:")
        for f in failures:
            print("  -", f)
        return 1
    print("OK: drift = |A2 last - A2 first|, wording carries 「A2 档」")
    return 0


if __name__ == "__main__":
    sys.exit(main())
