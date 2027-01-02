# Stability First — release qualification

Target: Metalio E-Ink 4 Plus, international `470-global` profile. Freeze new features while qualifying a candidate. Record firmware tag, commit, device revision, SD card, font, settings and battery level. Compare 1.0.19 against 1.0.18 on the same device, with identical settings and book files.

## Automated checks (required)

- CI build and image validation pass, release assets and SHA256SUMS match.
- The OTA image fits both 5 MiB app slots with at least 64 KiB spare.
- Host release validator tests pass, including corrupted/truncated images, wrong chip/project/version and full/app mismatch.
- Host tests compile actual reader prefetch-failure bookkeeping and glyph clipping helpers; all 64 failure masks, 12,000 clipping cases and reading-streak calendar cases must pass.
- Inspect the generated rollback configuration and bootloader; do not claim rollback from app-side APIs alone.
- No unreviewed changes to the flash partition layout, waveform or font/resource format.

## Hardware qualification

User photographs and feedback document real-device use of earlier Atelier builds; they are not controlled performance tests. No completed measurement record for 1.0.18/1.0.19 has been supplied. Keep quantitative results here rather than repeating caveats in the product README.

| Area | Required test | Proposed acceptance criteria |
| --- | --- | --- |
| Boot and shutdown | 20 cold starts, 20 sleep/wake cycles, 10 shutdowns | No unexpected resets, hang, vendor shutdown image or lost reading position |
| Power off with a book open | Turn pages, then power off from the book, from standby and by auto shutdown; sync off, on, and on without Wi-Fi | The device stays off, no restart and no new `metalio_coredump.elf`; the book reopens at its page |
| Resting contact | A finger or case edge left still on the glass for 2 minutes in a book, light sleep at 1 minute | Sleep starts about 75 s after the contact stopped moving; long presses, slow drags and the next touch work |
| Wi-Fi | 20 on/off and reconnect cycles; wrong password, router off, weak signal, no credentials, Drop and return to STA | No unexpected resets; errors recover without reboot; saved network reconnects |
| Software update | Check with Wi-Fi off/on, no saved network, rate limit, network loss, navigate away during check | Stays in page or cancels safely; no spontaneous Home navigation, no stuck disabled button |
| New release notice | Home with Wi-Fi on and off, no Internet, open a book during the check, standby, open the update page | At most one answered check a day, Wi-Fi never turned on by it, no dialog, no wake; the line on Home goes away once the page was opened |
| OTA | Compatible previous image to candidate, mismatched assets, interrupted download, corrupt image, recovery by USB | Failed downloads do not select new boot slot; successful update retains settings; verify rollback separately if supported |
| Reading | 500 page turns across EPUB/TXT and multiple chapters, reverse turns, font changes, bookmarks and resume | No crashes, missing pages or wrong progress; record median and p95 button-to-visible-page time |
| Italic and bold | EPUB books with `<i>`/`<b>` tags and with CSS classes, one of them opened and bookmarked on an older version, in Crisp and smooth text, small and large sizes | Styled words are shown; page count, reading position and bookmarks are those of the older version; no slower page turns |
| Light sleep time | 1, 2 and 5 minutes on Home and in a book, during a download, audiobook playback and USB; restart | Sleep starts after the chosen time, never during a transfer or playback; the choice survives a restart |
| Library | Open a library with 4, 64 and >64 books; wait for visible progress to resolve, switch pages/search/sort and reopen after reading | No repeated subtitle invalidation or progress polling once visible rows are resolved; counts update on new known progress. |
| Library covers | One book and list, a library with more than three pages: first visit after power-on, forward and back, fast page turns, open a book while covers load, books never shown before, standby while loading | Pages seen or prepared before show their covers in the first refresh; one more refresh for the saved covers of a new page; no wrong cover, no delay when opening a book. Record the `library covers` lines (first, all, updates) |
| RAM | Record internal/DMA/PSRAM free, largest blocks and low-water marks after boot and repeated reading, Wi-Fi and OTA | No allocation failures or sustained downward trend after warm-up; prefetch yields under memory pressure |
| Battery | 8 h sleep and 2 h scripted reading at fixed light level and network mode; repeat at least twice | No unexplained wakes or regression versus baseline beyond measurement uncertainty |
| Display | Inspect light/dark text, Vietnamese, gray artwork, page refresh and ghosting | Readable text; no new persistent ghosting or hard seam |

Collect serial logs for any unexpected reset, including reset reason and backtrace. Measure panel refresh separately from CPU navigation/raster work. Do not lower AA or lengthen full-refresh intervals merely to improve a benchmark.

## Short field report (same book, font, brightness and Wi-Fi state)

| Metric | 1.0.18 baseline | 1.0.19 candidate |
| --- | --- | --- |
| Cold open EPUB (seconds, 3 runs) | — | — |
| 20 ordinary page turns (median / slowest, ms) | — | — |
| Home return (seconds / visible flash) | — | — |
| Library idle (visible redraws in 60 s) | — | — |
| Overnight standby (8 h, battery % change) | — | — |
| Ghosting after 10 turns | — | — |

Record date, tag, SD card, book size, font/AA, refresh profile and light level. Use a short video to estimate latency; separate scheduled full refresh turns from ordinary turns. The short report does not replace the full release gate. Freeze new features and batch only measured regressions or critical fixes until reviewed.

## 1.0.2 (build 1.0.21) targeted regression candidate

Field photos on 1.0.19 showed uneven/stippled horizontal rules and duplicate, clipped sun artwork across the Settings title and firmware banner. Compare public 1.0.2 (build 1.0.21) with legacy 1.0.19 using the same book and font. Verify underline Off/Solid/Dashed, a range of position offsets, descenders and punctuation in Vietnamese, compact line spacing, justified and non-justified paragraphs, chapter titles, and the fallback label path where possible. Underline must not touch text or the next row. Settings must show one contained right-aligned landscape only in the firmware banner, with no seam or obstruction of version text; test dark mode, back navigation and portrait/landscape. The host tests do not replace physical verification.

## 1.0.5 (build 1.0.24) and subsequent version checks

- Compare each candidate with the preceding published Atelier version, using the identical device, books, font, SD card, settings and refresh configuration. Retain the earlier field reports as historical records.
- The pre-build host gate benchmarks the actual UTF-8 word-wrap planner against the previous release tag, alternating measurements on the same host over nine rounds. Record median ns/word and paired ratios for default and enabled modes. A median ratio above 1.25x blocks the firmware build; investigate regressions rather than bypassing the gate. Upload the report to CI and include it in release notes. This threshold allows for host timing noise; it is not an acceptance limit for physical page turns.
- Check Hyphenation Off (default), On, persistence after restart/reset, original hyphens, long UTF-8 words, both EPUB and TXT, vertical writing, and position preservation when switching modes. Check first opening after updating (cold layout) separately from repeat opening (warm layout). Keep the full hardware qualification above, including 500 page turns, RAM and power measurements.
- Record page-turn median and p95 (forward and backward), cold and warm book opening, boot/resume, library latency, memory and battery in each candidate field report. Do not claim a device speedup from the host microbenchmark. The Stable decision continues to require recorded hardware evidence and recovery verification.

## 1.0.6 (build 1.0.25) external-move and shutdown regression candidate

- On a backed-up test SD card, open EPUB and TXT, read and save a position and bookmark, then move each book into a Collection using USB (without renaming or editing content). Confirm progress appears when opening the Library and the reader resumes at the same source position; check bookmarks, reading time, Recent and repeated moves. Follow the existing safe-eject procedure. Repeat with an identical copy whose source remains and with two ambiguous orphan records; neither should be auto-linked. A pre-existing destination record, even a legacy recovery tail, must never be overwritten.
- Recovery searches only the same-filename state directory and uses the existing sampled content fingerprint, source absence, exact metadata path and size. It skips ambiguous or inaccessible state and scans at most 64 entries. Normal books with existing progress skip recovery; new books with no matching state directory do not read the book during recovery. Record library cold/warm scan latency on 64 and >64 books.
- Compare shutdown from Home, reader and Standby with a real EPUB cover, including auto shutdown after Standby; verify it survives the SD power cycle and no additional full-screen refresh is introduced. A missing/not-yet-loaded cover may still display a placeholder; never synchronously decode EPUB in the shutdown path. Verify wake/resume and recovery if power off fails.

## Release decision

The release candidate remains an Atelier prerelease until all required hardware results are recorded and reviewed. Stable promotion must be deliberate, not automatic after a successful build. Current automatic publishing creates only the test-channel tag. A stable tag/channel and installer/OTA discovery must be verified together before promotion. Keep the last known-good full image and USB recovery procedure available.

Rollback remains unverified: the pinned upstream checked-in sdkconfig has bootloader rollback disabled; verify the generated configuration and actual installed bootloader before changing that policy. Enabling it may require a full USB installation, not only an app OTA. Do not intentionally interrupt a flash/boot test without a recoverable test device and a verified full backup.

## 1.0.8 Atelier release candidate (internal build 1.0.27)

Candidate branch `release/atelier-1.0.8-rc` builds validated CI artifacts only. Do not merge into the auto-publishing branch or publish a stable release until the following are recorded for the exact candidate commit and image SHA-256.

- Data safety: back up SD, open existing EPUB/TXT once to acquire full identity, then rename/move; test same-name files, duplicate/ambiguous histories, existing destination, rename back, changed content outside sampled regions, >8 MiB books and >128 name groups. Verify position, bookmarks and Recent. Unverified/ambiguous cases must preserve all old records; do not silently merge or overwrite. Full hashing and bounded lookup may increase cold-open latency; measure before promotion.
- Power: force a recoverable display refresh retry in a controlled test and verify the same cover survives. Test direct/standby/auto shutdown, immediate shutdown before cover prewarm, failed power off and restart. Do not bound rail-restoration retries by resuming I/O against unverified rails; inspect hardware failure and recovery policy first.
- Fonts: test first installation, interrupted replacement, fallback and Vietnamese glyphs. Preserve existing user fonts, and do not change data partition hashes unnecessarily.
- Time: local streak/daily fields already use localtime, with separate Beijing-day compatibility fields in the record. Test midnight and UTC+7 before changing any persisted date semantics.
- CI: host regression, word-wrap benchmark, image validation, candidate checksums. Check the generated bootloader configuration and actual device recovery; app-side validation does not establish rollback. Stable promotion remains blocked if recovery or physical performance cannot be verified.
- Hardware qualification: compare with public 1.0.7 using the earlier full matrix; fill in actual results, not estimates. Keep the candidate artifact and exact checksum unchanged for promotion.

