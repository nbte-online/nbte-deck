#!/usr/bin/env python3
"""gen_icons.py - turns the site's app icons (cloud/web-src/src/content/apps.js) into src/aa_icons.h for Add apps,
and into res/store-icons.js for its page with tiles.

    python3 tools/gen_icons.py [APPS_JS] [OUT_H]      defaults: the monorepo's apps.js, src/aa_icons.h

Each app's icon on the site is a two-stop gradient and an SVG glyph stroked in a 24x24 box. The car has no SVG
renderer, so the glyph is flattened here into polylines (points in 1/16 of a glyph unit) that aa_ui.c strokes with
nbte_line. Supported: <path d> with M L H V C S Q A Z (absolute and relative), <rect rx>, <circle>. Stdlib only.
"""
import json
import math
import pathlib
import re
import sys

HERE = pathlib.Path(__file__).resolve().parent
DEFAULT_JS = HERE.parents[2] / "cloud" / "web-src" / "src" / "content" / "apps.js"
DEFAULT_OUT = HERE.parent / "src" / "aa_icons.h"
PAGE_OUT = HERE.parent / "res" / "store-icons.js"
SCALE = 16          # fixed point: 24 glyph units -> 384
CURVE_STEPS = 10    # segments per Bezier curve
ARC_STEP_DEG = 15   # one segment per this many degrees of an arc
EXTRA = [  # the app screens' own tiles: Restart iDrive, Settings, Connect, the store (first tile of Apps)
    ("_restart", ("#5C6470", "#22262C"), '<path d="M20.5 12a8.5 8.5 0 1 1-2.5-6"/><path d="M18 2.5V6h-3.5"/>'),
    ("_settings", ("#5C6470", "#22262C"),
     '<path d="M4 6h5M13 6h7M4 12h11M19 12h1M4 18h3M11 18h9"/>'
     '<circle cx="11" cy="6" r="2"/><circle cx="17" cy="12" r="2"/><circle cx="9" cy="18" r="2"/>'),
    ("_connect", ("#2B95FF", "#1452A8"),
     '<path d="M10 13a5 5 0 0 0 7.5.5l3-3a5 5 0 0 0-7-7l-1.7 1.7"/>'
     '<path d="M14 11a5 5 0 0 0-7.5-.5l-3 3a5 5 0 0 0 7 7l1.7-1.7"/>'),
    # the home screen's stock sections (T57), ids "@<HMI state>": own simple line drawings
    ("@20", ("#8B5CF6", "#4C1D95"), '<path d="M9 18V5l11-2v13"/><circle cx="6" cy="18" r="3"/><circle cx="17" cy="16" r="3"/>'),
    ("@40", ("#10B981", "#065F46"), '<path d="M12 2l7 19-7-4-7 4z"/>'),
    ("@30", ("#3B82F6", "#1E3A8A"),
     '<path d="M5 3h4l2 5-3 2a11 11 0 0 0 6 6l2-3 5 2v4a2 2 0 0 1-2 2A17 17 0 0 1 3 5a2 2 0 0 1 2-2z"/>'),
    ("@60", ("#64748B", "#1E293B"),
     '<path d="M3 16v-4l2-5h14l2 5v4z"/><circle cx="7" cy="17" r="2"/><circle cx="17" cy="17" r="2"/><path d="M3 12h18"/>'),
    ("@50", ("#0EA5E9", "#0C4A6E"),
     '<circle cx="12" cy="12" r="9"/><path d="M3 12h18M12 3a14 14 0 0 1 0 18M12 3a14 14 0 0 0 0 18"/>'),
    ("@1502", ("#F59E0B", "#92400E"),
     '<path d="M6 16V11a6 6 0 0 1 12 0v5l2 2H4z"/><path d="M10 21h4"/>'),
    ("_store", ("#F5A524", "#B45309"),
     '<path d="M4 8h16l-1.5 12h-13z"/><path d="M9 8a3 3 0 0 1 6 0"/><path d="M12 11.5v5M9.5 14h5"/>'),
    ("_pair", ("#5C6470", "#22262C"),
     '<rect x="3" y="2" width="11" height="20" rx="2"/><path d="M7 19h3M16 10h6M19 7v6"/>'),
    ("_devices", ("#5C6470", "#22262C"),
     '<rect x="3" y="2" width="10" height="18" rx="2"/><path d="M7 17h2M16 5h3q2 0 2 2v13q0 2-2 2h-9"/>'),
    ("_tile", ("#5C6470", "#22262C"),
     ''.join(f'<rect x="{x}" y="{y}" width="5" height="5" rx="1"/>' for y in (6, 13) for x in (2, 9.5, 17))),
    ("_menu", ("#5C6470", "#22262C"),
     '<path d="M9 5h12M9 12h12M9 19h12"/>' + ''.join(f'<circle cx="4" cy="{y}" r="1"/>' for y in (5, 12, 19))),
    ("_status", ("#5C6470", "#22262C"), '<path d="M2 12h5l3-9 4 18 3-9h5"/>'),
    ("_howto", ("#5C6470", "#22262C"),
     '<circle cx="12" cy="12" r="10"/><path d="M9 9a3 3 0 1 1 5 2q-2 1-2 3M12 17v.3"/>'),
    ("_forget", ("#E5484D", "#8E1B1F"),
     '<path d="M3 6h18M9 6V3h6v3M5 6l1 15h12l1-15M10 10v7M14 10v7"/>'),
    # the actions of App Installer's and Apps' native lists (aa_model.c action_image): the filter row, the card
    # buttons, Home's tile options; Remove uses _forget's bin
    ("_switch", ("#5C6470", "#22262C"), '<path d="M4 8h15M15 4l4 4-4 4M20 16H5M9 12l-4 4 4 4"/>'),
    ("_install", ("#22B36B", "#0B6B3A"),
     '<path d="M12 3v12M7 10l5 5 5-5M4 15v4a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2v-4"/>'),
    ("_update", ("#2B95FF", "#1452A8"),
     '<path d="M20 11a8 8 0 0 0-14.5-4.5M4 3.5V7h3.5M4 13a8 8 0 0 0 14.5 4.5M20 20.5V17h-3.5"/>'),
    ("_done", ("#22B36B", "#0B6B3A"), '<path d="M4 12.5l5 5L20 6"/>'),
    ("_open", ("#2B95FF", "#1452A8"), '<path d="M8 4.5v15l11.5-7.5z"/>'),
    ("_back", ("#5C6470", "#22262C"), '<path d="M19 12H5M11 6l-6 6 6 6"/>'),
    ("_move", ("#5C6470", "#22262C"),
     '<path d="M12 3v18M3 12h18M9 6l3-3 3 3M9 18l3 3 3-3M6 9l-3 3 3 3M18 9l3 3-3 3"/>'),
    ("_show", ("#5C6470", "#22262C"), '<path d="M2 12Q12 1 22 12Q12 23 2 12z"/><circle cx="12" cy="12" r="3"/>'),
    ("_hide", ("#5C6470", "#22262C"),
     '<path d="M2 12Q12 1 22 12Q12 23 2 12z"/><circle cx="12" cy="12" r="3"/><path d="M4 4l16 16"/>'),
    ("_size", ("#5C6470", "#22262C"), '<path d="M14 4h6v6M10 20H4v-6M20 4l-6 6M4 20l6-6"/>'),
]


