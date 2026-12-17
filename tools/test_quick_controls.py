from pathlib import Path
root = Path(__file__).resolve().parents[1] / "overlay/main"
panel = (root / "ui/common/widgets/screen_frontlight.cc").read_text()
touch = (root / "ui/common/drawing/adapter/epdiy/lv_adapter_epdiy_touch.cc").read_text()
sheet = (root / "ui/apps/book/settings/book_settings_sheet.cc").read_text()
for token in ("ScreenCreateStatusBar(root)", "NetworkWifiToggle()", "BlePageTurnerSetEnabled", "light.target_brightness()", "light.warmth()", "LV_SLIDER_ORIENTATION_HORIZONTAL", "EpdSetRefreshProfile", "EpdSetFullRefreshCount", "SaveLight()", "s_window_modal.Bind", "ScreenFrontlightOwnsDrag"):
    assert token in panel, token
assert "kQuickCatPawImage" not in panel
assert "origin.y>=DisplayUiLogH()-UiSy(72)" in touch
assert "origin.y>UiSy(84)" in touch
assert "ScreenReaderFontGesture(true)" in touch
assert "ui/apps/book/" not in touch
assert "OpenReadFontSettings();" in (root / "ui/apps/book/book_screen.cc").read_text()
assert "ScreenFrontlightOwnsDrag(origin.x, origin.y)" in touch
quick = sheet.split("static void AtelierQuickSettings",1)[1].split("static void BuildSheetSettings",1)[0]
for token in ("BookTextOption::LineGap", "BookReaderPrefsMarginPreset", "BookTextOption::AaStrength", "kAtelierAdvanced"):
    assert token in quick
assert "AddSwitchRow" not in quick
print("PASS quick-control state wiring and edge gesture/reader control source checks")

assert "SheetTocIcon(),SheetFontIcon(),SheetBookmarkNavIcon(),SheetSettingsIcon()" in sheet
assert "AtelierSlider(body,\"Aa\",kAdjustFont" in sheet
assert "if(standard) desired=LV_VER_RES*" in sheet
