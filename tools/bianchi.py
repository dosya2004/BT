#!/usr/bin/env python3
"""Bianchi's analytical model of saturated 802.11 DCF throughput, as an
independent check of the ns-3 simulation (wifi-ping without frame aggregation).

G. Bianchi, "Performance analysis of the IEEE 802.11 distributed coordination
function", IEEE JSAC 18(3), 2000. Every station always has a frame to send;
each transmission attempt collides with constant, independent probability p;
binary exponential backoff with m doubling stages. Basic access (no RTS/CTS),
one MPDU per transmission and an ACK, as in `wifi-ping --aggregation=false`.

Timing uses the 802.11ac (VHT) and 802.11ax (HE single-user) PHY formulas for a
single spatial stream, EDCA best effort (AIFSN 3, CWmin 15, CWmax 1023) and a
legacy ACK at the highest mandatory rate (6, 12, 24 Mbit/s) not above the data
MCS's non-HT reference rate, as ns-3 and real devices choose it. Collisions are charged the same time as a success (the
colliding stations wait for their ACK timeout, the others for EIFS), which is a
common simplification.

  tools/bianchi.py --standard ac --width 80 --mcs 7 --clients 1 5 10 20 50
  tools/bianchi.py --csv results/saturation.csv   # compare with simulation rows
"""

import argparse
import csv
import math
import sys

SLOT, SIFS, AIFSN = 9e-6, 16e-6, 3
AIFS = SIFS + AIFSN * SLOT
CW_MIN, CW_MAX = 15, 1023

# (bits per subcarrier, coding rate) per MCS
MCS = [(1, 1 / 2), (2, 1 / 2), (2, 3 / 4), (4, 1 / 2), (4, 3 / 4), (6, 2 / 3),
       (6, 3 / 4), (6, 5 / 6), (8, 3 / 4), (8, 5 / 6), (10, 3 / 4), (10, 5 / 6)]
DATA_SC = {  # data subcarriers per symbol, one spatial stream
    "ac": {20: 52, 40: 108, 80: 234, 160: 468},
    "ax": {20: 234, 40: 468, 80: 980, 160: 1960},
}

# MPDU around a UDP payload: QoS data header 26 + LLC/SNAP 8 + IPv4 20 + UDP 8
# + FCS 4, plus the 4-byte A-MPDU delimiter of a single-MPDU (S-MPDU) VHT/HE PPDU.
OVERHEAD_BYTES = 26 + 8 + 20 + 8 + 4 + 4
ACK_BYTES = 14
# Non-HT reference rate (Mbit/s) of each VHT/HE MCS (IEEE 802.11-2020, 10.6.6.5.2)
REFERENCE_RATE = [6, 12, 18, 24, 36, 48, 54, 54, 54, 54, 54, 54]


def ack_rate(mcs):
    return max(r for r in (6, 12, 24) if r <= REFERENCE_RATE[mcs])


def legacy_duration(nbytes, mbps):
    """Non-HT OFDM PPDU: 20 us preamble + 4 us symbols (16 service + 6 tail bits)."""
    ndbps = mbps * 4
    return 20e-6 + math.ceil((16 + 8 * nbytes + 6) / ndbps) * 4e-6


def ppdu_duration(standard, width, mcs, gi_ns, nbytes):
    bits, rate = MCS[mcs]
    ndbps = DATA_SC[standard][width] * bits * rate
    if standard == "ac":
        symbol = 3.6e-6 if gi_ns == 400 else 4.0e-6
        # L-STF, L-LTF, L-SIG (20), VHT-SIG-A (8), VHT-STF (4), VHT-LTF (4), VHT-SIG-B (4)
        preamble = 40e-6
    else:
        symbol = 12.8e-6 + gi_ns * 1e-9
        # legacy (20), RL-SIG (4), HE-SIG-A (8), HE-STF (4), one 2x HE-LTF (6.4 + GI)
        preamble = 36e-6 + 6.4e-6 + gi_ns * 1e-9
    nsym = math.ceil((16 + 8 * nbytes + 6) / ndbps)
    return preamble + nsym * symbol


def bianchi_tau(n, w=CW_MIN + 1, m=None):
    """Solves the fixed point tau(p), p = 1 - (1 - tau)^(n-1) by bisection on p."""
    if m is None:
        m = round(math.log2((CW_MAX + 1) / (CW_MIN + 1)))

    def tau_of(p):
        if abs(1 - 2 * p) < 1e-12:
            p += 1e-9
        return 2 * (1 - 2 * p) / ((1 - 2 * p) * (w + 1) + p * w * (1 - (2 * p) ** m))

    if n == 1:
        return tau_of(0.0), 0.0
    lo, hi = 0.0, 1.0 - 1e-12
    for _ in range(200):
        p = (lo + hi) / 2
        if 1 - (1 - tau_of(p)) ** (n - 1) > p:
            lo = p
        else:
            hi = p
    p = (lo + hi) / 2
    return tau_of(p), p


