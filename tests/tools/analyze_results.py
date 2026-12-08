#!/usr/bin/env python3
"""Analiza datelor brute de performanta (rol QA) - Proiect APD 2, mesagerie ESP32.

Citeste fisierele brute din tests/results/ care respecta conventia de nume

    <TEST>_<scenariu>_<distanta>_<directie>_r<rulare>_<sursa>.csv
    ex.:  PT-01_los_1m_AtoB_r1_ui.csv     PT-06_outdoor_25m_BtoA_r2_fw.csv

unde sursa este:
    ui  = export CSV din panoul de diagnostic (DATA -> ACK, RTT masurat de firmware):
          seq,scenario,id,status,retries,rtt_ms,rssi,error,timestamp
    fw  = /api/metrics.csv sau /test din consola seriala (PING -> PONG):
          seq,acked,rtt_ms,retries,rssi_dbm

Nu inventeaza si nu completeaza date: daca nu exista fisiere brute, scriptul
spune asta si se opreste. Definitiile statisticilor sunt aceleasi ca in firmware
(retry_manager.cpp) si in diagnostics.js:
    - deviatia standard este cea de populatie (impartire la N),
    - percentila 95 este "nearest-rank": rang = ceil(0.95 * N),
    - statisticile de RTT se calculeaza doar pe mesajele livrate (ACK primit),
    - RTT-ul din firmware porneste de la prima transmisie, deci include asteptarea
      pentru retransmisii; de aceea se raporteaza si mediana/p95 pe mesajele livrate
      din prima incercare (*_first_try_ms),
    - ui_send_errors = randuri esuate din alt motiv decat timeout de ACK (ex. WebSocket
      inchis); sunt excluse din numarul de mesaje trimise si din ratele de livrare.

Utilizare:
    python tests/tools/analyze_results.py
    python tests/tools/analyze_results.py --source fw --no-plots
Iesiri in tests/results/derived/ (nu in tests/results/, ca sa nu fie
confundate cu datele brute).
"""
import argparse
import csv
import math
import re
import statistics
import sys
from collections import defaultdict
from pathlib import Path

NAME_RE = re.compile(
    r"^(?P<test>[A-Z]{2}-\d{2})_(?P<scenario>[A-Za-z0-9-]+)_(?P<dist>\d+(?:\.\d+)?m|na)"
    r"_(?P<dir>AtoB|BtoA)_r(?P<run>\d+)_(?P<src>ui|fw)\.csv$"
)


def percentile_nearest_rank(sorted_vals, p):
    if not sorted_vals:
        return None
    rank = max(1, math.ceil(p / 100.0 * len(sorted_vals)))
    return sorted_vals[min(rank, len(sorted_vals)) - 1]


def to_float(s):
    try:
        return float(s)
    except (TypeError, ValueError):
        return None


def read_rows(path, src):
    """Returneaza lista de dict: delivered(bool), retries(int), rtt(float|None), rssi(float|None)."""
    out = []
    with open(path, newline="", encoding="utf-8-sig") as f:
        for r in csv.DictReader(f):
            if src == "ui":
                delivered = (r.get("status", "").strip().lower() == "delivered")
                rssi = to_float(r.get("rssi"))
            else:
                delivered = (r.get("acked", "").strip() == "1")
                rssi = to_float(r.get("rssi_dbm"))
            retries = to_float(r.get("retries"))
            rtt = to_float(r.get("rtt_ms")) if delivered else None
            if rssi == 0:  # 0 dBm nu e o valoare reala: firmware-ul pune 0 cand nu are RSSI
                rssi = None
            err = (r.get("error") or "").strip() if src == "ui" else ""
            out.append({"delivered": delivered,
                        "retries": int(retries) if retries is not None else 0,
                        "rtt": rtt, "rssi": rssi, "error": err})
    return out


