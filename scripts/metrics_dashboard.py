"""SVG views for the field capture."""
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
