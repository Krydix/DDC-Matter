# DDCMatter hardware

The V1 prototype CAD and manufacturing package is in
[ddcmatter-v1](ddcmatter-v1/README.md). Open `ddcmatter-v1.kicad_pro` in KiCad 10.

V1 uses a soldered ESP32-WROOM-32E-N16, USB-C power/programming, and an HDMI
control-only connection to an unused monitor input. It includes two 6 MiB flash
slots and a switchable HDMI +5 V supply for reconnection wake experiments.

Electrical and layout checks pass. Physical hardware, monitor wake compatibility,
USB behavior, RF performance, and assembly remain unvalidated. Firmware wake
support is included; an OTA updater and rollback integration are separate work.
