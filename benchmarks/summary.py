"""Summarize paired frame_pool_bench CSV output as Markdown."""
import csv
import sys
from collections import defaultdict
from statistics import median

groups = defaultdict(dict)
with open(sys.argv[1], newline="", encoding="utf-8-sig") as source:
    for row in csv.DictReader(source):
        group = groups[row["resolution"], row["workload"]]
        key = int(row["round"]), row["mode"]
        if key in group:
            raise ValueError("Duplicate trial")
        group[key] = row

if len(groups) != 6:
    raise ValueError("Expected three resolutions and two workloads")
for workload, unit, divisor in [("manage", "ns", 1), ("fill", "us", 1000)]:
    print(f"### {workload} ({unit}/frame)\n")
    print("| Resolution | Heap mean | Pool mean | Change | Heap P95 | Pool P95 | Heap P99 | Pool P99 | Pool faster |")
    print("|---|---:|---:|---:|---:|---:|---:|---:|---:|")
    for (size, kind), group in groups.items():
        if kind != workload:
            continue
        if len(group) != 16:
            raise ValueError("Expected eight matched pairs")

        def values(mode, field):
            return [float(group[r, mode][field]) / divisor for r in range(1, 9)]

        heap, pool = [values(m, "mean_ns") for m in ("heap", "pool")]
        h, p = median(heap), median(pool)
        wins = sum(a > b for a, b in zip(heap, pool))
        tails = " | ".join(f"{median(values(m, f)):.3f}"
                           for f in ("p95_ns", "p99_ns") for m in ("heap", "pool"))
        print(f"| {size} | {h:.3f} | {p:.3f} | {p/h-1:+.1%} | {tails} | {wins}/8 |")
    print()
