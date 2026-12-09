# Wire the microphone to the ESP32-C3

Five wires connect the INMP441 to the ESP32-C3 SuperMini. One short jumper on
the microphone module ties L/R to GND. All five wires land on the same pin row
of the SuperMini, so the wires stay short and leave the board on one side.

![Wiring diagram](images/wiring.svg)

Both boards are drawn to scale, seen from the top. To change the drawing, edit
and run `tools/draw_wiring.py`.

| INMP441 | ESP32-C3 SuperMini | Signal |
|---|---|---|
| VDD | 3V3 | 3.3 V power |
| GND | GND | Ground |
| SCK | GPIO4 | I2S bit clock |
| WS | GPIO3 | I2S word select (left/right clock) |
| SD | GPIO1 | I2S data from the microphone |
| L/R | GND on the module | Selects the left channel |

## Before you solder

- Check the pin labels on your own boards. The SuperMini and the INMP441
  module are made by many vendors, and some batches place the pins in a
  different order. The printed labels are what count, not the position in
  the diagram.
- Do not connect VDD to 5V. The INMP441 runs from 1.8 V to 3.3 V.
- Leave GPIO2, GPIO8 and GPIO9 free. They are strapping pins that decide how
  the chip boots. GPIO8 also drives the onboard blue LED.

## Solder the wires

1. Cut five silicone wires to about 4–6 cm.
2. Tin the pads on both boards and the ends of the wires.
3. Solder the wires from the table above. On the SuperMini, solder from the
   top and trim the leads flush on the underside, so the board sits flat on
   the ledges in the case. On the INMP441, solder from the back and keep the
   front flat.
4. On the INMP441, solder a short jumper from L/R to GND.
5. Check each joint for bridges between neighboring pads.

If you change the pins, also change `mic_sck_pin`, `mic_ws_pin` and
`mic_sd_pin` at the top of `firmware/laundry-listener.yaml`.

## Why these pins

- They sit next to 3V3 and GND on the same header row.
- None of them is a strapping pin or the USB data pair (GPIO18 and GPIO19).
- GPIO0 and GPIO1 can drive a 32 kHz crystal, but the SuperMini has none, so
  GPIO1 is free.
