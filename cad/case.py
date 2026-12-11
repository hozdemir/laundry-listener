#!/usr/bin/env python3
"""Parametric 3D-printed case for the washing-machine beep detector.

Holds an ESP32-C3 SuperMini and an INMP441 microphone module. Two printed
parts: a base and a lid. Change the numbers in the PARAMETERS block, then run

    .venv/bin/python cad/case.py

It writes cad/out/*.step, cad/out/*.stl and docs/images/case-*.svg.
Run cad/check_case.py afterwards to prove the parts still fit.

All sizes are in millimetres. "measured" means taken from a datasheet or
vendor drawing; "guess" means measure your own board and correct it.

Coordinates: X runs along the case and the SuperMini, from the USB-C end at
X=0 to the microphone at +X. Y runs across (the wired pin row is at +Y), Z up
from the back face. X=0, Y=0 is the inside corner of the cavity at the USB-C
end. Mounted, the case stands upright with the USB-C end down.
"""

import math
import re
from dataclasses import dataclass
from pathlib import Path
from types import SimpleNamespace

import cadquery as cq
from OCP.BRepTools import BRepTools_WireExplorer
from OCP.gp import gp_Ax3, gp_Dir, gp_Pnt, gp_Trsf
from OCP.TopAbs import TopAbs_REVERSED

# =============================================================================
# PARAMETERS
# =============================================================================

# --- Boards: ESP32-C3 SuperMini ----------------------------------------------
ESP_L = 22.52        # PCB length, USB-C end to far end. measured (vendor drawing, prototype: 22.5)
ESP_W = 18.0         # PCB width. measured (vendor drawing, prototype: 18.0)
ESP_T = 1.0          # PCB thickness. measured on the prototype; some batches are 0.8
ESP_PARTS_H = 3.0    # tallest part on top, USB-C excluded. measured (upper bound)
ESP_PARTS_MARGIN = 2.5  # strip along each long edge with only pin pads. guess
ESP_STANDOFF = 1.5   # gap under the PCB for solder joints. design choice
ESP_LEDGE = 1.2      # width of the support ledges under both short edges. checked:
#                      the prototype's underside is flat, pads only
LED_X = 11.0         # blue LED (GPIO8) centre, from the USB-C edge of the PCB
LED_Y = 14.5         # blue LED centre, from the long edge WITHOUT wires. Both
#                      measured: 3.5 mm in from the wired edge. Not the red
#                      power LED, which sits at 7.0 / 3.5

# --- Boards: USB-C receptacle on the SuperMini -------------------------------
USB_W = 9.0          # receptacle width. measured (standard top-mount part)
USB_H = 3.2          # receptacle height above the PCB top. measured
USB_L = 7.4          # receptacle length along the board. measured
USB_OVERHANG = 1.5   # how far the receptacle sticks out past the PCB edge. measured
USB_Y_OFFSET = 0.0   # receptacle centre offset from the PCB centre line. guess

# --- Boards: INMP441 microphone module ---------------------------------------
MIC_SHAPE = "round"  # "round" or "square": sets the pocket shape and the proxy
MIC_SIZE = 14.0      # diameter (round) or side (square). measured
MIC_T = 1.6          # PCB thickness. measured
MIC_CORNER_R = 1.0   # corner radius of square modules. guess
MIC_BACK_H = 1.2     # MEMS chip and solder joints on the back. guess

# --- Clearances (per side) ----------------------------------------------------
FIT = 0.25           # board to pocket
LID_FIT = 0.15       # lid tongue to the base's rabbet step: the friction fit
HOLD_FIT = 0.2       # gap between the lid's hold-down blocks and the board
TOP_GAP = 0.5        # minimum gap between the tallest board part and the lid

# --- Walls --------------------------------------------------------------------
WALL = 2.0           # side wall thickness; the rabbet splits it into two halves
FLOOR = 1.6          # base floor thickness
LID_T = 1.6          # lid plate thickness
CORNER_R = 3.0       # outside radius of the vertical corners; round corners
#                      pull less on the print bed, so no brim is needed
EDGE_R = 1.0         # outside rounding of the top and bottom faces. Both face
#                      the bed when printing; up to 1.2 mm the steepest layer
#                      stays near 45 degrees, so no supports and no brim
# Lid joint: a rabbet (step). The inner part of the base wall top is cut down
# by RABBET_H over RABBET_W; a tongue on the lid fills the step. The outside
# stays flush and the seam is hidden behind the step.
RABBET_H = 2.5       # depth of the step
RABBET_W = 1.0       # width of the step; the lid tongue is RABBET_W - LID_FIT
SNAP = True          # snap bumps on the tongue, grooves in the base step
SNAP_H = 0.5         # how far a snap bump sticks out of the tongue; it grips the
#                      base by SNAP_H - LID_FIT (0.35 mm). 0.1 mm was too little:
#                      the first print's lid fell off
SNAP_R = 0.8         # snap bump radius (half-round profile)
SNAP_LEN = 6.0       # length of each snap bump
SNAP_AT = (0.25, 0.75)  # bump centres along each long side, as a fraction of its
#                      length. Not the middle: there the thin walls flex apart
#                      and the bumps slip past without a click
HOLD_DOWN = True     # lid blocks that press the board onto its ledges
HOLD_BLOCK = 2.0     # side of each corner hold-down block (>= 5 lines of 0.4 mm)

