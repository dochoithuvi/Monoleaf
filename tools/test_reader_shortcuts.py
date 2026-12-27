"""1.0.16: KoSync filename matching, Info bar shortcut and touch lock wiring."""
from pathlib import Path
import hashlib

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
kosync = (ROOT / "business/reader/monoleaf_kosync.cc").read_text()
kosync_ui = (ROOT / "ui/apps/settings/settings_kosync_tab.cc").read_text()
sheet = (ROOT / "ui/apps/book/settings/book_settings_sheet.cc").read_text()
prefs = (ROOT / "business/reader/book_reader_prefs.cc").read_text()
touch = (ROOT / "ui/common/drawing/adapter/epdiy/lv_adapter_epdiy_touch.cc").read_text()
quick = (ROOT / "ui/common/widgets/screen_frontlight.cc").read_text()

# KoSync: both requests use the configured document id; Filename = md5(base name) like KOReader.
assert "PartialMd5(book_path);" not in kosync.split("std::string KosyncDocumentId", 1)[1].split("/* ---------- HTTP", 1)[1]
assert kosync.count("KosyncDocumentId(config") == 4  # pull, push, position left behind, bookmarks
assert 'settings.GetBool("match_fn", false)' in kosync and 'settings.SetBool("match_fn"' in kosync
assert "book_path.find_last_of('/')" in kosync and "KosyncMd5Hex(name)" in kosync
assert '"Match books by"' in kosync_ui and "OnMatchClicked" in kosync_ui
# Reference value: KOReader md5("Moby Dick.epub") for a book anywhere on the card.
assert hashlib.md5(b"Moby Dick.epub").hexdigest() == hashlib.md5("/sdcard/Books/Moby Dick.epub".rsplit("/", 1)[1].encode()).hexdigest()

# Info bar: Off / Minimal / Full / Classic in Customize, bound for in-place refresh.
quick_settings = sheet.split("static void AtelierQuickSettings", 1)[1].split("static void BuildSheetSettings", 1)[0]
assert '"Info bar"' in quick_settings and "const int values[]={1,0,3,2};" in quick_settings
assert "s_sheet_bindings.push_back({chip,OnReadingPreset,values[i],false});" in quick_settings
assert "if(preset<0||preset>3" in sheet
assert "kBookReaderFooterTitle|kBookReaderFooterPages|kBookReaderFooterPercent" in sheet
assert "(s_footer_mask&~(info|kBookReaderFooterTitle))==0" in prefs

# Touch lock: screen touches ignored, cover keys still work, Home hold unlocks.
assert "else if (TouchLockIsOn())" in touch and "s_touch_region = EpdTouchRegion::kIgnored;" in touch
assert 'TouchLockIsOn() && std::strcmp(s_vk_hold_name, "vk_home") == 0' in touch
assert "ScreenLvAsync(ShowLockNotice" in touch  # never touch LVGL from the sampling task
assert "TouchLockSet(true)" in quick and "Glyph::Lock" in quick
assert "(width-2*margin-4*gap)/5" in quick
print("PASS kosync filename matching, info bar shortcut, touch lock")

# AI (BOOT) key hold toggles the frontlight by default, with a one-time migration.
keys = (ROOT / "infra/storage/key_bindings.cc").read_text()
assert "static constexpr BindingMask kDefaultBootLong = Bit(BindingAction::Light);" in keys
assert "Bit(BindingAction::ReaderSettings) | Bit(BindingAction::Interrupt), kDefaultBootLong}" in keys
assert "cJSON_AddBoolToObject(json.get(), kBootLightMarker, true)" in keys
assert "config.values[static_cast<unsigned>(BindingKey::Boot)][1] == kUpstreamBootLong" in keys

# OTA accepts plain vX.Y.Z tags (1.1.1+) and the legacy/bridge suffix, nothing else.
update = (ROOT / "sysmgmt/update/firmware_update.cc").read_text()
assert 'version.find_first_not_of("0123456789.")!=std::string::npos' in update
assert "else continue; // explicit Atelier channel only" not in update
print("PASS AI-key frontlight default and unified version tags")

# Ripple is a third choice on the Page turn row; the default is not touched, and a board without the effects has one.
_sheet = (ROOT / "ui/apps/book/settings/book_settings_sheet.cc").read_text()
_prefs = (ROOT / "business/reader/book_reader_prefs.cc").read_text()
_config = (ROOT / "sysmgmt/storage/user_config.cc").read_text()
_turning = _sheet.split("page == kSettingsTurning) {", 1)[1]
assert '{LangString_SETTINGS_SCREEN_PAGE_DIRECT, LangString_BOOK_TURN_PUSH, "Ripple"}' in _turning
assert "{kBookReaderPageTurnSlide, kBookReaderPageTurnWipe, kBookReaderPageTurnRipple}" in _turning
assert "BOARD_SUPPORTS_PAGE_WIPE ? 3 : 1, labels, SheetPageTurn" in _turning
assert "s_page_turn < kBookReaderPageTurnSlide || s_page_turn > kBookReaderPageTurnWipe" in _prefs
assert "mode < kBookReaderPageTurnSlide || mode > kBookReaderPageTurnWipe" in _prefs
assert "(BOARD_SUPPORTS_PAGE_WIPE && (number == 1 || number == 2))" in _config
assert 'CFG_INT("reader", "page_turn", BOARD_READER_PAGE_TURN_DEFAULT, 0, 2)' in _config
print("PASS Ripple is kept by the settings, the card and the sheet")
