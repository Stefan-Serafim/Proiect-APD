"""Read consolidated message logs, validate individual trials and aggregate once."""
import csv
import math
from collections import defaultdict
from decimal import Decimal, InvalidOperation

FIELDS = ("scenario", "distance_m", "seq", "delivered", "retries", "rtt_ms")


def load(path):
    observations = {}
    extras = 0
    with path.open(encoding="utf-8-sig", newline="") as stream:
        reader = csv.reader(stream)
        header = next(reader, [])
        if any(header.count(k) != 1 for k in FIELDS):
            raise ValueError(f"{path}: expected {FIELDS}")
        for line, row in enumerate(reader, 2):
            if not any(row):
                continue
            if len(row) != len(header):
                raise ValueError(f"Row {line}: column count differs from header")
            extras += sum(bool(v.strip()) for k, v in zip(header, row) if not k)
            scene, distance, seq, delivered, retries, rtt = (row[header.index(k)].strip() for k in FIELDS)
            scene = {"Doi pereti": "Doi pereți"}.get(scene, scene)
            distance, seq, retries = float(distance), int(seq), int(retries)
            key = scene, distance, seq
            if not scene or not math.isfinite(distance) or distance < 0 or retries < 0 or seq < 0:
                raise ValueError(f"Row {line}: invalid condition or counter")
            if key in observations or delivered not in ("0", "1") or bool(rtt) != (delivered == "1"):
                raise ValueError(f"Row {line}: duplicate trial or inconsistent delivery and RTT")
            try:
                t = Decimal(rtt) if rtt else None
            except InvalidOperation as exc:
                raise ValueError(f"Row {line}: invalid RTT") from exc
            if t is not None and (not t.is_finite() or t < 0 or not math.isfinite(float(t))):
                raise ValueError(f"Row {line}: invalid RTT")
            observations[key] = (bool(int(delivered)), retries, t)
    if not observations:
        raise ValueError("No message records")
    return observations, extras


def analyze(path, out, reference, qa, save, chart):
    data, extras = load(path)
    same = data == load(reference)[0]
    origin = "MODEL" if same else "INPUT"
    groups, scenes, total = defaultdict(list), defaultdict(list), []
    for (scene, distance, seq), (ok, retries, t) in sorted(data.items()):
        row = dict(delivered=ok, retries=retries, rtt=float(t) if t is not None else None,
                   rssi=None, error="")
        groups[scene, distance].append(row)
        scenes[scene].append(row)
        total.append(row)

    def metrics(rows):
        return dict(**qa.summarize(rows, "ui"), all_retries=sum(r["retries"] for r in rows))

    details = [dict(origin=origin, scenario=s, distance_m=d, **metrics(rows))
               for (s, d), rows in groups.items()]
    pooled = []
    links = []
    for i, (scene, rows) in enumerate(scenes.items(), 1):
        subset = [r for r in details if r["scenario"] == scene]
        limit = max((r["distance_m"] for r in subset if 100*r["failed"] <= r["sent"]), default=None)
        pooled.append(dict(origin=origin, scenario=scene, last_at_most_1pct_m=limit, **metrics(rows)))
        panels = [(label, [(r["distance_m"], r[k]) for r in subset if r[k] is not None])
                  for k, label in [("mean_rtt_ms", "RTT mediu (ms)"), ("std_rtt_ms", "Deviație standard RTT (ms)"),
                                   ("median_rtt_ms", "Mediană RTT (ms)"), ("p95_rtt_ms", "P95 RTT (ms)"),
                                   ("first_try_pct", "Livrare din prima (%)"), ("recovered_pct", "Recuperare prin retry (%)"),
                                   ("final_loss_pct", "Eșec final (%)"), ("all_retries", "Retransmisii totale")]]
        source = "messages.csv · aceeași serie ca în exemplul generat" if same else path.name
        chart(out/f"scenario_{i}.svg", scene, f"{source} · Distanță în metri · RTT doar pentru confirmări", panels)
        links.append(f"[{scene}](scenario_{i}.svg)")
    pooled.append(dict(origin=origin, scenario="Total", last_at_most_1pct_m=None, **metrics(total)))
    save(out/"by_distance.csv", details)
    save(out/"by_scenario.csv", pooled)
    lines = ["# Analiza mesajelor", "", " · ".join(links), "",
             f"Mesaje analizate — {len(data):,}. Combinații de mediu și distanță — {len(groups)}.".replace(",", ".")]
    if same:
        lines += ["", "Toate înregistrările coincid cu modelul de referință din `docs/model/model_messages.csv` după uniformizarea diacriticelor și a numerelor. Le numărăm o singură dată. Captura RSSI de pe nodul A este o sursă separată."]
    if extras:
        lines += ["", f"Valori ignorate în coloane fără antet — {extras}. Toate cele șase câmpuri de analiză au fost păstrate."]
    lines += ["", "## Rezultate pe scenariu", "",
              "Ultima distanță este cea mai mare poziție din tabel cu cel mult 1% eșecuri. Pragul se aplică separat fiecărei poziții. Totalul combină mesajele individuale, cu ponderi date de numărul de rânduri.", "",
              "| Mediu | Mesaje | Din prima | Recuperate | Eșecuri | Eșec (%) | Retry total | Ultima distanță (m) |",
              "|---|---:|---:|---:|---:|---:|---:|---:|"]
    def fmt(v):
        if isinstance(v, float) and v.is_integer():
            return str(int(v))
        return "—" if v is None else str(v).replace(".", ",")
    def table(row, keys):
        return "| " + " | ".join(fmt(row[k]) for k in keys.split()) + " |"
    lines.extend(table(r, "scenario sent first_try recovered_by_retry failed final_loss_pct all_retries last_at_most_1pct_m") for r in pooled)
    lines += ["", "## Latență și livrare pe distanțe", "",
              "RTT este în milisecunde. Media, deviația standard de populație (σ), mediana și percentila 95 folosesc doar confirmările. P95 este observația de rang ⌈0,95 × n⌉. Procentele folosesc toate mesajele din rând. Retransmisiile includ și încercările mesajelor fără confirmare.", "",
              "| Mediu | m | N | Prima (%) | Retry reușit (%) | Eșec (%) | Media | σ | Mediana | P95 |",
              "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|"]
    lines.extend(table(r, "scenario distance_m sent first_try_pct recovered_pct final_loss_pct mean_rtt_ms std_rtt_ms median_rtt_ms p95_rtt_ms") for r in details)
    lines += ["", "[CSV pe distanțe](by_distance.csv) · [CSV pe scenarii](by_scenario.csv)", "",
              "Fiecare rând de intrare reprezintă o trimitere acceptată. Fără jurnale pereche, lipsa confirmării poate însemna pierderea mesajului sau a răspunsului. Fișierul nu separă sensurile și nu identifică sesiuni independente. Pragul de 500 ms din CSV se referă la RTT, fără măsurarea duratei în browser."]
    (out/"README.md").write_text("\n".join(lines)+"\n", encoding="utf-8")
