# Audiobook design for Monoleaf (470-global)

## Verified upstream baseline
Cloud Zao v2.0.93 (72f5531fdd5e9a30fecb3559c438a1bcbcf5b03d) already includes two distinct systems:
1. Online reading narration: business/audiobook/audiobook_session.cc and audiobook_prefs, voices, preview; UI lifecycle in ui/apps/book/settings/book_audiobook_ctrl.cc. Text is sent sentence by sentence over WebSocket; audio is Opus. Existing reader hooks in Monoleaf book_nav.cc call leave, page-change and poll. However the four-tab Monoleaf reader hides Listen and implements closed picker stubs. Crucially the checked-in cloudzao_endpoints.c declares empty audiobook WS, voices and preview URLs. Re-exposing a switch cannot make this service work. Vietnamese voice availability is unverified. Do not hardcode guessed endpoints or silently send book text to any service.
2. Offline/audio files: business/app_store/app_audio_player.cc supports local MP3, WAV PCM and Ogg Opus. AppAudioMp3Reader (minimp3) decodes in bounded frames to 16 kHz mono PCM and does not scan the full file at open. Reuse the upstream decoder, AudioRuntime arbitration and output pipeline; do not duplicate codecs or audio stacks. Existing AppAudioPlayer path API is scoped to SD_APP_ROOT and installed app assets; add an explicit validated audiobook source under the SD library, not an unrestricted absolute path.

## Recommended first milestone: local audiobook player
- SD audiobook folder, initially MP3, chapter files in folders, play/pause/next/previous, system volume/Bluetooth output (hardware validation required).
- Persist chapter and position via bounded SD checkpoints, not every audio frame. Accurate MP3 seeking is not exposed by the existing reader; implement and test safe seek/resume before promising exact time offsets.
- Keep UI event-driven (only progress at coarse intervals), worker owns file/decoder, audio resource manager arbitrates with other audio clients; on exit/standby or USB MSC/card removal stop or release resources safely, with no LVGL access from worker.
- No new large assets, SDKs, codecs, or partition changes. Compare linked app size and peak internal/PSRAM usage to v1.3.5 (4,827,568 bytes app, 415,312 bytes OTA headroom). Keep the reader and existing OPDS, BLE page-turner, Wi-Fi, USB and OTA regression tests.
- Acceptance: long MP3 CBR/VBR, chapter ordering, invalid/truncated audio, repeated play/pause, Bluetooth reconnect, file removal, storage/USB handoff, playback from cold start, resume, battery and screen refresh.

## Later optional milestone: text-to-speech
Restore a small Listen control through existing BookAudiobookApplyEnabled lifecycle only after a supported service is configured and its privacy/consent, Vietnamese voices, credentials and costs are verified. Keep default off. Online narration is not the same feature as local prerecorded audiobooks.

## Catalog sources
- Gutenberg: https://www.gutenberg.org/ebooks/offline_catalogs (XML OPDS planned retirement in 2027; OPDS2 requires separate investigation).
- Unglue.it: https://unglue.it/api/help (public OPDS EPUB filter).
- ManyBooks: https://manybooks.net/opds/ (anti-bot challenge observed; must qualify on actual device).