def read_apps(text):
    """[(name, (color0, color1), glyph svg)] in file order."""
    apps = []
    pattern = r"^  (\w+): \{\s*color: \[\"(#\w{6})\", \"(#\w{6})\"\],\s*glyph: '([^']*)'"
    for m in re.finditer(pattern, text, re.M):
        apps.append((m.group(1), (m.group(2), m.group(3)), m.group(4)))
    return apps


def tokens(d):
    """Path data split into commands and numbers ("1.5.5" is two numbers, as in SVG)."""
    return re.findall(r"[A-Za-z]|-?(?:\d+\.?\d*|\.\d+)(?:e-?\d+)?", d)


def arc_points(p0, rx, ry, phi, large, sweep, p1):
    """Points of an SVG elliptical arc from p0 to p1 (endpoint form, SVG spec F.6.5), p0 excluded."""
    if rx == 0 or ry == 0:
        return [p1]
    cos_p, sin_p = math.cos(math.radians(phi)), math.sin(math.radians(phi))
    dx, dy = (p0[0] - p1[0]) / 2, (p0[1] - p1[1]) / 2
    x1, y1 = cos_p * dx + sin_p * dy, -sin_p * dx + cos_p * dy
    rx, ry = abs(rx), abs(ry)
    lam = x1 * x1 / (rx * rx) + y1 * y1 / (ry * ry)
    if lam > 1:
        rx, ry = rx * math.sqrt(lam), ry * math.sqrt(lam)
    num = rx * rx * ry * ry - rx * rx * y1 * y1 - ry * ry * x1 * x1
    den = rx * rx * y1 * y1 + ry * ry * x1 * x1
    coef = math.sqrt(max(0.0, num / den)) * (-1 if large == sweep else 1)
    cx1, cy1 = coef * rx * y1 / ry, -coef * ry * x1 / rx
    cx = cos_p * cx1 - sin_p * cy1 + (p0[0] + p1[0]) / 2
    cy = sin_p * cx1 + cos_p * cy1 + (p0[1] + p1[1]) / 2
    a0 = math.atan2((y1 - cy1) / ry, (x1 - cx1) / rx)
    a1 = math.atan2((-y1 - cy1) / ry, (-x1 - cx1) / rx)
    delta = a1 - a0
    if sweep and delta < 0:
        delta += 2 * math.pi
    elif not sweep and delta > 0:
        delta -= 2 * math.pi
    steps = max(2, int(abs(math.degrees(delta)) / ARC_STEP_DEG))
    out = []
    for i in range(1, steps + 1):
        a = a0 + delta * i / steps
        ex, ey = rx * math.cos(a), ry * math.sin(a)
        out.append((cos_p * ex - sin_p * ey + cx, sin_p * ex + cos_p * ey + cy))
    out[-1] = p1
    return out


