"""Draws docs/images/wiring.svg: both boards to scale (11 px per mm).

Usage: python3 tools/draw_wiring.py [output.svg]
Board sizes match cad/case.py (ESP_L, ESP_W, MIC_SIZE).
"""
import sys
from pathlib import Path

OUT = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent / "docs" / "images" / "wiring.svg"
S = 11.0
out = []
a = out.append

W, H = 760, 480
a(f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {H}" width="{W}" height="{H}" font-family="Helvetica, Arial, sans-serif">')
a('''  <defs>
    <linearGradient id="metal" x1="0" y1="0" x2="1" y2="0">
      <stop offset="0" stop-color="#8d9196"/><stop offset="0.45" stop-color="#e4e6e8"/><stop offset="1" stop-color="#9a9ea3"/>
    </linearGradient>
    <linearGradient id="gold" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0" stop-color="#f1d27a"/><stop offset="1" stop-color="#b8862b"/>
    </linearGradient>
    <radialGradient id="micpcb" cx="0.4" cy="0.35" r="0.75">
      <stop offset="0" stop-color="#2b5bb8"/><stop offset="1" stop-color="#173d86"/>
    </radialGradient>
    <linearGradient id="espcb" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0" stop-color="#30343a"/><stop offset="1" stop-color="#1b1d21"/>
    </linearGradient>
  </defs>''')
a(f'  <rect width="{W}" height="{H}" fill="#ffffff"/>')

# ---------------------------------------------------------------- ESP32-C3 SuperMini
x0, y0 = 70.0, 78.0
bw, bh = 18.0 * S, 22.52 * S
cx = x0 + bw / 2
pitch = 2.54 * S
py0 = y0 + (bh - 7 * pitch) / 2
colL = x0 + 1.38 * S
colR = x0 + bw - 1.38 * S
pin_y = [py0 + i * pitch for i in range(8)]
right = ["5V", "GND", "3V3", "GPIO4", "GPIO3", "GPIO2", "GPIO1", "GPIO0"]
left = ["GPIO5", "GPIO6", "GPIO7", "GPIO8", "GPIO9", "GPIO10", "GPIO20", "GPIO21"]
used = {"GND", "3V3", "GPIO4", "GPIO3", "GPIO1"}

a('  <!-- ESP32-C3 SuperMini, top view, USB-C up. 22.5 x 18 mm, two rows of 8 pins at 2.54 mm. -->')
a(f'  <text x="{cx:.1f}" y="30" text-anchor="middle" font-size="15" font-weight="bold" fill="#202124">ESP32-C3 SuperMini</text>')
a(f'  <text x="{cx:.1f}" y="47" text-anchor="middle" font-size="11" fill="#5f6368">top view, USB-C up</text>')
a(f'  <rect x="{x0}" y="{y0}" width="{bw:.1f}" height="{bh:.1f}" rx="7" fill="url(#espcb)" stroke="#0e0f11" stroke-width="1.5"/>')
# USB-C receptacle, overhanging 0.6 mm
uw, ul = 9.0 * S, 7.4 * S
ux, uy = cx - uw / 2, y0 - 0.6 * S
a(f'  <rect x="{ux:.1f}" y="{uy:.1f}" width="{uw:.1f}" height="{ul:.1f}" rx="5" fill="url(#metal)" stroke="#6d7175"/>')
a(f'  <rect x="{ux+9:.1f}" y="{uy+4:.1f}" width="{uw-18:.1f}" height="10" rx="5" fill="#3a3d41"/>')
a(f'  <rect x="{ux+20:.1f}" y="{uy+7.5:.1f}" width="{uw-40:.1f}" height="3" rx="1.5" fill="#bfc3c7"/>')
a(f'  <text x="{cx:.1f}" y="{uy+ul-10:.1f}" text-anchor="middle" font-size="9" fill="#55595e">USB-C</text>')
# buttons under the receptacle
by = uy + ul + 8
for bx, name in ((x0 + 31, "BOOT"), (x0 + bw - 31 - 28, "RST")):
    a(f'  <rect x="{bx:.1f}" y="{by:.1f}" width="28" height="22" rx="2" fill="#e9eaec" stroke="#9aa0a6"/>')
    a(f'  <rect x="{bx+8:.1f}" y="{by+5:.1f}" width="12" height="12" rx="3" fill="#2d2f33"/>')
    a(f'  <text x="{bx+14:.1f}" y="{by+33:.1f}" text-anchor="middle" font-size="8" fill="#e8eaed">{name}</text>')
# chip, crystal, LED, antenna
chip = 5.0 * S
cy_chip = y0 + 13.2 * S
a(f'  <rect x="{cx-chip/2:.1f}" y="{cy_chip-chip/2:.1f}" width="{chip:.1f}" height="{chip:.1f}" rx="2" fill="#3b3e43" stroke="#5f6368"/>')
a(f'  <text x="{cx:.1f}" y="{cy_chip-2:.1f}" text-anchor="middle" font-size="7.5" fill="#c4c7c5">ESP32-C3</text>')
a(f'  <text x="{cx:.1f}" y="{cy_chip+9:.1f}" text-anchor="middle" font-size="6.5" fill="#9aa0a6">FH4</text>')
a(f'  <rect x="{cx+chip/2+8:.1f}" y="{cy_chip-8:.1f}" width="20" height="15" rx="2" fill="url(#metal)" stroke="#6d7175"/>')
a(f'  <rect x="{x0+28:.1f}" y="{cy_chip-4:.1f}" width="17" height="9" rx="1.5" fill="#5aa9ff" stroke="#2f7ad1"/>')
a(f'  <text x="{x0+36.5:.1f}" y="{cy_chip+17:.1f}" text-anchor="middle" font-size="7.5" fill="#e8eaed">LED</text>')
a(f'  <rect x="{cx-38:.1f}" y="{y0+bh-30:.1f}" width="76" height="18" rx="2" fill="#d8d2c4" stroke="#8a8475"/>')
a(f'  <text x="{cx:.1f}" y="{y0+bh-18:.1f}" text-anchor="middle" font-size="7.5" fill="#5b564b">antenna</text>')
# pads
for col in (colL, colR):
    for y in pin_y:
        a(f'  <circle cx="{col:.1f}" cy="{y:.1f}" r="8" fill="url(#gold)" stroke="#9c7322"/><circle cx="{col:.1f}" cy="{y:.1f}" r="3.6" fill="#141414"/>')
for name, y in zip(left, pin_y):
    a(f'  <text x="{x0-8:.1f}" y="{y+4:.1f}" text-anchor="end" font-size="11" fill="#9aa0a6">{name}</text>')

# ---------------------------------------------------------------- INMP441
mx, my, mr = 560.0, 222.0, 7.0 * S
dc = 4.5 * S
mcolL, mcolR = mx - dc, mx + dc
mrow = [my - pitch, my, my + pitch]
mic_left = ["GND", "VDD", "SD"]
mic_right = ["SCK", "WS", "L/R"]
a('  <!-- INMP441 module, about 14 mm round, two rows of 3 pins at 2.54 mm. -->')
a(f'  <text x="{mx:.1f}" y="{my-mr-30:.1f}" text-anchor="middle" font-size="15" font-weight="bold" fill="#202124">INMP441</text>')
a(f'  <text x="{mx:.1f}" y="{my-mr-13:.1f}" text-anchor="middle" font-size="11" fill="#5f6368">microphone module</text>')
a(f'  <circle cx="{mx}" cy="{my}" r="{mr:.1f}" fill="url(#micpcb)" stroke="#0f2a5e" stroke-width="1.5"/>')
a(f'  <circle cx="{mx}" cy="{my}" r="7" fill="url(#gold)" stroke="#9c7322"/><circle cx="{mx}" cy="{my}" r="3" fill="#0b0b0b"/>')
a(f'  <text x="{mx:.1f}" y="{my+mr-14:.1f}" text-anchor="middle" font-size="7.5" fill="#dfe6f5">sound port</text>')
for col, names in ((mcolL, mic_left), (mcolR, mic_right)):
    for y, name in zip(mrow, names):
        a(f'  <circle cx="{col:.1f}" cy="{y:.1f}" r="8" fill="url(#gold)" stroke="#9c7322"/><circle cx="{col:.1f}" cy="{y:.1f}" r="3.6" fill="#141414"/>')
        # silkscreen label just above its pad
        a(f'  <text x="{col:.1f}" y="{y-10.5:.1f}" text-anchor="middle" font-size="8" font-weight="bold" fill="#ffffff">{name}</text>')

# ---------------------------------------------------------------- wires
P = dict(zip(right, pin_y))
M = {n: (mcolL, y) for n, y in zip(mic_left, mrow)} | {n: (mcolR, y) for n, y in zip(mic_right, mrow)}

def path(pts):
    return "M" + " L".join(f"{x:.1f} {y:.1f}" for x, y in pts)

wires = [  # drawn in order: later ones on top
    ("#111111", [(colR, P["GND"]), (440, P["GND"]), (440, M["GND"][1]), M["GND"]]),
    ("#d32f2f", [(colR, P["3V3"]), (420, P["3V3"]), (420, M["VDD"][1]), M["VDD"]]),
    ("#29a3e0", [(colR, P["GPIO3"]), (368, P["GPIO3"]), (368, 342), (665, 342), (665, M["WS"][1]), M["WS"]]),
    ("#f2a900", [(colR, P["GPIO4"]), (384, P["GPIO4"]), (384, 360), (685, 360), (685, M["SCK"][1]), M["SCK"]]),
    ("#8e24aa", [(colR, P["GPIO1"]), (400, P["GPIO1"]), (400, M["SD"][1]), M["SD"]]),
]
a('  <g fill="none" stroke-linecap="round" stroke-linejoin="round">')
for color, pts in wires:
    d = path(pts)
    a(f'    <path d="{d}" stroke="#ffffff" stroke-width="9"/><path d="{d}" stroke="{color}" stroke-width="4.5"/>')
# L/R to GND jumper on the module, between the pin rows and around the sound port
lr, g = M["L/R"], M["GND"]
jd = (f"M{lr[0]:.1f} {lr[1]:.1f} C{lr[0]-18:.1f} {lr[1]+32:.1f} {mx-26:.1f} {lr[1]+30:.1f} {mx-26:.1f} {my+4:.1f} "
      f"L{mx-26:.1f} {g[1]+10:.1f} C{mx-26:.1f} {g[1]:.1f} {g[0]+14:.1f} {g[1]:.1f} {g[0]:.1f} {g[1]:.1f}")
a(f'    <path d="{jd}" stroke="#ffffff" stroke-width="7"/><path d="{jd}" stroke="#111111" stroke-width="3" stroke-dasharray="5 4"/>')
a('  </g>')
# pin dots on top of wire ends
for x, y in [(colR, P[n]) for n in used] + list(M.values()):
    a(f'  <circle cx="{x:.1f}" cy="{y:.1f}" r="3.6" fill="#141414"/>')
# right row labels, above the wires
for name, y in zip(right, pin_y):
    col = "#202124" if name in used else "#9aa0a6"
    w = "bold" if name in used else "normal"
    a(f'  <text x="{x0+bw+9:.1f}" y="{y-6:.1f}" font-size="11" font-weight="{w}" fill="{col}">{name}</text>')

# ---------------------------------------------------------------- legend
rows = [
    ("#d32f2f", "3V3 → VDD", None), ("#111111", "GND → GND", None), ("#f2a900", "GPIO4 → SCK", None),
    ("#29a3e0", "GPIO3 → WS", None), ("#8e24aa", "GPIO1 → SD", None), ("#111111", "L/R → GND, jumper on the module", "5 4"),
]
for i, (color, text, dash) in enumerate(rows):
    lx = 70 + (i % 3) * 215
    ly = 402 + (i // 3) * 24
    da = f' stroke-dasharray="{dash}"' if dash else ""
    sw = 3 if dash else 4.5
    a(f'  <line x1="{lx}" y1="{ly-4}" x2="{lx+26}" y2="{ly-4}" stroke="{color}" stroke-width="{sw}" stroke-linecap="round"{da}/>')
    a(f'  <text x="{lx+34}" y="{ly}" font-size="12" fill="#202124">{text}</text>')
a(f'  <text x="70" y="{H-16}" font-size="11" font-style="italic" fill="#5f6368">Drawn to scale. The pin order differs between makers: wire by the labels printed on your boards, not by position.</text>')
a('</svg>')
OUT.write_text("\n".join(out) + "\n")
