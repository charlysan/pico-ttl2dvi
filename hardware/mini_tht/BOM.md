# Mini through-hole adapter: bill of materials

The adapter stacks on top of a Waveshare RP2350-PiZero. All parts mount on the top side except J1, which is soldered on the bottom so it faces down onto the module's header.

| Ref | Qty | Part | Package | Optional | Notes |
|---|---|---|---|---|---|
| J1 | 1 | 2×20 female header | 2.54 mm, THT | no | Bottom side, socket facing down. Trim all other leads flush so they clear the module. |
| — | 1 | Waveshare RP2350-PiZero | module | no | Powered through its USB-C port |
| U1 | 1 | 74LVC245A (e.g. 74LVC245AN) | DIP-20 | no | Must be LVC: it runs at 3.3 V and needs 5 V-tolerant inputs |
| — | 1 | IC socket | DIP-20 | no | Recommended |
| C1, C2 | 2 | 100 nF ceramic | disc, 5 mm pitch | no | U1 supply decoupling |
| J3 | 1 | 2×5 IDC box header, vertical | 2.54 mm | no | Video input; see the [README](README.md) for the cable |
| SW1–SW3 | 3 | Tactile push button | 6 × 6 mm, THT | yes | PREV / NEXT / ENTER menu buttons |
| U3 | 1 | VS1838B or TSOP38238 IR receiver | 3-pin | yes | IR remote, GPIO6 |
| R9 | 1 | 100 Ω, 1/4 W | axial, 7.62 mm pitch | yes | U3 supply filter; fit with U3 |
| C3 | 1 | 100 nF ceramic | disc, 5 mm pitch | yes | U3 supply filter; fit with U3 |
| — | 4 | M2.5 standoff, 11 mm, with screws | — | yes | Holds the two boards together; check the height against your J1 header |

## Totals

| Part | Qty |
|---|---|
| 100 nF ceramic capacitor | 3 |
| 100 Ω resistor | 1 |
| 74LVC245A, DIP-20 | 1 |
| DIP-20 socket | 1 |
| 2×20 female header | 1 |
| 2×5 IDC box header | 1 |
| 6 mm tactile button | 3 |
| IR receiver | 1 |
