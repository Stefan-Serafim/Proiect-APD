"""Plot receiver evidence or QA sender batches. Python 3.9+, standard library."""
import argparse
import csv
import math
import statistics as stats
import sys
from collections import defaultdict
from html import escape
from pathlib import Path
import metrics_dashboard as dashboard
import message_analysis

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests" / "tools"))
import analyze_results as qa


def read(path):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        rows = list(csv.DictReader(stream))
    if not rows or any(None in r or None in r.values() for r in rows):
        raise ValueError(f"{path}: empty or malformed CSV")
    return rows


def save(path, rows):
    with path.open("w", encoding="utf-8", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=rows[0], lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)


def chart(path, title, note, panels):
    """Independent numeric axes. Missing measurements never become zeroes."""
    height = 94 + 235 * len(panels)
    svg = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 900 {height}" width="900" height="{height}">',
           '<rect width="100%" height="100%" fill="white"/>',
           '<g font-family="sans-serif" fill="#18354b">']

    def label(x, y, value, size=14, anchor="start"):
        svg.append(f'<text x="{x}" y="{y}" font-size="{size}" text-anchor="{anchor}">{escape(str(value))}</text>')

    label(26, 34, title, 23)
    label(26, 60, note)
    for i, (name, points) in enumerate(panels):
        top = 108 + 235 * i
        label(26, top - 15, name, 17)
        if not points:
            label(85, top + 60, "No observations")
            continue
        xs, ys = zip(*points)
        xmax = max(max(xs), 1)
        low, high = (min(ys)-2, max(ys)+2) if "dBm" in name else (0, max(1, max(ys)))
        if "%" in name:
            high = 100
        for j in range(6):
            y = top + 32*j
            svg.append(f'<path d="M88 {y}h770" stroke="#d6e1e8"/>')
            label(77, y+5, f"{high-(high-low)*j/5:.4g}", anchor="end")
            label(88+154*j, top+184, f"{xmax*j/5:.4g}", anchor="middle")
        for x, y in points:
            cx = 88+770*x/xmax
            cy = top+160*(high-y)/(high-low)
            svg.append(f'<circle cx="{cx:.2f}" cy="{cy:.2f}" r="4" fill="#007c79"><title>{x:g}, {y:g}</title></circle>')
    path.write_text("\n".join(svg + ["</g></svg>\n"]), encoding="utf-8")


def receiver(path, out):
    rows = read(path)
    combined = "tip" in rows[0]
    points, seen = [], set()
    for r in rows:
        if combined and r["tip"] == "chat":
            continue
        if combined and r["tip"] != "diagnostic":
            raise ValueError("Unknown record type")
        mid, status, time, signal = [r[k].strip() for k in (
            ("id_mesaj", "stare_receptie_node_a", "timp_de_la_pornire_node_a_ms", "rssi_dbm_node_a")
            if combined else ("msg_id", "receiver_status", "receiver_uptime_ms", "rssi_dbm"))]
        if status.lower() not in ("primit", "received") or not mid or mid.lower() in seen:
            raise ValueError(f"Check receipt or duplicate ID {mid}")
        seen.add(mid.lower())
        if signal and int(signal) != 0:
            points.append((int(time)/1000, int(signal)))
    if not points:
        raise ValueError("No RSSI observations")
    values = [y for _, y in points]
    save(out / "receiver.csv", [dict(received=len(seen), samples=len(values),
        min_dbm=min(values), mean_dbm=round(stats.mean(values), 2),
        median_dbm=stats.median(values), max_dbm=max(values))])
    chart(out / "signal.svg", "Received diagnostics | signal strength",
          f"{len(values)} readings. Horizontal axis shows receiver uptime (seconds). Gaps have no inferred values.",
          [("RSSI (dBm)", points)])


def sender(folder, out):
    groups = defaultdict(list)
    for path in sorted(folder.glob("*.csv")):
        match = qa.NAME_RE.fullmatch(path.name)
        if not match:
            continue
        test, scene, dist, direction, run, src = match.groups()
        for row in read(path):
            state = row["status" if src == "ui" else "acked"].strip().lower()
            if state not in (("delivered", "failed") if src == "ui" else ("1", "0")):
                raise ValueError(f"{path}: unresolved status {state}")
            if src == "ui" and "error" not in row:
                raise ValueError(f"{path}: missing error column")
            if int(row["retries"]) < 0:
                raise ValueError(f"{path}: negative retries")
            if state in ("delivered", "1"):
                t = float(row["rtt_ms"])
                if not math.isfinite(t) or t < 0:
                    raise ValueError(f"{path}: invalid RTT")
        groups[test, scene, direction, src, dist].extend(qa.read_rows(path, src))
    if not groups:
        raise ValueError("No QA filenames found. See docs/testing_protocol.md")
    figures = defaultdict(list)
    summary = []
    for key, rows in sorted(groups.items()):
        test, scene, direction, src, dist = key
        measures = qa.summarize(rows, src)
        summary.append(dict(test=test, scenario=scene, direction=direction, source=src,
                            distance=dist, **measures))
        if dist != "na":
            figures[key[:-1]].append((qa.dist_value(dist), measures))
    save(out / "conditions.csv", summary)
    for key, records in figures.items():
        panels = [(label, [(x, m[k]) for x, m in records if m[k] is not None])
                  for k, label in [("median_rtt_ms", "Median RTT (ms)"),
                                   ("p95_rtt_ms", "95th percentile RTT (ms)"),
                                   ("final_loss_pct", "No ACK (%)"),
                                   ("first_try_pct", "First attempt (%)"),
                                   ("recovered_pct", "Recovered by retry (%)"),
                                   ("delivered_retransmissions", "Retransmissions on delivered messages")]]
        chart(out / ("_".join(key)+".svg"), " / ".join(key),
              "Distance (m) on every horizontal axis. Runs pooled by distance. See conditions.csv for sample sizes.", panels)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    capture = ROOT/"docs/management/field/node_a.csv"
    parser.add_argument("input", type=Path, nargs="?", default=capture,
                        help="Receiver CSV, consolidated messages.csv or directory of QA sender batches")
    parser.add_argument("--out", type=Path, default=Path("build/metrics"))
    parser.add_argument("--model", action="store_true", help="Also generate a separate synthetic example")
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    try:
        if args.input.is_dir():
            sender(args.input, args.out)
        else:
            with args.input.open(encoding="utf-8-sig", newline="") as stream:
                header = next(csv.reader(stream), [])
            if set(message_analysis.FIELDS).issubset(header):
                message_analysis.analyze(args.input, args.out, ROOT/"docs/model/model_messages.csv",
                                         qa, save, chart)
            else:
                receiver(args.input, args.out)
        if args.input.resolve() == capture.resolve():
            dashboard.field(read(capture), args.out/"field_dashboard.svg")
        if args.model:
            dashboard.model(qa, save, args.out/"model")
    except (OSError, ValueError, KeyError, csv.Error) as exc:
        parser.error(str(exc))
    print(args.out.resolve())


if __name__ == "__main__":
    main()
