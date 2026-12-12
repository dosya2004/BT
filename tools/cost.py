#!/usr/bin/env python3
"""Cost of the simulated Wi-Fi 5 and Wi-Fi 6 deployments, from a venue sweep.

For every configuration in a venue summary (from ./run.sh scenario or sweep.py):
equipment (APs, PoE switches), installation (one cable run per AP), energy over
the lifetime, and the total per device and per satisfied device: a device whose
application requirements were met (venue columns usersRated, the devices with a
call, video or web pages in the window, and usersOkPct, the share of them
satisfied). Idle devices and downloads have no requirement and are not counted.

    cost.py results/library-aps/summary.csv [--prices costs/prices.conf]
            [--target 95]

With --target, for each standard and each combination of the other settings the
cheapest configuration whose mean usersOkPct reaches the target is reported,
e.g. how many Wi-Fi 5 vs Wi-Fi 6 APs a library needs and what they cost.

Only the Python standard library is used.
"""

import argparse
import configparser
import csv
import math
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent


def load_prices(path):
    cp = configparser.ConfigParser(inline_comment_prefixes=("#",))
    if not cp.read(path):
        sys.exit(f"error: cannot read {path}")
    try:
        c = cp["common"]
        common = {
            "currency": c.get("currency", "USD"),
            "cable_drop": c.getfloat("cable_drop"),
            "switch": c.getfloat("switch"),
            "switch_poe_ports": c.getint("switch_poe_ports"),
            "switch_poe_budget_w": c.getfloat("switch_poe_budget_w"),
            "kwh_price": c.getfloat("kwh_price"),
            "lifetime_years": c.getfloat("lifetime_years"),
        }
        per_std = {s: {"model": cp[s].get("model", s), "ap": cp[s].getfloat("ap"),
                       "ap_power_w": cp[s].getfloat("ap_power_w")} for s in ("ac", "ax")}
    except (KeyError, ValueError, TypeError) as e:
        sys.exit(f"error: {path}: missing or invalid value ({e})")
    return common, per_std


