# Monoleaf 0.5.0 Atelier — experimental first firmware integration

Target Metalio E-Ink 4 Plus, native 684 × 1216 portrait. CloudZao v2.0.90 remains pinned. This branch is NOT a stable release; compile and device validation are required.

Implemented: cover-led Home, vertical progress, real EPUB title/author fetched on the storage task, fallback title for missing cover, three outline icons only on Home (photo-derived centers x=34,439,614), Home-specific configurable short press map (Settings > Gán phím trang chủ), five-book library pages with lazy-loaded cover/author and no bottom pill, Manrope fontpack regeneration, Readerly R TTF migration for old default fonts, AA default on and binary glyph threshold 128. Existing reader, image streaming and caching, sync, transfer and settings routes remain available. Existing custom font selections and SD files are retained. No driver or VCOM changes.

Not implemented: full Atelier redesign of every settings/transfer/reader subpage, decorative landscape gradients, excerpt/page count on Home, QR Drop, adaptive image modes or image zoom. The current ProgressPeek exposes percentage and reading seconds, not total pages. The default font pack must be rebuilt in CI and flashed alongside app; do not install app-only over v0.4.0 for testing.

Hardware validation: confirm bezel mapping and icon centering; test no book / no SD / malformed EPUB / long metadata, quick Home transitions, custom Home key persistence and upstream non-Home bindings, USB/Wi-Fi transfer, KOReader sync, reader font & fallback glyphs, AA/clear/balanced refresh, RAM and battery. No stable OTA until passed.

Font sources: Manrope Google Fonts ofl/manrope (OFL; blob 75274da58537d6123b14f2cd0c355ad4681fc2b3). Readerly R files from xZenLabs/zen-os v4.4.1, font name table credits Newsreader and Nico Verbruggen; OFL notices included. Fonts are bundled through font_data, not compiled into every screen. 

## Preview 2 — hardware photo feedback
Preview 1 app version was 0.5.0 (CI log confirms), not 0.4.0. Preview 2 uses 0.5.0.2 for clear identification. Home decodes embedded cover directly to hero bounds before fallback cache and removes thumbnail frame. Library uses four rows with explicit two-line title and one-line metadata bounds; settings landing removes rounded group outlines and uses larger left-aligned heading. Other settings subpages remain upstream; decorative landscape and advanced image engine remain incomplete. No hardware validation of this patch yet.
