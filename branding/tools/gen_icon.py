"""Generate Stratary iso-stack icon drafts (SVG) + preview HTML."""
import math, os, sys

OUT = sys.argv[1]
os.makedirs(OUT, exist_ok=True)

C30, S30 = math.cos(math.radians(30)), math.sin(math.radians(30))

PAL = {
    # name: (top, left, right)
    "found":  ("#5A6372", "#414856", "#2C313B"),
    "strat":  ("#5B9BE0", "#3A76B8", "#265586"),
    "sim":    ("#55CDBE", "#33A698", "#21786E"),
    "game":   ("#F4B947", "#D4921F", "#A06B12"),
    "app":    ("#D3DCE6", "#A3B1C1", "#76869A"),
}

def shade(hexc):
    r, g, b = (int(hexc[i:i+2], 16) for i in (1, 3, 5))
    f = lambda k: "#%02X%02X%02X" % tuple(min(255, int(c * k + (12 if k > 1 else 0))) for c in (r, g, b))
    return (f(1.35), f(1.0), f(0.72))

PAL.update({
    "hw":     shade("#1F2640"),   # Hardware / OS / API
    "wicked": shade("#161922"),   # Wicked Engine
    "detroit":shade("#002670"),   # Detroit renderer
    "stratg": shade("#0F7510"),   # Stratary
    "simc":   shade("#1F9FB8"),   # Simtary
})

def proj(x, y, z, u):
    return ((x - y) * C30 * u, (x + y) * S30 * u - z * u)

def box(x, y, z, w, d, h, col, u, seam):
    top, left, right = PAL[col]
    P = lambda a, b, c: proj(a, b, c, u)
    faces = [
        (left,  [P(x, y+d, z), P(x+w, y+d, z), P(x+w, y+d, z+h), P(x, y+d, z+h)]),
        (right, [P(x+w, y, z), P(x+w, y+d, z), P(x+w, y+d, z+h), P(x+w, y, z+h)]),
        (top,   [P(x, y, z+h), P(x+w, y, z+h), P(x+w, y+d, z+h), P(x, y+d, z+h)]),
    ]
    out = []
    for fill, pts in faces:
        s = " ".join(f"{a:.2f},{b:.2f}" for a, b in pts)
        stroke = f' stroke="{seam}" stroke-width="{u*0.06:.2f}" stroke-linejoin="round"' if seam else ""
        out.append(f'<polygon points="{s}" fill="{fill}"{stroke}/>')
    return out

G = 0.12  # vertical gap between layers

def scene(name):
    """Boxes: (x, y, z, w, d, h, colour)."""
    b = []
    z = 0.0
    if name in ("full",):
        b.append((0, 0, z, 4, 4, 0.35, "found")); z += 0.35 + G
    if name in ("layered", "layered_min", "layered_word"):
        th = 0.42
        for col in ("hw", "wicked", "detroit"):
            b.append((0, 0, z, 4, 4, th, col)); z += th + G * 0.6
        b.append((0, 0, z, 4, 4, th * 1.15, "stratg")); zs = z + th * 1.15 + G
        if name == "layered_min":
            b.append((0, 0, zs, 2.4, 2.4, 0.85, "simc"))
            b.append((0, 0, zs + 0.85 + G, 1.3, 1.3, 0.85, "game"))
            return b
        b.append((0, 0, zs, 2.5, 2.5, 0.85, "simc"))
        if name != "layered_word":
            b.append((2.85, 0, zs, 1.15, 1.6, 0.6, "app"))
        b.append((0, 2.85, zs, 1.6, 1.15, 0.45, "app"))
        zm = zs + 0.85 + G
        b.append((0, 0, zm, 1.35, 1.35, 0.85, "game"))
        b.append((1.6, 0, zm, 0.9, 1.0, 0.5, "app"))
        return b
    # Stratary base platform
    b.append((0, 0, z, 4, 4, 1.0, "strat")); zs = z + 1.0 + G
    if name == "minimal":
        b.append((0, 0, zs, 2.6, 2.6, 0.9, "sim"))
        b.append((0, 0, zs + 0.9 + G, 1.5, 1.5, 0.9, "game"))
        return b
    # apps on Stratary: Simtary (big, back) + another app (front right)
    b.append((0, 0, zs, 2.5, 2.5, 0.85, "sim"))
    b.append((2.85, 0, zs, 1.15, 1.6, 0.6, "app"))
    b.append((0, 2.85, zs, 1.6, 1.15, 0.45, "app"))
    zm = zs + 0.85 + G
    # apps on Simtary: Milistry (amber) + another
    b.append((0, 0, zm, 1.35, 1.35, 0.85, "game"))
    b.append((1.6, 0, zm, 0.9, 1.0, 0.5, "app"))
    return b

S_PATH, S_BOUNDS = eval(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "S_glyph.txt")).read())

def word_path(text):
    from fontTools.ttLib import TTFont
    from fontTools.pens.svgPathPen import SVGPathPen
    from fontTools.pens.transformPen import TransformPen
    from fontTools.pens.boundsPen import BoundsPen
    f = TTFont(os.path.join(os.path.dirname(os.path.abspath(__file__)), "DINish-Bold.ttf"))
    gs, cmap, hmtx = f.getGlyphSet(), f.getBestCmap(), f["hmtx"]
    pen, bp, x = SVGPathPen(gs), BoundsPen(gs), 0
    for ch in text:
        g = cmap[ord(ch)]
        gs[g].draw(TransformPen(pen, (1, 0, 0, 1, x, 0)))
        gs[g].draw(TransformPen(bp, (1, 0, 0, 1, x, 0)))
        x += hmtx[g][0]
    return pen.getCommands(), bp.bounds