## 1.0.9 Atelier — public hardware-test prerelease (internal build 1.0.28)

At the owner’s request, skip publishing 1.0.8 and offer its validated candidate changes as 1.0.9 on the existing Atelier prerelease channel. Compare the host word-wrap gate against the last published 1.0.7 (build 1.0.26), not unpublished build 1.0.27. Repeat all 1.0.8 hardware qualification checks on the exact 1.0.9 image; CI does not establish device stability. Stable promotion remains blocked. Preserve OTA compatibility checks for both data partitions, image validation and SHA-256; use the full USB installer if the installed data partitions do not match, after a verified backup.

## Image rendering quality candidate (on 1.5.3)

Area-averaged image scaling in every decoder and blue-noise dithering of pictures to the panel's 16 greys (Settings → Display → Smooth image tones, on by default). Host tests and the firmware build pass. On hardware there has been one visual check of an earlier build on one device, with the test book written by `tools/build_render_test_epub.py`; nothing was measured and that is not a qualification. The changes and the hardware checks required before any release claim are in [RENDER_QUALITY.md](RENDER_QUALITY.md). Waveforms, refresh routing, refresh intervals, anti-aliasing defaults and the partition layout are unchanged; no device speed-up is claimed.

## 1.7.0 — list view, wake on key down

Host tests (`tools/test_library_list.py`, `tools/test_wake_start.py`) and a build only. To record on a device, on battery and with a USB cable:

- Power key: a tap, a one-second press and a 3 s hold from light sleep; the hold must still switch off, a shorter press must neither switch off nor go back to sleep. Repeat right after the reader went to sleep and with a book, the Library and Audiobooks open. The log has "power key down … -> wake", "light on after standby" and the wake-to-page time.
- Front light after a wake: comes back at the brightness it had, stays off when it was off, and stays off on the way to power off. Check auto power off from sleep as well.
- USB: the serial console and file transfer still work when the cable is plugged in before, during and after sleep, now that nothing waits for the computer.
- Cold start into the last book: "Opening your book", then the page, with no ghost of the first on the second. Also with no card and with the last book deleted.
- Library list in all three Home layouts: long titles, no author, 0 / 1 / 7 / 9 / many books, search, authors, collections, a new card with many unread EPUB files (page turns and opening a book while titles are read), and a file replaced under the same name.
- Back from Import and Front buttons, opened from Home, Library, Audiobooks and Settings.

## 1.7.1 — opening quotes stay with their word

Host test (`tools/test_line_breaks.py`, which compiles the line loops of `book_session.cc`) and a build only. Page layouts are not kept on the card between openings, so no cache version changes. To check on a device: the reported EPUB page at several text sizes, justified and with hyphenation on and off; a TXT book; that the last page, a bookmark and a percentage saved with 1.7.0 open on the same text; page turn and book opening times against 1.7.0.

## 1.7.2 — Library covers in the first picture

Host tests (`tools/test_library_covers.py`, `tools/test_image_rows.py`, `tools/test_settings_layout.py`, `tools/test_log_ring.py`) only. The aim is that all covers of a Library page are seen within 1 s of the tap; it is an aim and not a result until these are recorded on a device, with the number of books and the card noted:

- `library covers seen page=… covers=a/b after=…ms` is the time from opening the page to the end of the panel refresh that shows its covers. Record it (median and worst of at least ten) for: Home shown for 10 s first; tapped at once after a wake; tapped at once after switching on; the next and previous page; a page of books that were never opened, in each Home layout.
- `library ready page=…` and `library covers page=… quick=…ms` tell where the time went: covers already in memory, or read from the card. If the reading takes longer than the 500 ms the first picture waits, covers saved at the size of the tile are the next thing to try.
- The first picture of the Library must never be missing or late by more than half a second: an empty card, no card, a card taken out, back pressed at once, the power key pressed at once, sleep during the wait.
- Preparing on Home: opening a book, a key and the touch of a tile react as with 1.7.1 while it runs with many new books on the card; free internal memory and PSRAM with 500 and more books; current on Home until it is done, and in sleep, against 1.7.1; books copied over Wi-Fi and USB appear in the Library.
- Pictures from the same reader for wallpapers and covers in A2L8, EBGR and A2I1, against 1.7.1.
- Panel power: how often `PMIC power-on retry` is followed by `panel power-on result=ok`. The front light is driven by its own pins and not over the bus of the panel's power chip (read in the source, not measured), so it is not a likely cause.
- Log: the first lines after switching on are from before the board starts; with the log switched off, nothing is written.

### Log of 1.7.2 from one device (28 books, One book layout)

- Tapped about one second after Home appeared at start-up: 4 of 9 covers read from the card, `quick=1441ms`, `covers seen … after=2266ms`. A page turned to before it was prepared: `quick=686ms`, seen after 2059 ms, because the first picture stopped waiting at 500 ms and the covers needed a second refresh. The aim of 1 s is not met in these two cases.
- All 9 covers in memory: ready after 36 to 41 ms. The time seen was not logged then (the timing was started again by the cover job after the picture had been handed over); fixed in 1.7.3.
- About 0.3 s for each saved cover: two searches for its file, 137 KB through a transfer buffer of 4 KB, and scaling. What each of these takes was not measured.
- No restart in the log. The two crash files on the card are of 1.6.3 (power off with a book open, flash written from a task with its stack in PSRAM; fixed in 1.6.8) and of 1.0.33.

## 1.7.3 — Library covers at the size of the tile

Host tests (`tools/test_cover_tile.py`, `tools/test_library_covers.py`) only. The budget for 1 s: the panel refresh of this device takes about 0.7 s with its power-up (`draw=` in the log), which leaves about 0.3 s for the covers, so they have to be in memory before the tap. Look for `library ready page=` before each tap. To record on a device, besides the list of 1.7.2: `tile=` in the log lines and `covers seen … after=` for the same two cases, once Home has made the tiles (`library ready checked=`); the first start after the update with many books; free space and a full card; power switched off while tiles are written; a book replaced under the same name; a book deleted; both Library layouts in turn.

### Log of 1.7.3 from the same device (28 books, One book layout)

- First page, all 9 covers in memory: seen after 1102 ms (start-up, 1.9 s after Home showed its cover), 1089 ms (after standby) and 1069 ms (after a book). 1.7.2 took 2266 ms after a start. The aim of 1 s is missed by 0.07 to 0.10 s.
- Pages 2, 3 and 4: 860, 840 (one of its books has no cover) and 769 ms (one book).
- Preparing the first page from the tiles: 1114 ms at start-up while Wi-Fi starts, 746 ms after standby. Before that is done, opening the Library still waits for the covers.
- Of the first page's time about 78 ms pass before its covers are asked for (28 ms when turning) and 60 ms are the merge wait of a screen change. The rest of the difference to a page turn, about 0.1 s, is not explained by the log.
- No restart. The crash files are byte for byte those sent with the log of 1.7.2 (1.6.3 and 1.0.33).

## 1.7.4 — Library, Settings and font changes with less waiting

Host tests (`tools/test_library_covers.py`, `tools/test_library_list.py`, `tools/test_panel_blit.py`, `tools/test_settings_speed.py`, `tools/test_chapter_memo.py`) only. The aim is one second or less from the tap to the finished screen; none of it is measured on a device yet.

To record on a device, besides the list of 1.7.3:

- Library: `built=`, `drawn=` and `after=` of `library covers seen` for page 1 after a start, after standby and after a book; one refresh and not two when the Library opens in each layout; a book copied to the card over Wi-Fi shows up; Authors and Collections, their rows and a group; turning the page within a second of opening.
- Settings: `perf page … built_ms` and `seen_ms` for Settings, Display and each other page; scrolling Display at once and to its end; the scroll bar; changing the Home layout there; leaving Display before its lower part is made; standby on that page.
- Fonts sheet: `perf seen tab=1` the first time after a start and again; the number of refreshes; `perf fonts read … changed=`; a font added over USB, from the font store and removed; no card; a second page of fonts; choosing several files.
- Font and size: `perf change text ready_ms … together=` for a font used before and a new one, one step and five quick steps, at the start of a chapter and deep in a long one; `fonts=` (parts of the font file read) in `page preparation`; closing the sheet: the lower half of the page, the page number and the reading position; bold and italic; vertical text; a wallpaper behind the text; a comic; standby while the sheet is open.
- Chapter text in memory: `perf chapter text=file|memory`; free PSRAM and the largest free block after an hour of reading with several chapters; opening the Library and a picture book afterwards; USB while a book is open.

The panel's waveforms, voltages, timing and full-refresh interval are unchanged.

### Log of 1.7.4 from the same device

- Starting: panel ready after 1.8 s, card after 2.0 s, touch chip checked at 2.45 s, then 7.3 s for the set-up of the battery gauge (`BatteryGauge::ConfigureBq27220`, 2.46 to 9.74 s), Home about 11 s after switching on. The gauge is the largest part of the start and is unchanged in 1.7.5.
- Current: opening a book turned Wi-Fi on for KOSync, and page turns prolonged it. Lowest current 156 mA while Wi-Fi was held, 65 mA with it off and the processor at 53 MHz. The log covers less than five minutes, so it gives no battery life.
- Still over 1 s: Settings > Display 1.29 to 1.48 s, a change of font or size 1.33 to 1.84 s.

## 1.7.5 — Wi-Fi off while reading, start screen, choice of Home

Host tests (`tools/test_reading_network.py`, `tools/test_kosync_reconnect.py`, `tools/test_start_screens.py`) only. To record on a device:

- Wi-Fi: open a book with KOSync on and turn a page every 10 s for ten minutes. The `MlPower` lines should show the lower processor speed and current between pages from a few seconds after the sync, against 1.7.4 with the same book, light and network. The same without KOSync, with "Never", with a font download from the reading menu, with Drop and with an audiobook. The place on the server after closing the book, after standby and after power off.
- Start: the leaf upright and centred, about 2.5 s after switching on; `start screen sent to the panel after …ms` in the log; the time until Home, filmed on 1.7.4 and 1.7.5; traces of the leaf left on Home and on a page of a book; a start into a book, into a book that is gone from the card, without a card, with the touch chip missing; the start after an update; `PMIC power-on retry` during the leaf, while the battery gauge is set up on the same bus. No leaf when waking from sleep.
- Home: after a clean installation, after an update with and without a chosen layout; each row; Home, Back and a long press; standby and power off on this page, which then asks again; a start into a book first, which asks at the next start to Home.

### Log of 1.7.5 from the same device

