# monoleaf.

**A quieter way to read.**

An independent, reading-first firmware for the **Metalio E-Ink 4 Plus** — ESP32-S31, 4.7-inch 684 × 1216 E-Ink display — built on Cloud Zao's open-source firmware. Atelier brings a calm monochrome interface, thoughtful typography and lightweight artwork to a pocket-sized reader.

[**Web Installer**](https://dochoithuvi.github.io/Monoleaf/) · [**Mobile Installer**](https://dochoithuvi.github.io/Monoleaf/mobile/) · [**Firmware Releases**](https://github.com/dochoithuvi/Monoleaf/releases) · [**Support on Ko-fi ☕**](https://ko-fi.com/dochoithuvi)

> **[Monoleaf 1.4.0](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.4.0) · First stable release** · International Wi-Fi model (`470-global`). Back up your microSD card and settings before installing. See [Stability & validation](https://github.com/dochoithuvi/Monoleaf/blob/feat/atelier-1.0/docs/STABILITY.md) for release qualification and measured results.

> [!IMPORTANT]
> **Updating to [Monoleaf 1.6.4](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.6.4):** Devices running 1.5.4–1.5.9, 1.6.0, 1.6.2 or 1.6.3 with matching font and resource partitions can update through **Settings → Software update** over Wi-Fi. The 1.6.4 build retains the font and resource data of 1.5.4–1.6.3.
>
> If coming from 1.5.2 or another installation with incompatible data, install the latest compatible Full BIN through the [Web Installer](https://dochoithuvi.github.io/Monoleaf/) over USB. Back up books, progress and device settings first. A full flash can reset settings; use **Keep settings** only if the installer confirms compatibility. Never force an incompatible OTA or flash an OTA app BIN as a full image.
>
> See [Firmware Releases](https://github.com/dochoithuvi/Monoleaf/releases) for the release-specific instructions.

## Monoleaf on the device

<p align="center">
  <a href="docs/images/monoleaf-interface.webp"><img src="docs/images/monoleaf-interface.webp" alt="Nine Monoleaf screens showing Home, Settings, Quick Settings, typography, Sync, reading, audiobook playback, OPDS and the library" width="720"></a>
</p>

<p align="center"><em>Some screens show earlier builds. In 1.4.0, the default OPDS catalogs are Project Gutenberg and Unglue.it.</em></p>

## The Atelier experience

| Screen | Experience |
| --- | --- |
| Home | Real book cover, adaptive title, author, reading streak, progress and duration; Continue, Library and Settings shortcuts aligned with the device controls. |
| Reader | Readerly R typography, configurable spacing, margins and text weight, word-aware Latin-script wrapping, and adjustable reading information. |
| Library | Browse books and audiobooks with cover thumbnails. |
| One book | Optional Home and Library style: the time, one large cover with the pages still to read beside it, and nine covers to a Library page. Choose it in Settings. |
| Audiobooks | Play local MP3 files, drag to seek, skip back 15 seconds or ahead 30 seconds, and adjust playback speed from 0.75× to 2×. Set a sleep timer or resume the last chapter. |
| Sleep | Large calendar date, reading summary, current book and progress; no frozen clock. |
| Settings | Wi-Fi & USB, Display, Buttons, Sync, Import, System and Software update as separate categories. |
| Import | Transfer files over USB or Wi-Fi, scan the microSD card, or browse OPDS catalogs. |
| Sync | KOReader-compatible reading-position synchronization with confirmed upload status. |

- English-first interface, with Vietnamese text support.
- Manrope interface typography and Readerly R reading typography; custom reading fonts remain supported, and **Get fonts** in Aa → Font downloads 14 open-licence families to the memory card.
- Shared grayscale landscape artwork and cached book covers, designed to limit unnecessary rendering and memory use.
- Reading information can be customized; the newer default layout places battery, time and chapter at the top and a slim progress indicator and page count at the bottom. Existing custom preferences are respected.
- Reading-focused firmware: nonessential assistant and cloud features are hidden or disabled, while the upstream reading engine and core hardware support are retained.

## Install or update

### Web Installer (recommended)

1. Back up your books, reading progress and settings. Charge the device and use a reliable USB-C data cable.
2. Open the [Web Installer](https://dochoithuvi.github.io/Monoleaf/) on a computer with Chrome or Edge, or use the [verified installer](https://dochoithuvi.github.io/Monoleaf/mobile/) on a supported browser on Android/ iOS phones.
3. Select a published Atelier release from the live catalog, or download its matching Full BIN from [Releases](https://github.com/dochoithuvi/Monoleaf/releases) and follow the installer's file-selection instructions.
4. Use **Keep settings** only if the installer explicitly confirms compatibility. Otherwise use a complete installation after backing up. A complete image can overwrite device settings.
5. Connect the reader, review the selected firmware and installation mode, and follow the on-screen instructions. Do not disconnect during flashing.

Use only images intended for the Metalio E-Ink 4 Plus international model. Do not upload an OTA app BIN as a complete image. Browser USB/serial support varies by platform; a desktop browser is the fallback.

### Full flash backup and restore

The [Web Installer](https://dochoithuvi.github.io/Monoleaf/) and [Mobile Installer](https://dochoithuvi.github.io/Monoleaf/mobile/) include **Backup & restore**. Connect the reader and select “Back up full flash (.bin)”, then save the verified 16 MiB file (16,777,216 bytes) to a safe location. It includes firmware and internal flash data, not microSD files or eFuses. Backups may contain private credentials; never share them.

To restore, select the full backup from the same physical reader, confirm that all flash will be overwritten, and select “Restore full flash”. The installer validates the snapshot structure, checks the chip and flash size, and verifies the written data. Encrypted or secure-boot devices are unsupported. Keep the cable connected and screen awake; hardware qualification is pending.

### Smart OTA

The Atelier OTA client introduced in 1.0.5 checks GitHub Releases over Wi-Fi. Starting with the 1.0.13 stability candidate, checks are initiated explicitly from Software update; there is no boot-time update prompt or periodic OTA polling. It only offers an application update when the installed font and resource partitions match the package's compatibility hashes. The download is verified with SHA-256 before selecting the new boot partition.

- In 1.0.5–1.0.8, use **Settings → System → About → Check for updates**.
- In 1.0.9, the dedicated page is **Settings → System → Software update**; from 1.0.10 it is **Settings → Software update**, with current version, release notes, an explicit install confirmation and guidance when USB is required.
- If a release changes the font or resource partitions, use the Web Installer rather than forcing OTA.
- First-time installation and recovery require a compatible USB firmware image. See the Stability & validation notes for OTA recovery and qualification.

### Advanced: command-line recovery

Use Espressif's esptool only with the correct complete firmware image and device. A full flash can reset settings.

```bash
python -m pip install esptool
esptool --chip esp32s31 --port <PORT> write-flash 0x0 monoleaf-full-<release-tag>.bin
```

Replace the port and filename with your actual values. For returning to stock firmware, obtain the correct complete image from [Cloud Zao](https://github.com/CloudZao/Metalio-E-INK4-Plus) and follow its recovery instructions.

## monoleaf. Drop

Open **Settings → Import** or the transfer entry, choose the Wi-Fi transfer option, join the reader's hotspot, and open `http://192.168.4.1` in your browser. Follow the address displayed on the reader if it differs.

The embedded file manager uses the monoleaf. identity from 1.0.8, with a neutral palette, warm accent, dark mode and existing file operations. Auto-sort directs supported files into the appropriate folders. No Internet connection is needed to load the local interface.

| Content | SD-card folder |
| --- | --- |
| Books | `metalio/e-ink/books/` |
| Wallpapers | `metalio/e-ink/wallpaper/` |
| Device fonts | `metalio/e-ink/fonts/` |
| Fonts to convert | `metalio/e-ink/fonts_ttf/` |

SD scanning also imports supported EPUB and TTF/OTF files from eligible folders. Keep a backup: import can move files into the canonical library paths.

## Reading progress sync

Go to **Settings → Sync** and configure a KOReader progress-sync account. Create the account in KOReader first if necessary. The default service is `https://sync.koreader.rocks`; a compatible self-hosted server is also supported.

Opening a book moves to the position another device saved, with a short note, unless you have already turned pages. While a book is open, a changed position is uploaded in the background: whenever Wi-Fi is already connected, and otherwise Wi-Fi is turned on for it at most once every 15 minutes of reading. Leaving a book uploads its position too. Cross-device positions may be approximate due to different pagination. This synchronizes reading progress, not book files or all device settings.

## Release history

From **1.1.0**, Monoleaf uses one version number everywhere: on the device, on GitHub Releases and in the Web Installer. Bug fixes raise the last number (1.1.1); larger features raise the middle one (1.2.0). Earlier Atelier test builds carried two numbers: public 1.0.2–1.0.16 were tagged `v1.0.21-atelier-test`–`v1.0.35-atelier-test`, and the older table rows below use the numbering of that time.

| Version | Highlights |
| --- | --- |
| [**1.6.4**](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.6.4) | One book, a new Home and Library style: the time, one large cover, page edges for what is left to read and the front button actions; nine covers of equal height to a Library page. Get fonts downloads 14 open-licence font families to the memory card over Wi-Fi. A synced position right after opening a book no longer waits for the chapter being left, EPUB titles and covers are read by opening a book once, and text typed in search, OPDS and Sync uses the fast black/white refresh. |
| [**1.6.3**](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.6.3) | KOReader Sync: going back in a book is kept, even when the server still answers the earlier, further position. Sync no longer fills the shared network queue on a poor connection, and positions that could not be sent are uploaded when Wi-Fi is next on (until the reader is switched off). Quick settings are laid out again after a rotation and have a Settings entry on every screen. |
| [**1.6.2**](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.6.2) | A microSD card inserted or found after start-up is mounted without a restart, and Library says why a card cannot be used; cards must be FAT32 (64 GB and larger are usually sold as exFAT, which is not supported). Crisp text uses the short black/white refresh, chosen in one setting: Crisp, Strong, Medium or Light. Home shows a saved cover before opening the book. Fixes for the cover after power-on, OPDS and KOReader Sync. |
| [**1.6.0**](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.6.0) | Smoother page turns: the next display phase is prepared while the panel shows the current one, so phases follow at a steady 12 ms and a page turn takes about 30 ms less (about 617 instead of 647 ms on the panel). Panel timing, voltages and waveforms unchanged. |
| [**1.5.9**](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.5.9) | Sync saves the reading position while reading, so standby and the automatic power-off no longer lose it: free when Wi-Fi is already on, otherwise Wi-Fi is woken at most every 15 minutes. A short note after an automatic jump to another device's position. |
| [**1.5.8**](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.5.8) | Faster book open, covers not decoded again, quieter charger and logs, Wi-Fi stops scanning endlessly, Monoleaf Drop keeps the reader awake. |
| [**1.5.7**](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.5.7) | Book cover shows on Home and the standby screen right after power-on (it loads beside start-up work, with the saved cover as fallback); each cover load is noted in the runtime log on the card. |
| [**1.5.6**](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.5.6) | On-screen keyboard: no cleaning flash while typing (it waits until typing pauses), quicker black/white key response, and taps between keys reach the nearer key. |
| [**1.5.5**](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.5.5) | Less ghosting on Balanced and Fast page turns (stronger white drive, 34 instead of 30 phases, still faster than Clear); book titles use the selected system UI font. |
| [**1.4.0**](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.4.0) | First stable release. Faster seeking in long audiobooks, improved recovery after interrupted reads, and removal of the default ManyBooks catalog. |
| 1.3.0 | Built on Cloud Zao v2.0.93: battery % from the fuel-gauge chip, faster grey drawing and deeper greys, no lost wake key press, Wi-Fi/transfer/sleep fixes; unused stock apps removed (app ~350 KB smaller). |
| 1.2.0 | OPDS catalogs in Library › Import: saved servers (optional sign-in, plain HTTP on the LAN), browse, search, download into the Library; same file name replaces the old copy. |
| 1.1.0 | One version number. AI key hold toggles the frontlight, KoSync filename matching, Info bar shortcut in Customize, Quick Control touch lock. |
| 1.0.19 | Library progress polling sleeps when visible rows are resolved; subtitle updates only when its counts change. |
| 1.0.18 | Adaptive large Home title, visible-value-only Home progress refresh, skip unused glyph ink measurements. No font or waveform changes. |
| 1.0.17 | Default full refresh every 10 turns, retain partial-update safety, two-line compact Home title, skip unnecessary glyph spacing observations. |
| 1.0.16 | Drop transfer candidate: larger bounded WebSocket frames, browser backpressure and per-file receive/write timing. |
| 1.0.15 | Compact Home book-title layout; bold reading-streak count with clear wording at the history limit. |
| 1.0.14 | Reading refinement: exact white-background glyph blending, simplified Home snapshot access, understated local reading streak. |
| 1.0.13 | Stability candidate: bounded OTA metadata, download deadlines, Wi-Fi scan error handling, bounded reader cache, manual update checks and stricter CI release validation. |
| 1.0.12 | Wi-Fi reconnect without intentional reboot, explicit update checks over saved Wi-Fi, stronger landscape contrast. |
| 1.0.11 | Compact paragraph presets (12 px standard), clipped horizontal glyph blit and bounded near-page prefetch. |
| 1.0.10 | Top-level Software update, native Sleep-style power-off screen, font family cards with style selection on the current font directory page, and revised page prefetch priority. |
| 1.0.9 | Softer landscape gradients, a dedicated Software update screen, release notes and USB-install guidance. See Releases for publication status. |
| 1.0.8 | Balanced sleep date, revised reader information layout, progress line and monoleaf. Drop branding. |
| 1.0.7 | Fixed Sync page stacking; Wi-Fi & USB moved to the top of Settings. |
| 1.0.6 | Unified lowercase monoleaf. wordmark. |
| 1.0.5 | Smart OTA compatibility checks, streaming SHA-256 and automatic release publishing. |

For the latest **published** version and downloadable assets, check [GitHub Releases](https://github.com/dochoithuvi/Monoleaf/releases). The development branch can contain newer changes.

## Development

The active Atelier firmware is on [`feat/atelier-1.0`](https://github.com/dochoithuvi/Monoleaf/tree/feat/atelier-1.0). The default branch also hosts the installer; its firmware source may differ from Atelier.

This repository contains an overlay rather than a complete copy of upstream firmware. The Atelier GitHub Actions workflow:

1. Checks out Cloud Zao firmware at commit `72f5531fdd5e9a30fecb3559c438a1bcbcf5b03d` (v2.0.93).
2. Applies `overlay/` and generates the Atelier font pack.
3. Builds the `470-global` profile using ESP-IDF 6.1 for ESP32-S31.
4. Creates and validates the complete image and app image.
5. On the active Atelier branch, publishes a versioned release with the Full BIN, compatibility-specific OTA BIN and `SHA256SUMS`, only after successful build and upload.

The numeric firmware version comes from `VERSION`. Use a new version for new published firmware; existing releases are not silently replaced. Version-specific release notes belong in `docs/releases/<version>.md`. The installer retrieves published release information rather than requiring a manual firmware version update.

| Area | Source location (within the Atelier overlay) |
| --- | --- |
| Home, artwork and typography | `main/ui/home/` |
| Reader and pagination | `main/ui/apps/book/`, `main/business/reader/` |
| Settings and Sync | `main/ui/apps/settings/` |
| Sleep | `main/ui/apps/standby/` |
| Local file manager | `main/ui/apps/cloud/ap/fileman.html` |
| Update checks and OTA | `main/sysmgmt/update/`, `main/infra/ota/` |

See the [Atelier design and validation notes](https://github.com/dochoithuvi/Monoleaf/blob/feat/atelier-1.0/docs/ATELIER-1.0.md) for implementation history and outstanding design gaps.

## Stability First

Reading clarity, responsive page turns and predictable battery life take priority over new features. See the [release qualification and test results](https://github.com/dochoithuvi/Monoleaf/blob/feat/atelier-1.0/docs/STABILITY.md) for the test procedures and measurement protocol.

Share feedback with the firmware version, reproduction steps, and photos or logs in [GitHub Issues](https://github.com/dochoithuvi/Monoleaf/issues) or [Facebook](https://www.facebook.com/thanhcopp/).

## Support monoleaf.

monoleaf. is free and built in spare time: designing, testing on real devices, and keeping releases safe to install. If it makes your reader nicer to use, you can buy the project a coffee on Ko-fi. Every contribution helps pay for test hardware and keeps updates coming.

[![Support monoleaf. on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20monoleaf.-FF5E5B?logo=ko-fi&logoColor=white&style=for-the-badge)](https://ko-fi.com/dochoithuvi)

Not able to donate? Starring the repository, reporting bugs with photos, and sharing monoleaf. with other Metalio owners help just as much.

## Contributors

Thank you to everyone who helps improve monoleaf.

| Contributor | Contribution |
| --- | --- |
| [<img src="https://avatars.githubusercontent.com/u/279895208?v=4" width="40" height="40" alt="mrbean18779">](https://github.com/mrbean18779) [@mrbean18779](https://github.com/mrbean18779) | Early Monoleaf work: the simplified Home and Settings, the KOReader progress-sync client, firmware updates from GitHub Releases and the first release workflow. Included since [Monoleaf 0.2.0](https://github.com/dochoithuvi/Monoleaf/releases/tag/v0.2.0). |
| [<img src="https://avatars.githubusercontent.com/u/1392107?v=4" width="40" height="40" alt="nabobalis">](https://github.com/nabobalis) [@nabobalis](https://github.com/nabobalis) | Submitted [PR #4](https://github.com/dochoithuvi/Monoleaf/pull/4): area-averaged image scaling, 16-level grayscale dithering, host-side render tests and an EPUB render-test generator. Integrated in [Monoleaf 1.5.4](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.5.4). |
| [<img src="https://avatars.githubusercontent.com/u/3692969?v=4" width="40" height="40" alt="sobakaio">](https://github.com/sobakaio) [@sobakaio](https://github.com/sobakaio) | Submitted [PR #5](https://github.com/dochoithuvi/Monoleaf/pull/5): book titles use the selected system UI font at their existing sizes, with the built-in font kept as fallback. Integrated in [Monoleaf 1.5.5](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.5.5).<br>Submitted [PR #11](https://github.com/dochoithuvi/Monoleaf/pull/11): the image scaling and dithering tests now also build with Clang, so they can run on a Mac. Integrated in [Monoleaf 1.5.8](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.5.8).<br>Submitted [PR #13](https://github.com/dochoithuvi/Monoleaf/pull/13): quick settings are laid out again after a rotation and have a Settings entry on every screen. Integrated in [Monoleaf 1.6.3](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.6.3).<br>Submitted [PR #9](https://github.com/dochoithuvi/Monoleaf/pull/9): background loading of the reading font, EPUB titles and covers read in one pass, OPDS work off the interface task, retried Home thumbnails, and Russian and Ukrainian hyphenation from the memory card. Integrated in [Monoleaf 1.6.4](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.6.4). |

## Credits and license

monoleaf. is an independent modification of [Cloud Zao's Metalio E-Ink4-Plus firmware](https://github.com/CloudZao/Metalio-E-INK4-Plus), released under the MIT license. See [NOTICE.md](https://github.com/dochoithuvi/Monoleaf/blob/feat/atelier-1.0/NOTICE.md). Monoleaf's own contributions are GPL-3.0; see [LICENSE](https://github.com/dochoithuvi/Monoleaf/blob/feat/atelier-1.0/LICENSE).

Fonts: [Manrope (OFL 1.1)](https://github.com/dochoithuvi/Monoleaf/blob/feat/atelier-1.0/fonts/atelier/Manrope-OFL.txt), [Readerly (OFL 1.1)](https://github.com/dochoithuvi/Monoleaf/blob/feat/atelier-1.0/fonts/atelier/Readerly-OFL.txt), and [Be Vietnam Pro (OFL 1.1)](https://github.com/dochoithuvi/Monoleaf/blob/feat/atelier-1.0/fonts/BeVietnamPro-OFL.txt). The families offered by Get fonts are in [fonts/library](https://github.com/dochoithuvi/Monoleaf/tree/main/fonts/library), each with its OFL licence. The original firmware and font assets retain their respective licenses.