def summarize(rows, src):
    # UI exports local send errors separately from accepted sends without an ACK.
    attempted = len(rows)
    rows = [r for r in rows if r["delivered"] or r["error"] in ("", "Timeout / No ACK")]
    sent = len(rows)
    delivered = [r for r in rows if r["delivered"]]
    first_try = [r for r in delivered if r["retries"] == 0]
    recovered = [r for r in delivered if r["retries"] > 0]
    failed = sent - len(delivered)
    rtts = sorted(r["rtt"] for r in delivered if r["rtt"] is not None)
    rtts_ft = sorted(r["rtt"] for r in first_try if r["rtt"] is not None)
    rssis = [r["rssi"] for r in rows if r["rssi"] is not None]
    limit = 500.0 if src == "ui" else 50.0  # cerinte nefunctionale: ACK < 500 ms (UI), RTT radio < 50 ms (fw)

    def pct(n):
        return round(100.0 * n / sent, 2) if sent else None

    return {
        "attempted": attempted,
        "sent": sent,
        "delivered": len(delivered),
        "first_try": len(first_try),
        "recovered_by_retry": len(recovered),
        "failed": failed,
        "first_try_pct": pct(len(first_try)),
        "recovered_pct": pct(len(recovered)),
        "final_loss_pct": pct(failed),
        "delivered_retransmissions": sum(r["retries"] for r in delivered),
        "mean_rtt_ms": round(statistics.fmean(rtts), 2) if rtts else None,
        "std_rtt_ms": round(statistics.pstdev(rtts), 2) if len(rtts) > 1 else (0.0 if rtts else None),
        "median_rtt_ms": round(statistics.median(rtts), 2) if rtts else None,
        "p95_rtt_ms": percentile_nearest_rank(rtts, 95),
        "median_rtt_first_try_ms": round(statistics.median(rtts_ft), 2) if rtts_ft else None,
        "p95_rtt_first_try_ms": percentile_nearest_rank(rtts_ft, 95),
        "ui_send_errors": attempted - sent,
        "min_rtt_ms": rtts[0] if rtts else None,
        "max_rtt_ms": rtts[-1] if rtts else None,
        "pct_rtt_under_limit": round(100.0 * sum(1 for v in rtts if v < limit) / sent, 2) if sent else None,
        "rtt_limit_ms": limit,
        "mean_rssi_dbm": round(statistics.fmean(rssis), 2) if rssis else None,
    }


def dist_value(tok):
    return float(tok[:-1]) if tok.endswith("m") else float("inf")