- Change of font or size, `perf change text ready_ms`: 680 and 259 ms with the text in the same refresh as the sheet, 1659 to 2349 ms for the others. Opening the font took 21 to 116 ms, and about 600 ms when the fonts of the card were listed; finding and laying out the page 429 to 970 ms; drawing its letters 116 to 1103 ms.
- Closing the sheet during the layout of a long chapter: 11305 ms, `wait=structure`. The layout was stopped and started again from the first word.
- Laying out a whole chapter: 0.4 to 12.1 s.

## 1.7.6 — fonts and text size without the wait

Host tests (`tools/test_font_speed.py`, `tools/test_font_pool.py`, `tools/test_font_fallback.py`, `tools/test_settings_speed.py`) only. The panel takes about 0.7 s, so the text has to be ready about 0.3 s after the tap. To record on a device:

- `perf change text ready_ms` for: one size up and down; a font in view after the sheet was open for a few seconds; the same right after it opened; a font after scrolling; five quick steps; each at the start and deep in a long chapter. With each, `operation=font_load … spare= letters_ms=`, `page preparation` and `perf chapter … skip_ms= letters=`, which tell where the time went.
- Closing the sheet at once after a change in a long chapter: the whole page in the new font, the right place, the page number once the chapter is counted; a page turn before that; a contents entry or a percentage right after a change.
- `operation=spare_fonts opened= ready= duration_ms= psram=`: how long the next choices take, free internal memory and PSRAM with the sheet open and after it is closed, with 30 and more fonts and with very large font files; taps and scrolling while they are made; current with the sheet left open.
- Sleep, power off, USB, the card taken out, deleting fonts, the font store and leaving the book while spare fonts are being opened.
- Letters missing in a font, before and after a font was added over Wi-Fi, USB and the font store; bold and italic; vertical text; a TXT book; a comic.

The panel's waveforms, voltages, timing and full-refresh interval are unchanged.

## 1.7.7 — the page of a jump first, a start without waiting for the gauge

Host tests (`tools/test_page_first.py`, `tools/test_gauge_touch_start.py`, `tools/test_font_fallback.py`) only. To record on a device:

- The KOReader position, a percentage, a contents entry and a bookmark in a long chapter: time from the tap to the page, then until the page number appears; whether the lines move once and the right place stays on the page. A page turn, another jump, the Fonts sheet, sleep and leaving the book before the number appears.
- Reading on into a long chapter, and back into the one before.
- After such a jump: the position after sleep and after a restart, and the one KOReader receives.
- Power on until Home, three times. The first start after the update logs `operation=gauge_config result=verified`, the next ones `result=retained`; `BatteryGauge: online … stack_free=` and `touch chip ready; resets=1` on each.
- The level in the status bar after a start, compared with 1.7.6; with the charger attached and taken off; after the battery was fully empty. `MlPower` and `input=` lines as before.
- Sleep, power off and restart within five seconds after power on, on the first start after the update.
- Touch after a start with a finger on the screen, and after ten starts in a row.
- `MlFallback: operation=refresh` must not follow the Fonts sheet by itself; a font added to the card is still used for missing letters.

The panel's waveforms, voltages, timing and full-refresh interval, and the battery and charging limits, are unchanged.

## 1.7.8 — the last book stays ready, word spaces, unsent positions

Host tests (`tools/test_kept_book.py`, `tools/test_line_breaks.py`, `tools/test_kosync_reconnect.py`, `tools/test_page_first.py`, `tools/test_font_speed.py`, `tools/test_font_fallback.py`, `tools/test_home_cover_boot.py`) only. To record on a device:

- A justified EPUB in Literata at several sizes: a space between all words, also in tight lines. The same page in two other fonts. Position and bookmarks of a book read with 1.7.7.
- Leave a book and open it again, five times: time from the tap to the text, `perf open text ready_ms=… together=…`. The same after a start with Home shown for ten seconds (`KeptBook: operation=prepare`, `operation=ready_font`), directly after Home appears, with another book, and with the same file replaced over USB.
- The card taken out, USB storage, sleep, wake and power off while Home prepares the book, and with a book and its font kept. No open file may keep the card from being released.
- PSRAM free and largest block on Home after a large book, then Library covers, Wi-Fi and an update check.
- KOReader sync: read with Wi-Fi off, close the book, switch off, start, open the book with Wi-Fi on. It stays at its page and the server receives it (`operation=load_unsent`). Again with a newer position from another device.
- Home at power on, five times: `first home cover=1 waited=…ms`, one refresh. A book without a cover, and a start that goes back into the book.
- Leaving a book, a font change, a size change, Library, Settings and the reading sheet: tap to picture (`perf` lines, now with `render`, `copy` and `drawn`).
- The `slowest page` line after five minutes of reading; the size of the log compared with 1.7.7; `disconnected reason=` when the router is switched off.

The panel's waveforms, voltages, timing and full-refresh interval are unchanged.

## 1.7.9 — text weight, one place for each setting

Host tests (`tools/test_text_weight.py`, `tools/test_settings_layout.py`, `tools/test_settings_speed.py`, `tools/test_quick_controls.py`, `tools/test_minimal_layout.py`, `tools/test_library_list.py`) only. To record on a device:

- Weight 0 to 6 in a thin and in a heavy font, small and large, Crisp and Strong, with Vietnamese, bold and italic words: photographs of the same page; the page number and the line breaks do not change. Page turn times at 0 and at 6 (`slowest page` line). A quick run through the steps, then a page turn, another font, sleep and leaving the book.
- PSRAM: 12 KiB are taken with the first step above 0 and kept.
- Every slider at both ends, portrait and landscape: the signs of the buttons, and the space between the knob and the buttons. Quick panel and Settings > Display > Frontlight as well.
- The Fonts tab in portrait and landscape: as many fonts as in 1.7.8, Size and Weight, nothing cut off. The first page of the reading settings with all rows, large interface font as well.
- Settings: eight rows without scrolling; a long network name on one line; the network and the light change on the open page when Wi-Fi connects or the light is changed in the quick panel.
- Buttons: tap through the choices of a front key, leave at once, and switch off; the choice is there after the start and works on Home. Back from the functions of a key goes to Buttons. The same after a start into the last book, before Home was opened.
- `perf page` lines of Settings, Display, Home & library and Buttons compared with 1.7.8.

The panel's waveforms, voltages, timing and full-refresh interval are unchanged.

## 1.8.0 — covers that stay on Home, parts nothing uses

Host tests (`tools/test_home_kept_covers.py`, `tools/test_home_cover_boot.py`, `tools/test_trimmed_features.py`) only. To record on a device:

- Minimal Home: leave a book by Home and by Back, five times each; the large cover and the three small ones are in the first picture and do not change afterwards. The same after sleep, after ten minutes, and in Classic and One book.
- A cover that did change: the book file replaced over USB, a new book opened (it moves to the first place), a book removed. The old picture must not stay.
- The audiobooks list opened twice; an audiobook with its cover replaced.
- PSRAM free and largest block on Home, after a large book and after Library.
- MP3 audiobook over the speaker and over Bluetooth: play, pause, seek, speed, chapter end, sleep while playing, an update started while playing.
- Every key, short and long, on Home, in Library and in a book. A key that held "Open AI app" or "Hold to record" before the update: it does nothing, its other functions work, and a new choice is saved and still there after a restart.
- Timed page turn; sleep, wake, restart and power off; the update from the previous version and back.

Removed from the firmware: the assistant with its voice connection, online read-aloud, the factory and ageing tests, the camera, the Opus library and the log upload to a server that does not exist here. MP3 playback, Bluetooth audio and the logs on the card stay. The partition layout, the panel's waveforms, voltages, timing and full-refresh interval are unchanged.

## 1.8.1 — font choices that change the open sheet, Display in one picture

Host tests (`tools/test_font_marks.py`, `tools/test_font_pool.py`, `tools/test_settings_speed.py`, `tools/test_quick_controls.py`) only. To record on a device:

- Fonts tab, portrait and landscape: ten fonts one after the other, then back to the one before, then five sizes and five weights. One black card at a time, the styles of the right family, no grey left of the old card. `perf marks`, `perf seen` and `ready=` lines compared with 1.8.0.
- A family with one style after one with four and the other way round; a long press on a style; the pages of a long font list; a font from another page of the list; a bitmap font.
- PSRAM free and largest block after ten fonts; any `@@@ALLOC` line, now with `last=`, `caps=` and `psram=`.
- Settings > Display opened five times and a tap right after its picture; scroll to its end. `perf waited for the panel` lines: which part of the screen (`frame=`) and how long.
- Library opened ten seconds after the start and five seconds after a wake: covers from memory (`memory=` in `library covers`).
- The stock bookshelf in its reading layout: hold a book, select two, Back leaves the selection; Back and the page keys outside it as before.

The panel's waveforms, voltages, timing and full-refresh interval are unchanged.

## 1.8.2 — real names, covers asleep, mark as read

Host tests (`tools/test_library_marks.py`, `tools/test_external_move_and_shutdown.py`, `tools/test_home_kept_covers.py`, `tools/test_home_cover_boot.py`) only. To record on a device:

- Open a book from the Library, read, sleep, wake, read on without going Home and sleep again, three times: the cover, the title of the book and the author each time, never "EPUB" or the file's name. The same from Home, after power off from the book and from standby, and right after opening a book for the first time.
- A long title (two lines, then dots), a long author, a book without an author, a TXT file, an audiobook.
- Minimal Home: the names of the recent books right after power-on and after reading; no frame around the large cover, wide and narrow covers, and a clean edge between the cover and the shadow below it. A book without a cover keeps its frame.
- Library, as list, covers and One book: hold a book, Mark as read; it is under Finished, Home shows 100 %. Open it again: the place where reading stopped, with the reading time and the bookmarks. Mark as unread: it starts at the first page. Cancel, a tap beside the question, Back. A short tap still opens the book; letting go after a long press does not.
- The same for a book that was never opened, a TXT file, a book that was moved on a computer, and while the last position is still being written (at once after leaving the book).
- KOReader sync: a book marked as read does not change the place on the server. After Mark as unread the next open asks nothing and stays at the start.

The panel's waveforms, voltages, timing and full-refresh interval are unchanged.

## 1.8.3 — whole folders, bookmarks as text, light buttons

Host tests (`tools/test_transfer_page.py`, `tools/test_bookmark_notes.py`, `tools/test_kosync_reconnect.py`, `tools/test_page_first.py`, `tools/test_front_light.py`, `tools/test_opds_wiring.py`, `tools/test_reader_shortcuts.py`) and the upload page in a desktop browser against a stand-in for the reader. To record on a device:

