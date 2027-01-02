"""Offline regression selftest for analyze.py metrics caliber and wording (issues #55, #62).

Drives the real analyze.py load()/report() functions with fixed synthetic CSV
samples instead of re-deriving the model, so any regression of the A2 in-arm
drift caliber, the per-arm mean/P50/P95 stats, the A1-B mean/median diff caliber
or the printed wording is caught by scripts/ci/test.sh.

Coverage:
  1. drift == |A2 last value - A2 first value| (rising and falling scenarios).
  2. A1 first value differs from A2 first value on purpose: the old caliber
     |A1 first - A2 first| yields a different number, so reverting to it
     makes the assertions fail.
  3. The drift line carries the corrected 「A2 档」 wording; the old-caliber
     number must not appear on the drift line.
  4. Per-arm mean/P50/P95 and A1-B mean_diff/med_diff for fixed synthetic
     samples; the direction-mismatch branch (mean diff and P50 diff opposite
     signs) prints the 判不可信 line.

    python loop-yield-probe/tools/analyze-selftest.py

Exit 0 = drift caliber, stats caliber and wording still match issue #45 / #53 /
#62 订正口径.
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

_ARM_RE = re.compile(
    r"^\s*(\w+): n=(\d+) mean=(-?[\d.]+) P50=(-?[\d.]+) P95=(-?[\d.]+)")
_DIFF_RE = re.compile(r"mean diff=(-?[\d.]+)\s+P50 diff=(-?[\d.]+)")
_UNTRUSTWORTHY = "方向不一致"


def _drift_line(output):
    for line in output.splitlines():
        if "漂移" in line:
            return line
    return None


def _arm_stats(output, arm):
    """Parse the per-arm stats line for `arm`; return mean/P50/P95 or None."""
    for line in output.splitlines():
        m = _ARM_RE.match(line)
        if m and m.group(1) == arm:
            return {"mean": float(m.group(3)), "p50": float(m.group(4)),
                    "p95": float(m.group(5))}
    return None


def _diff_pair(output):
    """Return (mean_diff, med_diff) from the A1-B diff line, or None."""
    for line in output.splitlines():
        m = _DIFF_RE.search(line)
        if m:
            return float(m.group(1)), float(m.group(2))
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

    # Scenario 3: aligned pair. A1 sits above B on both mean and median, so
    # mean_diff and med_diff share a sign; the 判不可信 line must not print.
    aligned = {
        "A1": [100, 102, 104, 106, 108],
        "B": [50, 51, 52, 53, 54],
    }
    out = _run_scenario(analyze, aligned)
    exp_a1 = {"mean": 104.0, "p50": 104.0, "p95": 107.6}
    exp_b = {"mean": 52.0, "p50": 52.0, "p95": 53.8}
    for arm, exp in (("A1", exp_a1), ("B", exp_b)):
        got = _arm_stats(out, arm)
        if got is None:
            failures.append("aligned: %s arm stats line missing" % arm)
            continue
        for k, v in exp.items():
            if got[k] != v:
                failures.append(
                    "aligned: %s %s=%s, want %s" % (arm, k, got[k], v))
    diff = _diff_pair(out)
    if diff is None:
        failures.append("aligned: A1-B diff line missing")
    else:
        if diff[0] != 52.0:
            failures.append("aligned: mean_diff=%s, want 52.0" % diff[0])
        if diff[1] != 52.0:
            failures.append("aligned: med_diff=%s, want 52.0" % diff[1])
    if _UNTRUSTWORTHY in out:
        failures.append("aligned: same-sign pair must not print 方向不一致 line")

    # Scenario 4: opposite signs. A1 has two high outliers raising its mean
    # while its median stays low; mean_diff > 0 but med_diff < 0, so the
    # direction-mismatch branch prints the 判不可信 line (analyze.py:61-62).
    opposite = {
        "A1": [1, 2, 3, 100, 100],
        "B": [20, 21, 22, 23, 24],
    }
    out = _run_scenario(analyze, opposite)
    exp_a1 = {"mean": 41.2, "p50": 3.0, "p95": 100.0}
    exp_b = {"mean": 22.0, "p50": 22.0, "p95": 23.8}
    for arm, exp in (("A1", exp_a1), ("B", exp_b)):
        got = _arm_stats(out, arm)
        if got is None:
            failures.append("opposite: %s arm stats line missing" % arm)
            continue
        for k, v in exp.items():
            if got[k] != v:
                failures.append(
                    "opposite: %s %s=%s, want %s" % (arm, k, got[k], v))
    diff = _diff_pair(out)
    if diff is None:
        failures.append("opposite: A1-B diff line missing")
    else:
        if diff[0] != 19.2:
            failures.append("opposite: mean_diff=%s, want 19.2" % diff[0])
        if diff[1] != -19.0:
            failures.append("opposite: med_diff=%s, want -19.0" % diff[1])
    if _UNTRUSTWORTHY not in out:
        failures.append(
            "opposite: direction-mismatch branch missing 方向不一致 line")

    print("rising A2  :",
          "drift = |A2 last - A2 first| = %d"
          % abs(rising["A2"][-1] - rising["A2"][0]))
    print("falling A2 :",
          "drift = |A2 last - A2 first| = %d"
          % abs(falling["A2"][-1] - falling["A2"][0]))
    print("aligned    : A1 mean=104.0/P50=104.0/P95=107.6, B mean=52.0/"
          "P50=52.0/P95=53.8, mean diff=52.0, P50 diff=52.0")
    print("opposite   : A1 mean=41.2/P50=3.0/P95=100.0, B mean=22.0/"
          "P50=22.0/P95=23.8, mean diff=19.2, P50 diff=-19.0 (判不可信)")
    print()
    if failures:
        print("SELFTEST FAIL -- analyze.py stats/drift caliber or wording has regressed:")
        for f in failures:
            print("  -", f)
        return 1
    print("OK: drift = |A2 last - A2 first|; per-arm mean/P50/P95 and A1-B "
          "mean/P50 diff caliber match analyze.py; wording carries 「A2 档」")
    return 0


if __name__ == "__main__":
    sys.exit(main())
