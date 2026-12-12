#!/usr/bin/env python3
"""Summarise simulation result rows: mean and 95% confidence interval per configuration.

    aggregate.py FILE.csv [FILE.csv ...] [--out summary.csv]

Works for both programs (wifi-ping and venue). In their CSV files every column
before "run" is configuration and every column after it is a result. Rows are
grouped by the configuration; each group's runs are treated as independent
replications. The confidence interval uses Student's t distribution. Only the
Python standard library is used.
"""

import argparse
import csv
import math
import statistics
import sys
from pathlib import Path

# Result columns that are bookkeeping rather than metrics.
NOT_METRIC = {"wallSeconds"}

# Metrics shown in the printed table, per program, in this order (if present).
TABLE = [
    # wifi-ping
    ("lossPct", "loss %"), ("rttP50", "p50 ms"), ("rttP95", "p95 ms"), ("rttP99", "p99 ms"),
    ("rttMean", "mean ms"), ("bgUpRxMbps", "up Mbit/s"), ("bgDownRxMbps", "down Mbit/s"),
    # venue
    ("usersOkPct", "users OK %"), ("pingP50", "ping p50"), ("pingP95", "ping p95"), ("pingLossPct", "ping loss %"),
    ("callDelayP95", "call p95 ms"), ("callLossPct", "call loss %"),
    ("webLoadP95", "web p95 ms"), ("streamPct", "stream %"), ("bulkRxMbps", "bulk Mbit/s"),
]

# Two-sided 95% Student t critical values by degrees of freedom.
_T95 = {1: 12.706, 2: 4.303, 3: 3.182, 4: 2.776, 5: 2.571, 6: 2.447, 7: 2.365, 8: 2.306,
        9: 2.262, 10: 2.228, 11: 2.201, 12: 2.179, 13: 2.160, 14: 2.145, 15: 2.131,
        16: 2.120, 17: 2.110, 18: 2.101, 19: 2.093, 20: 2.086, 25: 2.060, 30: 2.042,
        40: 2.021, 60: 2.000, 120: 1.980}


def t95(df):
    if df in _T95:
        return _T95[df]
    for d in sorted(_T95):
        if d > df:
            return _T95[d]  # next larger df in the table: slightly conservative
    return 1.960


def read_rows(paths):
    rows = []
    for p in paths:
        with open(p, newline="") as f:
            rows.extend(csv.DictReader(f))
    return rows


def split_columns(columns):
    """(configuration columns, metric columns) of a result file."""
    columns = list(columns)
    if "run" not in columns:
        sys.exit("error: no 'run' column; not a result file of these programs")
    i = columns.index("run")
    return columns[:i], [c for c in columns[i + 1:] if c not in NOT_METRIC]


def summarise(rows):
    if not rows:
        return []
    config_cols, metrics = split_columns(rows[0])
    groups = {}
    for r in rows:
        groups.setdefault(tuple(r[c] for c in config_cols), []).append(r)
    out = []
    for key, members in groups.items():
        g = {"config": dict(zip(config_cols, key)), "n": len(members), "stats": {},
             "metrics": metrics}
        for m in metrics:
            vals = []
            for r in members:
                try:
                    vals.append(float(r.get(m, "")))
                except ValueError:
                    pass  # empty: metric not applicable in this run
            if not vals:
                continue
            mean = statistics.fmean(vals)
            sd = statistics.stdev(vals) if len(vals) > 1 else 0.0
            ci = t95(len(vals) - 1) * sd / math.sqrt(len(vals)) if len(vals) > 1 else float("nan")
            g["stats"][m] = (mean, sd, ci)
        out.append(g)

    def sort_key(g):
        def conv(v):
            try:
                return (0, float(v))
            except ValueError:
                return (1, v)
        return [conv(v) for v in g["config"].values()]
    return sorted(out, key=sort_key)


def write_summary(groups, path):
    if not groups:
        return
    config_cols = list(groups[0]["config"])
    metrics = groups[0]["metrics"]
    header = config_cols + ["n"] + [f"{m}_{s}" for m in metrics for s in ("mean", "sd", "ci95")]
    with open(path, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(header)
        for g in groups:
            row = [g["config"][c] for c in config_cols] + [g["n"]]
            for m in metrics:
                mean, sd, ci = g["stats"].get(m, (math.nan,) * 3)
                row += [_fmt(mean, 6), _fmt(sd, 6), _fmt(ci, 6)]
            w.writerow(row)


def _fmt(v, digits=3):
    return "" if v is None or (isinstance(v, float) and math.isnan(v)) else f"{v:.{digits}f}"


def print_table(groups):
    """Readable table: configuration columns that vary, then the key metrics."""
    if not groups:
        print("no rows")
        return
    cols = [c for c in groups[0]["config"]
            if len({g["config"][c] for g in groups}) > 1] or ["standard"]
    shown = [(m, label) for m, label in TABLE if any(m in g["stats"] for g in groups)]

    def cell(g, m):
        if m not in g["stats"]:
            return "-"
        mean, _, ci = g["stats"][m]
        return f"{mean:.3f}" if math.isnan(ci) else f"{mean:.3f} ±{ci:.3f}"

    header = cols + ["n"] + [label for _, label in shown]
    table = [[g["config"][c] for c in cols] + [str(g["n"])] + [cell(g, m) for m, _ in shown]
             for g in groups]
    widths = [max(len(header[i]), *(len(r[i]) for r in table)) for i in range(len(header))]
    print("  ".join(h.rjust(w) for h, w in zip(header, widths)))
    for r in table:
        print("  ".join(v.rjust(w) for v, w in zip(r, widths)))
    print("(mean ±95% confidence interval over runs)")


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("files", nargs="+", type=Path)
    ap.add_argument("--out", type=Path, help="write the summary CSV here")
    opts = ap.parse_args()
    groups = summarise(read_rows(opts.files))
    print_table(groups)
    if opts.out:
        write_summary(groups, opts.out)
        print(f"summary -> {opts.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