- Settings > Import > USB-C, then the back button on the screen: Import, and once more: Settings. The same with the back key, and with Transfer opened from the Library and from Home.
- Drop with the Wi-Fi panel open and with the password page open, back on the screen: Import at once, and no hotspot or Wi-Fi left running by it. Hotspot, then Wi-Fi, then USB, then back once: Import.
- USB connected to a computer, books copied, back: the page is left once the card is with the reader again, and the Library has the new books.
- The tabs beside the back button, in portrait and landscape and with the largest interface text.
- Upload folder from Chrome, Edge, Firefox and Safari on a computer: a series with two levels and Vietnamese names, 100 files, a second time over the first, stopped half way, Wi-Fi lost half way. On a phone the entry is not there and Upload files works as before.
- Bookmarks: add three, remove one: `/Bookmarks/<book>.md` on the card has two, in the order of the book, and the list in the reader is the same after a restart. Remove the last one: the file is gone. Time from the tap to the saved bookmark compared with 1.8.2. A book with bookmarks from an older version: open it, and its file is written once; the reader is as quick as before while that happens. A card that is full, and one that is taken out: the bookmark's own message only.
- Sync page: "Send bookmarks to CrossPoint Sync" is there only with an address that has "crosspoint" in it, and appears and goes away when the address is changed. Known limit: a server of one's own without that word in its address does not get the switch.
- With it on: two bookmarks are on the server after the book was closed, a removed one disappears with the next sync, one added without Wi-Fi arrives after the next connection or the next time the book is opened. Another server, or the switch off: no request but those for the position, and the position is synced as before.
- OPDS: Home > Import > OPDS, back: Import, back: Home. The same from the Library and from Settings, with the button and with the back key. Two feeds deep, back three times: the feed, the list of catalogs, Import. A download that runs goes on after leaving the page.
- Auto-sort on, in the folder of an author: an EPUB stays there, a font still goes to the fonts. From the root: to the books. Auto-sort off: the chosen folder, as before.
- Front light: every press of − and + in the quick panel is one step, holding goes on and stops at 0 and 100, the slider does not jump, a swipe up still closes the panel. The same values on the Front light page, after sleep and after a restart. "Warmth" is there with Dual only; moved to 0 or 100 it stays until the page is opened again or another light is chosen.
- Page turn has Direct refresh and Wipe. Ripple was tried on a device on 27 December and taken out: with Smooth text it was much too slow, with Crisp text passable. In that log 146 refreshes shared 117 power-ups, so about 29 of them were the extra step, and a scan took about 0.53 s on average. A reader on which Ripple was chosen in the trial build turns pages with Direct refresh again.
- Free internal RAM and PSRAM while bookmarks are sent; the time Wi-Fi stays on after a book was closed.

Content the server refuses (403, code 2003) is sent once and then rests until the bookmarks of that book change; `operation=send_bookmarks result=refused` is in the log once. How CrossPoint Sync takes bookmarks was written from a description of its interface. In the logs of the trial builds a server answered a second upload after the position with 200, twice; what it shows of the bookmarks, and a removed one, were not checked. The panel's waveforms, voltages, timing and full-refresh interval are unchanged.

## 1.8.4 — dictionary

Hold a word for 0.6 s: it is underlined and a small card shows its entry from a StarDict set in `/Dictionaries`. Host tests (`tools/test_dictionary.py`) only. The sets are not part of the firmware or of a release. To record on a device, with the `Dictionary` lines of the log (`operation=lookup … ms=`, from the end of the hold to the card):

- No `/Dictionaries` folder, an empty one, and one with a packed set only (`.dict.dz`, `.idx.gz`): a held finger acts as before, and the log says `result=none`. A set copied while a book is open is found the next time a book is opened.
- One word: about 0.3 s or less from the end of the hold to the card, with a small and a large set (over 100 000 words).
- 50 words in a row: the last as quick as the first; free internal RAM, PSRAM and its largest block before and after.
- The word under the finger is the one that is underlined: every size, a bitmap and an outline font, bold and italic words, Weight 6, letter gap, line spacing at its smallest, justified text, first lines, centred titles, a word at each edge of the page, and a word cut at the end of a line and at the end of a page.
- Portrait and landscape, both ways round. The card never covers its word, and no line of its text is cut.
- Closing: a tap on the card, beside it, and Back. The page does not turn, neither then nor when the finger that held the word is lifted. The page keys and a swipe scroll a long entry. Home, sleep with the card open, the quick panel over it, Auto turn on.
- A finger held on a space, a margin or a picture, and a finger that moves: as before. A short tap and a swipe turn the page as before.
- Right after a page turn, after a new font, and while a chapter is still being counted: a hold either shows the word that is under the finger or does what it did before.
- The card taken out while a book is open: "The dictionary could not be read", and the book goes on.
- Pronunciations in letters the interface font lacks are left out; no empty boxes.
- What stays on the glass of the underline and the card after closing, with Crisp and with smooth text.

Downloading (Settings › Home & library › Get dictionaries) uses the downloader of "Get fonts", with its list and files in `dictionaries/library` of the `main` branch. English-Vietnamese (111,023 words, 13 MB) and WordNet 3.1 (84,604 words, 16 MB) are there since 27 December; where they come from and their licences are in `NOTICE.md` and beside the files. Host tests (`tools/test_compact_font_refresh.py`) only; they also read both sets with the code of the reader. To record on a device:

- A large set over Wi-Fi: time, progress on its line, leaving the page and coming back, a tap to cancel, Wi-Fi lost half way, a full card. After each of these a held word either uses the set from before or does nothing; the next try asks only for the files that are missing.
- Afterwards the set is in use without opening the book again. With two sets, "Use" on the other one changes the card for the next held word, and the choice is there after a restart.
- A set copied by hand is on the page, also without Wi-Fi, and can be chosen.
- Turning pages during a download, and Get fonts: list, download, cancel and choice as in 1.8.3.

Not in this step: looking up in several sets at once, removing a set on the device, `.dict.dz`, 64-bit offsets, vertical text, selecting and marking text. The panel's waveforms, voltages, timing and full-refresh interval are unchanged.

## 1.8.4 — answers within a second

Log of 1.8.2 from one device, from the tap to the finished picture, in milliseconds:

| What | Times seen | Median | Slowest | Over 1 s |
|---|---|---|---|---|
| Settings and its pages | 13 | 889 | 1126 (Display) | 5 |
| The reading menu, its tabs and pages | 20 | 1097 | 1388 (Fonts) | 15 |
| Library, and turning its pages | 22 | 991 | 1595 | 8 |
| Opening a book, until its text is ready; the panel comes on top | 5 | 1005 | 1456 | 3 |
| Another font or size, until the text is ready; the panel comes on top | 4 | 326 | 598 | 0 |

About 670 ms of each picture is the panel itself and stays as it is, so everything else has to fit in the remaining 330 ms. What was changed, in software only:

- A book from the card: "Opening" was drawn first, and while the panel showed it (0.6 s) the reading of the book stood still, in five openings out of five. The page now waits up to 1 s for the text and then comes in the first picture. A book that needs longer shows "Opening" up to 1 s later than before.
- The list of fonts is read once after a book was opened, not when the menu is, and the Fonts tab waits up to 0.7 s (0.26 s before) for a list that is still being read.
- The letters of the interface: where each one is in the font pack was looked for in flash every time a label was measured or drawn, about 13 steps through a list of 19,845. The last 1024 answers are kept (24 KB of PSRAM). For the text of one Settings page, asked for as often as a page does, 120 searches instead of 6690 (`tools/test_ui_speed.py`, on a computer). Its share of the time on the device is not known; the log now says it.
- Labels that shrink to fit their button are measured once and not twice.
- A book opens with the page it was left on. The picture of the page is kept when the book is left: in memory at once, and on the card about a second later (`book_cache/pages`, 128 files at most, one for each book, 512 KB at most each, without loss). It is shown before the book itself is open, and only when the book, the place, the font, every text setting, the margins, the screen and the version are the same; otherwise the book opens as before. When the book is ready its own page is drawn, and the panel is only written again when that page differs. A tap made meanwhile is carried out then. Not kept: pages over a background picture, pages of a book with a sheet open.
- Asking a KOReader server for the position, preparing the cover for Home, writing the bookmarks and looking for dictionaries wait until the first page has been drawn, or 3 s.
- Waking up: the page that standby covered is kept, and the panel gets it back as soon as it has power, before the card is mounted. What was drawn on top of it, such as the clock, follows in a small update, so an old time can be seen for a moment. Not when the screen was turned, when standby began over another picture, or after a power-off.
- The serial port: every line of the log made its task wait for the port (115200 baud, about 10 ms for a line of 115 letters). Lines now go through a buffer of 8 KB and a task of low priority. The log on the card is as before. After a crash the last lines may be missing on the serial port.
- The reading menu at full height covers the page, so the page behind it is not drawn any more. Settings works out what to draw once for a page, not for every object on it. The list of fonts that is read ahead goes on when another tab is chosen; one asked for by the Fonts tab itself is still given up when that tab is left.

To record on a device, from the log:

- `MlPerf: tap to picture`, every five minutes: number, average, slowest and how many over 1 s, for `book`, `text`, `sheet`, `settings`, `library`, `word` and `wake`. This now includes the panel for a book and for a change of the text.
- `letters=a/b` on the lines of Settings, the reading menu and the Library: a letters were looked for in flash, b were asked for. A page that is opened a second time should have a near 0.
- Opening from the Library: ten books that were not opened since the start, small and large, one of them for the first time ever. `perf open text … together=1` when the text came in the first picture. Does the tap still feel answered when a large book takes longer?
- The first page turns right after opening, while the list of fonts is being read, compared with 1.8.3; the same with a hundred fonts on the card.
- The Fonts tab as the first thing after opening a book, and after a font was copied by USB.
- Another interface font from the card, back to the built-in one, the card taken out while it is in use, and sleep: letters never missing or from the wrong font.
- Leaving a book and opening it again, ten times, also after a restart, after another font, size or margin, after the book was read further on another device (KOReader), and with a tap or a swipe while it opens. The page is the right one, it does not flash a second time, and no page is turned that was not asked for.
- Waking up with the power key, twenty times: from a book, Home, Library and Settings, upright and in landscape, after a minute and after a night, with the card taken out while asleep. Nothing old stays on the glass, and the first touch is taken.
- The reading menu: every tab, both heights, closing it, and turning the screen with it open. Nothing is missing around its edge.
- Free PSRAM and internal RAM as in 1.8.3, less 24 KB, less 8 KB for the serial port, and less one page picture after a book was left.

