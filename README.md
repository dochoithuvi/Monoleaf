# monoleaf.

**A quieter way to read.**

An independent, reading-first firmware for the **Metalio E-Ink 4 Plus** (ESP32-S31, 4.7-inch 684 × 1216 E-Ink), international Wi-Fi model `470-global`. It is built on Cloud Zao's open-source firmware and adds a calm monochrome interface, called Atelier, with careful typography.

[**Web Installer**](https://dochoithuvi.github.io/Monoleaf/) · [**Mobile Installer**](https://dochoithuvi.github.io/Monoleaf/mobile/) · [**Firmware Releases**](https://github.com/dochoithuvi/Monoleaf/releases) · [**Discord**](https://discord.gg/ZH5yn3PmED) · [**Support on Ko-fi ☕**](https://ko-fi.com/dochoithuvi)

> [!IMPORTANT]
> **Updating to [Monoleaf 1.9.0](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.9.0)**
> - **From 1.5.3 or later:** use **Settings → Software update** over Wi-Fi.
> - **From 1.5.2 or older, or any other firmware:** install the Full BIN over USB with the [Web Installer](https://dochoithuvi.github.io/Monoleaf/).
>
> Back up your books, reading progress and settings first. A full flash can reset settings.

## Monoleaf on the device

<p align="center">
  <a href="docs/images/feature-cover.webp"><img src="docs/images/feature-cover.webp" alt="monoleaf. 1.9.0, a quieter way to read: a reader with a page of a book" width="720"></a>
</p>

### Choose your Home

The first start asks which Home you want. One tap opens it, and **Settings → Home & library → Home layout** changes it at any time.

<p align="center">
  <a href="docs/images/home-choice.webp"><img src="docs/images/home-choice.webp" alt="Two Monoleaf screens: the leaf shown while the reader starts, and the Choose your Home page with Minimal, Classic and One book" width="720"></a>
</p>

<p align="center"><em>Left: the start screen. Right: the page shown once, from version 1.7.5. Drawn on a computer, not photographed; the books are made up.</em></p>

| Home | What it shows |
| --- | --- |
| **Minimal** | The current book, its progress and your recent covers, without a status bar. |
| **Classic** | The current book with progress and reading time, the time and battery on top, and shortcuts above the front buttons. |
| **One book** | One large cover with the pages still to read beside it, the time and your reading streak. |

<p align="center">
  <a href="docs/images/feature-home.webp"><img src="docs/images/feature-home.webp" alt="The three Homes side by side: Minimal, Classic and One book" width="720"></a>
</p>

If you had already chosen a Home before 1.7.5, the page does not appear. Leaving it with Home or Back keeps Minimal.

## Features

<table>
  <tr>
    <td width="50%"><a href="docs/images/feature-dictionary.webp"><img src="docs/images/feature-dictionary.webp" alt="Hold a word to look it up: the dictionary sheet over a page of a book"></a></td>
    <td width="50%"><a href="docs/images/feature-word-hints.webp"><img src="docs/images/feature-word-hints.webp" alt="Word hints: short meanings above the rare words of a page"></a></td>
  </tr>
  <tr>
    <td width="50%"><a href="docs/images/feature-better-text.webp"><img src="docs/images/feature-better-text.webp" alt="Better text: weight, hyphenation, italic and bold words"></a></td>
    <td width="50%"><a href="docs/images/feature-fonts.webp"><img src="docs/images/feature-fonts.webp" alt="Fonts to download on the reader"></a></td>
  </tr>
  <tr>
    <td width="50%"><a href="docs/images/feature-library.webp"><img src="docs/images/feature-library.webp" alt="Two views of the Library: covers, or a plain list of titles"></a></td>
    <td width="50%"><a href="docs/images/feature-sleep-screen.webp"><img src="docs/images/feature-sleep-screen.webp" alt="Sleep screens: Monoleaf, the cover of the book, or your own picture"></a></td>
  </tr>
  <tr>
    <td width="50%"><a href="docs/images/feature-audiobooks.webp"><img src="docs/images/feature-audiobooks.webp" alt="Audiobooks: the player with cover, seeking, speed and sleep timer"></a></td>
    <td width="50%"><a href="docs/images/feature-sync.webp"><img src="docs/images/feature-sync.webp" alt="Reading position shared with KOReader through a sync server"></a></td>
  </tr>
  <tr>
    <td width="50%"><a href="docs/images/feature-folders-bookmarks.webp"><img src="docs/images/feature-folders-bookmarks.webp" alt="Uploading whole folders over Wi-Fi, and bookmarks as a Markdown file"></a></td>
    <td width="50%"><a href="docs/images/feature-less-waiting.webp"><img src="docs/images/feature-less-waiting.webp" alt="Less waiting: what the reader draws first"></a></td>
  </tr>
</table>

<p align="center"><em>Select a picture to enlarge it. The pictures of this page with a headline are illustrations of 1.9.0, drawn on a computer, not photographed.</em></p>

| Screen | What it does |
| --- | --- |
| Home | Cover, title, author, progress, reading time and streak, with shortcuts that line up with the device buttons. |
| Reader | Adjustable fonts, spacing, margins, text weight, hyphenation, italic and bold words and reading information. |
| Dictionary | Hold a word in a book to see what it means. Download English–Vietnamese, English–Spanish or WordNet 3.1 in Settings → Home & library → Get dictionaries, or copy your own StarDict files to `Dictionaries` on the card. |
| Word hints | A short meaning in small letters above the rare words of an English book, in English, Vietnamese or Spanish. Download a list in Settings → Home & library → Get dictionaries, then choose Few, Medium or Most in Aa → Settings → More settings → Word hints. Off at first. |
| Library | Books and audiobooks with cover thumbnails, or books as a plain list of titles, authors and progress (Settings → Home & library → Library view). |
| One book | Optional Home and Library style: the time and reading streak, one large cover with the pages still to read beside it, and nine covers to a Library page. Choose it at the first start or in Settings → Home & library. |
| Audiobooks | Local MP3 files, one folder for each book (`Author/Book` works too), with the cover from the MP3 file or a picture in the folder, seeking, 15 s back and 30 s ahead, 0.75× to 2× speed, sleep timer and resume. |
| Sleep | Calendar date, reading summary, current book and progress. Or the cover of the book you are reading, or your own picture (JPG or PNG): **Settings → Display → Sleep screen**. |
| Import | USB or Wi-Fi transfer, microSD scan, and OPDS catalogs (Project Gutenberg and Unglue.it by default). |
| Sync | KOReader-compatible reading-position sync. |

- The interface is in English. Vietnamese text is supported, and Thai works in books without extra fonts; Japanese books need a Japanese font on the card.
- The interface uses Manrope and books use Readerly R. Add your own fonts, or use **Get fonts** in Aa → Font to download 14 open-licence families.
- The voice assistant, online read-aloud, factory tests and camera support of the original firmware are removed, and its cloud features are hidden. The upstream reading engine stays.

## Install or update

### Web Installer (recommended)

1. Back up your books, progress and settings. Charge the reader and use a USB-C data cable.
2. Open the [Web Installer](https://dochoithuvi.github.io/Monoleaf/) in Chrome or Edge on a computer, or the [Mobile Installer](https://dochoithuvi.github.io/Monoleaf/mobile/) in a supported phone browser. If the phone cannot connect, use a computer.
3. Pick a release from the list, or choose a Full BIN downloaded from [Releases](https://github.com/dochoithuvi/Monoleaf/releases).
4. Select **Keep settings** only if the installer confirms compatibility. Otherwise do a complete installation.
5. Connect the reader, check the selected firmware and follow the steps. Do not unplug it while flashing.

Use only images for the Metalio E-Ink 4 Plus international model, and never flash an OTA BIN as a full image. The microSD card must be FAT32; cards of 64 GB and larger are usually sold as exFAT, which is not supported.

### Update over Wi-Fi

**Settings → Software update** checks GitHub Releases, shows the release notes and verifies the download with SHA-256. From 1.6.5, Home also looks for a new release at most once a day, only while Wi-Fi is already connected, and mentions it in one line. Nothing is downloaded until you choose to install it. It offers an update only when the installed font and resource partitions match. If they do not, use the Web Installer and never force the OTA.

### Full flash backup and restore

Both installers include **Backup & restore**.

- **Back up:** connect the reader, select “Back up full flash (.bin)” and keep the 16 MiB file somewhere safe. It holds the firmware and internal data, not the microSD card or eFuses. It may contain private credentials, so never share it.
- **Restore:** select a backup from the same physical reader, confirm that all flash will be overwritten, then select “Restore full flash”. Keep the cable connected and the screen awake.

Encrypted or secure-boot devices are unsupported. Full backup and restore still needs a test on a real device.

### Advanced: command-line recovery

Use esptool only with the correct full image for this device. It can reset settings.

```bash
python -m pip install esptool
esptool --chip esp32s31 --port <PORT> write-flash 0x0 monoleaf-full-<release-tag>.bin
```

To return to stock firmware, get the full image from [Cloud Zao](https://github.com/CloudZao/Metalio-E-INK4-Plus) and follow its recovery instructions.

## monoleaf. Drop

Copy files from a browser, with no Internet connection needed. Open **Settings → Import**, choose Wi-Fi transfer, join the reader's hotspot and open `http://192.168.4.1`, or the address shown on the reader. Auto-sort puts supported files into the right folder:

| Content | microSD folder |
| --- | --- |
| Books | `metalio/e-ink/books/` |
| Wallpapers | `metalio/e-ink/wallpaper/` |
| Device fonts | `metalio/e-ink/fonts/` |
| Fonts to convert (TTF/OTF) | `metalio/e-ink/fonts_ttf/` |

Scanning the card also imports EPUB, TTF and OTF files from other eligible folders. It can move them into these folders, so keep a backup.

## Reading progress sync

Create a KOReader progress-sync account in KOReader, then enter it in **Settings → Sync**. The default server is `https://sync.koreader.rocks`; compatible self-hosted servers also work.

- **Opening a book** moves to the position saved by another device, unless you have already turned pages.
- **While reading**, a new position is uploaded whenever Wi-Fi is on. Otherwise Wi-Fi is turned on for it at most once every 15 minutes.
- **Leaving a book** uploads the position too.

Only the reading position is synced, not books or settings. With a CrossPoint Sync server your bookmarks can be sent too; that switch is off by default. It can be approximate, because devices paginate differently.

## Release history

| Version | Highlights |
| --- | --- |
| [1.9.0](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.9.0) | The sleep screen you chose stays when the reader switches itself off, and a tap no longer waits for a scroll bar to go away. |
| [1.8.9](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.8.9) | A choice in Settings keeps its outline when another one is chosen, and the page of pictures shows all its small pictures first. |
| [1.8.8](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.8.8) | A sleep screen of your choice: Monoleaf, the cover of your book or your own picture, over the whole screen; arrows between pictures; a renamed or moved book keeps its place. |
| [1.8.7](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.8.7) | New English word hints for about 7,300 words of stories, in the form of the word; a new book is no longer read to its end before the first page; less waiting in Aa and Library. |
| [1.8.6](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.8.6) | An English–Spanish dictionary and word hints in Spanish, a line that ties each hint to its word, Few, Medium or Most of them, and about 1,250 common words added to English–Vietnamese. |
| [1.8.5](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.8.5) | Fixes a freeze of 1.8.4 after a change of font or layout, adds short meanings above the rare words of English books, and draws less when you try another font. |
| [1.8.4](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.8.4) | Hold a word to look it up, with English–Vietnamese and WordNet dictionaries to download, a book opens with the page you left, and waking up shows your page first. |
| [1.8.3](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.8.3) | Upload a whole folder over Wi-Fi, bookmarks are also a Markdown file on the card and can go to CrossPoint Sync, and the front light has − and + buttons and a warmth slider in Settings. |
| [1.8.2](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.8.2) | Hold a book in the Library to mark it as read, books are shown by their real title with the author on the sleep screen, and the cover no longer turns into "EPUB" there. |
| [1.8.1](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.8.1) | Choosing a font changes the open sheet instead of building it again, with the next fonts prepared first, and Settings > Display comes in one picture. |

The five latest versions. Older versions, full notes and downloads are on [GitHub Releases](https://github.com/dochoithuvi/Monoleaf/releases).

## Development

The firmware source is on [`feat/atelier-1.0`](https://github.com/dochoithuvi/Monoleaf/tree/feat/atelier-1.0). `main` hosts the installer, and its firmware source may differ.

This repository is an overlay, not a full copy of the upstream firmware. GitHub Actions checks out Cloud Zao v2.0.93 (`72f5531fdd5e9a30fecb3559c438a1bcbcf5b03d`), applies `overlay/`, generates the font pack and builds the `470-global` profile with ESP-IDF 6.1. When a build of the firmware branch has a new `VERSION`, it is published as a release with the Full BIN, OTA BIN and `SHA256SUMS`. Release notes go in `docs/releases/<version>.md`.

| Area | Location in `overlay/` |
| --- | --- |
| Home, artwork and typography | `main/ui/home/` |
| Reader and pagination | `main/ui/apps/book/`, `main/business/reader/` |
| Settings and Sync | `main/ui/apps/settings/` |
| Sleep | `main/ui/apps/standby/` |
| Local file manager | `main/ui/apps/cloud/ap/fileman.html` |
| Update checks and OTA | `main/sysmgmt/update/`, `main/infra/ota/` |

Clear text, responsive page turns and predictable battery life come before new features. See [Stability & validation](https://github.com/dochoithuvi/Monoleaf/blob/feat/atelier-1.0/docs/STABILITY.md) and the [Atelier design notes](https://github.com/dochoithuvi/Monoleaf/blob/feat/atelier-1.0/docs/ATELIER-1.0.md).

## Feedback

Report problems in [GitHub Issues](https://github.com/dochoithuvi/Monoleaf/issues), with the firmware version, the steps to reproduce, and photos or logs.

To talk about monoleaf. with other readers, join the [Discord](https://discord.gg/ZH5yn3PmED).

## Support monoleaf.

monoleaf. is free and built in spare time. A coffee on Ko-fi helps pay for test hardware and keeps updates coming. Starring the repository, reporting bugs and telling other Metalio owners help just as much.

[![Support monoleaf. on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20monoleaf.-FF5E5B?logo=ko-fi&logoColor=white&style=for-the-badge)](https://ko-fi.com/dochoithuvi)

## Contributors

Thank you to everyone who helps improve monoleaf.

| Contributor | Contribution |
| --- | --- |
| [<img src="https://avatars.githubusercontent.com/u/279895208?v=4" width="40" height="40" alt="mrbean18779">](https://github.com/mrbean18779) [@mrbean18779](https://github.com/mrbean18779) | Early Home and Settings, KOReader sync client, GitHub updates and the first release workflow (since [0.2.0](https://github.com/dochoithuvi/Monoleaf/releases/tag/v0.2.0)). |
| [<img src="https://avatars.githubusercontent.com/u/1392107?v=4" width="40" height="40" alt="nabobalis">](https://github.com/nabobalis) [@nabobalis](https://github.com/nabobalis) | [PR #4](https://github.com/dochoithuvi/Monoleaf/pull/4): image scaling, grey dithering and render tests ([1.5.4](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.5.4)). |
| [<img src="https://avatars.githubusercontent.com/u/3692969?v=4" width="40" height="40" alt="sobakaio">](https://github.com/sobakaio) [@sobakaio](https://github.com/sobakaio) | [PR #5](https://github.com/dochoithuvi/Monoleaf/pull/5): system font for book titles ([1.5.5](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.5.5)).<br>[PR #11](https://github.com/dochoithuvi/Monoleaf/pull/11): image tests build with Clang ([1.5.8](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.5.8)).<br>[PR #13](https://github.com/dochoithuvi/Monoleaf/pull/13): quick settings rotation and Settings entry ([1.6.3](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.6.3)).<br>[PR #9](https://github.com/dochoithuvi/Monoleaf/pull/9): faster book, Library and OPDS loading, Russian and Ukrainian hyphenation ([1.6.4](https://github.com/dochoithuvi/Monoleaf/releases/tag/v1.6.4)). |
| [<img src="https://avatars.githubusercontent.com/u/54600523?v=4" width="40" height="40" alt="michalbajdek">](https://github.com/michalbajdek) [@michalbajdek](https://github.com/michalbajdek) | [PR #18](https://github.com/dochoithuvi/Monoleaf/pull/18): interface in Polish, French, German, Spanish and Italian (coming in the next release). |

## Credits and license

monoleaf. is an independent modification of [Cloud Zao's Metalio E-Ink4-Plus firmware](https://github.com/CloudZao/Metalio-E-INK4-Plus), released under the MIT license; see [NOTICE.md](https://github.com/dochoithuvi/Monoleaf/blob/feat/atelier-1.0/NOTICE.md). Monoleaf's own contributions are GPL-3.0; see [LICENSE](https://github.com/dochoithuvi/Monoleaf/blob/feat/atelier-1.0/LICENSE).

Fonts: [Manrope (OFL 1.1)](https://github.com/dochoithuvi/Monoleaf/blob/feat/atelier-1.0/fonts/atelier/Manrope-OFL.txt), [Readerly (OFL 1.1)](https://github.com/dochoithuvi/Monoleaf/blob/feat/atelier-1.0/fonts/atelier/Readerly-OFL.txt), and [Be Vietnam Pro (OFL 1.1)](https://github.com/dochoithuvi/Monoleaf/blob/feat/atelier-1.0/fonts/BeVietnamPro-OFL.txt). The families offered by Get fonts are in [fonts/library](https://github.com/dochoithuvi/Monoleaf/tree/main/fonts/library), each with its OFL licence. The original firmware and font assets retain their respective licenses.