def deployment_cost(n_aps, std, common, per_std):
    """Itemised cost of n_aps access points of one standard."""
    p = per_std[std]
    aps_per_switch = min(common["switch_poe_ports"],
                         int(common["switch_poe_budget_w"] // p["ap_power_w"]))
    switches = math.ceil(n_aps / aps_per_switch)
    kwh = n_aps * p["ap_power_w"] * 8760 * common["lifetime_years"] / 1000
    items = {
        "apCost": n_aps * p["ap"],
        "switchCost": switches * common["switch"],
        "cabling": n_aps * common["cable_drop"],
        "energy": kwh * common["kwh_price"],  # at maximum power draw: an upper bound
    }
    items["total"] = sum(items.values())
    return items, switches


def read_summary(path):
    if not path.is_file():
        sys.exit(f"error: {path} not found")
    with open(path, newline="") as f:
        rows = list(csv.DictReader(f))
    if not rows or "usersRated_mean" not in rows[0] or "apsX" not in rows[0]:
        sys.exit(f"error: {path} is not a venue summary.csv (from sweep.py or aggregate.py)")
    return rows


def fnum(v):
    try:
        return float(v)
    except (TypeError, ValueError):
        return float("nan")


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("summary", type=Path, help="summary.csv of a venue sweep")
    ap.add_argument("--prices", type=Path, default=HERE.parent / "costs" / "prices.conf")
    ap.add_argument("--target", type=float,
                    help="required mean share of satisfied devices (%%), e.g. 95")
    ap.add_argument("--out", type=Path, help="write the table as CSV")
    a = ap.parse_args()

    common, per_std = load_prices(a.prices)
    cur = common["currency"]
    rows = read_summary(a.summary)
    config_cols = list(rows[0])[:list(rows[0]).index("n")]
    varying = [c for c in config_cols if len({r[c] for r in rows}) > 1]
    # Settings the user varied, as opposed to those that only follow from the
    # standard or the AP grid (guard interval, Wi-Fi 6 options, probes = 2 per AP).
    by_deploy = {}
    for r in rows:
        by_deploy.setdefault((r["standard"], r["apsX"], r["apsY"]), []).append(r)
    others = [c for c in varying if c not in ("standard", "apsX", "apsY", "devices") and
              any(len({r[c] for r in g}) > 1 for g in by_deploy.values())]

    print(f"Prices from {a.prices} ({cur}), lifetime {common['lifetime_years']:g} years:")
    for s in ("ac", "ax"):
        print(f"  {s}: {per_std[s]['model']}, {per_std[s]['ap']:g} per AP, "
              f"{per_std[s]['ap_power_w']:g} W")
    print(f"  cable run {common['cable_drop']:g} per AP, PoE switch {common['switch']:g}, "
          f"electricity {common['kwh_price']:g}/kWh\n")

    out_rows = []
    for r in rows:
        std = r["standard"]
        if std not in per_std:
            continue
        n_aps = int(r["apsX"]) * int(r["apsY"])
        devices = int(r["devices"])
        ok = fnum(r["usersOkPct_mean"])
        items, switches = deployment_cost(n_aps, std, common, per_std)
        rated = fnum(r["usersRated_mean"])
        satisfied = rated * ok / 100 if not math.isnan(ok) else float("nan")
        out_rows.append({
            **{c: r[c] for c in others},
            "standard": std, "aps": n_aps, "switches": switches, "devices": devices,
            "satisfied": round(satisfied, 1),
            "usersOkPct": ok, "usersOkCi95": fnum(r.get("usersOkPct_ci95")),
            **{k: round(v, 2) for k, v in items.items()},
            "perDevice": round(items["total"] / devices, 2),
            "perSatisfiedDevice": round(items["total"] / satisfied, 2) if satisfied else "",
        })

    cols = list(out_rows[0]) if out_rows else []
    show = [c for c in cols if c not in ("apCost", "switchCost", "cabling", "energy",
                                         "usersOkCi95")]

    def fmt(v):
        if isinstance(v, float):
            return "" if math.isnan(v) else f"{v:.1f}" if abs(v) < 1000 else f"{v:.0f}"
        return str(v)

    def print_rows(rs, cs):
        table = [[fmt(r[c]) for c in cs] for r in rs]
        widths = [max(len(c), *(len(t[i]) for t in table)) for i, c in enumerate(cs)]
        print("  ".join(c.rjust(w) for c, w in zip(cs, widths)))
        for t in table:
            print("  ".join(v.rjust(w) for v, w in zip(t, widths)))

    print(f"Cost per configuration ({cur}; total = APs + switches + cabling + energy):")
    print_rows(out_rows, show)

    if a.target is not None:
        print(f"\nCheapest deployment with at least {a.target:g} % of devices satisfied:")
        best = []
        # A Wi-Fi 6-only setting is empty in the Wi-Fi 5 rows: those match any value.
        match = lambda r, key: all(r[c] in (v, "") for c, v in zip(others, key))
        keys = {tuple(r[c] for c in others) for r in out_rows}
        full = {k for k in keys if "" not in k}
        for key in sorted(full or keys):
            for std in ("ac", "ax"):
                cands = [r for r in out_rows if r["standard"] == std and match(r, key) and
                         r["usersOkPct"] >= a.target]
                label = {**dict(zip(others, key)), "standard": std}
                if cands:
                    b = min(cands, key=lambda r: (r["total"], r["aps"]))
                    best.append({**label, "aps": b["aps"], "usersOkPct": b["usersOkPct"],
                                 "total": b["total"], "perDevice": b["perDevice"]})
                else:
                    best.append({**label, "aps": "none", "usersOkPct": float("nan"),
                                 "total": float("nan"), "perDevice": float("nan")})
        print_rows(best, list(best[0]))
        if any(b["aps"] == "none" for b in best):
            print("('none': no simulated AP count reached the target; simulate more APs)")

    if a.out:
        with open(a.out, "w", newline="") as f:
            w = csv.DictWriter(f, fieldnames=cols)
            w.writeheader()
            w.writerows(out_rows)
        print(f"\nwritten to {a.out}")


if __name__ == "__main__":
    main()
