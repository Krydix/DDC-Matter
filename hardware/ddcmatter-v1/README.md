# DDCMatter V1.0 prototype

This editable KiCad 10 design includes a three-sheet schematic, routed two-layer
PCB, manufacturing outputs and matching firmware configuration. It is ready for
prototype fabrication/assembly review. It has not been built or tested on a
physical monitor.

![Board top](preview/board-top.png)

## Design

- ESP32-WROOM-32E-N16 soldered module: Wi-Fi/BLE, 16 MB flash, PCB antenna.
  It preserves the firmware's ESP32 target and integrates RF circuitry, flash
  and clock, avoiding a separate RF design for small batches. Exact assembled
  cost depends on the shop's sourcing and setup fees.
- USB-C 5 V input and CH340C USB-UART programming, BOOT/RESET buttons and
  automatic download circuitry. There is no USB-PD negotiation.
- AP63203 3.3 V buck supply, shielded 4.7 µH inductor, resettable input fuse,
  and USB protection.
- TPD12S016PWR provides DDC translation/pull-ups, connector ESD protection,
  reverse-current blocking and a nominal 55 mA limited HDMI +5 V output.
- HDMI-A female connector accepts an ordinary cable to an unused **monitor
  input**. V1 has no video passthrough or video generation. TMDS, CEC and the
  utility line are unconnected. The display's normal video cable stays separate.

The monitor drives HDMI hot-plug detect (HPD). V1 only reads its translated
3.3 V value. Wake instead disables DDC, switches **HDMI pin 18 +5 V** off,
waits for discharge, restores power, waits one second, then restores DDC.
The 4.7 kΩ bleed resistor helps discharge pin 18. Both enables have external
pull-ups, so the control port is enabled at power-up and with ordinary firmware.

This approximates source reconnection; it cannot guarantee wake. A display may
ignore an unused input, briefly wake and return to standby because there is no
video, or switch to the empty input. HPD high is not proof the screen is awake.
The firmware separately reports whether a brightness DDC/CI query answered.

## Files for the PCB/assembly shop

| File | Purpose |
|---|---|
| `ddcmatter-v1.kicad_pro` | Open this project in KiCad 10 |
| `*.kicad_sch`, `*.kicad_pcb` | Editable schematic and routed board |
| `ddcmatter-v1-schematic.pdf` | Three-sheet electrical drawing |
| `fabrication/` | Gerbers, separate plated/nonplated Excellon drills, drill maps |
| `bom-assembly.csv` | Grouped BOM with exact manufacturer ordering codes |
| `assembly-positions.csv` | KiCad top-side placement coordinates in millimeters |
| `ddcmatter-v1.step` | Mechanical assembly model for review |
| `preview/` | Board rendering and schematic page images |
| `reports/erc.rpt`, `reports/drc.rpt` | Final KiCad check results |

Fabrication specification: 80 × 60 mm bounding box, two copper layers,
1.6 mm FR-4, 1 oz copper, solder mask both sides, top silkscreen, lead-free
finish (ENIG preferred for the exposed test pads). Use the supplied Edge.Cuts
outline, including the shallow antenna recess. There are three 3.2 mm NPTH
mounting holes. Vias are 0.6 mm pads / 0.3 mm drill. Minimum design track width
is 0.15 mm, default net clearance 0.18 mm (absolute rule minimum 0.15 mm),
copper-to-edge clearance 0.3 mm, and
hole-to-copper clearance 0.15 mm. The USB connector's locating holes make the
last requirement relevant; verify the shop accepts it. No blind/buried vias or
controlled-impedance video traces are required.

All 37 fitted components are on top. TP1–TP7 are exposed PCB copper, not fitted
parts; they are excluded from the assembly BOM and placement file. Connector
shell stakes require through-hole soldering in addition to the SMT contacts.
Check placement rotations and polarities against the CAD before the shop's
assembly approval; placement angle conventions differ between shops. Coordinates
use KiCad's drawing origin, with negative Y in the CSV. Do not silently translate
only one manufacturing file.

Use the exact N16 flash module and **PW/TSSOP-24** TPD12S016 package. Check any
substitute's pinout and footprint. The ESP32 antenna overhangs the recessed PCB
edge: preserve the footprint's copper keepout, and keep enclosure metal, wiring
and mounting hardware away from the antenna. Stencil/thermal-pad paste and
through-via solder wicking should be reviewed by the assembler.

Project symbols and used footprints are bundled. KiCad's standard 3D models are
referenced for interactive viewing; the STEP export works independently.
The native CAD files are the source of truth; regenerate manufacturing outputs
and rerun ERC/DRC after editing them.

## Firmware and flash

From the repository root:

```sh
make build-v1
make flash-v1 PORT=/dev/cu.usbserial-XXXXX
make monitor PORT=/dev/cu.usbserial-XXXXX
```

`build-v1` uses a separate `build/v1/` configuration, enables
`CONFIG_DDCMATTER_HDMI_WAKE`, selects 16 MB flash, and uses this directory's
`partitions.csv`. Ordinary `make build` keeps wake GPIO control disabled for
existing development boards. The web UI becomes available after Matter
commissioning as before. The reconnect pulse is a manual web/API action; it
does not add a Matter endpoint or automatically pulse during input switching.

