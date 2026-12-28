#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

ui_cc = (ROOT / "overlay/main/ui/home/monoleaf_ui.cc").read_text()
ui_h = (ROOT / "overlay/main/ui/home/monoleaf_ui.h").read_text()
settings = (ROOT / "overlay/main/ui/apps/settings/settings_screen.cc").read_text()
standby = (ROOT / "overlay/main/ui/apps/standby/standby_classic.cc").read_text()
standby_screen = (ROOT / "overlay/main/ui/apps/standby/standby_screen.cc").read_text()

assert 'GetBool("art_enabled", true)' in ui_cc
assert 'SetBool("art_enabled", !hidden)' in ui_cc
assert 'hide_decorative_art' not in ui_cc
assert len('art_enabled') <= 15
assert 'bool UiDecorativeArtHidden();' in ui_h
assert 'bool UiSetDecorativeArtHidden(bool hidden);' in ui_h
assert 'SettingsCreateToggle(images,"Decorative artwork",DisplayDecorativeArt)' in settings
assert 'lv_obj_set_state(decorative,LV_STATE_CHECKED,!UiDecorativeArtHidden())' in settings
assert 'UiSetDecorativeArtHidden(!enabled)' in settings

for relative in (
    "overlay/main/ui/apps/settings/settings_about_tab.cc",
    "overlay/main/ui/apps/settings/settings_kosync_tab.cc",
    "overlay/main/ui/apps/settings/settings_screen.cc",
    "overlay/main/ui/apps/standby/standby_classic.cc",
    "overlay/main/ui/home/monoleaf_library.cc",
    "overlay/main/ui/home/monoleaf_opds_ui.cc",
    "overlay/main/ui/home/monoleaf_ui.cc",
):
    assert "UiDecorativeArtHidden()" in (ROOT / relative).read_text(), relative

assert "return !UiDecorativeArtHidden() && Wallpaper_HasStandbySelection();" in standby_screen
assert standby.count("UiDecorativeArtHidden()") >= 3

print("PASS decorative artwork toggle default, Settings wiring, load guards, and Standby fallback")