def bezier(p0, c1, c2, p3):
    """Cubic Bezier points, p0 excluded."""
    out = []
    for i in range(1, CURVE_STEPS + 1):
        t = i / CURVE_STEPS
        u = 1 - t
        out.append(tuple(u ** 3 * p0[k] + 3 * u * u * t * c1[k] + 3 * u * t * t * c2[k] + t ** 3 * p3[k]
                         for k in (0, 1)))
    return out


ARGS = {"M": 2, "L": 2, "H": 1, "V": 1, "C": 6, "S": 4, "Q": 4, "A": 7, "Z": 0}


def path_lines(d):
    """Polylines of one path's data."""
    lines, cur, pos, start, cmd, last_ctrl = [], [], (0.0, 0.0), (0.0, 0.0), "M", None
    toks, i = tokens(d), 0
    while i < len(toks):
        if toks[i].isalpha():
            cmd = toks[i]
            i += 1
            if cmd in "Zz":
                cur.append(start)
                pos = start
                lines.append(cur)
                cur, last_ctrl = [], None
                continue
        n = ARGS[cmd.upper()]
        v = [float(t) for t in toks[i:i + n]]
        i += n
        rel = cmd.islower()
        ox, oy = pos if rel else (0.0, 0.0)
        up = cmd.upper()
        ctrl = None
        if up == "M":
            if len(cur) > 1:
                lines.append(cur)
            pos = start = (v[0] + ox, v[1] + oy)
            cur = [pos]
            cmd = "l" if rel else "L"     # further pairs are line-to
        elif up == "L":
            pos = (v[0] + ox, v[1] + oy)
            cur.append(pos)
        elif up == "H":
            pos = (v[0] + ox, pos[1])
            cur.append(pos)
        elif up == "V":
            pos = (pos[0], v[0] + oy)
            cur.append(pos)
        elif up in "CS":
            if up == "C":
                c1, c2, end = (v[0] + ox, v[1] + oy), (v[2] + ox, v[3] + oy), (v[4] + ox, v[5] + oy)
            else:
                c1 = (2 * pos[0] - last_ctrl[0], 2 * pos[1] - last_ctrl[1]) if last_ctrl else pos
                c2, end = (v[0] + ox, v[1] + oy), (v[2] + ox, v[3] + oy)
            cur += bezier(pos, c1, c2, end)
            pos, ctrl = end, c2
        elif up == "Q":
            q, end = (v[0] + ox, v[1] + oy), (v[2] + ox, v[3] + oy)
            c1 = (pos[0] + 2 * (q[0] - pos[0]) / 3, pos[1] + 2 * (q[1] - pos[1]) / 3)
            c2 = (end[0] + 2 * (q[0] - end[0]) / 3, end[1] + 2 * (q[1] - end[1]) / 3)
            cur += bezier(pos, c1, c2, end)
            pos = end
        elif up == "A":
            end = (v[5] + ox, v[6] + oy)
            cur += arc_points(pos, v[0], v[1], v[2], int(v[3]), int(v[4]), end)
            pos = end
        last_ctrl = ctrl
    if len(cur) > 1:
        lines.append(cur)
    return lines


def attrs(tag):
    """Attributes of one SVG element as a dict of strings."""
    return dict(re.findall(r'([\w-]+)="([^"]*)"', tag))


def circle_line(cx, cy, r):
    """A closed polyline around a circle (a dot when r is tiny: one point stroked)."""
    if r < 1:
        return [(cx, cy), (cx, cy)]
    steps = 24
    return [(cx + r * math.cos(2 * math.pi * i / steps), cy + r * math.sin(2 * math.pi * i / steps))
            for i in range(steps + 1)]


def rect_line(x, y, w, h, rx):
    """A closed polyline around a rectangle with round corners."""
    if rx <= 0:
        return [(x, y), (x + w, y), (x + w, y + h), (x, y + h), (x, y)]
    d = (f"M{x + rx} {y}H{x + w - rx}A{rx} {rx} 0 0 1 {x + w} {y + rx}V{y + h - rx}"
         f"A{rx} {rx} 0 0 1 {x + w - rx} {y + h}H{x + rx}A{rx} {rx} 0 0 1 {x} {y + h - rx}"
         f"V{y + rx}A{rx} {rx} 0 0 1 {x + rx} {y}Z")
    return path_lines(d)[0]


