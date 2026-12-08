"""SVG views for the field capture and a separate, seeded teaching model."""
import math
import random
import statistics
from html import escape


class Canvas:
    def __init__(self, height, title, caption):
        self.parts = [f'<svg xmlns="http://www.w3.org/2000/svg" width="1000" height="{height}" viewBox="0 0 1000 {height}">',
                      '<rect width="100%" height="100%" fill="#f3f6fa"/>',
                      '<g font-family="Arial, sans-serif">']
        self.text(32, 46, title, 26, bold=True)
        self.text(32, 75, caption, 16)

    def text(self, x, y, value, size=15, color="#19324a", anchor="start", bold=False):
        weight = 700 if bold else 400
        self.parts.append(f'<text x="{x}" y="{y}" text-anchor="{anchor}" font-weight="{weight}" font-size="{size}" fill="{color}">{escape(str(value))}</text>')

    def rect(self, x, y, w, h, color="white", radius=0):
        self.parts.append(f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="{radius}" fill="{color}"/>')

    def line(self, x, y, u, v, color="#ccd7df", width=1):
        self.parts.append(f'<line x1="{x}" y1="{y}" x2="{u}" y2="{v}" stroke="{color}" stroke-width="{width}"/>')

    def dot(self, x, y, color, label):
        self.parts.append(f'<circle cx="{x}" cy="{y}" r="5" fill="{color}"><title>{escape(str(label))}</title></circle>')

    def write(self, path):
        path.write_text("\n".join(self.parts + ["</g></svg>\n"]), encoding="utf-8")


def field(rows, path):
    values = sorted(int(r["rssi_dbm_node_a"]) for r in rows if r["tip"] == "diagnostic")
    markers = sorted((int(r["mesaj"].split("m")[0]), r["stare_receptie_node_a"] == "primit")
                     for r in rows if r["tip"] == "chat")
    c = Canvas(686, "Măsurători în teren   /   Cetățuia Brașov",
               "8 decembrie 2026     •     Nod B → Nod A     •     Date recuperate de la receptor")
    teal = "#087e79"
    for i, (name, value) in enumerate([
            ("Recepții", len(values)), ("Medie RSSI", f"{statistics.mean(values):.2f} dBm"),
            ("Mediană", f"{statistics.median(values):g} dBm"), ("Interval", f"{min(values)} … {max(values)} dBm")]):
        x = 30 + 238*i
        c.rect(x, 100, 224, 85, radius=10)
        c.text(x+16, 128, name)
        c.text(x+16, 163, value, 22, teal, bold=True)
    c.rect(30, 205, 460, 286, radius=10)
    c.text(50, 240, "Distribuția RSSI", 20, bold=True)
    c.text(50, 266, "Număr de recepții pe interval de 5 dBm")
    bins = list(range(-100, -50, 5))
    counts = [sum(b <= v < b+5 for v in values) for b in bins]
    for i, (b, n) in enumerate(zip(bins, counts)):
        x, h = 63+41*i, 122*n/max(counts)
        c.rect(x-14, 432-h, 28, h, teal, 2)
        c.text(x, 423-h, n, anchor="middle")
        c.text(x, 454, b, 13, anchor="middle")
    c.text(50, 478, "Limita inferioară a intervalului (dBm)", 13)
    c.rect(510, 205, 460, 286, radius=10)
    c.text(530, 240, "Boxplot RSSI", 20, bold=True)
    c.text(530, 266, "Cutia cuprinde jumătatea centrală a valorilor.")
    q1, med, q3 = statistics.quantiles(values, method="inclusive")
    def pos(v):
        return 550+7.6*(v+100)
    c.line(pos(min(values)), 345, pos(max(values)), 345, teal, 2)
    c.rect(pos(q1), 314, pos(q3)-pos(q1), 62, "#98ded4")
    for v in (min(values), med, max(values)):
        c.line(pos(v), 310, pos(v), 380, "#19324a", 3)
    for v in range(-100, -49, 10):
        c.text(pos(v), 406, v, anchor="middle")
    c.text(530, 443, f"Q1 = {q1:g}     •     Mediană = {med:g}     •     Q3 = {q3:g} dBm")
    c.text(530, 470, "Extremitățile indică minimul și maximul observat.", 14)
    c.rect(30, 511, 940, 148, radius=10)
    c.text(50, 545, "Distanțe consemnate în chat", 20, bold=True)
    for i, (distance, received) in enumerate(markers):
        x = 105+131*i
        color = teal if received else "#9a5200"
        c.text(x, 588, f"{distance} m", 21, color, "middle", True)
        c.text(x, 614, "Primit pe A" if received else "Doar pe B", 15, color, "middle")
    c.text(50, 643, "Fiecare marcaj se referă la un mesaj individual. Poziția fiecărui diagnostic RSSI nu a fost înregistrată.", 14)
    c.write(path)


SCENES = [("Interior liber", "#1564ad", 0.06, [1, 5, 10, 15, 20, 25]),
          ("Doi pereți", "#ae4c10", 0.34, [1, 5, 10, 15, 20, 25]),
          ("Exterior", "#087e79", 0.13, [1, 10, 20, 25, 40, 50, 75, 100])]


def model(qa, save, out):
    rng = random.Random(20261208)
    summary, raw = [], []
    for scene, color, slope, distances in SCENES:
        for d in distances:
            p = min(.92, .025+slope*d/20)
            batch = []
            for seq in range(1, 101):
                for retry in range(4):
                    delivered = rng.random() >= p
                    if delivered:
                        break
                rtt = round(12+.15*d+200*retry+rng.uniform(0, 15), 2) if delivered else None
                batch.append(dict(delivered=delivered, retries=retry, rtt=rtt, rssi=None, error=""))
                raw.append(dict(origin="MODEL", scenario=scene, distance_m=d, seq=seq,
                                delivered=int(delivered), retries=retry, rtt_ms=rtt))
            summary.append(dict(origin="MODEL", scenario=scene, distance_m=d,
                                **qa.summarize(batch, "ui")))
    out.mkdir(parents=True, exist_ok=True)
    save(out/"model_messages.csv", raw)
    save(out/"model_summary.csv", summary)
    c = Canvas(1000, "Latență, livrare și retransmisii",
               "Serie de referință generată   •   100 de mesaje pentru fiecare combinație de distanță și mediu")
    for i, (scene, color, _, _) in enumerate(SCENES):
        c.dot(48+240*i, 109, color, scene)
        c.text(62+240*i, 115, scene)
    panels = [("median_rtt_ms", "Latență mediană (ms)"), ("p95_rtt_ms", "Percentila 95 a latenței (ms)"),
              ("final_loss_pct", "Fără confirmare (%)"), ("first_try_pct", "Livrare din prima (%)"),
              ("recovered_pct", "Recuperare prin retry (%)"),
              ("delivered_retransmissions", "Retransmisii la mesaje livrate")]
    for i, (key, title) in enumerate(panels):
        x, y = 30+480*(i%2), 140+280*(i//2)
        c.rect(x, y, 460, 262, radius=10)
        c.text(x+20, y+31, title, 19, bold=True)
        limit = 100 if key.endswith("pct") else max(4, 20*math.ceil(max(r[key] for r in summary)/20))
        for j in range(5):
            v = y+196-36*j
            c.line(x+58, v, x+430, v)
            c.text(x+48, v+5, f"{limit*j/4:g}", 13, anchor="end")
            c.text(x+58+93*j, y+218, 25*j, 13, anchor="middle")
        c.text(x+244, y+244, "Distanță (m)", 14, anchor="middle")
        for scene, color, _, _ in SCENES:
            prev = None
            for r in summary:
                if r["scenario"] != scene:
                    continue
                point = (x+58+3.72*r["distance_m"], y+196-144*r[key]/limit)
                if prev:
                    c.line(*prev, *point, color, 2)
                c.dot(*point, color, f"{scene}, {r['distance_m']} m, {r[key]}")
                prev = point
    c.write(out/"model.svg")