def text_on_top(path, bounds, cx, cy, z, length, fill):
    """Text lying on the top plane centred at grid (cx, cy): baseline rises to the right (-y),
    letter-up points up-left (-x). length = baseline length in grid units."""
    x0, y0, x1, y1 = bounds
    k = length / (x1 - x0)
    gcx, gcy = (x0 + x1) / 2, (y0 + y1) / 2
    a, b = k * C30, -k * S30
    c, d = -k * C30, -k * S30
    e = (cx - cy) * C30 - (a * gcx + c * gcy)
    f = (cx + cy) * S30 - z - (b * gcx + d * gcy)
    return f'<path d="{path}" fill="{fill}" transform="matrix({a:.5f} {b:.5f} {c:.5f} {d:.5f} {e:.4f} {f:.4f})"/>'

WORD = word_path("Stratary")

def s_on_top(cx, cy, z, height, fill):
    """DINish 'S' lying on the top plane at grid (cx, cy): baseline rises to the right (-y),
    letter-up points up-left (-x)."""
    x0, y0, x1, y1 = S_BOUNDS
    k = height / (y1 - y0)
    gcx, gcy = (x0 + x1) / 2, (y0 + y1) / 2
    a, b = k * C30, -k * S30
    c, d = -k * C30, -k * S30
    e = (cx - cy) * C30 - (a * gcx + c * gcy)
    f = (cx + cy) * S30 - z - (b * gcx + d * gcy)
    return f'<path d="{S_PATH}" fill="{fill}" transform="matrix({a:.5f} {b:.5f} {c:.5f} {d:.5f} {e:.4f} {f:.4f})"/>'

def render(name, seam=None, size=256, letter=None):
    u = 1.0
    polys, xs, ys = [], [], []
    boxes = sorted(scene(name), key=lambda t: (t[2], t[0] + t[1]))
    for bx in boxes:
        x, y, z, w, d, h, col = bx
        for pt in [(x, y, z), (x+w, y, z), (x, y+d, z), (x+w, y+d, z),
                   (x, y, z+h), (x+w, y, z+h), (x, y+d, z+h), (x+w, y+d, z+h)]:
            px, py = proj(*pt, u); xs.append(px); ys.append(py)
        polys += box(*bx, u=u, seam=seam)
        if letter and col == "stratg":
            if name == "layered_word":
                polys.append(text_on_top(*WORD, 3.32, 2.0, z + h, 3.5, letter))
            else:
                polys.append(s_on_top(3.3, 3.3, z + h, 1.15, letter))
    minx, maxx, miny, maxy = min(xs), max(xs), min(ys), max(ys)
    w, h = maxx - minx, maxy - miny
    side = max(w, h) * 1.08
    vx, vy = minx - (side - w) / 2, miny - (side - h) / 2
    body = "\n  ".join(polys)
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="{vx:.2f} {vy:.2f} {side:.2f} {side:.2f}" '
            f'width="{size}" height="{size}">\n  {body}\n</svg>\n')

variants = {
    "G_word_white":    ("layered_word", None, "#F2F8EE"),
    "G_word_dark":     ("layered_word", None, "#0A4A0B"),
    "F_S_white":       ("layered", None, "#F2F8EE"),

    
}
for fn, v in variants.items():
    sc, seam = v[0], v[1]
    letter = v[2] if len(v) > 2 else None
    with open(os.path.join(OUT, f"stratary_{fn}.svg"), "w") as f:
        f.write(render(sc, seam, letter=letter))

# preview page
cells = []
for fn in variants:
    row = "".join(
        f'<div class="cell"><img src="stratary_{fn}.svg" width="{s}" height="{s}"><span>{s}</span></div>'
        for s in (256, 64, 32, 16))
    cells.append(f'<h3>{fn}</h3><div class="row dark">{row}</div><div class="row light">{row}</div>')
lockup = ('<h3>Powered by lockup</h3><div class="row dark lock"><img src="stratary_G_word_white.svg" width="56" height="56">'
          '<div><small>POWERED BY</small><b>STRATARY</b></div></div>'
          '<div class="row light lock"><img src="stratary_G_word_white.svg" width="56" height="56">'
          '<div><small>POWERED BY</small><b>STRATARY</b></div></div>')
html = f"""<html><head><style>
body{{font-family:Segoe UI,sans-serif;background:#888;margin:12px}}
h3{{margin:10px 0 4px;font-size:14px}}
.row{{display:flex;gap:24px;align-items:flex-end;padding:12px;width:fit-content}}
.dark{{background:#1f2228;color:#ccc}} .light{{background:#f4f5f7;color:#333}}
.cell{{display:flex;flex-direction:column;align-items:center;font-size:11px;gap:4px}}
.lock div{{display:flex;flex-direction:column;line-height:1}}
.lock small{{font-size:10px;letter-spacing:3px;opacity:.7}}
.lock b{{font-size:30px;letter-spacing:5px;font-weight:700}}
</style></head><body>{''.join(cells)}{lockup}</body></html>"""
with open(os.path.join(OUT, "preview.html"), "w") as f:
    f.write(html)
print("ok")