# --- USB-C cable --------------------------------------------------------------
# The end wall has a hole only the size of the receptacle. The cable's plastic
# overmold stays outside, so the receptacle must sit close to the outer face:
# the end wall is thinned to USB_WALL from inside where the board meets it.
PORT_FIT = 0.3       # clearance around the receptacle in the hole
USB_WALL = 1.6       # end wall left in front of the board: about USB_OVERHANG, so the
#                      receptacle face sits just behind the outer face
USB_MAX_RECESS = 1.0 # how far the receptacle face may sit behind the outer
#                      face and still let a plug seat fully

# --- Microphone pocket (in the lid) -------------------------------------------
PORT_D = 1.8         # sound port diameter
PORT_CHAMFER = 1.0   # depth of the 45-degree funnel on the outside (0 = none)
GASKET_T = 1.0       # foam gasket ring between module and lid (0 = none)
GASKET_ID = 3.0      # gasket ring inner diameter
MIC_RIM_T = 1.2      # wall of the pocket that locates the module
MIC_RIBS = True      # crush ribs that hold the module in its pocket
MIC_RIB_FIT = 0.05   # gap left by the ribs (printed holes shrink, so this grips)
WIRE_GAP = 3.0       # space between the board's far end and the mic pocket
WIRE_SPACE = 2.0     # free height under the mic module for the wires

# --- LED ------------------------------------------------------------------------
LED_HOLE = True      # hole in the lid above the blue status LED. It is near the
#                      wired edge: keep the wires off it
LED_HOLE_D = 1.5
LED_CHAMFER = 0.6    # outside funnel, so the LED shows from an angle too

# --- Mounting (the back face is always flat, ready for double-sided tape) -----
SCREW = True         # M3 countersunk screw hole through the floor
SCREW_D = 3.4        # clearance hole
SCREW_HEAD_D = 6.4   # countersink top diameter (90 degrees)
SCREW_BOSS_D = 8.0   # floor is thickened here, under the board
MAGNETS = True       # two round magnet pockets, magnets pressed in from inside
MAGNET_D = 8.0       # two magnets in a row under the microphone
MAGNET_H = 4.0
MAGNET_FIT = 0.15    # radial clearance
MAGNET_SKIN = 0.6    # plastic between magnet and the back face
MAGNET_WALL = 1.0    # wall around each magnet pocket
MAGNET_RIBS = True   # crush ribs that hold the magnets without glue
MAGNET_RIB_FIT = 0.05  # gap left by the ribs (printed holes shrink, so this grips)
MAGNET_LEAD_IN = 0.8 # rib-free top of the pocket, so a magnet starts in straight

# =============================================================================
# Below this line you should not need to change anything.
# =============================================================================

HERE = Path(__file__).resolve().parent
OUT_DIR = HERE / "out"
IMG_DIR = HERE.parent / "docs" / "images"


def params(**overrides):
    """The PARAMETERS block as one object, with optional overrides."""
    p = {k: v for k, v in globals().items() if k.isupper() and isinstance(v, (int, float, str, tuple))}
    unknown = set(overrides) - set(p)
    if unknown:
        raise KeyError(f"unknown parameter(s): {sorted(unknown)}")
    p.update(overrides)
    return SimpleNamespace(**p)


@dataclass(frozen=True)
class Layout:
    """Every position the parts and checks share, derived from the parameters."""

    p: SimpleNamespace
    in_x: float          # cavity size
    in_y: float
    cavity_r: float      # cavity corner radius
    board_x0: float      # PCB footprint
    board_x1: float
    board_y0: float
    board_y1: float
    z_board: float       # PCB bottom
    z_board_top: float
    x_pocket: float      # inside face of the thinned end wall
    usb_front_x: float   # receptacle front face
    usb_cy: float
    usb_cz: float
    open_y0: float       # USB-C opening in the end wall
    open_y1: float
    open_z0: float
    open_z1: float
    mic_cx: float
    mic_cy: float
    pocket: float        # pocket side length
    z_mic_front: float
    z_mic_back: float
    z_lid: float         # top of the base walls = underside of the lid plate
    z_top: float         # outside top of the lid
    z_snap: float
    magnet_xs: tuple
    x_slab: float        # start of the magnet slab, just past the board
    z_plinth: float      # top of the magnet plinth

    @property
    def led_xy(self):
        return (self.board_x0 + self.p.LED_X, self.board_y0 + self.p.LED_Y)