Not reached by this: a cover that is seen for the first time has to be decoded (1.2 to 1.6 s in the Library), the first page of a book that was never opened, a page with pictures, and another font or size (1.1 to 1.4 s with the panel in the log of 1.8.2). Nothing above was measured on a device yet. The panel's waveforms, voltages, timing and full-refresh interval are unchanged.

## 1.8.5 — a freeze, word hints, and what the log of 1.8.4 showed

**Word hints.** A short meaning in small letters above the rare words of an English book: Aa › Settings › More settings › Word hints, off at first, with Few, Medium or Many of them, in English or Vietnamese. They come from a list on the card (`Dictionaries/Word-Hints-English.hints`, 0.5 MB, 35,336 words; `Word-Hints-Vietnamese.hints`, 1 MB, 51,492 words) that is read once into PSRAM and stays there while hints are on. `tools/build_word_hints.py` makes the lists from WordNet, the Vietnamese Wiktionary and word frequencies.

- With hints off, no line, page or saved place changes: `tools/test_word_hints.py` compares the pixels.
- With hints on, a line gets room above it, so a page has fewer lines and the pages of a book are counted anew, as after another line spacing. Few, Medium, Many and the language only draw the page again.
- One meaning for a word, the most common one, not the one that fits the sentence. No hint for names, titles, words in capitals, words that are cut at the end of a line, lines with letters of another language, and the second time on a page. A hint that has no room beside another is left out.
- Not for vertical text, comics, or books whose language is not English. A book that names no language gets hints when its title (EPUB) or its text (TXT) looks English.

**From the log of 1.8.4** (one device):

- A book opened from the Library was drawn without its text first, because the Library ended the wait for the picture when it was closed. Each page now ends only the wait it asked for.
- A cover of 194 × 2 points: a thin line was named as the cover of a book. A picture more than five times as long as wide is not taken as a cover any more; the next candidate is.
- The Fonts sheet needed 1018 to 1218 ms from the tap to the picture, about 200 ms of it for drawing. Another font drew the whole page again, also where the sheet covers it, and with it the sheet. Now only what can be seen of the page is drawn (`tools/test_behind_sheet.py`), and the page behind the lower part of the sheet is left out.

To record on a device, from the log:

- `BookSheet: perf seen tab=1 … render=a/b`: a was 183 to 322 ms in 1.8.4. Ten fonts one after another, both slider ends, each tab, closing the sheet after each: nothing old stays above, beside or under the sheet, and the page is right when it is closed.
- `BookLayout: perf open seen_ms` for ten books opened from the Library, five of them for the second time.
- `WordHints: operation=read … ms=`: reading the list, once after the start; and the page turns with Many, compared with Off (`ReaderWork: page preparation … raster=`).
- Hints with a serif and a sans font, at the smallest and the largest size, upright and in landscape, with Crisp text and with anti-aliasing. The letters are readable and touch neither the line above nor their word.
- Turning hints on and off in the middle of a book: the same sentence is on the page, bookmarks and the place on a KOReader server too.
- A long press on a word under a hint still opens the dictionary with that word.
- Free PSRAM with a list in memory and a large book with pictures; the card taken out while a list is chosen.

**The device froze after another font, another style or word hints** (log of the trial build: one core fully busy from a tap until the device was switched off 14 minutes later, no crash, no message). The tap that closes the sheet, or turns the page, can lay the page out again. That happens inside the click of the page, and there the dictionary took its own touch handlers off in a loop, "until none is found". During a click LVGL only marks handlers and removes them afterwards, so it found them again without end. The loop came with the dictionary in 1.8.4; no dictionary has to be on the card for it. Now they are taken off with one call. `tools/test_dictionary.py` runs the functions of the firmware against the order LVGL works in, and refuses such a loop anywhere in the overlay.

- To record: with the Fonts sheet and with Settings open, change the font, the style (regular, bold, italic), the size and word hints, 20 times each, and close the sheet each time with a tap on the page, half of the times at once, before the new text is there. Then turn pages by tapping, open the contents and hold a word.

Not done: hints by how a word is used in its sentence, hiding single words, and several languages at once. Nothing above was measured on a device yet. The panel's waveforms, voltages, timing and full-refresh interval are unchanged.

## 1.8.6 — word hints like those of an e-reader, and Spanish

- A thin line with a peak over the word shows which word a hint belongs to. The letters of a hint are 18 px and made bolder up to a line height of 53, then the bold faces of 23 and 30 px. A page at the usual size keeps one line more than in 1.8.5. The pages of a book with hints are counted anew once.
- Few, Medium and Most. "Most" takes the place of Many and also has words with a Zipf frequency up to 4.5 (3.75 with Many). Who had Many gets Most. The lists have a fourth level; 1.8.5 reads them and leaves that level out.
- English: a short definition where there was only "kind of ...".
- Spanish: `English-Spanish` (FreeDict+WikDict, and the Spanish WordNet for words it lacks) in Get dictionaries, and `Word-Hints-Spanish.hints`. WikDict lists the meanings of a word by the alphabet; `tools/build_spanish_dictionary.py` puts the usual ones first. Without the chosen list on the card, the first of the others is used, and shown as chosen.
- English–Vietnamese: about 1,250 common words that the Vietnamese Wiktionary, or the data read from it, lacks ("new", "white", "table", "eat", "problem"). A fifth of them are from the English Wiktionary; most were written with the help of a language model, are marked [Monoleaf] in the dictionary, and have not been checked by a translator. The entries from before are unchanged.
- 1.8.5 can download the Spanish list but cannot use it: the lists on `main` change together with the release that knows them. The dictionary works from 1.8.4 on.
- Power, from a log of a trial build on a device: a page of a book with hints, nothing touched, light at 10: 66 mA on average, as before without them (65 mA in 1.7.5); 92 mA over five minutes with 75 pictures. The hotspot of the file transfer keeps the device awake at 90 to 94 mA until it is left. One log, no comparison side by side.
- A dictionary and one list are used at a time. Another language on the card costs neither memory nor time.

To record on a device: the points on hints under 1.8.5 again, with the new letters; the line over a word with Crisp text and with anti-aliasing; "Most" on a page full of rare words; each of the three languages with and without its list on the card; a long press on an inflected English word with the Spanish set ("went", "women", "running"); Spanish accents and ñ in a hint and on the card of the dictionary. Apart from the power above, nothing here was measured on a device yet. The panel's waveforms, voltages, timing and full-refresh interval are unchanged.

## 1.8.7 — better English hints, and less waiting

The panel needs about 0.65 to 0.77 s for one picture; that part is the same as before.

**English word hints.** `dictionaries/additions/Word-Hints-English.txt` has a meaning for about 7,300 words of stories, written with the help of a language model, each with its part of speech. The builder puts them into the form of the word ("loathed": "hated", "cottages": "small houses", "drifted": "moved apart") and only then looks in WordNet: for one easier word of the same meaning, a definition of at most three words, or "kind of" for a thing. A word whose senses are far apart ("bark", "bolt") has no hint, nor has one for which only a vague verb is known. The list has 18,210 forms instead of 52,058, so fewer words of a page have one. Vietnamese and Spanish are unchanged.

- The device reads the list from the card: it has to be downloaded again. 1.8.5 and 1.8.6 can use it too.

**The first open of a new book.** Read from the code, not measured: before the first page the whole file of a new book, up to 8 MB, was read for its SHA-256, and each part of the record was looked for on the card. Now a book is opened with its length and the digest is made 4 s after the first page. The cover jobs of Home wait while a book opens; those of the Library stop when it is left. The log has `perf open stages lock= position= record= book= page= marks= total=` and `opf ok … opf_ms= toc_ms=`.

**Aa.** The page that is seen is drawn before the pages of the chapter are counted; the widths of hints are kept; a font that is not used any more is closed later. The tabs of Settings are built once and then shown and hidden (`perf build tab= page= ms= kept=`).

**Home, Settings, Library.** The letters of the built-in fonts are drawn into their cache in the background after the first Home (`UiFont operation=warm letters= ms=`). The Library opens a book for its cover only after its own page is on the panel, and stops when it is left.

**save_progress.** The 808 ms were the wait in the queue of a background task. No tap waits for it: the reader only puts the place into the queue, and the lock is not held while the card is written.

**Removed.** The drawings on OPDS, Library and Get fonts, which white boxes cut into (they stay on Home, standby and Import), and the notice about a font that is not complete. The font engine of the vendor checks that there is a callback before it calls it; what is drawn for a missing letter does not change.

To record on a device, with the log on:

- Five books that were never opened, one of them larger than 8 MB and one with a long table of contents: tap to first page, and the two lines above. The same five again.
- Restart within 4 s after opening a new book, then open it again: place, bookmarks and statistics are right.
- A new book opened while the Library still looks for covers; back to the Library: the covers go on.
- Aa: another font, size and style ten times each, with hints Off and Most; each tab of Settings three times; close with a tap on the page.
- Settings and each of its pages within 5 s after the start, and again after a minute. The first turn of the pages in OPDS, Library and Get fonts.
- Free PSRAM and the largest free block after an hour, compared with 1.8.6.
- A page with "recently", "hated" and names of one syllable, with each of the three levels.

Nothing above was measured on a device yet. The panel's waveforms, voltages, timing and full-refresh interval are unchanged.

## After 1.8.7 — a trial build: a picture for the sleep screen, and what the log of 1.8.7 showed

**Sleep screen.** Settings, Display has a row that opens the picture page of the vendor and comes back. Until now that page was only reached from the reading settings, as a background. "Use for sleep" then asks for the whole screen or for the picture over the page; "Clear selection" goes back to the standard one. Pictures are in `metalio/e-ink/wallpaper/`, where Drop puts a .jpg or .png.

**From the log of 1.8.7 on a device** (one device, few samples each):

| Action | Until seen |
| --- | --- |
| A book that is kept, again | 825 ms |
| Wake to the page | 787 to 793 ms |
| A word in the dictionary | 984 ms |
| Library | 900 to 1,095 ms |
| A new book of 4.3 MB, first open | 1,853 ms (about 3,100 ms before 1.8.7) |

The panel takes about 690 ms of each of these. There is no sample of a change of font or size with 1.8.7.

- New book: place 100 ms and record 484 ms of the 814 ms before the page. Up to sixty names were looked for on the card, each missing one about 6 ms. Three folders are now listed once (`SdDataBookIsNew`); when anything in them could be the place or the bookmarks of the book, or a list cannot be read to its end, each name is looked for as before. The record is written, synced and read back as before.
- New book: the panel took about 820 ms, not 690, while the cover for Home was read and decoded. That work now waits until the page is seen, 1.5 s at most.
- Library: a second small picture followed the first 84 to 107 ms later when it was not known how far a book had been read. That is now looked up ahead for the first page and for the pages next to the one on screen. The covers of the next page that the card has come before a book without one is opened.
- OPDS: a failed download writes its reason to the log, `operation=download result=failed reason=`, without the address. A 403 without a login is no longer called a missing password.

