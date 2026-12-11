# Case

A two-part printed case for the ESP32-C3 SuperMini and the INMP441
microphone: a base that holds the board and a lid that holds the microphone.
The lid snaps on; no screws are needed.

Outside size with the default parameters: 46.5 × 22.5 × 12.2 mm.

The board and the microphone sit in a row along the case: the board at the
USB-C end, the microphone at the other end. Mount the case upright on the
side of the machine, with the USB-C end facing down,
so the cable hangs straight down and the microphone faces into the room.

## USB-C port

The end wall has a hole only the size of the USB-C receptacle (9.6 × 3.8 mm
with the default `PORT_FIT`). The cable's plastic overmold stays outside, so
the receptacle must sit close to the outer face. Where the board meets the end
wall, the wall is thinned from inside to `USB_WALL` (0.8 mm), and the board's
end sits in that pocket. The receptacle face ends up 0.45 mm behind the outer
face. Up to about 1 mm (`USB_MAX_RECESS`), a plug still seats fully. The
script refuses values outside 0 to 1 mm.

## Lid joint

The lid and the base meet in a rabbet, a step cut into the top of the wall.
The inner half of the base wall is lower by `RABBET_H` (2.5 mm), and a tongue
on the lid fills the step. The outside stays flush, the seam is hidden, and
the step holds the lid in place sideways. Four snap bumps on the tongue, two
on each long side at the quarter points, click into grooves in the step.
They sit off the middle because there the thin walls flex apart and a bump
slips past without a click. A bump grips by `SNAP_H - LID_FIT` (0.35 mm); the
groove leaves 0.5 mm of the outer wall behind it.

![Section: the lid tongue sits in the step of the base wall](../docs/images/case-section-mic.svg)

`WALL` is 2.0 mm so that both halves are at least two nozzle lines wide: the
base keeps `WALL - RABBET_W` (1.0 mm) and the tongue is `RABBET_W - LID_FIT`
(0.85 mm). The script refuses values that make either half thinner than
0.8 mm.

![Case, closed](../docs/images/render-closed.png)
![Case, exploded](../docs/images/render-exploded.png)
![Section through the sound port](../docs/images/case-section.svg)

## Files

| File | What it is |
|---|---|
| `case.py` | The parametric model. Edit the numbers at the top. |
| `check_case.py` | Proves the parts fit. Exits non-zero on failure. |
| `render.py` | Draws the shaded pictures in `docs/images/render-*.png`. |
| `out/case_base.stl`, `out/case_lid.stl` | Ready to slice. The lid is already flipped. |
| `out/fit_test_ring.stl` | The top 4.5 mm of the base walls. Print it with a lid to try the snaps in minutes. |
| `out/case_base.step`, `out/case_lid.step` | The parts for CAD, in assembled position. |
| `out/case_assembly.step` | Base, lid, and simple models of both boards, magnets and gasket. |

## Change a parameter

1. Open `case.py`. The `PARAMETERS` block at the top lists every size in
   millimetres, grouped as boards, clearances, walls, USB-C, microphone, LED
   and mounting. Comments marked `guess` are values to check against your own
   boards.
2. Change a number, for example `WALL = 2.0` or `MAGNETS = False`.
3. Regenerate and check, from the repository root:

   ```sh
   .venv/bin/python cad/case.py
   .venv/bin/python cad/check_case.py
   .venv/bin/python cad/render.py   # optional: redraw the pictures
   ```

`case.py` rewrites everything in `cad/out/` and the `docs/images/case-*.svg`
previews. `check_case.py` loads the exported files and checks that no board
touches the case, that the lid tongue has the configured clearance, that the
lid and base are flush, that no lid feature is too thin to print, that a USB-C
plug reaches the receptacle, and that the sound port and the LED hole, if any,
are open.
It then repeats the checks with a few changed parameters.

