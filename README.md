# Monoleaf

A minimal reading firmware for the **Metalio E-Ink 4 Plus** (ESP32-S31, 4.7" 684 × 1216 E-Ink),
built on top of Cloud Zao's official firmware.

> **Status:** builds cleanly, **not yet tested on real hardware**. Back up your microSD card before flashing.

## What it looks like

One home screen, black and white, no scrolling.

| Icon | What it does |
| --- | --- |
| Book (selected) | Home = Library: up to 4 recently read books with progress; **All books** opens the full shelf |
| Aa | Continue the last book |
| Cloud | Transfer books (Wi-Fi, USB, cloud push) |
| Gear | Settings |
| Moon | Standby |

- **Standby screen:** MONOLEAF, the date in large type, a short line, and a *Currently reading* card with progress.
  There is no clock: the E-Ink panel freezes in standby, so a clock would be wrong a minute later.
- **Bottom keys on the home screen:** next page = continue reading, previous page = open the shelf.
- **Language:** English throughout (Chinese if the device is set to Chinese).

### Removed

Baiwen AI assistant, Daily checklist, Wallpaper, 4G calls, App Store and WorkBuddy. Every way into them from the UI is
blocked: they are not on the home screen, holding BOOT no longer opens the AI, and a key bound to *Open AI* does
nothing. Their code is still compiled so the core firmware stays intact, and background services (checklist sync,
cloud activation) still run as in the stock firmware.

## Install

### Easiest: the web installer

Use **Chrome or Edge** on a computer (Safari and Firefox cannot talk to USB devices).

1. Download the firmware (step 1 below) and unzip it.
2. Open the installer, either online at **https://dochoithuvi.github.io/Monoleaf/** (when GitHub Pages is on)
   or locally: download this repository (*Code → Download ZIP*), unzip it and open `docs/index.html` in Chrome.
   The page is a single file and works offline.
3. Drop the `.bin` files from the `out` folder onto the page. It recognises each file and its address.
4. Pick **Keep my settings** (recommended) or **Complete image**.
5. Plug the Metalio in with a USB-C data cable, click **Connect & install** and choose the device in the list.
   Wait for *Done*; the device restarts into Monoleaf.

The installer refuses to write anything unless the connected chip is an ESP32-S31, and it verifies every write.
It uses [esptool-js](https://github.com/espressif/esptool-js) 0.7.1 (Apache-2.0), bundled in `docs/vendor/`.
To rebuild the page after editing `docs/src/installer.html`: `python3 tools/build_installer.py`.

### Command line (esptool)

#### 1. Download

1. Open the [**Actions**](https://github.com/dochoithuvi/Monoleaf/actions) tab and pick the latest successful
   **Monoleaf** run (you need to be signed in to GitHub).
2. Under **Artifacts**, download `monoleaf` and unzip it. You need:
   - `Metalio-E-Ink4-Plus.bin` and `ota_data_initial.bin` (app only), **or**
   - `monoleaf-full-<version>.bin` (complete image).

#### 2. Install esptool

On a computer with Python 3:

```bash
pip install esptool
```

#### 3. Connect the device

Plug the Metalio into the computer with a USB-C data cable and find its port:

- **Windows:** Device Manager → *Ports (COM & LPT)*, e.g. `COM5`
- **macOS:** `ls /dev/cu.usbmodem*`
- **Linux:** `ls /dev/ttyACM*`

If the virtual USB disk is turned on (*Transfer → USB transfer*), turn it off first.

#### 4. Flash

**Option A — keep your settings (recommended).** Wi-Fi, language and other saved settings stay:

```bash
esptool --chip esp32s31 --port <PORT> write-flash 0xd000 ota_data_initial.bin 0x80000 Metalio-E-Ink4-Plus.bin
```

**Option B — complete image.** Also rewrites the bootloader, partition table, resources and fonts.
Saved settings may be erased; your microSD card (books, reading progress, fonts) is not touched:

```bash
esptool --chip esp32s31 --port <PORT> write-flash 0x0 monoleaf-full-<version>.bin
```

When esptool finishes, the device restarts into Monoleaf. If it does not, press the power key or unplug and
replug it.

### Go back to the stock firmware

Download `metalio-e-ink4-plus.bin` from [CloudZao/Metalio-E-INK4-Plus](https://github.com/CloudZao/Metalio-E-INK4-Plus)
and flash it the same way as Option B, at address `0x0`.

## How it is built

This repository does **not** contain the full source. It holds only the files that Monoleaf changes or adds,
in `overlay/`. On every push to `main`, GitHub Actions:

1. downloads Cloud Zao's firmware at commit `6ef40d7` (v2.0.90),
2. copies `overlay/` on top of it,
3. builds the `470-global` profile with ESP-IDF 6.1.0 for the ESP32-S31,
4. merges the images and uploads them as the `monoleaf` artifact.

### Changed files

| File | Change |
| --- | --- |
| `main/ui/home/home_minimal.h/.cc` | New: the minimal home screen |
| `main/ui/home/home_screen.cc` | Builds the minimal home instead of the app grid |
| `main/ui/application_ui.cc` | Only Reader, Transfer and Settings can open |
| `main/ui/apps/assistant/assistant_screen.cc` | `RequestOpen()` does nothing |
| `main/ui/apps/book/book_screen.h/.cc` | Adds `BookScreen::CreateForPath()` to open a book from home |
| `main/ui/apps/book/book_vk.cc` | Holding BOOT while reading no longer opens the AI |
| `main/ui/apps/standby/standby_classic.cc` | Minimal standby screen |

Build flags:

- `-DMETALIO_MINIMAL_UI=0` turns Monoleaf off (stock UI).
- `-DMETALIO_MINIMAL_UI_VIETNAMESE=1` shows the home and standby screens in Vietnamese.

## License

Monoleaf's own files (`overlay/` and the workflow) are GPL-3.0, see `LICENSE`.
The stock firmware is by Cloud Zao under the MIT license, see `NOTICE.md`.
