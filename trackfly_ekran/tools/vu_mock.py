#!/usr/bin/env python3
"""Draws the VU meter screen (640x172, same geometry and colours as ui.ino) as SVG.
   python3 tools/vu_mock.py > ../../website/static/track-fly-vu.svg"""
BANDS, COLS, ROWS, PITCH, D, TOP = 12, 3, 10, 11, 7, 34
X0 = (640 - ((BANDS * (COLS + 1) - 1) * PITCH - (PITCH - D))) // 2
LABELS = ["63", "100", "160", "250", "400", "630", "1K", "1K6", "2K5", "4K", "6K3", "10K"]
LIT = [7, 9, 8, 6, 7, 5, 6, 4, 5, 3, 4, 2]          # a moment of Pink Floyd
PEAK = [9, 10, 9, 8, 8, 7, 7, 6, 6, 5, 5, 4]
TX, SLOT, OR, DIM, BG = "#F2EFEA", "#343437", "#FF5A1F", "#8E8B86", "#0E0E0F"
FONT = 'font-family="Kode Mono, ui-monospace, SFMono-Regular, Menlo, monospace"'
o = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="-16 -16 672 204" width="1344" height="408" role="img" '
     f'aria-label="Track Fly VU meter: twelve columns of dots from 63 Hz to 10 kHz, an orange peak on each">',
     f'<rect x="-16" y="-16" width="672" height="204" rx="18" fill="#050506"/>',
     f'<rect x="0" y="0" width="640" height="172" fill="{BG}"/>',
     f'<text x="20" y="24" {FONT} font-size="15" fill="{DIM}" letter-spacing="1">WISH YOU WERE HERE  ·  PINK FLOYD</text>']
for i in range(5):
    o.append(f'<circle cx="{640 - 20 - 48 - 8 - (5 - i) * 9 + 2.5}" cy="{19.5}" r="2.5" fill="{TX if i < 4 else SLOT}"/>')
o.append(f'<text x="620" y="24" {FONT} font-size="15" fill="{DIM}" text-anchor="end">82%</text>')
for b in range(BANDS):
    for r in range(ROWS):
        if r == PEAK[b] - 1:
            fill, op = OR, 1
        elif r < LIT[b]:
            fill, op = TX, round((120 + 135 * r / (ROWS - 1)) / 255, 2)
        else:
            fill, op = SLOT, 1
        for c in range(COLS):
            x = X0 + (b * (COLS + 1) + c) * PITCH + D / 2
            y = TOP + (ROWS - 1 - r) * PITCH + D / 2
            o.append(f'<circle cx="{x}" cy="{y}" r="{D/2}" fill="{fill}" opacity="{op}"/>')
    cx = X0 + b * (COLS + 1) * PITCH + ((COLS - 1) * PITCH + D) / 2
    o.append(f'<text x="{cx}" y="{TOP + ROWS * PITCH + 18}" {FONT} font-size="12" fill="{DIM}" text-anchor="middle">{LABELS[b]}</text>')
o.append('</svg>')
print("\n".join(o))
