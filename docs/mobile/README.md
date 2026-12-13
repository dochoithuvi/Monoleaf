# Mobile Installer — Atelier Preview 1

Android Chrome 148+ (native USB Web Serial), HTTPS, USB-C data cable and OTG. No APK, no third-party runtime dependency. Desktop installer is unchanged. Only the exact Atelier Preview 1 full binary is accepted (SHA-256 pinned). Automatic download may be blocked by GitHub release CORS; manual download and selection of the one full BIN always remain available. Keep settings splits the verified image into app, fonts and OTA selector, checks ESP32-S31, 16 MB flash and matching partition-table MD5 before writing. Full mode requires explicit acknowledgement. Each write is verified and checked again before reset. Probe does not write flash, but enters ROM bootloader and resets. No Android/device hardware test yet; older Chrome/WebUSB polyfill intentionally not implemented in this first version.

Open https://dochoithuvi.github.io/Monoleaf/mobile/ when GitHub Pages serves docs from main.

## Preview 1.1 diagnostics
Unfiltered Serial chooser and a separate WebUSB device descriptor scan are read-only: no open/claim, no flash. Serial flashing still requires chip, size, partition and checksum guards; WebUSB flashing is not implemented. Chrome Android Web Serial availability does not guarantee USB serial device support.

## Preview 1.2 — direct CDC transport
WebUSB is the default on capable Android browsers. Narrowly supports 303a:1001, CDC control interface 0 and data interface 1 (bulk IN/OUT), not JTAG interface 2. Supports CDC line coding and DTR/RTS for esptool-js, plus manual BOOT/no-reset option. No new firmware or changes to release hashes. Mock tests exercise endpoint choice, signal requests, read/write and failure cleanup. Real Android/Metalio USB claim, reset, ROM sync and flashing remain unverified. Probe first; RAM stub/volatile register access may occur, but no flash writes.
