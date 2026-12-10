# DDC-Matter

An ESP32 firmware that exposes a connected monitor's brightness, contrast, and input source as a **Matter** accessory — controllable from Apple Home, Google Home, or any Matter-compatible controller.

It uses **DDC/CI over I²C** to read the monitor's EDID, query and set VCP codes, and automatically identify the monitor's input capabilities from the [ddccontrol-db](https://github.com/ddccontrol/ddccontrol-db) database. A built-in HTTP web UI lets you review and override the detected configuration.

---

## Features

| Feature | Details |
|---|---|
| **EDID identification** | Reads 128-byte EDID from I²C address `0x50`; parses PnP manufacturer ID and monitor name |
| **DDC/CI control** | Brightness (VCP `0x10`), Contrast (VCP `0x12`), Input Source (VCP `0x60`) |
| **Monitor database** | Fetches monitor profile XML from ddccontrol-db by PnP ID to map input values to human-readable labels |
| **Matter bridge** | DDC/CI controls exposed as named bridged lights with live add/remove/rename support |
| **Web config UI** | HTTP single-page app for reviewing configuration, testing live brightness/contrast/input writes, and saving overrides after commissioning completes |
| **BLE commissioning** | Standard esp-matter BLE + QR-code commissioning flow |
| **NVS persistence** | User config and cached monitor profiles survive reboots |

---
# Installation

Installing on the ESP can be done entirely trough this [Github Pages Website](https://krydix.github.io/DDC-Matter/) no code cloning needed. Supported Browsers are Google Chrome or Edge

## Pairing Code

To pair the accessory with your Smart Home, use this Matter code once the firmware is flashed onto the ESP
![Pairing Code](https://docs.espressif.com/projects/esp-matter/en/latest/esp32/_images/matter_qrcode_20202021_3840.png)

## Setup

After the ESP is paired with Matter, the configuration site is available under [display-switcher.local](http://display-switcher.local)

There, the different inputs and Hex Values can be set and testet, Auto-Probe Input will try to do that for you by testing all the different known values display manufacturer uses.

Inputs that do not need to be exposed to Matter can be disabled here as well.

## LG-Specific Behavior

Some LG displays expose standard MCCS input feature `0x60` in their capabilities string but do not return a usable current input through that register. The firmware now handles that case more defensively:

- adds a short delay between `GetVCP` transmit and receive so slow DDC/CI replies are parsed reliably
- rejects `0x60` input readback when the monitor reports `current=0`
- falls back to LG-specific heuristics when EDID identifies an LG display (`monitor name` starts with `LG ` or PnP ID is `GSM`)
- uses manufacturer feature `0xF8` as an additional fingerprint when normal input readback is unavailable

This does not make LG input state perfect for every model, but it prevents the main firmware from treating bogus `0x60` data as authoritative.

---

## Hardware

The [DDCMatter V1 custom PCB](hardware/ddcmatter-v1/README.md) includes editable
KiCad files, Gerbers/drills, an assembly BOM and placement data. It uses a
soldered 16 MB ESP32 module, USB-C power/programming and a control-only HDMI
cable to an unused monitor input. Build with `make build-v1` and program with
`make flash-v1`; the existing web installer targets the older 4 MB layout.
Two 6 MiB application slots provide A/B OTA storage; an OTA updater and rollback
integration are not implemented yet. The PCB is a prototype awaiting bench tests.

The web UI has an experimental **Wake display** action, available on every
board. It runs a ladder of wake steps:

1. Send Wake-on-LAN to the last selected input's computer, if a MAC is saved.
   A display only stays awake while its selected source sends a picture.
2. Send DDC/CI power-on (VCP `0xD6` = 1) and read the power mode back.
3. V1 PCB only: when the display does not report "on", cycle HDMI pin 18 power
   while isolating DDC to imitate a source being plugged in, then repeat step 2
   and re-select the last input in case the display jumped to the empty
   control input. HPD is a read-only monitor output.

Selecting an input from Matter also sends the DDC/CI power-on first; the HDMI
reconnect pulse never runs automatically. Wake depends on the monitor and is
not guaranteed: some displays switch DDC/CI off in standby or ignore `0xD6`.

| Signal | GPIO |
|---|---|
| I²C SDA | GPIO 21 |
| I²C SCL | GPIO 22 |
| Bus speed | 100 kHz |

Connect the ESP32 DDC bus to the monitor's DDC/CI pins through a **3.3 V ↔ 5 V level shifter**. The level shifter provides its own pull-ups — do **not** add additional pull-ups on the ESP32 side.

---

## Monitor Detection Fallback Chain

On every boot (and on demand via the web UI), the firmware resolves the monitor's input layout through this ordered chain:

1. **NVS user config** — a saved override from the web UI takes highest precedence
2. **NVS cached profile** — the last successfully fetched ddccontrol-db result for the same PnP ID
3. **Remote ddccontrol-db fetch** — `https://raw.githubusercontent.com/ddccontrol/ddccontrol-db/master/db/monitor/u<PNP_ID>.xml`
4. **Direct DDC capabilities query** — VCP `0xF3` multi-part read, parsed for input values
5. **MCCS defaults** — hardcoded standard input labels (VGA, DVI, DP, HDMI)

> **Note:** The remote fetch (step 3) requires network connectivity. On a freshly commissioned device the network is available after BLE commissioning, so the first boot will fall through to DDC capabilities or MCCS defaults and populate the cache on the next detect cycle.

---

## Matter Endpoints

The ESP32 is modeled as a Matter bridge because it translates the non-Matter DDC/CI monitor into Matter devices.

| Role | Device type / cluster | Maps to |
|---|---|---|
| Root | Root Node | ESP32 Matter node |
| Bridge | Aggregator | Parent of all DDC/CI bridged devices |
| Brightness | Bridged Dimmable Light / Level Control (`0x0008`) | VCP `0x10` |
| Contrast | Bridged Dimmable Light / Level Control (`0x0008`) | VCP `0x12` |
| Each enabled input | Bridged On/Off Light / On/Off (`0x0006`) | Input source selection, up to 5 inputs |

Each bridged control has a stable `UniqueID` and endpoint ID. Input slots are populated from the monitor detection chain above and stored in NVS. Disabling an input removes its bridged endpoint; enabling it later resumes the same endpoint instead of creating a new accessory.

## Known Input Codes

The firmware currently knows the common MCCS input values plus a set of LG-specific values used by some displays. These are the values users can try in the web UI when auto-detection is wrong.

Standard DDC input switching uses destination `0x51` with VCP `0x60`.
LG-specific input switching uses destination `0x50` with manufacturer-specific VCP `0xF4`.

The web UI input fields expect normal decimal numbers, so use the `Decimal value` column below when typing values manually.

Common MCCS values:

| Input | Decimal value | Hex |
|---|---:|---|
| VGA 1 | `1` | `0x01` |
| VGA 2 | `2` | `0x02` |
| DVI 1 | `3` | `0x03` |
| DVI 2 | `4` | `0x04` |
| Composite video 1 | `5` | `0x05` |
| Composite video 2 | `6` | `0x06` |
| S-Video 1 | `7` | `0x07` |
| S-Video 2 | `8` | `0x08` |
| Tuner 1 | `9` | `0x09` |
| Tuner 2 | `10` | `0x0A` |
| Tuner 3 | `11` | `0x0B` |
| Component video 1 | `12` | `0x0C` |
| Component video 2 | `13` | `0x0D` |
| Component video 3 | `14` | `0x0E` |
| DisplayPort 1 | `15` | `0x0F` |
| DisplayPort 2 | `16` | `0x10` |
| HDMI 1 | `17` | `0x11` |
| HDMI 2 | `18` | `0x12` |
| HDMI 3 | `19` | `0x13` |
| HDMI 4 | `20` | `0x14` |
| USB-C 1 | `25` | `0x19` |
| USB-C 2 | `27` | `0x1B` |
| USB-C 3 | `28` | `0x1C` |

LG-specific values used by some displays:

| Input | Decimal value | Hex |
|---|---:|---|
| HDMI 1 (LG specific) | `144` | `0x90` |
| HDMI 2 (LG specific) | `145` | `0x91` |
| HDMI 3 (LG specific) | `146` | `0x92` |
| HDMI 4 (LG specific) | `147` | `0x93` |
| DisplayPort 1 (LG specific) | `208` | `0xD0` |
| DisplayPort 2 (LG specific) | `209` | `0xD1` |
| DisplayPort 3 (LG specific) | `192` | `0xC0` |
| DisplayPort 4 (LG specific) | `193` | `0xC1` |
| USB-C 1 (LG specific) | `210` | `0xD2` |
| USB-C 2 (LG specific) | `211` | `0xD3` |
| USB-C 3 (LG specific) | `224` | `0xE0` |
| USB-C 4 (LG specific) | `225` | `0xE1` |

Not all LG displays use the same family of LG-specific inputs. For example, some models appear to use `USB-C 3` and `DisplayPort 3`, while others use `USB-C 1` and `DisplayPort 1`. So for LG displays, users may need to try both the `1/2` and `3/4` LG-specific families.

For the current LG probing fallback, the firmware prioritizes these LG candidates first: `0xD0`, `0xD1`, `0x90`, `0x91`, `0xD2`.

---

## Web Config UI

After commissioning completes, the firmware starts the web UI HTTP server on port 80. Access it via the device IP address shown in the serial log or your router's client list. The single-page frontend (embedded from `frontend/index.html`) shows:

- Detected monitor name and PnP ID
- ddccontrol-db match status
- 5 input rows with hex input value, label, and a **Test** button
- Live brightness and contrast test sliders wired directly to DDC/CI
- Current input readback for standard `0x60`, alternate `0xF4`, and the resolved active input
- Brightness/contrast VCP code overrides
- **Refresh from database** — re-runs the remote fetch
- **Auto-Probe Inputs** — cycles known standard and LG-specific input codes, keeps the values that actually read back, and restores the original input
- **Open Commissioning Window** — re-enables Matter commissioning for multi-admin pairing from Apple Home or another controller after the device is already commissioned
- **Save to NVS** — persists the current config as the user override

REST API:

| Method | Path | Description |
|---|---|---|
| `GET` | `/api/config` | Return current config JSON |
| `POST` | `/api/config` | Write and persist config |
| `GET` | `/api/levels` | Return the current brightness and contrast VCP state |
| `POST` | `/api/levels` | Send a one-shot brightness or contrast write |
| `GET` | `/api/input-source` | Return standard, alternate, and resolved input readback |
| `POST` | `/api/test` | Send a one-shot DDC write to test an input value |
| `POST` | `/api/probe-inputs` | Probe known input values using input readback and update the in-memory mapping |
| `GET` | `/api/detect` | Re-run the full detection chain |
| `POST` | `/api/wake` | Attempt to wake the display; optional `reconnect` (`auto`, `always`, `never`; default `auto`) and integer `offMs` (100–5000, default 2000) for the V1 HDMI reconnect pulse |
| `POST` | `/api/matter/open-commissioning-window` | Re-open a temporary Matter commissioning window for Apple Home or another controller |

`GET /api/config` includes `hdmiReconnectSupported`. The wake response contains
`ok`, `powerOnSent`, `reconnected`, `ddcResponding`, `powerMode` (VCP `0xD6`
readback, 0 when the display does not report it) and `inputRestored`, plus
`offMs` and `hpd` when a reconnect pulse ran; successful execution does not
establish visible wake. `reconnect: "always"` returns HTTP 501 on builds without
the V1 circuit, invalid values return 400, and a busy DDC bus returns 409. The
wake action remains available when startup did not detect the sleeping monitor,
after normal Matter commissioning.

The web UI is also published on the local network at `http://display-switcher.local/`.
To avoid mDNS conflicts with Matter, the firmware uses ESP-IDF's shared `mdns` backend for both Matter DNS-SD and the `_http._tcp` web UI advertisement instead of running CHIP `MinimalMdns` alongside a second responder.

## Matter Discovery

The firmware uses Matter's normal discovery transports:

- BLE advertisement during the initial commissioning flow
- `_matterc._udp` DNS-SD advertisement while the device is commissionable on the local network
- `_matter._tcp` DNS-SD advertisement after the device has been commissioned onto a fabric
- `display-switcher.local` and `_http._tcp` for the built-in config UI, published through the same ESP-IDF `mdns` responder that Matter uses in this repo

Once the device is already commissioned, it will not appear as a fresh accessory in Apple Home until a new commissioning window is opened. The web UI exposes an action for that multi-admin flow.

## Metadata And Naming

The firmware sets the root Matter Basic Information `NodeLabel` to `Display-Switcher` in code. Product metadata continues to come from the build-time or factory device-instance configuration.

Commissionable DNS-SD advertisements also include `DN=Display-Switcher` as a human-readable bridge name.

Brightness, contrast, and every input are exposed as individual Bridged Nodes. Their writable `Bridged Device Basic Information.NodeLabel` values are initialized from the persistent firmware/web UI configuration on every boot. Saving a renamed input updates that Matter attribute immediately, allowing bridge-aware controllers such as Apple Home to update the bridged accessory name. If an input is disabled when renamed, its latest name is applied when it is enabled again.

If later you move to factory-generated Matter data for production, `product-name`, `product-label`, and related device instance fields can also be set via `esp-matter-mfg-tool`. That may help commissioners that read factory metadata, but it still does not guarantee Apple Home will use those values as the displayed accessory or endpoint names.

---

## Project Structure

```
main/
  app_main.cpp      Boot sequence, Matter callbacks, DDC orchestration
  ddc.c / ddc.h     I²C DDC/CI driver (EDID, VCP get/set, capabilities query)
  edid.c / edid.h   EDID parser (PnP ID, monitor name descriptor)
  mccs.c / mccs.h   MCCS input label table and default slot filler
  monitor_db.c/.h   ddccontrol-db HTTP fetch and capability string parser
  config.c / config.h  NVS load/save for user config and cached profiles
  matter.cpp / matter.h  esp-matter endpoint setup and cluster callbacks
  webserver.c / webserver.h  HTTP server and REST API
  CMakeLists.txt
frontend/
  index.html        Embedded web UI (EMBED_FILES)
idf_component.yml   Component dependencies (esp_matter ^1.4.2, mdns ^1.8.2)
sdkconfig.defaults  Project-level Kconfig defaults
CMakeLists.txt
```

---

## Setup & Build

The repo now includes a consistent setup and build flow:

```bash
make dev-init
make build
make flash PORT=/dev/tty.usbserial-0001
```

After flashing, commission the device from Apple Home or another Matter controller. The current firmware is built with esp-matter test onboarding parameters, so the setup values are:

```text
Manual setup code: 34970112332
Discriminator:     3840
Passcode:          20202021
QR payload:        MT:Y.K9042C00KA0648G00
```

In Apple Home, use Add Accessory, then More Options if the device does not appear immediately in the first scan list. The device advertises over BLE for initial commissioning, then uses Matter DNS-SD (`_matterc._udp` before pairing and `_matter._tcp` after pairing).

To keep commissioning isolated from the rest of the application, monitor detection, DDC polling, and the web UI now start only after the device has completed Matter commissioning or on later boots when it is already commissioned.
This build switches Matter off CHIP `MinimalMdns` (`CONFIG_USE_MINIMAL_MDNS=n`) so Matter DNS-SD and `display-switcher.local` share the same ESP-IDF `mdns` responder.

### Standalone Debug Image

If you want the raw UART debug shell instead of the normal Matter app:

```bash
make build-debug
make flash-debug
make monitor
```

For non-interactive command sending from the host, use:

```bash
python3 scripts/serial_debug.py input
python3 scripts/serial_debug.py "probe-known"
python3 scripts/serial_debug.py "ddc-get 0x51 0x60"
```

The helper auto-detects a serial port when possible and waits for the `dbg> ` prompt between commands.

If flashing fails with `Failed to connect to ESP32: No serial data received`, the serial port is correct but the chip did not enter the ROM bootloader. Two built-in fallback paths are available:

```bash
make flash-safe
make flash-manual PORT=/dev/tty.usbserial-0001
```

`make flash-safe` lowers the flash baud rate to `115200`. `make flash-manual` uses direct `esptool` flashing with `--before no_reset --after no_reset`, so you can enter download mode manually by holding `BOOT`, tapping `EN/RESET`, then releasing `BOOT` before the command runs.

What `make dev-init` does:

- clones pinned copies of ESP-IDF and esp-matter into `.deps/`
- installs ESP-IDF toolchain support for `esp32`
- bootstraps the connectedhomeip / Pigweed environment required by esp-matter
- installs a user-local `cmake<4`, because ESP-IDF v5.4.1 is not compatible with Homebrew CMake 4.x on this machine
- writes `.env.mk` so subsequent `make` targets reuse the same paths consistently

Available build targets:

- `make build`
- `make merged-bin`
- `make reconfigure`
- `make clean`
- `make fullclean`
- `make detect-port`
- `make size`
- `make flash`
- `make flash-safe`
- `make flash-manual`
- `make erase-flash`
- `make erase-nvs`
- `make fresh-flash`
- `make monitor`
- `make monitor-idf`
- `make flash-monitor`
- `make flash-monitor-idf`
- `make web-installer`
- `make ci-pages`
- `make install-hooks`

`make flash`, `make flash-safe`, `make flash-manual`, `make monitor`, `make monitor-idf`, `make flash-monitor`, and `make flash-monitor-idf` probe serial candidates on macOS and Linux and automatically select the one that responds as an ESP32. If more than one ESP32 responds, set `PORT=/dev/...` explicitly. The probe resets the selected board once before the requested operation.

If you want to test the device like a fresh ESP32, use one of these reset targets:

- `make erase-flash` removes the entire chip contents, including the firmware image, Wi-Fi credentials, Matter fabrics, and the app's saved config.
- `make erase-nvs` removes only the NVS partition, which is where Wi-Fi credentials, Matter state, and the app's persisted config live in this project.
- `make fresh-flash` performs `erase-flash` and then flashes the current firmware again.

`make monitor` uses a plain serial monitor that exits with `Ctrl+C`. `make monitor-idf` uses the ESP-IDF monitor if you want its richer decoding behavior; that one still uses the ESP-IDF keybindings such as `Ctrl+]` to exit.

`make ci-pages` runs the GitHub Pages firmware build and installer staging in an isolated `.ci-pages/` workspace. Run `make install-hooks` once to enable the repository's pre-push hook. The hook validates the exact outgoing commit rather than uncommitted working-tree changes, caches successful validation by commit SHA, and blocks the push if the local Pages pipeline fails. For an intentional emergency bypass, use `SKIP_CI_PAGES=1 git push`.

Both monitor targets use the firmware console baud rate (`115200`) by default. This is intentionally separate from the flash baud rate (`460800` by default), because using the flash baud for the serial console will produce garbled output.

If you want to use an external flasher that accepts a single image, run `make merged-bin`. This writes `build/ddc_matter_display_controller_merged.bin`, which contains the bootloader, partition table, and app image merged for flashing at offset `0x0`.

---

## Web Installer

A GitHub Pages web flasher is now supported via `esp-web-tools`.

- Local staging: `make web-installer`
- Local output: `build/web-installer/`
- Auto deployment: `.github/workflows/pages.yml` builds the firmware on pushes to `main` and deploys the installer page to GitHub Pages

The published page can flash the latest ESP32 firmware directly from Chrome or Edge using Web Serial, without requiring users to install ESP-IDF locally.

---

## Build Status

The firmware now builds successfully into a flashable image for ESP32 classic. The current partition layout uses a custom `partitions.csv` with a `0x300000` factory app slot so the Matter image fits in 4 MB flash.

---

## Dependencies

| Dependency | Source |
|---|---|
| ESP-IDF v5.x | https://github.com/espressif/esp-idf |
| esp-matter release/v1.4.2 snapshot `2e4e0050c0bf6167f6bfc3351086c4e1126a6893` | https://github.com/espressif/esp-matter |
| connectedhomeip | pulled transitively by esp-matter |
| mdns ^1.8.2 | https://github.com/espressif/esp-idf (managed component) |
| ddccontrol-db | runtime fetch only — https://github.com/ddccontrol/ddccontrol-db |

No compile-time external dependencies beyond ESP-IDF and esp-matter.

---

## References

- MCCS/DDC-CI spec: [MCCS standard](https://www.ddcutil.com/mccs_background/)
- ddcutil VCP codes: https://www.ddcutil.com/command_getvcp/
- EDID byte layout: https://en.wikipedia.org/wiki/Extended_Display_Identification_Data
- ddccontrol packet implementation: [ddcutil src/base/ddc_packets.c](https://github.com/rockowitz/ddcutil)
- esp-matter example — Level Control: `examples/light/`
- esp-matter bridge examples: `examples/bridge_apps/`

---

## License

MIT
