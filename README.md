# Monoleaf

A minimal reading firmware for the **Metalio E-Ink 4 Plus** (ESP32-S31, 4.7" 684 × 1216 E-Ink),
built on top of Cloud Zao's official firmware.

> **Status:** builds cleanly, **not yet tested on real hardware**. Back up your microSD card before flashing.

## What it looks like

Black and white, Vietnamese, set in **Be Vietnam Pro**, no scrolling. A black pill-shaped tab bar at the bottom of
the home and library screens has four buttons:

| Button | What it does |
| --- | --- |
| House | **Trang chủ** (home): today's date; a *Đang đọc* card with the cover, title, time read, progress and a big **Tiếp tục đọc** button; a *Thống kê đọc* card with reading time today, this week, in total and books finished |
| Book | **Thư viện** (library): every book on the card as a numbered list, six per page, recently read first; the latest book has a **Tiếp tục** button; page keys or ‹ › turn pages |
| Download | **Nhập sách**: transfer books over Wi-Fi |
| Gear | **Cài đặt**: settings |

- **Standby screen:** MONOLEAF, the weekday, the day in very large type, the month, today's reading time and a
  rounded *Đang đọc* card. There is no clock: the E-Ink panel freezes in standby, so a clock would be wrong a minute
  later. Press the power key to go to standby.
- **Keyboard:** the key you press turns black for about a quarter of a second, so you can see each press on E-Ink.
- **Bottom keys on the home screen:** next page = continue reading, previous page = open the shelf.
- **Language:** the Monoleaf screens (home, library, standby, KOReader sync) are in Vietnamese. Stock screens
  inside Settings, Transfer and the reader menus are still in English for now.
- **Fonts:** Be Vietnam Pro (SIL Open Font License) is built into the font partition at every interface size, and
  the reading fonts `bevietnampro_36/40/44_2.ef` and `BeVietnamPro-Regular/Bold.ttf` are copied to the card on first
  start; 40 px Be Vietnam Pro becomes the default reading font.
- **Books anywhere on the card:** every time you return to the home screen (and right after the card is remounted,
  e.g. after copying over USB), Monoleaf looks for `.epub` files in every folder of the microSD card and moves them
  into the library folder `metalio/e-ink/books/`, keeping their names (`Name (2).epub` if a name is taken).
  System folders and everything under `metalio/` are skipped. A short message tells you how many were added.
- **Real covers:** the recent books on the home screen show their cover (loaded in the background and cached).
- **Proper word wrapping:** Latin-script text (English, Vietnamese, French…) wraps only between words, and justified
  lines are stretched at the spaces instead of between letters. Only a word longer than a whole line is hyphenated.
  Chinese text keeps character-by-character layout.
- **Fonts anywhere on the card:** `.ttf` / `.otf` files found on the card are moved into
  `metalio/e-ink/fonts_ttf`, where the reading settings list them.
- **Sharp text:** text is drawn in crisp 1-bit black and white by default. If you prefer smoother (grey,
  anti-aliased) reading text, turn on anti-aliasing in the reading settings.
- **Updates from GitHub:** when Wi-Fi is on at start-up, Monoleaf checks this repository's
  [Releases](https://github.com/dochoithuvi/Monoleaf/releases) and offers to install a newer version
  (Settings → About → *Check for updates*). If Wi-Fi comes up later, it checks again every two minutes until one
  check succeeds. It never contacts Cloud Zao's update server.
- **KOReader Sync:** Settings → *KOReader Sync* takes the server, username and password of a KOReader progress-sync
  account (typed on the on-screen keyboard; only an MD5 hash of the password is stored, as KOReader does). Your
  position is uploaded when you close a book; when you open a book that another device has read further, Monoleaf
  asks whether to jump there. Positions are matched by percentage (EPUBs also send the chapter to KOReader), so
  between Monoleaf devices it is exact, while KOReader may land a few lines or at the start of the chapter.
  Create the account in KOReader first: *Tools → Progress sync → Register*. The default server is
  `https://sync.koreader.rocks`; a self-hosted koreader-sync-server works too.

### Removed

- **Apps:** Baiwen AI assistant, Daily checklist, Wallpaper, 4G calls, App Store and WorkBuddy. Every way into them is
  blocked: they are not on the home screen, holding BOOT no longer opens the AI, and a key bound to *Open AI* does nothing.
- **Background services:** AI activation polling and voice preparation, the AI chat and image stores, weather,
  checklist sync and cloud reading sync no longer start. Less network traffic, longer battery life.
- **Cloud Zao online update:** replaced by Monoleaf's own GitHub Releases check (see above), so the stock firmware is
  never offered over Monoleaf. You can also update with the web installer, esptool, or by copying
  `Metalio-E-Ink4-Plus.bin` to the root of the microSD card (the stock SD-card update still works).
- **Transfer:** the *Cloud* tab (needs a Cloud Zao account) is gone; Transfer opens straight on the Wi-Fi hotspot.
- **Settings:** *Theme* (stock home grid styles), *Chat* (AI) and *Test* (factory tests) are hidden.

The removed apps' code is still compiled so the core firmware stays intact.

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

1. Open [**Releases**](https://github.com/dochoithuvi/Monoleaf/releases) and download the files of the latest
   release. (Development builds are also on the [**Actions**](https://github.com/dochoithuvi/Monoleaf/actions) tab,
   under *Artifacts*, when you are signed in to GitHub.)
2. You need:
   - `monoleaf-full-<version>.bin` (complete image), **or**
   - `Monoleaf-app.bin`, `monoleaf-fonts-<version>.bin` and `ota_data_initial.bin` (keeps your settings).

> **Coming from v0.3 or older:** v0.4 needs the new font pack in the device's `font_data` partition, which an
> over-the-air update cannot write. Install v0.4 once with the web installer or esptool (either option below).
> Later versions update over the air again. (Releases up to v0.3 named the app `Metalio-E-Ink4-Plus.bin`; from v0.4
> it is `Monoleaf-app.bin`, so older devices are not offered an update they could not use.)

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
esptool --chip esp32s31 --port <PORT> write-flash 0xd000 ota_data_initial.bin 0x80000 Monoleaf-app.bin 0xae4000 monoleaf-fonts-<version>.bin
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
| `main/ui/home/home_minimal.h/.cc` | New: the home screen (option C cards) |
| `main/ui/home/monoleaf_ui.h/.cc` | New: cards, pill buttons, progress bars, the pill tab bar |
| `main/ui/home/monoleaf_library.h/.cc` | New: the library list |
| `main/ui/home/monoleaf_fonts.h/.cc` | New: Be Vietnam Pro text styles; copies the bundled reading fonts to the card |
| `main/ui/common/drawing/font/fontpack_lvgl.cc` | More font slots, bold sizes, Vietnamese diacritics inside the line height |
| `main/ui/common/widgets/screen_keyboard.cc` | Pressed keys light up |
| `main/assets/fonts/font.fontpack` | font_data image built by `tools/build_font_data.py` (Be Vietnam Pro + MiSans CJK + reading fonts) |
| `main/ui/home/home_screen.cc` | Builds the minimal home instead of the app grid |
| `main/ui/application_ui.cc` | Only Reader, Transfer and Settings can open |
| `main/ui/apps/assistant/assistant_screen.cc` | `RequestOpen()` does nothing |
| `main/ui/apps/book/book_screen.h/.cc` | Adds `BookScreen::CreateForPath()` to open a book from home |
| `main/ui/apps/book/book_vk.cc` | Holding BOOT while reading no longer opens the AI |
| `main/ui/apps/standby/standby_classic.cc` | Minimal standby screen |
| `main/business/reader/monoleaf_epub_import.h/.cc` | New: finds `.epub` and `.ttf`/`.otf` files anywhere on the card and moves them where the device looks for them |
| `main/sysmgmt/application.cc` | No AI, weather, checklist, cloud sync or Cloud Zao update check at boot; retries the GitHub check when Wi-Fi comes up |
| `main/ui/apps/settings/settings_about_tab.cc` | *Check for updates* row |
| `main/business/reader/vertical_text.h`, `text_spacing.h`, `book_session.cc`, `html_content.cc` | Word wrapping and justification for Latin-script text (UTF-8 aware) |
| `main/ui/apps/settings/settings_screen.cc` | Hides Theme, Chat and Test; adds KOReader Sync |
| `main/ui/apps/settings/settings_kosync_tab.h/.cc` | New: the KOReader Sync settings page |
| `main/business/reader/monoleaf_kosync.h/.cc` | New: KOReader sync client (book ID, upload, download) |
| `main/ui/apps/book/reader/monoleaf_kosync_reader.h/.cc` | New: upload on close, "jump there?" on open |
| `main/ui/apps/book/reader/book_open_worker.cc`, `main/ui/apps/book/book_nav.cc` | Call the sync hooks |
| `main/ui/apps/cloud/cloud_screen.cc` | Transfer without the Cloud tab, opens on the Wi-Fi hotspot |
| `main/boards/metalio-e-ink4-plus/config.h` | Reading text 1-bit by default; Be Vietnam Pro as the default reading font |
| `main/sysmgmt/update/firmware_update.cc` | Update check against GitHub Releases; no error pop-up at start-up |
| `main/infra/ota/firmware_image.cc` | Follows the download redirect used by GitHub Releases |

Build flags:

- `-DMETALIO_MINIMAL_UI=0` turns Monoleaf off (stock UI).
- `-DMETALIO_MINIMAL_UI_VIETNAMESE=0` switches the remaining translated messages back to English.

## Versions and releases

- The version is in the `VERSION` file (numbers only, e.g. `0.2.0`) and becomes the firmware version shown in
  Settings → About.
- To publish: create a release on GitHub with a tag like `v0.2.0` (numbers only after the `v`). GitHub Actions builds
  it with that version and attaches `monoleaf-full-v0.4.0.bin`, `Monoleaf-app.bin`, `monoleaf-fonts-v0.4.0.bin` and
  `ota_data_initial.bin`.
  Devices then see it as an update. Draft releases are ignored; pre-releases are offered too.

## License

Monoleaf's own files (`overlay/` and the workflow) are GPL-3.0, see `LICENSE`.
The stock firmware is by Cloud Zao under the MIT license, see `NOTICE.md`.
Be Vietnam Pro is © The Be Vietnam Pro Project Authors, under the SIL Open Font License 1.1 (`fonts/BeVietnamPro-OFL.txt`).