def write_csv(path, rows, fieldnames):
    with open(path, "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=fieldnames)
        w.writeheader()
        for r in rows:
            w.writerow(r)


def md_table(rows, cols):
    def fmt(v):
        return "-" if v is None else str(v)
    lines = ["| " + " | ".join(cols) + " |", "|" + "|".join(["---"] * len(cols)) + "|"]
    for r in rows:
        lines.append("| " + " | ".join(fmt(r.get(c)) for c in cols) + " |")
    return "\n".join(lines)


def make_plots(by_cond_rows, pooled_rtts, out_dir, src):
    try:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
    except ImportError:
        print("matplotlib lipseste: graficele sunt sarite (pip install matplotlib).")
        return
    scenarios = sorted({(r["test"], r["scenario"], r["direction"]) for r in by_cond_rows})
    for test, scen, direction in scenarios:
        rows = sorted((r for r in by_cond_rows
                       if (r["test"], r["scenario"], r["direction"]) == (test, scen, direction)),
                      key=lambda r: dist_value(r["distance"]))
        labels = [r["distance"] for r in rows]
        fig, ax = plt.subplots(1, 3, figsize=(15, 4.2))
        data = [pooled_rtts[(test, scen, r["distance"], direction)] for r in rows]
        if any(data):
            ax[0].boxplot([d if d else [float("nan")] for d in data], showfliers=True)
            ax[0].set_xticks(range(1, len(labels) + 1))
            ax[0].set_xticklabels(labels)
        ax[0].set_title("RTT (doar mesaje livrate)")
        ax[0].set_ylabel("ms")
        ax[0].set_xlabel("distanta")
        x = range(len(rows))
        ft = [r["first_try_pct"] or 0 for r in rows]
        rc = [r["recovered_pct"] or 0 for r in rows]
        fl = [r["final_loss_pct"] or 0 for r in rows]
        ax[1].bar(x, ft, label="livrat din prima")
        ax[1].bar(x, rc, bottom=ft, label="recuperat prin retry")
        ax[1].bar(x, fl, bottom=[a + b for a, b in zip(ft, rc)], label="fara ACK in fereastra de masurare")
        ax[1].set_xticks(list(x))
        ax[1].set_xticklabels(labels)
        ax[1].set_ylim(0, 100)
        ax[1].set_ylabel("% din mesaje trimise")
        ax[1].set_title("Rezultatul livrarii")
        ax[1].legend(fontsize=8)
        rs = [r["mean_rssi_dbm"] for r in rows]
        ax[2].plot(list(x), [v if v is not None else float("nan") for v in rs], marker="o")
        ax[2].set_xticks(list(x))
        ax[2].set_xticklabels(labels)
        ax[2].set_title("RSSI mediu")
        ax[2].set_ylabel("dBm")
        fig.suptitle(f"{test} / {scen} / {direction} (sursa: {src})")
        fig.tight_layout()
        fig.savefig(out_dir / f"{test}_{scen}_{direction}_{src}.png", dpi=130)
        plt.close(fig)


def main():
    here = Path(__file__).resolve().parent
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--results-dir", default=str(here.parent / "results"))
    ap.add_argument("--out-dir", default=None, help="implicit: <results-dir>/derived")
    ap.add_argument("--source", choices=["ui", "fw", "both"], default="both")
    ap.add_argument("--no-plots", action="store_true")
    args = ap.parse_args()

    res_dir = Path(args.results_dir)
    out_dir = Path(args.out_dir) if args.out_dir else res_dir / "derived"
    files = []
    for p in sorted(res_dir.glob("*.csv")):
        m = NAME_RE.match(p.name)
        if m and (args.source == "both" or m["src"] == args.source):
            files.append((p, m.groupdict()))
    if not files:
        print(f"Nu exista fisiere brute care sa respecte conventia de nume in {res_dir}.\n"
              "Nimic de analizat (scriptul nu genereaza date).")
        return 0
    per_run, pooled_rows = [], defaultdict(list)
    for p, m in files:
        rows = read_rows(p, m["src"])
        if not rows:
            print(f"ATENTIE: {p.name} nu contine randuri; ignorat.")
            continue
        s = summarize(rows, m["src"])
        per_run.append({"file": p.name, "test": m["test"], "scenario": m["scenario"],
                        "distance": m["dist"], "direction": m["dir"], "run": int(m["run"]),
                        "source": m["src"], **s})
        key = (m["src"], m["test"], m["scenario"], m["dist"], m["dir"])
        pooled_rows[key].extend(rows)

    if not per_run:
        print("Fisierele brute nu contin randuri de masurare. Nimic de analizat.")
        return 0
    out_dir.mkdir(parents=True, exist_ok=True)

    by_cond = []
    for (src, test, scen, dist, direction), rows in sorted(
            pooled_rows.items(), key=lambda kv: (kv[0][0], kv[0][1], kv[0][2], dist_value(kv[0][3]), kv[0][4])):
        runs = sum(1 for r in per_run if (r["source"], r["test"], r["scenario"], r["distance"], r["direction"])
                   == (src, test, scen, dist, direction))
        by_cond.append({"source": src, "test": test, "scenario": scen, "distance": dist,
                        "direction": direction, "runs": runs, **summarize(rows, src)})

    cols_run = list(per_run[0].keys())
    cols_cond = list(by_cond[0].keys())
    write_csv(out_dir / "summary_per_run.csv", per_run, cols_run)
    write_csv(out_dir / "summary_by_condition.csv", by_cond, cols_cond)
    show = ["source", "test", "scenario", "distance", "direction", "runs", "attempted", "sent", "first_try_pct",
            "recovered_pct", "final_loss_pct", "mean_rtt_ms", "std_rtt_ms", "median_rtt_ms",
            "p95_rtt_ms", "median_rtt_first_try_ms", "pct_rtt_under_limit", "ui_send_errors", "mean_rssi_dbm"]
    md = md_table(by_cond, show)
    (out_dir / "summary_by_condition.md").write_text(md + "\n", encoding="utf-8")
    print(md)
    print(f"\nScris in {out_dir}: summary_per_run.csv, summary_by_condition.csv, summary_by_condition.md")

    # avertismente de calitate a datelor
    for r in by_cond:
        if r["sent"] < 100 and r["source"] == "ui":
            print(f"ATENTIE: {r['test']}/{r['scenario']}/{r['distance']}/{r['direction']}: "
                  f"doar {r['sent']} mesaje (cerinta: minimum 100).")

    if not args.no_plots:
        for src in ("ui", "fw"):
            sub = [r for r in by_cond if r["source"] == src]
            if sub and args.source in ("both", src):
                make_plots(sub, pooled_rtts_for(pooled_rows, src), out_dir, src)
    return 0


def pooled_rtts_for(pooled_rows, src):
    out = defaultdict(list)
    for (s, test, scen, dist, direction), rows in pooled_rows.items():
        if s == src:
            out[(test, scen, dist, direction)].extend(
                r["rtt"] for r in rows if r["delivered"] and r["rtt"] is not None)
    return out


if __name__ == "__main__":
    sys.exit(main())