def glyph_lines(svg):
    """All polylines of a glyph's elements."""
    lines = []
    for tag in re.findall(r"<(?:path|rect|circle)\b[^>]*>", svg):
        a = attrs(tag)
        if tag.startswith("<path"):
            lines += path_lines(a["d"])
        elif tag.startswith("<rect"):
            f = {k: float(a.get(k, 0)) for k in ("x", "y", "width", "height", "rx")}
            lines.append(rect_line(f["x"], f["y"], f["width"], f["height"], f["rx"]))
        else:
            lines.append(circle_line(float(a["cx"]), float(a["cy"]), float(a["r"])))
    return lines


def encode(lines):
    """Points as "x, y," pairs; a polyline ends with -1 (and the glyph with -2)."""
    out = []
    for line in lines:
        pts = [(round(x * SCALE), round(y * SCALE)) for x, y in line]
        dedup = [p for k, p in enumerate(pts) if k == 0 or p != pts[k - 1]] or pts[:1]
        if len(dedup) == 1:
            dedup.append(dedup[0])
        out += [v for p in dedup for v in p] + [-1]
    return out + [-2]


def render(apps):
    """The C header text."""
    head = ["/* aa_icons.h - GENERATED by tools/gen_icons.py from the site's apps.js: do not edit by hand.",
            " * The site's icons for our apps: gradient stops (0xRRGGBB) and the glyph as polylines in a 24x24 box,",
            f" * points in 1/{SCALE} units, -1 ends a polyline, -2 the glyph.",
            " * Stroke 1.8 units, round caps (as AppIcon.vue).",
            " */",
            "#ifndef AA_ICONS_H", "#define AA_ICONS_H", "", "#include <stdint.h>", "",
            f"#define AA_ICON_SCALE {SCALE}", "",
            "typedef struct { const char *id; uint32_t c0, c1; const int16_t *glyph; } AaIcon;", ""]
    body = []
    for name, (c0, c1), svg in apps:
        nums = encode(glyph_lines(svg))
        rows = [", ".join(str(v) for v in nums[k:k + 16]) for k in range(0, len(nums), 16)]
        var = re.sub(r"\W", "_", name)   # "@20" -> "_20": a C identifier
        body.append(f"static const int16_t AA_GLYPH_{var}[] = {{\n    " + ",\n    ".join(rows) + "\n};")
    table = ["static const AaIcon AA_ICONS[] = {"]
    for name, (c0, c1), _ in apps:
        var = re.sub(r"\W", "_", name)
        table.append(f'    {{"{name}", 0x{c0[1:].upper()}, 0x{c1[1:].upper()}, AA_GLYPH_{var}}},')
    table.append("};")
    return "\n".join(head + body + [""] + table + ["", "#endif", ""])


def keep_numbers(icons, header):
    """ICONS in the order of the header text already written, new ones at the end: an icon's place in the table is
    its ImageID, and Apps and App Installer of different releases must mean the same picture by one number."""
    known = re.findall(r'^    \{"([^"]+)",', header, re.M)
    return sorted(icons, key=lambda icon: known.index(icon[0]) if icon[0] in known else len(known))


def render_page(apps):
    """The text of res/store-icons.js: app name -> its gradient and glyph, as on the site."""
    lines = ["/* Generated by tools/gen_icons.py from the site's app icons: [colour, colour, glyph in a 24x24 box]. */",
             "var STORE_ICONS = {"]
    for name, (start, stop), svg in apps:
        parts = [svg[i:i + 90] for i in range(0, len(svg), 90)]
        glyph = " +\n        ".join(json.dumps(part, ensure_ascii=False) for part in parts)
        lines.append(f'    {name}: ["{start}", "{stop}",\n        {glyph}],')
    return "\n".join(lines)[:-1] + "\n};\n"


def main():
    """Reads apps.js, writes the header and, with the default paths, the page's icons."""
    src = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else DEFAULT_JS
    out = pathlib.Path(sys.argv[2]) if len(sys.argv) > 2 else DEFAULT_OUT
    apps = read_apps(src.read_text(encoding="utf-8"))
    if not apps:
        sys.exit(f"no icons found in {src}")
    if len(sys.argv) == 1:
        PAGE_OUT.write_text(render_page(apps), encoding="utf-8")
    apps = keep_numbers(apps + EXTRA, out.read_text(encoding="utf-8") if out.exists() else "")
    out.write_text(render(apps), encoding="utf-8")
    print(f"{out}: {len(apps)} icons")


if __name__ == "__main__":
    main()