def layout(p):
    if p.MIC_SHAPE not in ("round", "square"):
        raise ValueError("MIC_SHAPE must be 'round' or 'square'")
    if p.WALL < 1.2 or p.FLOOR < 1.2 or p.LID_T < 1.2:
        raise ValueError("WALL, FLOOR and LID_T must be at least 1.2 mm")
    # Every printed feature must be at least two 0.4 mm lines wide.
    if p.RABBET_W - p.LID_FIT < 0.8 or p.WALL - p.RABBET_W < 0.8:
        raise ValueError("RABBET_W - LID_FIT and WALL - RABBET_W must be at least 0.8 mm")
    if not 0 <= p.EDGE_R <= 1.2 or p.EDGE_R >= p.CORNER_R:
        raise ValueError("EDGE_R must be 0..1.2 mm and smaller than CORNER_R: a larger "
                         "rounding on a bed face overhangs past 45 degrees")
    if p.HOLD_BLOCK < 1.6 or p.HOLD_BLOCK + 0.2 > p.ESP_PARTS_MARGIN + p.FIT:
        raise ValueError("HOLD_BLOCK must be at least 1.6 mm and fit in the pad strip")

    # The board's USB-C end sits in a pocket that thins the end wall to USB_WALL.
    x_pocket = -(p.WALL - p.USB_WALL)
    board_x0 = x_pocket + p.FIT
    usb_front_x = board_x0 - p.USB_OVERHANG
    recess = usb_front_x + p.WALL
    if not 0 <= recess <= p.USB_MAX_RECESS:
        raise ValueError(f"USB-C receptacle face sits {recess:.2f} mm behind the outer face; "
                         f"adjust USB_WALL so it is 0..{p.USB_MAX_RECESS} mm")
    board_x1 = board_x0 + p.ESP_L
    board_y0 = p.FIT
    board_y1 = board_y0 + p.ESP_W
    z_board = p.FLOOR + p.ESP_STANDOFF
    z_board_top = z_board + p.ESP_T

    usb_cy = (board_y0 + board_y1) / 2 + p.USB_Y_OFFSET
    usb_cz = z_board_top + p.USB_H / 2
    open_w = p.USB_W + 2 * p.PORT_FIT
    open_h = p.USB_H + 2 * p.PORT_FIT

    # The microphone sits beyond the board's far end, on the case's long axis.
    # The pocket rim hangs from the lid, LID_FIT clear of the base walls.
    pocket = p.MIC_SIZE + 2 * p.FIT
    rim = p.MIC_RIM_T + p.LID_FIT
    in_y = max(board_y1 + p.FIT, pocket + 2 * rim)
    mic_cy = in_y / 2
    mic_cx = board_x1 + p.WIRE_GAP + p.MIC_RIM_T + pocket / 2
    in_x = mic_cx + pocket / 2 + rim

    # Magnets: two in a row under the microphone end, past the board, in a
    # slab that also stops the board sliding away from the USB-C end.
    magnet_xs = ()
    z_plinth = p.FLOOR
    x_slab = board_x1 + p.FIT
    if p.MAGNETS:
        r = p.MAGNET_D / 2 + p.MAGNET_FIT
        if 2 * r + p.MAGNET_WALL > in_y:
            raise ValueError("magnets are wider than the case; make them smaller")
        pitch = 2 * r + p.MAGNET_WALL
        in_x = max(in_x, x_slab + 2 * pitch)  # make room for both
        mid = (x_slab + in_x) / 2
        magnet_xs = (mid - pitch / 2, mid + pitch / 2)
        z_plinth = max(p.FLOOR, p.MAGNET_SKIN + p.MAGNET_H + 0.2)

    parts_top = z_board_top + max(p.USB_H, p.ESP_PARTS_H)
    z_lid = max(
        parts_top + p.TOP_GAP,                              # clear of the USB-C shell
        z_plinth + p.WIRE_SPACE + p.MIC_BACK_H + p.MIC_T + p.GASKET_T,
    )
    z_mic_front = z_lid - p.GASKET_T
    return Layout(
        p=p,
        in_x=in_x,
        in_y=in_y,
        # Inside corners follow the outside, but no rounder than lets a board
        # corner keep FIT from both walls (r <= FIT / (1 - 1/sqrt(2)) = 3.4 FIT).
        cavity_r=min(max(p.CORNER_R - p.WALL, 0.0), 3.0 * p.FIT),
        board_x0=board_x0,
        board_x1=board_x1,
        board_y0=board_y0,
        board_y1=board_y1,
        z_board=z_board,
        z_board_top=z_board_top,
        x_pocket=x_pocket,
        usb_front_x=usb_front_x,
        usb_cy=usb_cy,
        usb_cz=usb_cz,
        open_y0=usb_cy - open_w / 2,
        open_y1=usb_cy + open_w / 2,
        open_z0=usb_cz - open_h / 2,
        open_z1=usb_cz + open_h / 2,
        mic_cx=mic_cx,
        mic_cy=mic_cy,
        pocket=pocket,
        z_mic_front=z_mic_front,
        z_mic_back=z_mic_front - p.MIC_T,
        z_lid=z_lid,
        z_top=z_lid + p.LID_T,
        z_snap=z_lid - p.RABBET_H / 2,
        magnet_xs=magnet_xs,
        x_slab=x_slab,
        z_plinth=z_plinth,
    )