Seen in the log and not changed: free internal DMA memory went down to 0 to 2 KB, and one allocation of 32 KB failed, while Wi-Fi was on and a cover was decoded right after a book had been opened.

To record on a device, with the log on:

- Five books never opened before: tap to first page, and `perf open stages`. One of them copied from a computer together with its old .pos and .bmk files: place and bookmarks are there. One moved to another folder on a computer: the same.
- A new book, left within a second and opened again; the device put to sleep within a second: place and cover on Home are right.
- Library right after the start, again after a minute, and five pages forward and back.
- A picture for the sleep screen: a photo from a phone, a small PNG, one with transparency; full screen and over the page; sleep from Home and from a book, wake, restart; the picture deleted from the card while chosen; Clear selection.
- An OPDS download that fails, and its line in the log.

**Second trial build: pictures of the sleep screen page, and the title in One book.** From the log of the first one (one device, PNG pictures of 684 x 1216 with transparency, more than 1 MB each): the picture was shown and removed in three sleeps; the first page of nine pictures took 16 to 17 s, 1.4 to 2.1 s for each; every new visit took that again.

- A finished small picture is kept in the cache folder of the card, like a Library cover: about 60 KB, for one version (size and date) of the file. Later visits read it. Those that are ready come in the first picture of the page, which waits 0.5 s at most for them (`perf thumbs items= memory= saved= missing= ms=`).
- Pictures of the next page are no longer decoded while the page on the screen waits for its own: only one PNG is decoded at a time.
- PNG: the pixels are the same (`tools/test_png_rows.py`). The loops of the row filters and of the grey values had a call for each byte or pixel, because the file has a compiler setting of its own; the decoder rested 10 ms for every 32 rows and again for each part of such a row, now after 100 ms of work; the file is read 32 KB at a time.
- zlib is compiled with -O2 instead of for size. Books and every PNG use it. `overlay/main/CMakeLists.txt` is a copy of the upstream file with this one addition and has to be imported again when the upstream pin moves; so have `wallpaper_list.cc` and `wallpaper_thumbs.cc`.
- One book: the title has the full width and is shown whole: one line in the size of Classic, else two smaller ones, else three in the size of the text. The author and the percentage share the line below it; a note about a new release takes the place of the author until it was opened.

To record: the page with new pictures, `perf thumbs decoded=`; left and opened again, and after a restart, `saved=`; a picture replaced by another of the same name; turning pages while pictures are still decoded; opening one before all are there; opening a book for the first time and a long chapter (zlib); One book with a title of one, two, three and more lines, without a cover, with an audiobook, and with a new release waiting.

The panel's waveforms, voltages, timing and full-refresh interval are unchanged.

**Third trial build: the small pictures were not kept.** The log of the second one (same device and pictures) has `memory=0 saved=0 missing=9` for every visit of a full page, also right after `decoded=9 of=9`. A picture took 1.1 to 1.7 s instead of 1.4 to 2.1 s, a page of nine 12 to 14 s instead of 16 to 17 s, and again with every visit.

- Cause: the small picture for the card was taken from the cache in memory, and that cache takes nothing while another task holds the right to fill caches. The directory reader holds it while it prepares the next pages at the lowest priority, so for as long as pictures are decoded. Only the last page, which has no next one, kept its three. The host test had a cache that takes everything.
- Now the picture itself is written to the card, also when the page was left while it was decoded. `perf thumbs decoded= of= stored=` says how many were. The host test has a cache that refuses.
- `perf png kb= read= inflate= rows=` says for each PNG where its time went.

To record: `stored=` equal to `decoded=` on a full page, then `saved=9 missing=0` on the next visit and after a restart, with the time from the tap to the picture.

**Fourth trial build: which sleep screen, and arrows for many pictures.**

- Settings, Display, "Sleep screen": Monoleaf (date and reading), Book cover, or My picture. Without a choice it is as before: the picture when one was chosen, Monoleaf otherwise. Choosing another one keeps the picture for later, and choosing a picture for sleep on the picture page switches to it. My picture without a picture opens that page.
- Book cover: whole, as large as the screen allows, on the background. It is the cover that is in memory for Home, now loaded as large as the panel while this choice is set, because the card and the decoder are not used on the way to sleep. A book without a cover, or one that is not in memory in a size of at least a third of the width, gets the Monoleaf screen. The power-off screen is unchanged.
- The picture page has an arrow at each side of the page number when there is a page to go to. A single picture has the same arrows, with "12/24" between them, across the pages of the list; the page keys do the same. Back from a picture goes to its page and not to the first one. No arrows while pictures are selected or one is adjusted, and no step while one is being set, saved or deleted.
- A single picture is decoded while the panel shows its page, not after that.

To record: each of the three with sleep from Home and from a book, wake, restart; Book cover with a book with a large cover, a small one and none, an audiobook, and right after a new book was opened (`sleep cover`); free PSRAM with it; Home after it was chosen (`perf` line of Home, because it scales a larger cover down); a full screen and a transparent picture, another screen chosen and the picture chosen again; the arrows with 1, 9, 10 and 30 pictures, one page further from the last picture of a page, during standby, and with the card taken out; time from the tap to the next picture.

## 1.8.8 — the sleep screen fills the panel, pictures are decoded once, renamed books keep their place

Built on the fourth trial build. The user tried that one on the reader: the cover did not fill the screen, and pictures were still slow to open. No log of it. Nothing below was measured on a reader yet. The panel's waveforms, voltages, timing, full-refresh interval and the partition layout are unchanged.

**Book cover and My picture fill the panel.** The picture is enlarged until it covers 684 x 1216 and cut evenly at the two sides that are too long, when no more than 13 % of a side goes: 2:3 loses 7.8 % at the left and at the right, 5:8 5 %, 3:4 12.5 %. A square cover, or a picture of another shape, stays whole as before. While Book cover is chosen, Home keeps the cover in a box of 862 x 1216 (811 x 1216 for 2:3, about 1 MB of PSRAM instead of 0.7 MB), so that it is not enlarged for the panel; 862 x 1216 stays within the 1 MB that the PNG decoder gives at most. A cover kept smaller by an earlier version is decoded once more. When the filled picture cannot be made (memory), the cover is shown whole as in 1.8.7. `sleep cover WxH filled=`.

**A picture is decoded once.** `business/reader/monoleaf_picture_copy.cc`: the first time a picture of the wallpaper folder is decoded, it is decoded whole within 862 x 1216 and kept in the cache folder of the card (`.../cache/pictures`, about 1 MB each, at most 30; the oldest go). The single picture and the sleep screen read it, and scale or fill from it. A PNG is unpacked whole even for its small picture, so the page of pictures keeps the copy while it makes the small one; a JPEG small picture is decoded small as before. After the small pictures of a page, each picture of the page is kept, one after another; while a picture is looked at, the one after it and the one before it. Another page, opening a picture, leaving the page or sleep stop that at once; the picture that is asked for goes before it.
- A copy is used only for the same file length and date, with the size and a sum of its pixels in a trailer after them: a copy that is cut short, damaged, of a replaced picture or of another card is not used, and the original is decoded as before. A full card keeps no copy and shows the picture all the same. A deleted picture takes its copy with it. Nothing changes the picture itself. The sleep screen's task reads the card while it is put away (it holds a permit) and never writes there.
- `ui/apps/standby/standby_wallpaper.cc` is now a copy of the upstream file with this change, to be imported again when the upstream pin moves.
- `perf picture copy= WxH decode= kept= ms=`, `perf standby picture copy= ms=`, `perf pictures kept= of= ms=`.

**Renamed or moved books keep their place.** Since 1.8.7 a new record is written without the digest of the whole file, which is added 4 s after the first page if the book is still open. A record without it cannot be told from another book of the same length under another name, so a book left within about 5 s and then renamed or moved on a computer started again at page 1 without its bookmarks. Now each record that still waits for it (from the opens, and from the records of the card after a start) gets it in the background on a quiet Home, 5 s after Home is shown, one book after another; opening a book or sleep stops it, and it goes on the next time. Books over 8 MB never had the digest and still do not. `operation=complete_books done= dropped= ms=`.

To record on a device, with the log on:

- Book cover with a 2:3, a 5:8, a 3:4 and a square cover, a book without one and an audiobook; sleep from Home and from a book; the title on the cover is not cut badly; free PSRAM while Book cover is chosen, compared with 1.8.7.
- My picture full screen with a picture of the panel's shape, a 2:3 photo, a landscape one; the overlay mode unchanged.
- The picture page: first visit of a page of PNG and of JPEG pictures (`perf thumbs`, `perf pictures`), then a picture opened (`perf picture copy=1`), the arrows to the next and the one before, and sleep with it (`perf standby picture copy=1`). The time from the tap to the picture.
- A picture replaced by another of the same name, a picture deleted, a card nearly full.
- A book opened for the first time and left within 2 s, Home for 10 s (`complete_books`), then renamed on a computer: place and bookmarks are there. The same without the 10 s on Home: it is not, as before.

## 1.8.9 — outline of a choice, small pictures first

From a video and a log of 1.8.8 on the reader.

- Settings, Display and Home & library: the choice that was set when the page opened lost its outline once another one was chosen ("My picture", "Clear" in the video). It was made without one, and only the colors were swapped afterwards. Every choice has the outline now; on the chosen one it is black on black.
- The page of pictures: 1.8.8 made the large copy of each PNG before its small picture was shown. In the log that took 1.9 to 3.0 s for each new picture, of which 0.3 to 0.5 s was after the decoding. The small picture is decoded small again and shown first; the copies are made after the whole page, as the other pictures already were. That decodes a new PNG twice, once in the background. A small picture is made from the copy when there is one.

To record: each row of choices, forth and back; the first visit of a page of PNG pictures (`perf thumbs decoded=`), then without touching it (`perf pictures kept=`), paging quickly, and a picture opened before its copy was made.

## 1.9.0 — the sleep screen stays after the automatic power-off, and less waiting

**Reported on 1.8.8:** with "Book cover" as the sleep screen, the device showed the Monoleaf screen once it had switched itself off after sleeping. *Seen in the code:* the power-off screen was always Monoleaf, whatever was chosen; a picture was replaced in the same way.

