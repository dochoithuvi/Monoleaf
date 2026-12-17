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

assert "SheetFontIcon(),SheetTocIcon(),SheetBookmarkNavIcon(),SheetSettingsIcon()" in sheet
assert "AtelierSlider(body,\"Aa\",kAdjustFont" in sheet
assert "if(standard) desired=LV_VER_RES*" in sheet

# Physical 1.0.11 photographs exposed reversed upstream asset names, a
# duplicate size row and overlaid arrows. Guard the corrected layout wiring.
assert "FONT_AWESOME_BLUETOOTH" in panel and "FONT_AWESOME_SUN" in panel and "FONT_AWESOME_MOON" in panel
assert "QuickGlyph(row" in panel and "LV_ALIGN_RIGHT_MID,0,0" in panel
assert "y+(row_h-32)/2" not in panel
fonts = sheet.split("static void BuildSheetFonts",1)[1].split("static bool RefreshSheetFontControls",1)[0]
assert "auto* footer=SheetBox(body,width,pager_height)" in fonts
assert "AddNumericRow" not in fonts
assert "AtelierSlider(body,\"Aa\",kAdjustFont" in fonts
assert "lv_line_set_points(arrow,chevron,3)" in sheet
assert "⌄" not in sheet and "↕" not in sheet and "↔" not in sheet
# Independent arithmetic checks of the fixed lanes at 470 portrait/landscape.
for width, height in ((684,1216),(1216,684)):
    gap, margin, status = 14, 28, 55
    row = min(103,(height-status-5*gap)//4)
    assert 4*row+5*gap <= height-status
    tile = (width-2*margin-3*gap)//4
    assert margin+4*tile+3*gap <= width-margin
    icon, value = 60, 86
    track = width-2*margin-icon-value-2*gap
    assert track > 0
print("PASS corrected physical-layout source checks and geometry arithmetic")