# --- Shape helpers ------------------------------------------------------------


def box(x0, y0, z0, x1, y1, z1, r=0.0):
    """Axis-aligned box from corner to corner, vertical edges rounded by r."""
    s = cq.Workplane("XY").box(x1 - x0, y1 - y0, z1 - z0, centered=False).translate((x0, y0, z0))
    return s.edges("|Z").fillet(r) if r > 0 else s


def cbox(cx, cy, z0, w, d, z1, r=0.0):
    """Box centred on (cx, cy) in plan."""
    return box(cx - w / 2, cy - d / 2, z0, cx + w / 2, cy + d / 2, z1, r)


def cyl(cx, cy, z0, d, h):
    """Vertical cylinder standing on z0."""
    return cq.Workplane("XY").circle(d / 2).extrude(h).translate((cx, cy, z0))


def xcyl(x0, cy, cz, r, length):
    """Cylinder along X starting at x0."""
    return cq.Workplane("YZ").circle(r).extrude(length).translate((x0, cy, cz))


def cone(cx, cy, z_wide, d_wide, d_narrow, depth):
    """Cone from d_wide at z_wide down to d_narrow at z_wide - depth."""
    s = cq.Solid.makeCone(d_wide / 2, d_narrow / 2, depth, cq.Vector(cx, cy, z_wide), cq.Vector(0, 0, -1))
    return cq.Workplane("XY").add(s)


# --- Board proxies (for the assembly and the fit checks) ----------------------


def esp32_proxy(L):
    p = L.p
    pcb = box(L.board_x0, L.board_y0, L.z_board, L.board_x1, L.board_y1, L.z_board_top)
    # USB-C receptacles are obround: straight sides, round ends.
    usb = (cq.Workplane("YZ").center(L.usb_cy, L.usb_cz).slot2D(p.USB_W, p.USB_H)
           .extrude(p.USB_L).translate((L.usb_front_x, 0, 0)))
    parts = box(L.board_x0, L.board_y0 + p.ESP_PARTS_MARGIN, L.z_board_top,
                L.board_x1, L.board_y1 - p.ESP_PARTS_MARGIN, L.z_board_top + p.ESP_PARTS_H)
    return pcb.union(usb).union(parts)


def mic_proxy(L):
    p = L.p
    if p.MIC_SHAPE == "round":
        pcb = cyl(L.mic_cx, L.mic_cy, L.z_mic_back, p.MIC_SIZE, p.MIC_T)
    else:
        pcb = cbox(L.mic_cx, L.mic_cy, L.z_mic_back, p.MIC_SIZE, p.MIC_SIZE, L.z_mic_front, p.MIC_CORNER_R)
    back = cbox(L.mic_cx, L.mic_cy, L.z_mic_back - p.MIC_BACK_H, 6.0, 6.0, L.z_mic_back)
    hole = cyl(L.mic_cx, L.mic_cy, L.z_mic_back - 0.01, 1.0, p.MIC_T + 0.02)  # PCB sound hole
    return pcb.union(back).cut(hole)


def gasket_proxy(L):
    p = L.p
    if p.GASKET_T <= 0:
        return None
    od = p.MIC_SIZE - 2.0
    return cyl(L.mic_cx, L.mic_cy, L.z_mic_front, od, p.GASKET_T).cut(
        cyl(L.mic_cx, L.mic_cy, L.z_mic_front - 1, p.GASKET_ID, p.GASKET_T + 2))


def magnet_proxies(L):
    p = L.p
    return [cyl(x, L.mic_cy, p.MAGNET_SKIN, p.MAGNET_D, p.MAGNET_H) for x in L.magnet_xs]


# --- Printed parts ------------------------------------------------------------


def usb_port(L):
    """Receptacle-shaped hole through the end wall, plus the pocket inside
    that thins the wall to USB_WALL where the board's end meets it."""
    p = L.p
    w, h = L.open_y1 - L.open_y0, L.open_z1 - L.open_z0
    length = L.x_pocket - (-p.WALL - 1) + 0.01
    hole = (cq.Workplane("YZ").center(L.usb_cy, L.usb_cz).slot2D(w, h)
            .extrude(length).translate((-p.WALL - 1, 0, 0)))
    # The pocket also clears the rounded inside corner the board end now passes.
    pocket = box(L.x_pocket, 0, L.z_board, L.cavity_r + 0.01, L.board_y1 + p.FIT,
                 L.z_board_top + p.USB_H + p.PORT_FIT)
    return hole.union(pocket)


