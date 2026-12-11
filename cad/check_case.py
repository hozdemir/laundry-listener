#!/usr/bin/env python3
"""Fit checks for cad/case.py. Exits non-zero if any check fails.

    .venv/bin/python cad/check_case.py            # exported files + parameter variants
    .venv/bin/python cad/check_case.py --defaults # exported files only

With default parameters it checks the files in cad/out/ (run cad/case.py first).
Then it rebuilds the case in memory with a few changed parameters and runs the
same checks, to prove the parametrics hold.
"""

import sys
from pathlib import Path

import cadquery as cq
from OCP.BRepExtrema import BRepExtrema_DistShapeShape

sys.path.insert(0, str(Path(__file__).resolve().parent))
import case  # noqa: E402

VARIANTS = [
    {"WALL": 2.4, "RABBET_W": 1.2},
    {"RABBET_H": 1.5, "HOLD_DOWN": False, "EDGE_R": 0.0, "CORNER_R": 2.0},
    {"MAGNETS": False},
    {"MAGNET_RIBS": False, "MAGNET_D": 10.0, "MAGNET_H": 2.0},
    {"MIC_SHAPE": "square"},
    {"LED_HOLE": True},
    {"GASKET_T": 0.0, "SCREW": False, "SNAP": False, "PORT_CHAMFER": 0.0},
    {"ESP_T": 0.8, "FIT": 0.3, "LID_FIT": 0.3, "USB_OVERHANG": 1.0, "WALL": 2.4,
     "RABBET_W": 1.2, "CORNER_R": 3.0},
]

EPS_VOL = 1e-4   # mm^3: anything below is a numerical artefact of touching faces
EPS_LEN = 1e-3   # mm
MIN_WIDTH = 0.8  # mm: two 0.4 mm nozzle lines
MIN_AREA = 2.5   # mm^2: about a 1.6 x 1.6 mm column


class Checker:
    def __init__(self, label):
        self.label = label
        self.failures = []

    def check(self, ok, what):
        print(f"  [{'ok' if ok else 'FAIL'}] {what}")
        if not ok:
            self.failures.append(what)


def overlap(a, b):
    return a.intersect(b).Volume()


def distance(a, b):
    d = BRepExtrema_DistShapeShape(a.wrapped, b.wrapped)
    return d.Value()


