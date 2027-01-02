from pathlib import Path
root = Path(__file__).resolve().parents[1] / "overlay/main"
panel = (root / "ui/common/widgets/screen_frontlight.cc").read_text()
touch = (root / "ui/common/drawing/adapter/epdiy/lv_adapter_epdiy_touch.cc").read_text()
sheet = (root / "ui/apps/book/settings/book_settings_sheet.cc").read_text()
home = (root / "ui/home/home_screen.cc").read_text()
frontlight_header = (root / "ui/common/widgets/screen_frontlight.h").read_text()
assert "ScreenIsHome()" not in panel
assert "s_home_settings" not in panel
assert "ScreenFrontlightSetHomeSettingsAction" not in panel+home+frontlight_header
assert "UiOpenApp(UiAppId::Settings)" in panel
assert "const int settings_h=seg_h+gap;" in panel
assert "LV_EVENT_RESOLUTION_CHANGED" in panel
assert "s_ui.width=LV_HOR_RES" in panel and "s_ui.height=LV_VER_RES" in panel
assert "QuickSettingsResolutionChanged" in panel and "ScreenFrontlightShow();" in panel
for token in ("ScreenCreateStatusBar(root, true)", "NetworkWifiToggle()", "BlePageTurnerSetEnabled", "light.target_brightness()", "light.warmth()", "LV_SLIDER_ORIENTATION_HORIZONTAL", "EpdSetRefreshProfile", "EpdSetFullRefreshCount", "SaveLight()", "s_window_modal.Bind", "ScreenFrontlightOwnsDrag"):
    assert token in panel, token
assert "kQuickCatPawImage" not in panel
assert "origin.y>=DisplayUiLogH()-UiSy(72)" in touch
assert "origin.y>UiSy(84)" in touch
assert "ScreenReaderFontGesture(true)" in touch
assert "ui/apps/book/" not in touch
assert "OpenReadFontSettings();" in (root / "ui/apps/book/book_screen.cc").read_text()
assert "ScreenFrontlightOwnsDrag(origin.x, origin.y)" in touch
quick = sheet.split("static void AtelierQuickSettings",1)[1].split("static void BuildSheetSettings",1)[0]
for token in ("BookTextOption::LineGap", "BookReaderPrefsMarginPreset", "SheetTextLook", "kAtelierAdvanced"):
    assert token in quick
assert "AddSwitchRow" not in quick
print("PASS quick-control state wiring and edge gesture/reader control source checks")

# 1.3.1: icon-only tab bar (Contents, Fonts, Marks, Settings) drawn with crisp box strokes.
assert "SheetGlyph::Contents,SheetGlyph::Fonts,SheetGlyph::Bookmark,SheetGlyph::Settings" in sheet
nav = sheet.split("// Icon-only tabs", 1)[1].split("lv_obj_update_layout(body);", 1)[0]
assert "SheetLabel" not in nav and "names[" not in nav
assert "AtelierSlider(left,LangString_BOOK_SIZE,kAdjustFont" in sheet and "AtelierSlider(right,LangString_BOOK_WEIGHT" in sheet
assert "std::max(ScreenMeasureTextWidth(font,LangString_BOOK_SIZE)," in sheet
assert "ScreenMeasureTextWidth(font,LangString_BOOK_WEIGHT))+UiSx(8)" in sheet
assert "BuildAtelierFontFamilies(body)" in sheet
assert "kAtelierMarginSlider" in sheet
assert "BookmarkDeleteOne" in sheet
# 1.4.2: only the font tab is a half sheet; contents, bookmarks and settings fill the screen.
# 1.7.9: it is higher by the one more slider, so that the list of fonts keeps its rows.
assert "if(standard) desired=st.settings.reader_tab!=1?LV_VER_RES" in sheet
assert ":LV_HOR_RES>LV_VER_RES?LV_VER_RES*72/100:LV_VER_RES/2+AtelierSliderHeight()+UiSy(8);" in sheet
assert "atelier_quick" not in sheet
# 1.4.2: settings detail pages go back to More settings, and "Advanced settings" is gone.
assert "bool ReadingSettingsPageBack()" in sheet and '"Advanced settings"' not in sheet
assert "st.settings.reader_settings_page = kAtelierAdvanced;" in sheet
vk = (root / "ui/apps/book/book_vk.cc").read_text()
assert vk.count("{ ReadingSettingsPageBack(); }") == 2 and "SelectReadingSheetTab(3); });" not in vk
# 1.4.2: - / + are solid bars on large buttons, never lv_line or font glyphs.
step = sheet.split("static void AddStepGlyph(lv_obj_t* button,int delta,int box_h){",1)[1].split("static void StepButtonEnable",1)[0]
assert "lv_line" not in step and "SheetBox(button" in step
num = sheet.split("static void AddNumericRow",1)[1].split("static void OnMarginSide",1)[0]
assert "AddStepGlyph(dec, -1" in num and "AddStepGlyph(inc, 1" in num and "LangString_BOOK_DECREASE" not in num
assert "AtelierStepButton(row,button_w,button_h,-1" in sheet
# 1.4.2: TOC fills the screen with more rows per page.
assert "UiLayoutCount(list_height, minimum_row, 0, 40)" in sheet

