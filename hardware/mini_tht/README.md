# Mini through-hole adapter

**Tested with a Commodore 128 in 80-column mode.** The Mini plugs into the
Waveshare RP2350-PiZero and takes RGBI video through a single IDC header.
Standard `ttl2dvi` firmware 0.2.4 worked with the `pizero` board profile.

<p align="center">
  <img width="42%" src="./screenshots/assembled.jpg" alt="Bare Mini PCB, underside with J1 socket and populated board">
  <img width="42%" src="./screenshots/connected.jpg" alt="Mini fitted to the Waveshare with the IDC ribbon and mini HDMI connected">
</p>

## Assembly and power

See the [bill of materials](./BOM.md). Solder the J1 socket on the underside
and trim the other component leads so they clear the Waveshare. Disconnect
power before fitting or removing the Mini.

Power the RP2350-PiZero through its USB-C port. (on the right edge) The adapter uses the module’s 3.3 V output on J1 pins 1 and 17. The 5 V pins (2 and 4) are unused. The mini schematic omits the external power connector J6 and diode D2.

Open `ttl2dvi_tht.kicad_pro` in KiCad. This variant starts from the [Rev A through-hole design](../tht/revA/).

The schematic uses one 74LVC245AN (DIP-20). VCC and DIR connect to 3.3 V, and /OE connects to ground. U1 pins 18 through 11 drive GPIO20 through GPIO27 directly. Keep these GPIOs configured as inputs.

The IR receiver U3 connects to GPIO6. R9 (100 Ω) and C3 (100 nF) filter its supply. R9 is the only resistor. The debug headers and IR activity LED are omitted.

## Connecting the C128

Connect the C128 RGBI port to J3, the vertical 2×5 IDC header (2.54 mm pitch).
The Mini requires **sequential wiring**. Match [DE-9 and IDC pin numbers](../../docs/waveshare/idc_pinout.txt)
1 through 9 and leave IDC pin 10 open. Check continuity with both ends
unplugged before connecting the cable.

| Signal | DE-9 pin | J3 pin |
|---|---:|---:|
| Ground | 1 | 1 |
| Red, green, blue | 3, 4, 5 | 3, 4, 5 |
| Intensity | 6 | 6 |
| Horizontal sync | 8 | 8 |
| Vertical sync | 9 | 9 |

### Two tested cables

<p align="center">
  <img width="55%" src="./screenshots/working_cables.jpg" alt="Two working cables. The homemade ribbon on the left has rearranged conductors at the blue DE-9. The Cablexpert cable on the right has soldered wires.">
</p>

- **Left — homemade ribbon.** Split and rearrange the conductors at the
  DE-9 end before crimping. For the connector shown, its crimp contacts
  alternate between the two rows. Starting at the contact for DE-9 pin 1,
  feed the wires in this order, numbered by their **IDC socket pins**:
  `1 6 2 7 3 8 4 9 5`. This gives a finished cable wired pin 1 to pin 1,
  pin 2 to pin 2, and so on. Verify the contact order on your connector.
- **Right — Cablexpert DB9 serial port receptacle bracket.** Remove the
  metal mounting bracket and plug the DE-9 directly into the C128 RGBI port.
  The tested cable worked without rewiring.

### Why an unmodified ribbon can give a black screen

<p align="center">
  <img width="45%" src="./screenshots/left_non_working.jpg" alt="Original unsuccessful ribbon on the left, with conductors still in ribbon order. Working Cablexpert cable on the right.">
</p>

The original home made cable on the left was crimped without separating the wires.
This can interleave the DE-9 pins as seen from J3. The table shows
**end-to-end continuity** for each wiring pattern.

| J3 pin | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 |
|---|---|---|---|---|---|---|---|---|---|
| DE-9 pin, sequential (required) | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 |
| DE-9 pin, interleaved (example) | 1 | 6 | 2 | 7 | 3 | 8 | 4 | 9 | 5 |

With the original home made cable the menu worked, but the C128 picture stayed black.
We measured horizontal sync on J3 pin 6 and vertical sync on pin 8, matching
the interleaved example. Rearranging the conductors restored the picture
with the same firmware.

## C128 test results

Select **C128** in the menu or enter `source 2` in the USB console. This
saves the selection and reboots the board. No SD card is required.

The PAL 80-column BASIC screen produced stable sync at 15.63 kHz horizontal
and 50.08 Hz vertical. A separate USB capture of the Colour menu contained
all 16 RGBI values, including brown and both greys. The photo below shows
the monitor output. Interlaced modes have not been tested.

![C128 desktop on the monitor with all 16 colour swatches visible](./screenshots/C128Screen.jpg)