def run(label, L, parts, base, lid):
    """base and lid are Shapes (exported or in memory); proxies come from parts."""
    p = L.p
    c = Checker(label)
    print(f"\n== {label}")

    for name, s in (("base", base), ("lid", lid)):
        c.check(s.isValid() and len(s.Solids()) == 1, f"{name} is one valid solid ({s.Volume():.0f} mm^3)")

    bb = base.fuse(lid).BoundingBox()
    print(f"  outer size: {bb.xlen:.2f} x {bb.ylen:.2f} x {bb.zlen:.2f} mm")

    proxies = {k: v.val() for k, v in parts.items() if k not in ("base", "lid") and v is not None}
    for name, s in proxies.items():
        for pname, part in (("base", base), ("lid", lid)):
            v = overlap(s, part)
            c.check(v < EPS_VOL, f"{name} does not touch {pname} (overlap {v:.5f} mm^3)")

    v = overlap(base, lid)
    c.check(v < EPS_VOL, f"lid does not overlap base (overlap {v:.5f} mm^3)")
    below = lid.intersect(cq.Solid.makeBox(500, 500, L.z_lid - 1e-3, cq.Vector(-250, -250, 0)))
    gap = distance(below, base)
    c.check(abs(gap - p.LID_FIT) < 0.01, f"lid tongue to base clearance {gap:.3f} mm (configured {p.LID_FIT})")

    # Rabbet: the lid's outline matches the base's, so the outside is flush.
    bb_b, bb_l = base.BoundingBox(), lid.BoundingBox()
    flush = max(abs(bb_b.xmin - bb_l.xmin), abs(bb_b.xmax - bb_l.xmax),
                abs(bb_b.ymin - bb_l.ymin), abs(bb_b.ymax - bb_l.ymax))
    c.check(flush < EPS_LEN, f"lid and base outsides are flush (offset {flush:.4f} mm)")

    # The base's step is really there: just below the base's top edge, the wall
    # is WALL - RABBET_W thick.
    zs = L.z_lid - p.RABBET_H / 2
    # The probe crosses the Y=0 wall clear of the snap groove and the corner blocks.
    x_probe = L.in_x / 2 + p.SNAP_LEN / 2 + p.LID_FIT + 1
    probe = cq.Solid.makeBox(0.2, p.WALL + 1, 0.2, cq.Vector(x_probe, -p.WALL - 0.5, zs))
    wall_left = overlap(probe, base) / 0.04
    c.check(abs(wall_left - (p.WALL - p.RABBET_W)) < 0.01,
            f"rabbet leaves {wall_left:.2f} mm of base wall (expected {p.WALL - p.RABBET_W:.2f})")

    # Printability: every piece of the lid that hangs below the plate is at
    # least MIN_LINES nozzle lines wide and has a real cross-section, so the
    # slicer cannot drop it. A 1 x 1 mm pin fails this.
    for z in (L.z_lid - p.RABBET_H / 2, (L.z_board_top + L.z_lid - p.RABBET_H) / 2):
        slab = cq.Solid.makeBox(500, 500, 0.05, cq.Vector(-250, -250, z))
        pieces = lid.intersect(slab).Solids()
        thin = [s for s in pieces
                if min(s.BoundingBox().xlen, s.BoundingBox().ylen) < MIN_WIDTH
                or s.Volume() / 0.05 < MIN_AREA]
        c.check(not thin, f"lid section at z={z:.2f}: {len(pieces)} pieces, none thinner than "
                          f"{MIN_WIDTH} mm or smaller than {MIN_AREA} mm^2"
                          + (f" (too small: {[round(s.Volume() / 0.05, 2) for s in thin]} mm^2)" if thin else ""))

    # USB-C: a plug's metal shell (8.4 x 2.6 mm) slides in from outside up to
    # the receptacle face without touching the case, and the face sits close
    # enough to the outer face for the overmold to let the plug seat fully.
    esp = proxies["esp32"]
    rec = esp.intersect(cq.Solid.makeBox(50, 50, p.USB_H, cq.Vector(-10, -10, L.z_board_top))).BoundingBox()
    rcy, rcz = (rec.ymin + rec.ymax) / 2, (rec.zmin + rec.zmax) / 2
    shell = cq.Solid.makeBox(30, 8.4, 2.6, cq.Vector(rec.xmin - 30 - EPS_LEN, rcy - 4.2, rcz - 1.3))
    v = overlap(shell, base) + overlap(shell, lid)
    c.check(v < EPS_VOL, f"USB-C plug shell reaches the receptacle (overlap {v:.5f} mm^3)")
    recess = rec.xmin - base.BoundingBox().xmin
    c.check(abs(rec.xmin - L.usb_front_x) < EPS_LEN and 0 <= recess <= p.USB_MAX_RECESS,
            f"receptacle face {recess:.2f} mm behind the outer end face (max {p.USB_MAX_RECESS})")
    hole = base.intersect(cq.Solid.makeBox(p.WALL + 2, 40, 40, cq.Vector(-p.WALL - 1, rcy - 20, rcz - 20)))
    big = cq.Solid.makeBox(30, p.USB_W + 2 * p.PORT_FIT + 1.0, p.USB_H + 2 * p.PORT_FIT + 1.0,
                           cq.Vector(rec.xmin - 30 - EPS_LEN, rcy - (p.USB_W + 2 * p.PORT_FIT + 1.0) / 2,
                                     rcz - (p.USB_H + 2 * p.PORT_FIT + 1.0) / 2))
    c.check(overlap(big, base) > EPS_VOL, "USB-C hole is no bigger than the receptacle plus PORT_FIT")

    # A rod 90 % of the port diameter on the mic centre passes from the module
    # face out through the lid: the port is open and centred within 5 % of D.
    mic = proxies["mic"].BoundingBox()
    mx, my = (mic.xmin + mic.xmax) / 2, (mic.ymin + mic.ymax) / 2
    rod = cq.Solid.makeCylinder(0.45 * p.PORT_D, 20, cq.Vector(mx, my, mic.zmax + EPS_LEN))
    v = overlap(rod, lid)
    c.check(v < EPS_VOL, f"sound port open above mic centre ({mx:.2f}, {my:.2f}) (overlap {v:.5f} mm^3)")
    if "gasket" in proxies:
        v = overlap(rod, proxies["gasket"])
        c.check(v < EPS_VOL, f"gasket ring leaves the port open (overlap {v:.5f} mm^3)")
    fat = cq.Solid.makeCylinder(0.55 * p.PORT_D + 0.5, 20, cq.Vector(mx, my, mic.zmax + EPS_LEN))
    c.check(overlap(fat, lid) > EPS_VOL, "sound port is not oversized")

    if p.LED_HOLE:
        lx, ly = L.led_xy
        rod = cq.Solid.makeCylinder(0.45 * p.LED_HOLE_D, 30, cq.Vector(lx, ly, L.z_board_top + EPS_LEN))
        v = overlap(rod, lid) + overlap(rod, base)
        c.check(v < EPS_VOL, f"LED hole open above the LED (overlap {v:.5f} mm^3)")

    if p.MAGNETS:
        for k in ("magnet1", "magnet2"):
            zb = proxies[k].BoundingBox().zmin
            c.check(abs(zb - p.MAGNET_SKIN) < EPS_LEN, f"{k} sits {zb:.2f} mm above the back face")
            # Sideways, the nearest plastic at mid height: the ribs, or the pocket wall without them.
            m = proxies[k].BoundingBox()
            mid = cq.Solid.makeCylinder(p.MAGNET_D / 2, 0.5, cq.Vector(m.center.x, m.center.y, m.zmin + 1.5))
            side = distance(mid, base)
            want = p.MAGNET_RIB_FIT if p.MAGNET_RIBS else p.MAGNET_FIT
            c.check(abs(side - want) < 0.01, f"{k} is held {side:.3f} mm from the plastic sideways (configured {want})")

    # Brim-free printing: each part stands on one flat face that covers most of
    # its footprint, and the vertical corners are round.
    for name, part, bed_z in (("base", base, 0.0), ("lid", lid, L.z_top)):
        bb = part.BoundingBox()
        flat = [f for f in part.Faces() if f.geomType() == "PLANE"
                and abs(f.BoundingBox().zmin - bed_z) < EPS_LEN and abs(f.BoundingBox().zmax - bed_z) < EPS_LEN]
        area = sum(f.Area() for f in flat)
        share = area / (bb.xlen * bb.ylen)
        c.check(share > 0.8, f"{name} bed face covers {share:.0%} of its footprint")

    zmin = base.BoundingBox().zmin
    c.check(abs(zmin) < EPS_LEN, "base back face is at z=0")
    return c.failures


