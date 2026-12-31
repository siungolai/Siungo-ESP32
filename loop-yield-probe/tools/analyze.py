"""Parse loop-yield-probe CSV output and compute A/B/A stats for issue #41.

Reads harness stdout lines of the form:
  window,ARM,window,elapsed_ms,idle_hits,iters,busy_us_avg,busy_us_total

Prints per-arm samples, mean/P50/P95 for idle_hits, iters, busy_us_avg, plus
A/B/A drift and mean-difference direction check (PIPE-EVID-007/010/011).
"""
import statistics as st
import sys
from collections import defaultdict


def load(path):
    arms = defaultdict(list)
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        for line in f:
            p = line.strip().split(",")
            if len(p) < 7 or p[0] != "window":
                continue
            arm = p[1]
            try:
                rec = dict(
                    idx=int(p[2]),
                    elapsed=int(p[3]),
                    idle=int(p[4]),
                    iters=int(p[5]),
                    busy_avg=float(p[6]),
                    busy_total=int(p[7]),
                )
            except ValueError:
                continue
            arms[arm].append(rec)
    return arms


def pct(xs, q):
    if not xs:
        return float("nan")
    xs = sorted(xs)
    k = (len(xs) - 1) * q
    f = int(k)
    c = min(f + 1, len(xs) - 1)
    return xs[f] + (xs[c] - xs[f]) * (k - f)


def report(arms, key, label):
    print(f"\n== {label} ({key}) ==")
    vals = {}
    for arm in ("A1", "B", "A2"):
        xs = [r[key] for r in arms.get(arm, [])]
        if not xs:
            continue
        vals[arm] = xs
        print(f"  {arm}: n={len(xs)} mean={st.mean(xs):.1f} P50={pct(xs,0.5):.1f} "
              f"P95={pct(xs,0.95):.1f} min={min(xs):.1f} max={max(xs):.1f} samples={xs}")
    if "A1" in vals and "B" in vals:
        mean_diff = st.mean(vals["A1"]) - st.mean(vals["B"])
        med_diff = pct(vals["A1"], 0.5) - pct(vals["B"], 0.5)
        print(f"  A1-B mean diff={mean_diff:.1f}  P50 diff={med_diff:.1f}")
        if mean_diff * med_diff < 0:
            print("  方向不一致：均值差与 P50 差符号相反 -> 判不可信，补样本重测")
    if "A1" in vals and "A2" in vals:
        drift = abs(vals["A2"][-1] - vals["A2"][0])
        print(f"  A 组内漂移（A2 档末值 - A2 档首值 绝对值）={drift:.1f}")


def main():
    paths = sys.argv[1:] or ["probe-output.txt"]
    arms = defaultdict(list)
    for path in paths:
        for k, v in load(path).items():
            arms[k].extend(v)
    print("files:", paths)
    print("arms:", {k: len(v) for k, v in arms.items()})
    report(arms, "idle", "空闲 hook 计数（等效空闲计数器）")
    report(arms, "iters", "loop 迭代数")
    report(arms, "busy_avg", "单次迭代忙时 µs")
    report(arms, "busy_total", "窗口忙时合计 µs")


if __name__ == "__main__":
    main()
