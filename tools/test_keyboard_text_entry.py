"""On-screen keyboard (1.5.6): no periodic cleaning flash while typing, fast black/white key updates, wider key hits."""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"

refresh = (ROOT / "ui/common/drawing/adapter/epdiy/epd_refresh.cc").read_text()
assert '#include "epd_text_entry.h"' in refresh
assert "void EpdNoteTextEntry() {\n    text_entry_us.store(esp_timer_get_time());" in refresh
# Typing only postpones the partial-count cleaning; page turns and explicit full refreshes still promote.
promote = re.search(r"bool promote = (.*?);\n", refresh, re.S).group(1)
assert "page_refresh_due || (!typing && partials_before >= refresh_limit)" in promote, promote
assert "profile_full || full || state_unknown" in promote
assert "kTextEntryHoldUs = 3 * 1000 * 1000" in refresh
# Partials keep counting while typing, so the cleaning runs on the first change after the pause.
assert "if (changed > 0 || equalize_black) ++partials;" in refresh

header = (ROOT / "ui/common/drawing/adapter/epdiy/epd_text_entry.h").read_text()
assert "void EpdNoteTextEntry();" in header

policy = (ROOT / "ui/common/drawing/rendering/epd_content_policy.cc").read_text()
assert "bool EpdHasContentRole(lv_obj_t* object)" in policy
assert "void EpdClearContentRole(lv_obj_t* object)" in policy
assert "lv_obj_remove_event_cb(object, Deleted);" in policy

kb = (ROOT / "ui/common/widgets/screen_keyboard.cc").read_text()
light = kb[kb.index("static void LightKey("):kb.index("void ScreenKeyboardKeyboard::Rebuild()")]
assert light.index("EpdNoteTextEntry();") < light.index("PaintKey(btn, true);"), "note the press before drawing it"
assert "EpdSetContentRole(root, EpdContentRole::FastMonochrome);" in kb
assert "lv_obj_set_ext_click_area(btn, (kKbGap + 1) / 2);" in kb
# The input is only made black/white by the keyboard itself, and restored when typing ends.
active = kb[kb.index("static void KeyboardSetActive("):kb.index("static void KeyboardHide(")]
assert "!EpdHasContentRole(input)" in active
assert "EpdSetContentRole(input, EpdContentRole::FastMonochrome);" in active
assert "EpdClearContentRole(input);" in active
assert "session->input_binary = false;" in active
# 1.5.8: one panel update per key. The previous key is restored in the same update that lights the next one, and
# only the last key of a burst switches back alone after a pause; a deleted key is forgotten.
assert "lv_timer_create(UnlightKey, 260" not in kb
assert "kKeyLitIdleMs = 1500" in kb  # longer than the usual gap between two keys
assert light.index("PaintKey(s_lit_key, false);") < light.index("PaintKey(btn, true);")
assert "lv_obj_add_event_cb(btn, ForgetLitKey, LV_EVENT_DELETE, nullptr);" in kb
assert "lv_timer_set_repeat_count(s_unlight_timer, 1);" in light
# Tap offsets are summed and logged every 20 taps (diagnostic for the hit area).
assert 'ESP_LOGI("Kbd", "taps=%d mean_dx=%ld mean_dy=%ld' in kb
# Screens without a text area echo the text in a label. Labels are drawn with grey edges by default, and one grey pixel
# makes the whole update use the slower grey waveform, so each of these labels is black/white too.
for path, label in (("ui/home/monoleaf_library.cc", "s.search_text"), ("ui/home/monoleaf_opds_ui.cc", "s.search_text"),
                    ("ui/home/monoleaf_opds_ui.cc", "s.values[i]"),
                    ("ui/apps/settings/settings_kosync_tab.cc", "s_ui.edit_label")):
    code = re.sub(r"\s+", "", (ROOT / path).read_text())
    assert f"EpdSetContentRole({label},EpdContentRole::FastMonochrome);" in code, (path, label)
# Every caller that passes no text area is in the list above.
callers = {p.relative_to(ROOT).as_posix() for p in ROOT.rglob("*.cc") if re.search(r"ScreenKeyboardCreate\([^,()]*,\s*nullptr", p.read_text())}
assert callers == {"ui/home/monoleaf_library.cc", "ui/home/monoleaf_opds_ui.cc", "ui/apps/settings/settings_kosync_tab.cc"}, callers
# A frame refused because the panel is busy is tried again on the next UI round, except while the screen is frozen.
adapter = (ROOT / "ui/common/drawing/adapter/epdiy/lv_adapter_epdiy.cc").read_text()
timer = adapter.split("static void DisplayRefreshTimer(", 1)[1].split("\n}", 1)[0]
assert "if (!RenderDisplay(" in timer and "!s_freeze_updates.load(" in timer and "lv_timer_ready(timer);" in timer
print("keyboard text entry ok")