def load_step(path):
    return cq.importers.importStep(str(path)).val()


def main():
    failures = []
    L, parts = case.build()
    out = case.OUT_DIR
    missing = [n for n in ("case_base.step", "case_lid.step", "case_base.stl", "case_lid.stl",
                           "case_assembly.step") if not (out / n).is_file()]
    if missing:
        print(f"missing exports {missing}: run cad/case.py first")
        return 1
    base, lid = load_step(out / "case_base.step"), load_step(out / "case_lid.step")
    failures += run("defaults (exported STEP files)", L, parts, base, lid)

    assy = cq.importers.importStep(str(out / "case_assembly.step"))
    solids = assy.solids().vals()
    ok = all(s.isValid() for s in solids) and len(solids) >= 4
    print(f"  [{'ok' if ok else 'FAIL'}] case_assembly.step: {len(solids)} valid solids")
    if not ok:
        failures.append("assembly")

    # Print-ready lid: its largest flat face lies on z=0.
    flipped = case.lid_print_ready(parts["lid"], L).val()
    bed = max(flipped.Faces(), key=lambda f: f.Area())
    fb = bed.BoundingBox()
    ok = abs(fb.zmin) < EPS_LEN and abs(fb.zmax) < EPS_LEN and abs(flipped.BoundingBox().zmin) < EPS_LEN
    print(f"  [{'ok' if ok else 'FAIL'}] lid STL is flipped, outside face ({bed.Area():.0f} mm^2) on z=0")
    if not ok:
        failures.append("lid orientation")

    if "--defaults" not in sys.argv:
        for over in VARIANTS:
            L, parts = case.build(**over)
            failures += run(f"variant {over}", L, parts, parts["base"].val(), parts["lid"].val())

    print(f"\n{'FAILED: ' + str(len(failures)) + ' check(s)' if failures else 'all checks passed'}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
