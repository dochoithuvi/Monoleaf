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

assert ui_cc.count("if (UiDecorativeArtHidden()) return;") >= 3
font_store = (ROOT / "overlay/main/ui/home/monoleaf_font_store_ui.cc").read_text()
assert "MlAtelierArt(root, true, 0);" in font_store

assert "return !UiDecorativeArtHidden() && Wallpaper_HasStandbySelection();" in standby_screen
assert "if (!UiDecorativeArtHidden()) {" in standby

print("PASS decorative artwork toggle default, Settings wiring, load guards, and Standby fallback")