- Book cover: the cover the device slept with is held in memory until the panel has it. Nothing is read from the card or decoded for it.
- My picture: read again from the card, as for sleep, after the card has its power back; the copy of the size of the panel is used when there is one. Over the page as well, for a picture set that way.
- Without a cover, without a picture, or when it cannot be read: Monoleaf with "Powered off", as before.
- It is the same screen for every way to switch off. A device that is off and one that sleeps now look the same.

*Seen in a log of the trial build:* the queue that reads the book records since that build had 1,564 bytes of its 4 KB stack left, and its largest job had not run. It has 8 KB now, in external memory.

**The trial build on a device** (one device, few samples each, before the two changes above): no restart by a fault in the log. A page of Settings 849 and 913 ms, Display 975 and 1,040 ms, Library 971 ms, wake 778 to 801 ms: about the same as 1.8.9. Three books were opened without their kept page, in 1,147 to 1,616 ms; that log does not allow a comparison. The two cases that were changed most, the Library right after a wake and a tap about three seconds after a page appeared, are not in the log.

To check on a device: for each of the three sleep screens, sleep from Home and from a book until the device switches itself off, and switch it off by hand; the same with a book without a cover, a picture that was deleted, one over the page, and the card taken out; then start it and look for the place in the book. The current while switched off.

### The trial build: every operation under a second, from a log of 1.8.9

The goal is one second from the tap to the picture. The panel takes about 690 ms of it, so 300 ms are left for the rest.

**From the log of 1.8.9 on a device** (one device, few samples each):

| Operation | From the tap to the picture |
| --- | --- |
| A page of Settings | 867 to 1,145 ms |
| Display in Settings | 1,050 to 1,089 ms, and 1,688 ms once (782 ms of it waiting for the panel) |
| Aa menu, another tab | 989 and 1,040 ms |
| Library | 880 to 931 ms, and 2,282 ms once, right after a wake |
| A book that was read before | 817 to 945 ms with its kept page, 1,128 to 1,438 ms without |
| Wake | 786 to 791 ms |

**What this build changes.** No waveform, voltage, timing or refresh choice is touched.

- *Seen in the log and in the code:* three seconds after a page with a scroll bar appeared, the whole page was drawn again to take the bar away, and a tap in that moment waited for the panel. The bar now stays while the page is open, and showing it draws a strip at the right edge.
- *Seen in the log and in the code:* after a wake the list of books waited on the Storage queue behind the reading of all book records. These are read on another queue, five seconds after Home appeared. A book opened for the first time before that looks through the records itself.
- *A cause that is likely, not measured:* while the panel draws, both cores convert pixels for it, and page preparation gets what is left. Repeated groups of pixels (paper) are no longer looked up again. The bytes for the panel are the same.
- *Measured on a computer only:* LVGL announced a layout change for each object to all labels. Building a page like Display takes 23 % fewer instructions with a changed copy of `lv_obj_pos.c`; the picture is the same.
- *Not explained:* in two openings the kept page belonged to another place. The log now says why a page was not kept (`operation=keep result=skipped reason=`).

To record, against the table above: Settings and each of its pages, once at once and once by tapping about three seconds after the page appeared; the Library within two seconds after a wake; the Aa tabs; a book opened again after leaving it shortly after a wake; the scroll bars of Settings, of long lists and of the contents list; the `epd ... scan= feed=` line of `MlPerf` (feed: both cores added up, before this build unknown); page turns and ghosting as before.

## 1.9.1 — Wi-Fi on the transfer page, and word spacing

**Reported on 1.9.0:** "The wifi keeps turning off even when I'm in the transfer via wifi option."

- *Seen in the log and in the code:* the page looked at the Wi-Fi switch once, when a tab was opened. With Wi-Fi off it asked for no transfer, and Wi-Fi that was switched on afterwards had nothing to stay on for: it went off after the usual 30 seconds. The page now follows the switch while it is open. It says that Wi-Fi is off, has a button to switch it on, and starts the transfer once it is on. Switched off during a transfer, the page takes its code away, and starts again when Wi-Fi is back.
- *Seen in the code, not known to be part of the report:* a transfer over the home network has a connection of its own, for which the usual one is stopped. The status bar and the tile in quick settings said "Offline" with a crossed-out sign during a good transfer. They say "Transfer" now. A tap on the tile still ends it.
- *Seen in the code, not known to be part of the report:* that connection was never joined again when the network went away for a moment. It is now, once every 6 seconds for 3 minutes. A file that was on its way has to be sent again.
- The 30 seconds after which Wi-Fi goes off on other pages are unchanged. The log has `operation=transfer_wifi`, `operation=wifi_tile` and `operation=rejoin`.

**Word spacing** is new under Aa > More settings > Spacing, from -4 to 24 pixels, 0 at first. It changes the space and the no-break space only, on top of the letter spacing, and never takes more than a third of a space away. Lines are broken, measured and drawn with the same step. At 0 the pages are those of 1.9.0, and layouts that were kept stay valid. Vertical text does not have it. In justified text the spaces are widened to fill the line in any case; there the setting decides how many words a line gets.

Host tests only. To check on a device:

- Transfer, for the hotspot and for the home network: open the page with Wi-Fi off and switch it on with the button, and with the tile; switch it off and on during a transfer; leave the page and look for Wi-Fi to go off after 30 seconds. Five minutes without a touch while a 50 MB file is sent. The router restarted during a transfer, and the same address afterwards.
- Word spacing at -4, 0, 8 and 24: a Vietnamese and an English book, justified and left-aligned, with and without hyphenation, a title in the middle, word hints, a word held for the dictionary; the place in the book before and after a change; the restart of the reader; a backup of the settings and back.

## 1.9.2 — from the tap to the picture in 1 s

From a 1.9.0 device log: 40 of 93 operations took over 1 s, 0.69 s of each being the panel. Waveforms, voltages, refresh rules, letters and pictures are unchanged. Host tests only; nothing here was measured on a device.

What changed, and the line of the log that shows it:

- The chapter is kept in memory for the next font or size, also when it is made of many small files. There was room for two of them, which pushed each other out in turn, and the page above the sheet read all files before its own. Up to 32 files, 1 MiB together. `perf chapter text=` says memory or file, and `missed=` why it was not memory.
- A single tap on − or + starts at once instead of after 90 ms. With the picture of the step before still on its way, or after a quick pair, taps are joined as before. In the model of `test_step_pace.py` quick rhythms are not slower; the first pair of someone who starts tapping quickly can be, because its first picture has the panel.
- A new font or size no longer has the whole sheet drawn again: frames and flags behind it are set only where they differ. `area=` of `perf change` and `perf seen` is the part of the screen that was drawn, in percent.
- After − or + the next two sizes the same way are made ready first, then the one back. The chapter's pages are counted after that, 3 s later at most.
- Get fonts: the list and the font of the book stay unless something was downloaded. Coming back shows the page the book was left on together with the sheet; the book is opened behind it. `perf open last_page`, `operation=show from=memory_sheet`.
- Swedish can be chosen for the hyphenation of a TXT file or a book with another language in it, when its patterns are on the card. They are not built in: their licence (LPPL) is not one of those the firmware has patterns under. A language without a file no longer takes a place from one that is there.
- Settings pages: the texts are measured less often while a page is made (`built_ms`, `letters=`).

On a device, same book, fonts and card, a log of 1.9.1 and one of 1.9.2:

- Aa > Fonts: ten steps of the size 3 s apart, ten fonts 3 s apart, then ten quick steps. The size and font shown at the end are the ones chosen last, page and text agree, no old rows above or behind the sheet after it is closed.
- − and + at both ends of the range: the thin frame of the button that cannot go on. Weight, line spacing and margins as well.
- A book of many small files and one of few large ones; word hints on and off; a TXT file. Chapters in the right order, nothing missing, the reading position kept.
- Get fonts and back without a download, then with one: the new font is in the list, and the text uses it when chosen. Reading settings > background picture and back, with and without choosing one. Touches and keys right after coming back; Back key; standby in that moment; a card taken out there.
- Status bar, footer and page number with the sheet open and after closing it, portrait and landscape, dark theme.
- Settings, Display and each other page five times: headings, hints, values and icons where they were.
- Swedish: `sv.bin` of the hyphenation zip in `metalio/e-ink/hyphenation` on the card. A Swedish EPUB with Hyphenation on, then a Swedish TXT with SV chosen under Aa > More settings > Text layout. Without the file SV is not offered; with RU, UA and SV the choices take two rows.
- Free PSRAM and its largest block after an hour of reading with font changes.

## 1.9.3 — Bengali books, and quick taps in the Fonts sheet

Waveforms, voltages, refresh rules, letters and pictures are unchanged. Host tests, and the log of a first trial; what is under "Saving after the picture" came after it and was not measured on a device.

Bengali. A font with Bengali letters is not enough: vowel signs stand before the letter they follow, and consonants join into one shape. The font has the rules for that (OpenType GSUB and GPOS).

- `bengali_letters.h` cuts the text into clusters, what a reader sees as one letter; `monoleaf_shaper.cc` puts each together by the rules of the font. Layout, drawing, underlines and a held word take a cluster as one letter. At most 6144 different ones between two starts, of at most 15 characters; what does not fit is drawn letter by letter.
- `test_bengali.py`: 377 made-up words (`tools/testdata/bengali`) have the glyphs and places HarfBuzz gives them with Noto Sans Bengali; 3000 damaged copies of the font tables do no harm; a page is laid out as wide as it is drawn.
- The reading font does not need Bengali letters: any TTF or OTF on the card (`metalio/e-ink/fonts_ttf`) that has them is used for them, as for Thai and Japanese. The first check after the update reads each font of the card once more.
- Not in this trial: Bengali in the Library, the contents and other screens; bitmap `.ef` fonts; hyphenation of Bengali, which its books do not need; other scripts that need joining (Hindi, Arabic).

Fonts sheet.

- A font that is kept ready gives back the memory its letters do not need. Up to nine are made ready instead of six, with the same 5 MiB that has to stay free. `operation=font_load was=` says how far the chosen font was: `ready`, `open`, `opening`, `waiting`, `no_room` or `not_wanted`; `of=` how many there were.
- Counting pages, preparing the next page and opening fonts wait until the picture was handed to the panel, up to 1.2 s. It was 0.4 s, so that they ran next to the slowest pictures.
- Quick taps wait for one picture. The wait was counted from the first tap and could end just before the text of the last one: the sheet then went to the panel alone and the text one refresh later. Now 0.8 s from each tap, 2.3 s at most.

Saving after the picture (second trial). In the log of the first trial 29 font and size changes needed 0.78 to 1.32 s until the text was seen, 18 of them more than a second. The chosen font was written to the flash between opening the font and the text, about 80 ms with both cores stopped, and the reading time and the copy of the settings on the card followed while the page was drawn: that took 127 to 170 ms instead of 70 to 95.