def build_base(L):
    p = L.p
    w = p.WALL
    base = box(-w, -w, 0, L.in_x + w, L.in_y + w, L.z_lid, p.CORNER_R)
    if p.EDGE_R > 0:
        base = base.faces("<Z").edges().fillet(p.EDGE_R)  # bed face
    base = base.cut(box(0, 0, p.FLOOR, L.in_x, L.in_y, L.z_lid + 1, L.cavity_r))

    # Ledges under both short edges of the board.
    base = base.union(box(L.x_pocket - 0.01, 0, p.FLOOR - 0.01, L.board_x0 + p.ESP_LEDGE, L.board_y1, L.z_board))
    base = base.union(box(L.board_x1 - p.ESP_LEDGE, -0.01, p.FLOOR - 0.01, L.x_slab, L.in_y + 0.01, L.z_board))
    # Two stops past the board's far end keep it from sliding toward the mic.
    # Each grows out of a side wall, so none is a free-standing pin, and the
    # wires to the microphone pass between them.
    for y0, y1 in ((-0.01, 2.0), (L.in_y - 2.0, L.in_y + 0.01)):
        base = base.union(box(L.x_slab, y0, p.FLOOR - 0.01, L.x_slab + 1.6, y1, L.z_board_top + 1.0))

    if p.MAGNETS:
        # One slab across the mic end of the case holds both magnet pockets.
        base = base.union(box(L.x_slab, -0.01, p.FLOOR - 0.01, L.in_x + 0.01, L.in_y + 0.01, L.z_plinth))
        for x in L.magnet_xs:
            base = base.cut(cyl(x, L.mic_cy, p.MAGNET_SKIN, p.MAGNET_D + 2 * p.MAGNET_FIT, L.z_plinth))
            if p.MAGNET_RIBS:
                # Four ribs press the magnet in its pocket, as in the mic
                # pocket. The steel the case sticks to pulls each magnet
                # against the skin, so the ribs only keep it from falling out
                # inside. The top is left free as a lead-in.
                rib_r = 0.6
                reach = p.MAGNET_D / 2 + p.MAGNET_RIB_FIT + rib_r
                pocket = cyl(x, L.mic_cy, p.MAGNET_SKIN - 0.01, p.MAGNET_D + 2 * p.MAGNET_FIT + 0.01,
                             L.z_plinth - p.MAGNET_SKIN + 0.02)
                h = L.z_plinth - p.MAGNET_LEAD_IN - p.MAGNET_SKIN
                for k in range(4):
                    a = math.pi / 4 + k * math.pi / 2  # diagonal, clear of the neighbour pocket
                    rib = cyl(x + reach * math.cos(a), L.mic_cy + reach * math.sin(a), p.MAGNET_SKIN, 2 * rib_r, h)
                    base = base.union(rib.intersect(pocket))

    if p.SCREW:
        sx = (L.board_x0 + L.board_x1) / 2
        sy = (L.board_y0 + L.board_y1) / 2
        z_boss = L.z_board - 0.5  # half a millimetre under the PCB
        base = base.union(cyl(sx, sy, p.FLOOR - 0.01, p.SCREW_BOSS_D, z_boss - p.FLOOR + 0.01))
        base = base.cut(cyl(sx, sy, -1, p.SCREW_D, z_boss + 2))
        csk = (p.SCREW_HEAD_D - p.SCREW_D) / 2
        base = base.cut(cone(sx, sy, z_boss, p.SCREW_HEAD_D, p.SCREW_D, csk))

    # Rabbet: cut the inner part of the wall top down by RABBET_H.
    rw = p.RABBET_W
    base = base.cut(box(-rw, -rw, L.z_lid - p.RABBET_H, L.in_x + rw, L.in_y + rw, L.z_lid + 1,
                        L.cavity_r + rw))

    base = base.cut(usb_port(L))

    if p.SNAP:
        for y_face, sign in ((-rw, -1), (L.in_y + rw, 1)):
            # Groove axis sits where the lid's bump axis sits; radius adds LID_FIT.
            axis_y = y_face - sign * (p.LID_FIT + p.SNAP_R - p.SNAP_H)
            for cx in snap_xs(L):
                base = base.cut(xcyl(cx - p.SNAP_LEN / 2 - p.LID_FIT, axis_y, L.z_snap,
                                     p.SNAP_R + p.LID_FIT, p.SNAP_LEN + 2 * p.LID_FIT))
    return base


def snap_xs(L):
    """Centres of the snap bumps along each long side."""
    return tuple(f * L.in_x for f in L.p.SNAP_AT)


