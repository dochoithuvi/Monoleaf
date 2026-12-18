# Flash size audit — 470-global

Baseline: v1.3.4, build 50211977842. ESP32-S31 has 16 MiB flash; each OTA app slot is 5 MiB.
- App: 4,826,144 bytes; 416,736 bytes headroom (7.95%) per slot.
- Font data: 5,201,941 bytes of 5,242,880; 40,939 bytes headroom.
- Full image: 16,621,589 bytes, includes padding and reserved OTA layout; not app usage.
- Resource slot: 400 KiB; the new build reports actual resource binary size.
- Upstream already uses size optimization and LTO. It still supplies audio, BLE, TLS, app store and other modules. Removing source files alone does not prove a smaller linked app.
- Candidate applies -Oz only to five cold UI translation units and avoids per-segment string copies in OPDS path normalization. No partition, asset, font, network, reader hot-path, or feature removals. Keep this branch separate from automatic release; compare measured binary size and validate hardware before merge.
- CI publishes flash-size.json, size-files.csv and a job summary. Do not treat OTA_1 as free storage.
