# Local build and flash

## Prerequisites

- macOS with OrbStack and Docker running. Start OrbStack with `orbctl start` if needed.
- Git, Python 3, and a C++ compiler for the host tests.
- `uvx` for `esptool` when flashing.
- A verified full-flash backup and a USB data cable.
- A clean vendor checkout at `$HOME/Documents/Projects/Metalio-E-INK4-Plus` (override with `MONOLEAF_VENDOR_FW`).

## Build locally

Run from the branch root:

```bash
./tools/build_local.sh
```

The script uses the same ESP-IDF image and board profile as CI. By default it builds the vendor checkout's current `main`; set `MONOLEAF_UPSTREAM_COMMIT` to a commit such as `72f5531fdd5e9a30fecb3559c438a1bcbcf5b03d` for a CI-pinned build. It runs the hyphenation and font-fallback host tests, builds the fonts and firmware, and merges the full image.

The default build workspace is `$HOME/Documents/Projects/monoleaf-local-build`. Set `MONOLEAF_BUILD_ROOT` to an absolute path to use another workspace. The vendor repository remains separate and must stay clean. Pull upstream changes with:

```bash
git -C "$HOME/Documents/Projects/Metalio-E-INK4-Plus" pull
```

By default, the next build uses the new vendor revision; a pinned `MONOLEAF_UPSTREAM_COMMIT` remains fixed. The first run may pull the Docker image and create a separate build copy under the workspace. Later runs reuse the image, build copy, Docker layers, and ccache; changing the vendor revision recreates that build copy.

Build products are written to the workspace's `out` directory (by default `$HOME/Documents/Projects/monoleaf-local-build/out`), including:

- `monoleaf-full-<commit>.bin`
- `Monoleaf-app.bin`
- `monoleaf-fonts-<commit>.bin`
- `flash_args` and `build.log`

Build timestamps can make app and full-image SHA-256 hashes differ between local and CI runs. Record the checksum of the artifact you actually flash.

The script does not replace the full GitHub preflight suite or hardware qualification.

## Flash a full image

1. Verify the backup and record its checksum. Do not continue without a working backup.
2. Recheck the serial port and confirm the reader is the expected ESP32-S31:

   ```bash
   ls /dev/cu.usbmodem*
   uvx --from esptool esptool --chip esp32s31 --port /dev/cu.usbmodemXXXX chip-id
   ```

   Replace `XXXX` with the actual serial port.

3. Write the full image at offset `0x0`:

   ```bash
   uvx --from esptool esptool --chip esp32s31 --port /dev/cu.usbmodemXXXX \
     write-flash 0x0 /path/to/monoleaf-full-<commit>.bin
   ```

   A full image overwrites the flash. Do not use this command for an app-only OTA update.
4. Wait for `Hash of data verified`, then boot the reader to its normal home screen. If it does not boot, power-cycle it and follow the device recovery procedure before trying another write.

## Copy RU/UK hyphenation files

1. On the reader, open **Home → Transfer → USB → Method one → Enable USB disk**. Wait until the computer can access the SD card.
2. Copy `ru.bin` and `uk.bin` to `metalio/e-ink/hyphenation/` on the card. Keep the corresponding license notices with them.
3. Eject the volume safely on the computer. On the reader, select **Disable USB disk** in the same menu and wait for it to finish.
4. Recheck the serial port before any future USB flashing.

Open **Text layout → Hyphenation**. RU and UA choices appear only when the existing loader accepts the corresponding files. Select a language and verify hyphenation on a test book.