def fit_test_ring(base, L):
    """The top of the base walls only, standing on the bed: a quick print to try
    the lid's fit and snaps before printing the whole base."""
    p = L.p
    z0 = L.z_lid - p.RABBET_H - 2.0
    band = box(-p.WALL - 1, -p.WALL - 1, z0, L.in_x + p.WALL + 1, L.in_y + p.WALL + 1, L.z_lid + 1)
    band = band.cut(box(0, 0, z0 - 1, L.in_x, L.in_y, L.z_lid + 2, L.cavity_r))
    return base.intersect(band).translate((0, 0, -z0))


def build_lid(L):
    p = L.p
    w = p.WALL
    lid = box(-w, -w, L.z_lid, L.in_x + w, L.in_y + w, L.z_top, p.CORNER_R)
    if p.EDGE_R > 0:
        lid = lid.faces(">Z").edges().fillet(p.EDGE_R)  # outside face, on the bed when printed

    # Rabbet tongue: fills the base's step, LID_FIT clear of it on the outside
    # and underneath. Its inner face is flush with the cavity wall.
    f = p.LID_FIT
    t = p.RABBET_W - f
    tongue = box(-t, -t, L.z_lid - p.RABBET_H + f, L.in_x + t, L.in_y + t, L.z_lid + 0.01,
                 L.cavity_r + t)
    lid = lid.union(tongue.cut(box(0, 0, 0, L.in_x, L.in_y, L.z_top + 1, L.cavity_r)))

    if p.SNAP:
        for y_face, sign in ((-t, -1), (L.in_y + t, 1)):
            axis_y = y_face - sign * (p.SNAP_R - p.SNAP_H)
            for cx in snap_xs(L):
                bump = xcyl(cx - p.SNAP_LEN / 2, axis_y, L.z_snap, p.SNAP_R, p.SNAP_LEN)
                outside = box(cx - p.SNAP_LEN, y_face if sign > 0 else y_face - 2, L.z_snap - 2,
                              cx + p.SNAP_LEN, y_face + 2 if sign > 0 else y_face, L.z_snap + 2)
                lid = lid.union(bump.intersect(outside))

    # Mic pocket: a rim that locates the module, open toward the board.
    # A round module gets a round pocket; a square one a square pocket.
    def pocket_shape(z0, size, z1, grow=0.0):
        if p.MIC_SHAPE == "round":
            return cyl(L.mic_cx, L.mic_cy, z0, size, z1 - z0)
        r = p.MIC_CORNER_R + p.FIT + grow
        return cbox(L.mic_cx, L.mic_cy, z0, size, size, z1, r)

    rim = pocket_shape(L.z_mic_back, L.pocket + 2 * p.MIC_RIM_T, L.z_lid + 0.01, p.MIC_RIM_T)
    lid = lid.union(rim.intersect(box(f, f, 0, L.in_x - f, L.in_y - f, L.z_top)))
    lid = lid.cut(pocket_shape(L.z_mic_back - 1, L.pocket, L.z_lid))
    if p.MIC_RIBS:
        rib_r = 0.6
        reach = p.MIC_SIZE / 2 + p.MIC_RIB_FIT + rib_r  # rib axis distance from the mic centre
        for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            lid = lid.union(cyl(L.mic_cx + dx * reach, L.mic_cy + dy * reach, L.z_mic_back,
                                2 * rib_r, p.MIC_T).intersect(pocket_shape(0, L.pocket + 0.01, L.z_top)))

    # Hold-down: a block over the board's far corner on the side without wires
    # (the wires run along the other long edge to the mic), and a pad over the
    # USB-C shell. The block keeps LID_FIT from the side wall below the rabbet
    # and joins the tongue above it, so it is braced instead of standing free.
    # It is a 45-degree gusset: HOLD_BLOCK long where it meets the board and
    # longer toward the lid plate, along the board's pin-pad strip, so it does
    # not print as a thin free-standing post. Its far face is flat, clear of
    # the base's wire posts past the board.
    if p.HOLD_DOWN:
        z0 = L.z_board_top + p.HOLD_FIT
        z_join = L.z_lid - p.RABBET_H + f
        x0, x1 = L.board_x1 - p.HOLD_BLOCK, L.board_x1
        y1 = L.board_y0 + p.HOLD_BLOCK
        z1 = L.z_lid + 0.01
        x_top = max(L.board_x0, x0 - (z1 - z0))
        # Workplane("XZ") extrudes toward -Y: start at y1 and extrude past the wall.
        gusset = (cq.Workplane("XZ").polyline([(x0, z0), (x1, z0), (x1, z1), (x_top, z1)]).close()
                  .extrude(y1 + 0.01).translate((0, y1, 0)))
        # LID_FIT clear of the side wall below the rabbet; joined to the tongue above.
        gusset = gusset.cut(box(x_top - 1, -1, z0 - 1, x1 + 1, f, z_join))
        lid = lid.union(gusset)
        # Clipped LID_FIT clear of the end wall: with a thick wall the pad
        # reaches past the USB-C pocket, where the wall is full.
        pad = cbox(L.usb_front_x + 3.5, L.usb_cy, L.z_board_top + p.USB_H + p.HOLD_FIT, 3.0, 5.0, L.z_lid + 0.01)
        lid = lid.union(pad.intersect(box(f, -1, 0, L.in_x, L.in_y + 1, L.z_top)))

    # Sound port with an outside funnel.
    lid = lid.cut(cyl(L.mic_cx, L.mic_cy, L.z_lid - 1, p.PORT_D, p.LID_T + 2))
    if p.PORT_CHAMFER > 0:
        lid = lid.cut(cone(L.mic_cx, L.mic_cy, L.z_top + 0.01,
                           p.PORT_D + 2 * (p.PORT_CHAMFER + 0.01), p.PORT_D, p.PORT_CHAMFER + 0.01))

    if p.LED_HOLE:
        lx, ly = L.led_xy
        lid = lid.cut(cyl(lx, ly, L.z_board_top, p.LED_HOLE_D, L.z_top))
        if p.LED_CHAMFER > 0:
            lid = lid.cut(cone(lx, ly, L.z_top + 0.01, p.LED_HOLE_D + 2 * (p.LED_CHAMFER + 0.01), p.LED_HOLE_D,
                               p.LED_CHAMFER + 0.01))

    # Clear the tongue on the end wall above the board, which reaches into the
    # wall pocket: in a low case the tongue would land on the board's parts.
    lid = lid.cut(box(-p.WALL - 1, min(0.0, L.open_y0), L.z_lid - p.RABBET_H - 1, 0.01,
                      max(L.board_y1 + p.FIT, L.open_y1), L.z_lid))
    return lid