To set up the Python environment, see [the setup guide](../docs/setup.md#set-up-the-tools).

## Open in CAD

- **FreeCAD:** File → Open, pick `out/case_assembly.step`. Each part is a
  separate object you can hide or measure.
- **Fusion:** File → Open → Open from my computer, pick a `.step` file. Fusion
  uploads it and opens it as a new design.

The STEP files are solids, not a parametric history. To change the design,
edit `case.py`.

## Print

- FDM, 0.4 mm nozzle, PLA or PETG, 0.2 mm layers.
- 5 perimeters (the walls are 2.0 mm), 20 % infill.
- No supports and no brim. The base prints floor down. The lid STL is
  already flipped, outside face down. Both stand on a flat face with round
  corners. The 1 mm edge rounding (`EDGE_R`) on the bed side stays near 45
  degrees, so it prints cleanly.
- Try the lid on `fit_test_ring.stl` before printing the whole base. If the
  lid is too tight, raise `LID_FIT` by 0.05 mm. If it does not click or
  falls off, raise `SNAP_H` by 0.05 mm (up to 0.6) or move `SNAP_AT` toward
  the corners, where the walls are stiffer.

## Assemble

1. **Solder.** Wire the boards as in [the wiring guide](../docs/wiring.md):
   five wires to the SuperMini pin row and a jumper from L/R to GND on the
   INMP441. On the SuperMini, solder from the top and trim the leads flush on
   the underside. On the INMP441, solder from the back (the side with the
   microphone chip) and keep the front flat. About 40 mm of thin silicone
   wire is enough.
2. **Mount the base** if you use a screw or magnets. Screw it down with an M3
   countersunk screw from inside before the board goes in, or press two
   8 × 4 mm magnets into the pockets from inside with the same pole facing
   out. No glue: four ribs in each pocket grip the magnet, and the steel the
   case sticks to pulls the magnet against the back, not out of the pocket.
   Start the magnet in the rib-free top of the pocket and push it down with a
   flat tool until it bottoms out. The two magnets repel each other, so hold
   the first one down while you press in the second. With double-sided tape,
   stick it on at the end; the back is flat.
3. **Place the board.** Tilt the board, push the USB-C receptacle into the
   hole in the end wall, and lay the board flat on its two ledges. The far
   end of the board rests against the magnet slab, which stops it sliding.
4. **Place the microphone.** If you use a foam gasket, lay a ring (about
   12 mm outside, 3 mm inside, 1 mm thick) in the lid pocket, centred on the
   sound port. Press the module in front face down. The ribs in the pocket
   hold it.
5. **Close the lid.** Lay the wires along the wired long edge of the board,
   over the pin row and clear of the blue LED next to it, and into the gap between the board's far end and the microphone. Press
   the lid on until the snaps click. The corner block and the pad on the lid
   press the board onto its ledges.

## Measure before you print

These values vary between board makers. `LED_X`, `LED_Y`, `USB_OVERHANG` and
`MIC_SIZE`, `ESP_T` and `ESP_PARTS_H` were measured on the prototype's boards; check them on yours with
calipers or a ruler:

- `LED_X`, `LED_Y`: where the blue LED sits on your SuperMini. Not the red
  power LED, which is always on. On the prototype the blue LED is 3.5 mm in
  from the wired edge.
- `USB_OVERHANG`: how far the USB-C receptacle sticks out past the PCB edge.
  Keep `USB_WALL` about the same, so the receptacle face sits just behind the
  outer face; `case.py` stops with a message if it does not.
- `ESP_T`: PCB thickness, 1.0 or 0.8 mm.
- `ESP_PARTS_H`, `ESP_LEDGE`: tallest part on top, and that the bottom is
  clear 1.2 mm in from each short edge.
- `MIC_SIZE`, `MIC_SHAPE`: your INMP441 module's outline.
- `MAGNET_D`, `MAGNET_H`: your magnets. If they go in too hard or fall out,
  change `MAGNET_RIB_FIT` by 0.05 mm, up for looser, down for tighter; a
  printer that makes holes smaller than drawn needs it looser.
- `USB_W`, `USB_H`: the receptacle's outline. The hole is this plus
  `PORT_FIT` on each side.