def throughput(n, standard="ac", width=80, mcs=7, gi_ns=800, payload=1400, ack_mbps=None):
    """Saturated throughput (Mbit/s of UDP payload) and collision probability."""
    ack_mbps = ack_mbps or ack_rate(mcs)
    tau, p = bianchi_tau(n)
    t_data = ppdu_duration(standard, width, mcs, gi_ns, payload + OVERHEAD_BYTES)
    t_ack = legacy_duration(ACK_BYTES, ack_mbps)
    ts = t_data + SIFS + t_ack + AIFS
    tc = ts
    p_tr = 1 - (1 - tau) ** n
    p_s = n * tau * (1 - tau) ** (n - 1) / p_tr
    slot = (1 - p_tr) * SLOT + p_tr * p_s * ts + p_tr * (1 - p_s) * tc
    return p_s * p_tr * payload * 8 / slot / 1e6, p


def from_csv(path):
    with open(path, newline="") as f:
        rows = list(csv.DictReader(f))
    if not rows or "aggregation" not in rows[0]:
        sys.exit(f"{path}: not a wifi-ping CSV with an 'aggregation' column")
    groups = {}
    for r in rows:
        if r["aggregation"] != "false" or r["ofdma"] == "true" or not r["bgUpRxMbps"]:
            continue
        if r["rateControl"] != "constant" or float(r["bgDownMbps"] or 0) > 0:
            continue
        key = (r["standard"], int(r["width"]), int(r["mcs"]), int(r["gi"]), int(r["numClients"]))
        tx, acked = int(r.get("staDataTx") or 0), int(r.get("staDataAcked") or 0)
        p_sim = 1 - acked / tx if tx else float("nan")
        groups.setdefault(key, []).append((float(r["bgUpRxMbps"]), float(r["bgUpMbps"]), p_sim))
    if not groups:
        sys.exit(f"{path}: no rows with --aggregation=false, --ofdma=false, constant rate and "
                 "uplink background traffic only")
    print("Throughput (Mbit/s) and collision probability per attempt (p), simulation vs model")
    print(f"{'std':4}{'width':>6}{'mcs':>4}{'gi':>5}{'n':>5}{'runs':>5}{'sim':>9}{'model':>8}"
          f"{'diff %':>8}{'p sim':>8}{'p model':>8}")
    for (std, width, mcs, gi, n), vals in sorted(groups.items()):
        sim = sum(v[0] for v in vals) / len(vals)
        ps = [v[2] for v in vals if not math.isnan(v[2])]
        p_sim = sum(ps) / len(ps) if ps else float("nan")
        model, p = throughput(n, std, width, mcs, gi)
        offered = vals[0][1] * n
        note = "" if offered > 1.2 * model else "  (offered load below saturation)"
        p_txt = f"{p_sim:>8.3f}" if not math.isnan(p_sim) else f"{'-':>8}"
        print(f"{std:4}{width:>6}{mcs:>4}{gi:>5}{n:>5}{len(vals):>5}{sim:>9.2f}{model:>8.2f}"
              f"{100 * (sim - model) / model:>8.1f}{p_txt}{p:>8.3f}{note}")


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--standard", choices=["ac", "ax"], default="ac")
    ap.add_argument("--width", type=int, choices=[20, 40, 80, 160], default=80)
    ap.add_argument("--mcs", type=int, default=7)
    ap.add_argument("--gi", type=int, default=800, help="guard interval in ns")
    ap.add_argument("--payload", type=int, default=1400, help="UDP payload in bytes")
    ap.add_argument("--clients", type=int, nargs="+", default=[1, 2, 5, 10, 20, 50])
    ap.add_argument("--csv", help="compare with the rows of a wifi-ping CSV instead")
    a = ap.parse_args()
    if a.csv:
        from_csv(a.csv)
        return
    if a.mcs > (9 if a.standard == "ac" else 11):
        ap.error("--mcs too high for this standard")
    print(f"802.11{a.standard}, {a.width} MHz, MCS {a.mcs}, GI {a.gi} ns, "
          f"{a.payload}-byte UDP payload, no aggregation, saturated uplink")
    print(f"{'clients':>8}{'Mbit/s':>10}{'p coll':>8}")
    for n in a.clients:
        s, p = throughput(n, a.standard, a.width, a.mcs, a.gi, a.payload)
        print(f"{n:>8}{s:>10.2f}{p:>8.3f}")


if __name__ == "__main__":
    main()