| Signal | ESP32 GPIO | Behavior |
|---|---|---|
| DDC SDA | 21 | 100 kHz I²C through U4 |
| DDC SCL | 22 | 100 kHz I²C through U4 |
| HDMI power enable | 26 | Open-drain, released/high enables pin 18 |
| DDC level-shifter enable | 27 | Open-drain, released/high enables DDC |
| HPD sense | 34 | Input only, U4-translated 3.3 V |
| Status LED | 25 | Hardware provision; wake firmware does not drive it |

`POST /api/wake` accepts `{"reconnect":"auto","offMs":2000}`; `reconnect` is
`auto`, `always` or `never`, and the integer `offMs` range is 100–5000 ms.
Empty request bodies use `auto` and 2000 ms. The sequence first sends DDC/CI
power-on (VCP `0xD6`); `auto` runs the reconnect pulse only when the display
does not then report "on". The pulse holds the DDC bus mutex, works when
startup did not detect a monitor, and attempts to restore both enables even
after a GPIO error. Afterwards power-on is sent again, DDC/CI is probed up to
three times, and the last selected input is re-asserted. The response contains
`ok`, `powerOnSent`, `reconnected`, `offMs`, `hpd`, `ddcResponding`,
`powerMode` and `inputRestored`. `ok` means the sequence completed, not that
the screen visibly woke. Existing HTTP access controls and commissioning timing
apply unchanged.

The flash map provides `otadata`, `ota_0` and `ota_1`, with **6 MiB per app**;
NVS remains at 0x9000 and PHY data at 0xf000. The tested V1 binary is
0x2193d0 bytes, leaving about 65% of each app slot available. Flash is storage;
this module has no PSRAM. There is **no completed OTA updater** in this change:
OTA delivery, validation policy, boot-health confirmation and rollback still
need implementation and testing. Initial USB flashing installs the partition
table; ordinary application OTA cannot migrate an old 4 MB partition layout.
Do not use the repository's existing 4 MB web installer or `merged-bin` target
for this board. Use `flash-v1`, which consumes the correct generated flash map.

## First prototype checks

1. Inspect assembly and check for shorts before power. Start with HDMI
   disconnected and a current-monitored 5 V USB supply. Confirm TP3 is about
   5 V and TP2 is 3.3 V; check supply ripple and temperature under Wi-Fi load.
2. Confirm USB enumeration, automatic reset/download, and BOOT/RESET fallback.
   Program with `make flash-v1`, then commission Matter. Verify actual flash
   identification reports 16 MB and the expected partition table boots.
3. Measure HDMI pin 18 at TP7, DDC at TP4/TP5 (3.3 V side), and HPD through
   firmware. **TP6 is connector-side HPD and can be 5 V**, not a direct ESP32
   logic probe point. Confirm the enable sequence and pin 18 discharge on a
   scope before connecting a monitor. Check unplugged/unpowered backfeed.
4. Connect the spare monitor HDMI input. Test EDID, brightness, contrast and
   input switching while awake. Put the monitor in its real standby mode and
   test 0.1–5 second wake pulses. Record visible wake, DDC response, input
   selection and return-to-standby behavior separately.
5. Check USB cable orientations, startup/inrush/current draw, and RF range in
   the intended enclosure. Use a regulated 5 V supply rated at least 1 A for
   initial standalone testing. CC resistors do not negotiate extra current;
   verify the permitted budget of any computer USB port used for programming.

No physical power, EMC/ESD, USB compliance, RF or monitor compatibility testing
has been performed. These checks are the path from a CAD prototype to a proven
device. KiCad reports zero ERC messages, zero DRC violations and zero unconnected
pads with schematic parity checked. Reports list the standard inactive checks;
there are no per-violation exclusions. Host wake-sequence tests and both firmware
builds pass; those do not establish electrical performance.

## References and library attribution

- [Espressif module datasheet](https://documentation.espressif.com/esp32-wroom-32e_esp32-wroom-32ue_datasheet_en.html)
- [ESP-IDF OTA and partition behavior](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/system/ota.html)
- [TI TPD12S016 datasheet](https://www.ti.com/lit/ds/symlink/tpd12s016.pdf)
- [TI explanation of HDMI source power and sink HPD](https://e2e.ti.com/support/interface/f/interface-forum/403173/ds90uh929-q1-hpd)
- [Diodes AP63203 datasheet](https://www.diodes.com/datasheet/download/AP63200-AP63201-AP63203-AP63205.pdf)
- [Bourns SRP5030T inductor data](https://www.bourns.com/docs/product-datasheets/srp5030t.pdf)

Bundled symbols/footprints derive from the KiCad 10 libraries, copyright their
respective contributors, under the [KiCad library license](KICAD-LIBRARY-LICENSE.md).
Symbols were flattened into a project library, ESP32 ground pins made explicit,
and CH340C's V3 pin modeled for the chosen 3.3 V supply mode. The TPD12S016 symbol
was created for its TSSOP pinout. The ESP32 footprint uses 0.3 mm thermal-via
drills and omits the tiny front pin-1 silk triangle near the recessed board edge.
Other library geometry is retained.