def build(**overrides):
    """Build everything. Returns (layout, parts) where parts maps name -> Workplane or None."""
    L = layout(params(**overrides))
    magnets = magnet_proxies(L)
    parts = {
        "base": build_base(L),
        "lid": build_lid(L),
        "esp32": esp32_proxy(L),
        "mic": mic_proxy(L),
        "gasket": gasket_proxy(L),
    }
    for i, m in enumerate(magnets):
        parts[f"magnet{i + 1}"] = m
    return L, parts


# --- Export -------------------------------------------------------------------

COLORS = {
    "base": (0.85, 0.85, 0.88),
    "lid": (0.55, 0.75, 0.95),
    "esp32": (0.10, 0.25, 0.60),
    "mic": (0.15, 0.50, 0.20),
    "gasket": (0.20, 0.20, 0.20),
    "magnet": (0.60, 0.60, 0.60),
}


def lid_print_ready(lid, L):
    """Lid flipped so its outside face is on the print bed."""
    return lid.rotate((0, 0, 0), (1, 0, 0), 180).translate((0, 0, L.z_top))


def assembly(parts):
    a = cq.Assembly(name="case")
    for name, wp in parts.items():
        if wp is not None:
            color = COLORS["magnet" if name.startswith("magnet") else name]
            a.add(wp, name=name, color=cq.Color(*color))
    return a


def svg(shapes, path, eye):
    """Line drawing seen from direction `eye`, with world Z pointing up on the page."""
    d = cq.Vector(*eye).normalized()
    right = cq.Vector(0, 0, 1).cross(d)
    right = right.normalized() if right.Length > 1e-9 else cq.Vector(1, 0, 0)
    # Re-express the model in a frame whose Z is the eye direction and X is
    # horizontal; getSVG then draws that X to the right and world Z up.
    t = gp_Trsf()
    t.SetTransformation(gp_Ax3(gp_Pnt(0, 0, 0), gp_Dir(d.x, d.y, d.z), gp_Dir(right.x, right.y, right.z)))
    solids = [(s.val() if isinstance(s, cq.Workplane) else s).moved(cq.Location(t)) for s in shapes]
    cq.exporters.export(cq.Compound.makeCompound(solids), str(path), exportType="SVG", opt={
        "width": 640, "height": None, "marginLeft": 10, "marginTop": 10,
        "projectionDir": (0, 0, 1), "showAxes": False, "showHidden": False,
        "strokeWidth": -1, "strokeColor": (30, 30, 30),
    })