# Physical 1.0.11 photographs exposed reversed upstream asset names, a
# duplicate size row and overlaid arrows. Guard the corrected layout wiring.
# Native-resolution paths shared between tiles and slider icons.
for glyph in ("Wifi","Signal","Bluetooth","Sun","Refresh","Lock","Moon"):
    assert f"Glyph::{glyph}" in panel
assert "quick_action_glyphs::Rasterize(glyph,size,stride,asset->pixels)" in panel
assert "LV_COLOR_FORMAT_A8" in panel and "transform_scale" not in panel
assert "font_awesome" not in panel
assert "QuickIconColor(s_ui.light_icon" in panel and "QuickIconColor(s_ui.pager_icon" in panel
assert "QuickIcon(row" in panel and "LV_ALIGN_RIGHT_MID,0,0" in panel
assert "static lv_color_t QuickTile() { return UiColorBackground(); }" in panel
assert "s_ui.light_value[i]!=values[i]" in panel
assert "s_ui.refresh_count!=count" in panel
assert "old.phase==view.phase && old.enabled==view.enabled" in panel
assert "ScreenFrontlightApplyNetworkView(const monoleaf_network::View& view)" in panel
assert "lv_timer_create(RefreshWifi" not in panel
assert "lv_obj_get_parent(status.network_label),LV_OBJ_FLAG_HIDDEN" not in panel
assert 'src/misc/cache/instance/lv_image_cache.h' in panel
assert 'src/misc/cache/instance/lv_image_header_cache.h' in panel
adapter=(root/"ui/common/drawing/adapter/epdiy/lv_adapter_epdiy.cc").read_text()
update=adapter.split("void LvAdapterEpdiy::UpdateStatusBar(bool update_all)",1)[1].split("void LvAdapterEpdiy::BindStatusBar",1)[0]
assert update.count("monoleaf_network::ReadView()")==1
assert "monoleaf_network::Icon(network_view)" in update
assert "monoleaf_network::BusyText(network_view)" in update
assert "ScreenFrontlightApplyNetworkView(network_view)" in update
assert "board.GetNetworkStatus()" not in update
assert "light_status" not in panel and "wifi_status" not in panel
# 1.0.13 device photos: light-grey fills vanished. The panel must be tagged
# grey-capable and every grey control must carry a dark edge as a fallback.
# 1.4.5: black/white Quick Control, fast DU updates while dragging.
# Sharp UI text is inherited by the panel; do not force a monochrome subtree.
assert "EpdContentRole::FastMonochrome" not in panel and "0xe2e2e2" not in panel
assert "RequestFullOnNextCommit()" not in panel
assert "EpdContentRole::FastMonochrome" not in adapter
assert "QuickMuted" not in panel
assert "lv_obj_set_style_border_color(obj,QuickEdge(),0)" in panel
assert "lv_obj_set_style_border_color(slider,QuickEdge(),LV_PART_MAIN)" in panel
assert "lv_obj_set_style_border_width(slider,3,LV_PART_KNOB)" in panel
assert "LV_OPA_TRANSP,LV_PART_KNOB" not in panel
# Card closes with a rule; captions sit in their own lane below the icon.
assert "lv_obj_set_style_border_side(panel,LV_BORDER_SIDE_BOTTOM,0)" in panel
assert "const int icon_lane=std::max(1,tile_h-caption_lane);" in panel
assert "TileCaption(" in panel
assert "y+(row_h-32)/2" not in panel
fonts = sheet.split("static void BuildSheetFonts",1)[1].split("static bool RefreshSheetFontControls",1)[0]
assert "auto* footer=SheetBox(body,width,pager_height)" in fonts
assert "AddNumericRow" not in fonts
assert "AtelierSlider(body,LangString_BOOK_SIZE,kAdjustFont" in fonts
assert "⌄" not in sheet and "↕" not in sheet and "↔" not in sheet
# Independent arithmetic checks of the fixed lanes at 470 portrait/landscape.
for width, height in ((684,1216),(1216,684)):
    gap, margin, status = 14, 28, 55
    row = min(94,(height-status-5*gap)//4)
    assert 4*row+5*gap <= height-status
    tile = (width-2*margin-3*gap)//4
    assert margin+4*tile+3*gap <= width-margin
    icon, value = 60, 86
    track = width-2*margin-icon-value-2*gap
    assert track > 0
print("PASS corrected physical-layout source checks and geometry arithmetic")

assert 'const int pages[] = {kSettingsRotation, kSettingsFooter,  kSettingsTapZones,  kSettingsBackground,' in sheet  # 4 x 2 cards
assert '"Page turn"' in (root/"assets/lang_home.cc").read_text()
assert "landscape ? 4 : 2" in sheet
assert "family && family->size()==1" in sheet
assert "if(!st.settings.font_multi){BuildAtelierFontFamilies(body);return;}" in sheet
assert "BookReaderPrefsSetMarginPreset(value)" in sheet
assert "kBookmarkRemoveOne" in sheet
assert "lv_obj_set_style_bg_color(row,current?AtelierMuted()" in sheet
# 1.0.14 reader sheet: grey-capable, clean tab switch, vector icons, compact pagers.
# 1.4.5: the whole reader panel updates with the fast black/white waveform.
assert ("EpdSetContentRole(sheet, MonoleafUiAntialias() ? EpdContentRole::ApplicationImage : "
        "EpdContentRole::Monochrome)") in sheet
assert "static lv_color_t AtelierMuted(){return lv_color_hex(0xffffff);}" in sheet
assert "display->RequestFullOnNextCommit();" not in sheet.split("void SelectReadingSheetTab",1)[1].split("bool CancelBookmarkMultiSelection",1)[0]
assert "LangString_BOOK_MORE_SETTINGS" in sheet and '"..."' not in sheet
assert '"Aa B"' not in sheet and "FontStyleLabel(name)" in sheet
assert "s_toc_page_label" in sheet and "AtelierChevron(footer" in sheet
assert "lv_obj_check_type(slider,&lv_slider_class)" in sheet

# Match the physical drawable area (684x1216 less 2 px inset on every edge).
# The compact font body reserves separate family, pager, style and size lanes.
for w,h in ((680,1212),(1212,680)):
    sx=lambda n:(n*680+240)//480
    sy=lambda n:(n*1212+400)//800
    nav=min(sy(48),h//7)+4
    header=sy(30)
    sheet_h=h*(50 if w<h else 72)//100
    body=sheet_h-nav-header-2*sy(4)-4
    for caption_height in (24,30,36):
        row=max(sy(40),caption_height+sy(12))
        size=max(sy(56),caption_height+sy(20))
        pager=max(sy(34),caption_height+sy(6))
        gap=sx(8)
        list_h=body-row-size-pager-3*sy(8 if w<h else 3)
        rows=3 if w<h else 2
        card=(list_h+gap)//rows-gap
        assert card>=row and rows*card+(rows-1)*gap<=list_h
        usable=w-8-2*sx(16)
        track=usable-2*min(sx(60),size)-sx(48)-3*sx(12)
        assert track>0
print("PASS reserved compact bottom-sheet geometry at portrait/landscape sizes")


# Execute real native-resolution rasterizer with padded rows, both panel sizes,
# and a monochrome threshold. Require solid cores, transparent background,
# coverage AA edges, and no clipping or writes outside the destination.
import subprocess
import tempfile
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "quick-icons-test"
    subprocess.run(["g++","-std=c++17","-O2","-Wall","-Wextra","-Werror",
                    "-I",str(root / "ui/common/drawing/rendering"),
                    str(Path(__file__).with_name("test_quick_icons.cc")),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
    subprocess.run(["g++","-std=c++17","-O2","-Wall","-Wextra","-Werror",
                    "-I",str(root / "ui/common/drawing/rendering"),
                    str(Path(__file__).with_name("test_network_view.cc")),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