- `monoleaf_picture_first.h`: the place in the book is saved once the page was handed to the panel, settings of the reader once the panel is done with it. One wait lasts 1.5 s at most; closing the book, standby and power-off end it.
- The reading time was written to the flash with every page. Now with the check every 45 s, two seconds after a book is closed, and before standby and power-off; without any of these after a minute. The place in the book and the time of that book are still saved with every page. After a crash or a reset the total can be short by about 45 s, as before when no page was turned (`test_picture_first.py`).
- Opening the Fonts sheet over a page draws the sheet and no longer the page above it.

On a device, same book, fonts and card, a log of 1.9.2 and one of the trial:

- A Bengali EPUB with a Latin reading font and a Bengali font on the card, then with the Bengali font as reading font: compare some lines with the same book on a phone. Font sizes, weights, bold and italic, justified and left-aligned; first letter of a paragraph; a held word, highlight and bookmark; closing and opening at the same place; without any Bengali font.
- English, Vietnamese, Japanese and Thai books: the pages, their number and the place in the book are those of 1.9.2.
- Aa > Fonts: ten steps of the size and ten fonts 3 s apart, then ten quick ones of each. The size and font shown at the end are the ones chosen last; page and text agree.
- Reading time: note the total, read some minutes, then close the book, use standby, switch off, each once; nothing of it is missing. The font chosen last and the page are there after switching off right after a change.
- Turning pages quickly right after closing the sheet. Free PSRAM and its largest block after an hour with font changes.

## Trial after 1.9.5 — a library of up to 5,000 books

Waveforms, voltages, refresh rules, letters, pictures and the files on the card are unchanged.

- The Library showed 2,000 books and was silent about the others; search did not find them either. The limit is 5,000 now. When the card has more, the Library says so once after power-on.
- Memory: from 2,000 books on the prepared list is handed to the Library and not copied, and it is let go when a book is opened from Home. Beyond 2,000 books reading goes on only while 3 MB of PSRAM are free; the message is the same then.
- The order, the groups and the results of a search are those of 1.9.5 (`test_library_many.py` compares them for up to 5,000 books). Sort keys are made once per book, groups are found by hash, and a search makes the keys of author and path only when the title does not match.
- Reading the list stops when nobody waits for it any more, so a book opened from Home does not wait for a long card.
- Titles that are read for the first time are saved every 96 books as before up to 768 known books, then every eighth part of the list: the file is rewritten as a whole each time. After a power cut the titles since then are read again.

On a device, with 2,000, 2,800 and 5,000 EPUBs, in folders and all in one folder; Wi-Fi on and off; with a large book opened after it:

- `perf scan books= ms= card= names= sort= more= psram free=` for each Library and Home, and `perf list filter= search= books= groups= ms=` for Authors, Collections and a search. Target: below 1 s from touch to picture.
- Time of `library covers seen`, free PSRAM and its largest block, a first start without `ml_library_meta.tsv`.
- A card with fewer than 2,000 books: times and order as in 1.9.5.

The audiobook list and player were in English in every language. Their 29 texts are translated now (`LISTEN_*`), and "Audio" and "Audiobook" on Home follow the language. Not read by native speakers yet; on a device look for cut words on Play, Speed, Timer, Volume and Refresh.

## 1.9.5 — twenty-one languages, and a page that asks for one

Waveforms, voltages, refresh rules and letters are unchanged.

- New: Swedish, Danish, Norwegian (bokmål), Finnish, Czech, Hungarian, Turkish, Ukrainian and Indonesian, 448 texts each. English comes first in the list, the others by their own names. Ukrainian and Czech have their plural forms, Hungarian dates start with the year.
- Texts are packed (`tools/build_locales.py`, `assets/locales/packed_locales.h`): 83 KB for 20 languages; the 11 of 1.9.4 took about 16 KB each. The `.inc` files stay the source; run the tool after a change, `test_languages.py` compares. A language is unpacked into PSRAM when it is chosen, 9 to 18 KB, and kept until the next start because screens hold pointers into it. Without memory, or with damaged data, the screens are English and the choice is tried again at the next start.
- `monoleaf_first_language.*`: shown in place of Home while the screens are in English and `ui/lang_chosen` is not set. A tap saves the language and goes on to "Choose your Home" in that language, or to Home. Home and Back keep English and settle it; another page, a switch-off or a failed save does not. Settings that cannot be read are not taken for "never chosen".
- The settings file on the card always has a language, "en-US" for everyone who chose none, so a reader that was set to English by hand before is asked once as well. `lang_chosen` is only in the reader. Starting into a book comes first, as before; the page then waits for a start without one.
- "Choose your Home" is translated. Its last line was cut off in English and has two lines now; a long title takes the smaller size.
- Simplified Chinese was lost at the next start with a card in the reader: the settings file allowed five characters for the code, `zh-Hans` has seven, and the file won with "en-US". Fixed; readers that lost it are asked for a language now.

Not seen on a device yet: both pages, each new language in the places named for 1.9.4, Chinese after a restart. `operation=load_language` in the log is a language that could not be unpacked.

## 1.9.4 — fonts ready sooner, and the screens in twelve languages

Waveforms, voltages, refresh rules, letters and pictures are unchanged.

### First trial: the letters of a new font, drawn together

Program code runs from flash through an instruction cache of 16 KiB. A letter loaded and drawn by FreeType needs more code than that, so with one letter after the other the same code was read again for each. The log of 1.9.3 has 102 letters in 327 to 408 ms, the opening of the font included.

- `ttf_runtime.cc`, `LetterBatch`: up to 32 letters are looked up, then loaded, then drawn. Counted with a cache of that size in cachegrind (x86 code, 14 fonts of the library at 38 px), a letter has 350 to 380 instead of 545 to 570 misses for fonts made from a variable one, 560 to 825 instead of 740 to 985 for the others.
- Letters whose lines may cross are drawn four times as large each way and averaged, as FreeType does; what is inside a pixel is added at once.
- Bitmap glyphs, Bengali clusters and very large outlines are drawn one by one as before, and so is everything when there is no memory for the batch.
- `test_font_batch.py`: every font of the library and the Bengali one at three sizes, 32,490 letters: the same pixels as one by one and as FreeType gives them; stopped at any moment, with each allocation failing in turn and with small caches the letters drawn afterwards are right.

To check on a device, same book, fonts and card, with a log of 1.9.3 and one of the trial:

- Aa > Fonts: ten sizes and ten fonts 3 s apart, then ten quick ones. `operation=ready_font … letters= duration_ms=`, `perf change seen_ms`.
- Open a book that was not open before, five times; turn twenty pages; standby and wake on a page.
- Vietnamese, italic and bold words, chapter titles, a Bengali and a Japanese book: letters as in 1.9.3.

### Third trial: drawn letters are kept on the card

Log of the first trial: 31 font and size changes, median 1,035 ms from touch to picture, 1,460 ms at most; about 780 ms of that is rendering and the panel. A font that was not ready spent 120 to 360 ms on its letters. A second trial, with the program in PSRAM, needed about twice as long for a letter while other work was going on and left 1.6 MB of PSRAM free, and was given up.

- `monoleaf_letter_file.*`: the letters drawn with a font file at one size go to `books/cache/letters` in the folder for temporary files, at most 256 files of at most 320 letters or 256 KB of pictures each. The next time the font is opened at that size they are read instead. A file belongs to the path, size and date of the font file, the pixel size and the FreeType version, and has a sum over its contents; anything else is not used and the letters are drawn. Scripts with thousands of characters and Bengali clusters are not kept.
- Each font file has its own letters, also when it is a fallback for another one. Which font a letter comes from is decided as before.
- Written only when at least eight letters are new, together with those in the file, by a background task that waits for the picture and stops between two files. Never between a tap and its picture. What waits is at most 16 files and 768 KB.
- With the Fonts sheet open and nothing to do for a second, up to 14 more choices (four sizes up and down, the next fonts) are drawn for the card, each of them once. A tap, closing the sheet, leaving the book and standby stop it.
- The picture of the last page: its end is read first, so a picture made with another font no longer costs the reading of the whole file while the book is opened.
- `test_letter_file.py`: 56 fonts at three sizes, 24,696 letters read back the same as drawn with no outline loaded; mixed fonts and fallbacks, 300 files with one wrong bit, files cut short, a replaced font, no memory at each place, stopping, a card that cannot be written, 600 fonts in 256 files.

On a device, besides the list above:

- The same ten sizes and ten fonts twice, the second time after a restart. `operation=read_letters px= files= letters= ms=`, `operation=save … ms=` (MlLetters), `operation=fonts_ahead drawn=`, `perf change seen_ms`.
- Free PSRAM after that, size of `books/cache/letters` in the folder for temporary files, and the font list after deleting a font with the sheet open a moment before.

Logs of the same reader and book, from touch to picture:

| | First trial | Third trial |
| --- | --- | --- |
| Font or size changed | 31, median 1,035 ms, 21 over 1 s | 32, median 966 ms, 12 over 1 s |
| The same, tapped after the picture before was there | 26, median 1,026 ms, 16 over 1 s | 19, median 910 ms, 3 over 1 s |
| Book opened | 9, median 1,062 ms, 6 over 1 s | 8, median 958 ms, 3 over 1 s |
| Font made ready at start | 1,048 ms | 307 ms |

Still over 1 s: quick taps while the picture before is on its way, a book without a kept page, Connections while Wi-Fi connects.

### Languages

- PR #18: Polish, French, German, Spanish and Italian. Added after it: Dutch, Brazilian Portuguese, Russian, Vietnamese, Simplified Chinese and Japanese, 442 texts each in `assets/locales`. A text that is missing is shown in English.
- Only letters that the font pack of every reader has, because an update does not replace the font pack. The pack has Russian in one thin weight only, so the program brings the letters of Manrope, 33 KB (`tools/build_russian_letters.py`, `UnicodeSource` in `fontpack_lvgl.cc`); Russian titles of books use them too. Chinese and Japanese from the bank that book titles use. `test_core_153.py` checks each letter of each text.
- Simplified Chinese is `zh-Hans`: `zh-CN` would bring back pictures and the upload page of the upstream firmware.
- Year, month and day stand in this order in Chinese and Japanese; Russian has its three plural forms.
- The sleep and boot pictures, the web pages of Transfer and the names of fonts stay in English.

Not seen on a device yet, for each language: Home in all three styles, Library, the Aa sheet, quick settings, every page of Settings, the sleep screen. Look for cut words, lines that touch and captions under the keys.
