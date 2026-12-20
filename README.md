# monoleaf.

**A quieter way to read.**

An independent, reading-first firmware for the **Metalio E-Ink 4 Plus** — ESP32-S31, 4.7-inch 684 × 1216 E-Ink display — built on Cloud Zao's open-source firmware. Atelier brings a calm monochrome interface, thoughtful typography and lightweight artwork to a pocket-sized reader.

[**Web Installer**](https://dochoithuvi.github.io/Monoleaf/) · [**Mobile Installer**](https://dochoithuvi.github.io/Monoleaf/mobile/) · [**Firmware Releases**](https://github.com/dochoithuvi/Monoleaf/releases) · [**Development source**](https://github.com/dochoithuvi/Monoleaf/tree/feat/atelier-1.0)

> **Monoleaf 1.4.0 · First stable release** · International Wi-Fi model (`470-global`). Back up your microSD card and settings before installing. See [Stability & validation](https://github.com/dochoithuvi/Monoleaf/blob/feat/atelier-1.0/docs/STABILITY.md) for release qualification and measured results.

> [!IMPORTANT]
> **Upgrading to [Monoleaf 1.5.3](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.5.3) from 1.5.2: USB installation required once.** This release changes the font partition to add multilingual UI glyphs. The Wi-Fi OTA app alone cannot update that partition; older installations with incompatible font or resource data also require USB.
>
> Connect your Metalio E-Ink 4 Plus (`470-global`) to a computer with a USB-C data cable. Use the [Web Installer](https://dochoithuvi.github.io/Monoleaf/) and select 1.5.3, or download [`monoleaf-full-v1.5.3.bin`](https://github.com/dochoithuvi/Monoleaf/releases/download/v1.5.3/monoleaf-full-v1.5.3.bin) for the installer's local-file option. Back up your books, reading progress and device settings first. A full flash can reset settings; choose **Keep settings** only if the installer explicitly confirms compatibility. Do not force OTA or flash the OTA BIN as a full image.
>
> **Future updates:** Once compatible font and resource partitions are installed, use **Settings → Software update** over Wi-Fi for app-only releases. USB is only required again when a later release changes the installed data partitions or needs recovery.

## On the device

<p align="center">
  <img src="docs/images/home-quick-settings.webp" alt="Metalio E-Ink 4 Plus running monoleaf. Atelier with Home, reading streak and Quick Settings visible" width="260">
</p>

<p align="center"><em>Owner photograph · Home and Quick Settings on an earlier Atelier build.</em></p>

## The Atelier experience

| Screen | Experience |
| --- | --- |
| Home | Real book cover, adaptive title, author, reading streak, progress and duration; Continue, Library and Settings shortcuts aligned with the device controls. |
| Reader | Readerly R typography, configurable spacing, margins and text weight, word-aware Latin-script wrapping, and adjustable reading information. |
| Library | Recent books, author groups (including Unknown authors), and personal Collections indexed from SD folders; first EPUB cover for each author and collection, plus covers and reading progress within groups. |
| Sleep | Large calendar date, reading summary, current book and progress; no frozen clock. |
| Settings | Wi-Fi & USB, Display, Buttons, Sync, Import, System and Software update as separate categories (1.0.10). |
| Import | USB transfer, local Wi-Fi file management and SD-card scanning. |
| Sync | KOReader-compatible reading-position synchronization with confirmed upload status. |

- English-first interface, with Vietnamese text support.
- Manrope interface typography and Readerly R reading typography; custom reading fonts remain supported.
- Thai and Japanese text appear automatically in any reading font: Thai comes from a built-in Noto Serif Thai, and Japanese from any Japanese font copied to `metalio/e-ink/fonts_ttf/` on the card (1.5.2).
- Shared grayscale landscape artwork and cached book covers, designed to limit unnecessary rendering and memory use.
- Reading information can be customized; the newer default layout places battery, time and chapter at the top and a slim progress indicator and page count at the bottom. Existing custom preferences are respected.
- Reading-focused firmware: nonessential assistant and cloud features are hidden or disabled, while the upstream reading engine and core hardware support are retained.

## Install or update

### Web Installer (recommended)

1. Back up your books, reading progress and settings. Charge the device and use a reliable USB-C data cable.
2. Open the [Web Installer](https://dochoithuvi.github.io/Monoleaf/) on a computer with Chrome or Edge, or use the [verified installer](https://dochoithuvi.github.io/Monoleaf/mobile/) on a supported browser/device.
3. Select a published Atelier release from the live catalog, or download its matching Full BIN from [Releases](https://github.com/dochoithuvi/Monoleaf/releases) and follow the installer's file-selection instructions.
4. Use **Keep settings** only if the installer explicitly confirms compatibility. Otherwise use a complete installation after backing up. A complete image can overwrite device settings.
5. Connect the reader, review the selected firmware and installation mode, and follow the on-screen instructions. Do not disconnect during flashing.

Use only images intended for the Metalio E-Ink 4 Plus international model. Do not upload an OTA app BIN as a complete image. Browser USB/serial support varies by platform; a desktop browser is the fallback.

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

SD scanning also imports supported EPUB and TTF/OTF files from eligible folders. Keep a backup: import moves files into the canonical library paths while preserving source folder hierarchy for EPUBs (from public 1.0.3). Create folders under `metalio/e-ink/books/` over USB or Drop to organize personal collections; root books are Uncollected.

## Reading progress sync

Go to **Settings → Sync** and configure a KOReader progress-sync account. Create the account in KOReader first if necessary. The default service is `https://sync.koreader.rocks`; a compatible self-hosted server is also supported.

From 1.5.3, enabled sync automatically pulls a remote position when opening a book without a Jump/Stay dialog and uploads changed progress when closing. If you have already navigated while the network request was pending, your local action wins. Cross-device positions may be approximate due to different pagination. This synchronizes reading progress, not book files or all device settings.

## Release history

| Version | Highlights |
| --- | --- |
| 1.0.4 (build 1.0.23) | Author and collection groups display the first EPUB cover in title order; visible thumbnails use the existing cache. |
| 1.0.3 (build 1.0.22) | Author groups, Unknown authors, personal folder collections and folder-preserving SD import. |
| 1.0.2 (build 1.0.21, new numbering) | Straight, aligned reader underlines with safe offset bounds; a single compact landscape in the Settings firmware banner. |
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
5. On the active Atelier branch, publishes 1.4.0 as stable and other builds as prereleases with the Full BIN, compatibility-specific OTA BIN and `SHA256SUMS`, only after successful build and upload.

Since 1.1.0, the device and VERSION use the same version. Release tags use vX.Y.Z after the 1.1.0 bridge. New release notes belong in `docs/releases/<version>.md`.

| Area | Source location (within the Atelier overlay) |
| --- | --- |
| Home, artwork and typography | `main/ui/home/` |
| Reader and pagination | `main/ui/apps/book/`, `main/business/reader/` |
| Settings and Sync | `main/ui/apps/settings/` |
| Sleep | `main/ui/apps/standby/` |
| Image decoding, scaling and dithering | `main/infra/image/`, `main/ui/common/drawing/rendering/` |
| Local file manager | `main/ui/apps/cloud/ap/fileman.html` |
| Update checks and OTA | `main/sysmgmt/update/`, `main/infra/ota/` |

See the [Atelier design and validation notes](https://github.com/dochoithuvi/Monoleaf/blob/feat/atelier-1.0/docs/ATELIER-1.0.md) for implementation history and outstanding design gaps.

## Stability First

Reading clarity, responsive page turns and predictable battery life take priority over new features. See the [release qualification and test results](https://github.com/dochoithuvi/Monoleaf/blob/feat/atelier-1.0/docs/STABILITY.md) for the release checks and measurement protocol.

Share feedback with the firmware version, reproduction steps, and photos or logs in [GitHub Issues](https://github.com/dochoithuvi/Monoleaf/issues) or [Facebook](https://www.facebook.com/thanhcopp/).

## Credits and license

monoleaf. is an independent modification of [Cloud Zao's Metalio E-Ink4-Plus firmware](https://github.com/CloudZao/Metalio-E-INK4-Plus), released under the MIT license. See [NOTICE.md](https://github.com/dochoithuvi/Monoleaf/blob/feat/atelier-1.0/NOTICE.md). Monoleaf's own contributions are GPL-3.0; see [LICENSE](https://github.com/dochoithuvi/Monoleaf/blob/feat/atelier-1.0/LICENSE).

Fonts: [Manrope (OFL 1.1)](https://github.com/dochoithuvi/Monoleaf/blob/feat/atelier-1.0/fonts/atelier/Manrope-OFL.txt), [Readerly (OFL 1.1)](https://github.com/dochoithuvi/Monoleaf/blob/feat/atelier-1.0/fonts/atelier/Readerly-OFL.txt), [Be Vietnam Pro (OFL 1.1)](https://github.com/dochoithuvi/Monoleaf/blob/feat/atelier-1.0/fonts/BeVietnamPro-OFL.txt), and [Noto Serif Thai (OFL 1.1)](https://github.com/dochoithuvi/Monoleaf/blob/feat/atelier-1.0/fonts/fallback/NotoSerifThai-OFL.txt). The original firmware and font assets retain their respective licenses.

