#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

ui_cc = (ROOT / "overlay/main/ui/home/monoleaf_ui.cc").read_text()
ui_h = (ROOT / "overlay/main/ui/home/monoleaf_ui.h").read_text()
settings = (ROOT / "overlay/main/ui/apps/settings/settings_screen.cc").read_text()
standby = (ROOT / "overlay/main/ui/apps/standby/standby_classic.cc").read_text()
epd = (ROOT / "overlay/main/ui/common/drawing/adapter/epdiy/lv_adapter_epdiy.cc").read_text()

assert 'std::atomic<int> s_decorative_art_hidden{-1};' in ui_cc
assert 'settings.GetBool("art_enabled", true)' in ui_cc
assert 'settings.SetBool("art_enabled", !hidden)' in ui_cc
assert 's_decorative_art_hidden.store' in ui_cc
assert 'hide_decorative_art' not in ui_cc
assert len('art_enabled') <= 15
assert 'bool UiDecorativeArtHidden();' in ui_h
assert 'bool UiSetDecorativeArtHidden(bool hidden);' in ui_h
assert 'SettingsCreateToggle(images,LangString_SETTINGS_DECORATIVE_ART,DisplayDecorativeArt)' in settings
assert 'lv_obj_set_state(decorative,LV_STATE_CHECKED,!UiDecorativeArtHidden())' in settings
assert 'UiSetDecorativeArtHidden(!enabled)' in settings

assert ui_cc.count("if (UiDecorativeArtHidden()) return;") >= 3
assert 'void MlAtelierArt' in ui_cc
assert 'if (!UiDecorativeArtHidden()) {' in standby
assert not (ROOT / 'overlay/main/ui/apps/standby/standby_screen.cc').exists()
assert 'UiDecorativeArtHidden' not in epd

print('PASS decorative artwork toggle, cached preference, and untouched sleep-picture path')