def export_images(L, parts):
    IMG_DIR.mkdir(parents=True, exist_ok=True)
    solids = [wp for wp in parts.values() if wp is not None]
    svg(solids, IMG_DIR / "case-iso.svg", (-1, -1.3, 1.0))

    lift = {"esp32": 9.0, "mic": 22.0, "gasket": 26.0, "lid": 32.0}
    exploded = [wp.translate((0, 0, lift.get(n, 0.0))) for n, wp in parts.items() if wp is not None]
    svg(exploded, IMG_DIR / "case-exploded.svg", (-1, -1.3, 0.8))

    top = [wp for n, wp in parts.items() if wp is not None and n != "lid"]
    svg(top, IMG_DIR / "case-top.svg", (0, 0, 1))
    svg([lid_print_ready(parts["lid"], L)], IMG_DIR / "case-lid-inside.svg", (-0.6, -1.0, 1.4))

    # Cross-sections through the sound port, across and along the case.
    section_svg(parts, IMG_DIR / "case-section.svg", "x", L.mic_cx)
    section_svg(parts, IMG_DIR / "case-section-mic.svg", "y", L.mic_cy)


def wire_points(wire):
    """Points along a wire, in order, following each edge's orientation."""
    pts = []
    exp = BRepTools_WireExplorer(wire.wrapped)
    while exp.More():
        edge = cq.Edge(exp.Current())
        n = 2 if edge.geomType() == "LINE" else 24
        ps = edge.positions([i / (n - 1) for i in range(n)])
        if exp.Current().Orientation() == TopAbs_REVERSED:
            ps = ps[::-1]
        pts.extend(ps[:-1])
        exp.Next()
    return pts


def section_svg(parts, path, axis, at, scale=24.0):
    """Filled cross-section of every part on the plane axis=at (axis 'x' or 'y')."""
    normal = (1, 0, 0) if axis == "x" else (0, 1, 0)
    origin = (at, 0, 0) if axis == "x" else (0, at, 0)
    plane = cq.Face.makePlane(500, 500, basePnt=origin, dir=normal)
    u = (lambda v: v.y) if axis == "x" else (lambda v: v.x)  # horizontal on the page
    paths, us, zs = [], [], []
    for name, wp in parts.items():
        if wp is None:
            continue
        r, g, b = (int(255 * c) for c in COLORS["magnet" if name.startswith("magnet") else name])
        for face in wp.val().intersect(plane).Faces():
            loops = [wire_points(w) for w in [face.outerWire()] + face.innerWires()]
            for loop in loops:
                us += [u(v) for v in loop]
                zs += [v.z for v in loop]
            paths.append((loops, f"rgb({r},{g},{b})"))
    m = 1.0
    u0, z1 = min(us) - m, max(zs) + m
    w, h = (max(us) - min(us) + 2 * m) * scale, (max(zs) - min(zs) + 2 * m) * scale
    out = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{w:.0f}" height="{h:.0f}" '
           f'viewBox="0 0 {w:.1f} {h:.1f}">', f'<rect width="{w:.1f}" height="{h:.1f}" fill="white"/>']
    for loops, color in paths:
        d = " ".join("M " + " L ".join(f"{(u(v) - u0) * scale:.2f},{(z1 - v.z) * scale:.2f}" for v in loop) + " Z"
                     for loop in loops)
        out.append(f'<path d="{d}" fill="{color}" fill-rule="evenodd" stroke="#222" stroke-width="0.8"/>')
    out.append("</svg>")
    Path(path).write_text("\n".join(out) + "\n")


def pin_step_timestamp(path):
    """Fix the export time in a STEP header so unchanged parts give unchanged files."""
    text = Path(path).read_text()
    Path(path).write_text(re.sub(r"(FILE_NAME\('[^']*',)'[^']*'", r"\1'2000-01-01T00:00:00'", text, count=1))


def export_all():
    L, parts = build()
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    base, lid = parts["base"], parts["lid"]
    cq.exporters.export(base, str(OUT_DIR / "case_base.step"), exportType="STEP")
    cq.exporters.export(lid, str(OUT_DIR / "case_lid.step"), exportType="STEP")
    cq.exporters.export(base, str(OUT_DIR / "case_base.stl"), exportType="STL",
                        tolerance=0.01, angularTolerance=0.1)
    cq.exporters.export(lid_print_ready(lid, L), str(OUT_DIR / "case_lid.stl"), exportType="STL",
                        tolerance=0.01, angularTolerance=0.1)
    cq.exporters.export(fit_test_ring(base, L), str(OUT_DIR / "fit_test_ring.stl"), exportType="STL",
                        tolerance=0.01, angularTolerance=0.1)
    assembly(parts).export(str(OUT_DIR / "case_assembly.step"), exportType="STEP")
    for name in ("case_base.step", "case_lid.step", "case_assembly.step"):
        pin_step_timestamp(OUT_DIR / name)
    export_images(L, parts)

    bb = base.union(lid).val().BoundingBox()
    print(f"outer size: {bb.xlen:.2f} x {bb.ylen:.2f} x {bb.zlen:.2f} mm (X x Y x Z)")
    print(f"wrote {OUT_DIR} and {IMG_DIR}/case-*.svg")
    return L, parts


if __name__ == "__main__":
    export_all()
