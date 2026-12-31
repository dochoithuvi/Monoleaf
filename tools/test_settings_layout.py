"""Settings: one connections page, big rows, and line icons that stay inside their grid. Host check only.
With a file name it also draws the icons, for looking at them."""
from pathlib import Path
import re
import sys

root = Path(__file__).resolve().parents[1] / "overlay/main/ui/apps/settings"
icons = (root / "settings_icons.h").read_text()
screen = (root / "settings_screen.cc").read_text()
common = (root / "settings_common.cc").read_text()

shapes = {}
for name, body in re.findall(r"Stroke (k\w+)\[\] = \{(.*?ML_END)\};", icons, re.S):
    strokes = []
    for kind, args in re.findall(r"ML_(L|A|D|BOX)\(([^)]*)\)", body):
        v = [int(x) for x in args.split(",")]
        if kind == "BOX":
            a, b, c, d = v
            strokes += [("L", [a, b, c, b]), ("L", [c, b, c, d]), ("L", [c, d, a, d]), ("L", [a, d, a, b])]
        else:
            strokes.append((kind, v))
    assert strokes, name
    for kind, v in strokes:
        if kind == "L":
            assert all(10 <= x <= 230 for x in v), (name, v)
        elif kind == "D" or v[3:] == [0, 360]:
            assert all(v[2] + 5 <= x <= 235 - v[2] for x in v[:2]), (name, v)
        else:
            assert all(0 <= x <= 360 for x in v[3:]), (name, v)
    shapes[name] = strokes
used = set(re.findall(r"return (k\w+);", screen[screen.index("TabIcon("):screen.index("static void DrawIcon(")]))
used |= set(re.findall(r"settings_icons::(k\w+)", screen)) - {"kGrid"}
assert used == set(shapes), used ^ set(shapes)
assert "s->kind != Stroke::kEnd" in screen

category = screen[screen.index("static void ShowAtelierCategory(int cat){"):screen.index("static void ShowHome(){")]
buttons, connections = category.split("case kButtonsPage:")[1].split("case kSystemPage:")[0], category.split("case kConnectionsPage:")[1]
assert "LangString_SETTINGS_CATEGORY_CONNECTIONS" in screen and "Wi-Fi & Bluetooth" not in screen
assert "SettingsTab::kPager" in connections and "SettingsTab::kPager" not in buttons, "the page turner is in one place"
assert connections.index("kWifi") < connections.index("kBluetooth") < connections.index("kPager")
# Import has one entry, Languages is only in System, and everything about the buttons is one page.
assert "monoleaf. Drop" not in screen
assert "case SettingsTab::kAbout: case SettingsTab::kPower: case SettingsTab::kDateTime: case SettingsTab::kLanguage:" in screen
system_rows = category.split("case kSystemPage:", 1)[1].split("case kConnectionsPage:", 1)[0]
assert "SettingsTab::kLanguage" in system_rows
preferences = screen.split("auto* preferences = SettingsCreateListGroup", 1)[1].split("SettingsCreateSectionTitle(s_ui.content_page, LangString_SETTINGS_SYSTEM)", 1)[0]
assert "SettingsTab::kLanguage" not in preferences
legacy_system = screen.split("auto* system = SettingsCreateListGroup", 1)[1].split("for (auto* group", 1)[0]
assert "SettingsTab::kLanguage" in legacy_system
language = (root / "settings_language_tab.cc").read_text()
assert language.count("SettingsCreateListRow(group") == 1
assert "LangLanguageAt(i)" in language
assert "LangCurrent()" in language and "LangSetLanguage(code, true)" in language
assert "SettingsScreen::RefreshLanguage();" in language
assert 'LangCurrentName()' in screen
assert 'LangSetLanguage(saved.c_str(), false);' in (root.parents[2] / "assets/lang_home.cc").read_text()
assert 'SettingsCreateListRow(group, choice->name, "", OnLanguageSelected' in language
assert "LV_LABEL_LONG_WRAP" in screen and "ScreenFitLabel" in screen
polish = (root.parents[2] / "assets/locales/pl-PL.inc").read_text()
for text in ("Języki", "Ustawienia", "Połączenia", "Ekran główny i biblioteka", "Zaawansowane ustawienia ekranu"):
    assert text in polish, text
print("PASS language selection: System-only placement, registry autonyms, restored active row and Polish labels")
assert buttons.index("HomeMinimal_BuildKeyRows(page);") < buttons.index("SettingsTab::kHaptic") < buttons.index("SettingsKeysBuild(page);")
assert "return CreateOnCategory<kButtonsPage>();" in screen.split("SettingsScreen::CreateKeys() {", 1)[1].split("\n}", 1)[0]
home = (root.parents[1] / "home/home_minimal.cc").read_text()
assert "HomeMinimal_CreateKeySettings" not in home + screen and home.count('SetInt("atelier_keys"') == 1
assert "lv_timer_create(SaveKeyDraft,1000,nullptr)" in home, "tapping through the choices is one write"
pages = re.search(r"enum AtelierPage:int\{(.*?),kAtelierPageCount\};", screen)[1].split(",")
names = re.search(r"kAtelierCategories\[\]=\{(.*?)\};", screen, re.S)[1].replace("\n", "").replace(" ", "").split(",")
order = re.search(r"constexpr int order\[\]=\{(.*?)\};", screen)[1].split(",")
row_icons = re.search(r"icons\[\]=\{(.*?)\};", screen, re.S)[1].replace("\n", "").replace(" ", "").split(",")
assert len(pages) == len(names) == len(row_icons) and sorted(order) == sorted(pages)
assert dict(zip(pages, names))["kHomePage"] == "&LangString_SETTINGS_CATEGORY_HOME" and dict(zip(pages, row_icons))["kHomePage"] == "settings_icons::kHome"
# One name and one order for a setting, wherever it is shown.
quick = (root.parents[1] / "common/widgets/screen_frontlight.cc").read_text()
sheet = (root.parents[1] / "apps/book/settings/book_settings_sheet.cc").read_text()
refresh_names = "LangString_SETTINGS_REFRESH_CLEAR,LangString_SETTINGS_REFRESH_BALANCED,LangString_SETTINGS_REFRESH_FAST"
assert refresh_names in screen and refresh_names in quick
for text in (screen, sheet):
    assert "LangString_SETTINGS_TEXT_CRISP,LangString_SETTINGS_TEXT_STRONG,LangString_SETTINGS_TEXT_MEDIUM,LangString_SETTINGS_TEXT_LIGHT" in text
    assert "Anti-aliasing" not in text
assert "LangString_SETTINGS_TEXT_EDGES" in screen and "LangString_BOOK_TEXT_EDGES_FAST" in sheet
# 1.8.9: a choice keeps its outline when another one is chosen: ShowChosen only swaps the colors.
choice = screen.split("static lv_obj_t* DisplayChoice(", 1)[1].split("\n}", 1)[0]
assert "lv_obj_set_style_border_width(button," in choice and "lv_obj_set_style_border_color(button,UiColorForeground(),0);" in choice
assert "MlPillButton(" not in screen.replace(choice, ""), "every pill of Settings is made by DisplayChoice"
title = screen.split("static void AtelierTitle(const char* title){", 1)[1].split("\n}", 1)[0]
assert "ScreenFitLabel(s_ui.title" in title and "MlFont(MlText::Page)" in title
assert "ScreenFitLabel(label" in choice and "lv_obj_get_content_width(button)" in choice
assert "LV_EVENT_SIZE_CHANGED" in choice
assert "kRowHeight = UiSy(64)" in common and "UiSy(51)" not in common
assert "std::clamp<int>(left/" in screen
# The first page has the letters and icons of the pages inside: SettingsCreateListRow sets the text, one constant the icons.
first = screen[screen.index("static void ShowHome(){"):].split("#else")[0]
assert "HeroLight" not in first and "AddIcon(row,icons[i],kIconSize);" in first and "kHomeIconSize" not in screen
assert "MlFont(MlText::MetaBold)" in first, "a new version stays marked"

if len(sys.argv) > 1:
    from PIL import Image, ImageDraw
    k, size = 4, 60
    sheet = Image.new("L", (6 * 90 * k, (len(shapes) + 5) // 6 * 90 * k), 255)
    draw = ImageDraw.Draw(sheet)
    for i, strokes in enumerate(shapes.values()):
        ox, oy, w = (i % 6 * 90 + 15) * k, (i // 6 * 90 + 15) * k, 4 * k
        p = lambda x: x * size * k / 240
        for kind, v in strokes:
            if kind == "L":
                draw.line((ox + p(v[0]), oy + p(v[1]), ox + p(v[2]), oy + p(v[3])), fill=0, width=w)
                for x, y in (v[:2], v[2:4]):
                    draw.ellipse((ox + p(x) - w / 2, oy + p(y) - w / 2, ox + p(x) + w / 2, oy + p(y) + w / 2), fill=0)
            else:
                rad = p(v[2]) + (k if kind == "D" else w / 2)
                box = (ox + p(v[0]) - rad, oy + p(v[1]) - rad, ox + p(v[0]) + rad, oy + p(v[1]) + rad)
                draw.ellipse(box, fill=0) if kind == "D" else draw.arc(box, v[3], v[4] if v[4] > v[3] else v[4] + 360, fill=0, width=w)
    sheet.resize((sheet.width // k * 2, sheet.height // k * 2), Image.LANCZOS).save(sys.argv[1])
print("PASS settings: one connections page, large rows and switches, icons inside their grid")

# Light sleep after 1, 2 or 5 minutes; 5 is the default, and a stored value that is no option gives the default.
main = root.parents[2]
header = (main / "sysmgmt/power/policy/power_policy.h").read_text()
policy = (main / "sysmgmt/power/policy/power_policy.cc").read_text()
private = (main / "sysmgmt/power/policy/power_policy_priv.h").read_text()
power = (root / "settings_power_tab.cc").read_text()
assert "kPowerPolicyIdleStandbyOptionsSec[] = {60, 120, BOARD_IDLE_TO_STANDBY_SECONDS};" in header
assert "int power_policy_idle_to_standby_sec = BOARD_IDLE_TO_STANDBY_SECONDS;" in policy
assert "NormalizeIdleStandbySec(settings.GetInt(kIdleStandbyNvsKey, BOARD_IDLE_TO_STANDBY_SECONDS))" in policy
assert "settings.SetInt(kIdleStandbyNvsKey, guard.idle)" in policy and "!idle_ok" in policy
assert "static_cast<int64_t>(power_policy_idle_to_standby_sec) * 1000000LL" in private
assert len(re.search(r'kIdleStandbyNvsKey = "(\w+)"', policy)[1]) <= 15, "NVS key length"
assert "BOARD_IDLE_TO_STANDBY_SECONDS" not in power and "SetIdleToStandbySec(sec)" in power
print("PASS light sleep: 1, 2 or 5 minutes, saved, 5 by default")

# The sleep screen is chosen below the light on Display: Monoleaf, the cover or a picture, from the page that comes back to it.
sleep = screen[screen.index("static void OpenSleepPictures("):screen.index("static void DisplayRefresh(")]
assert "DisplayLight(page);DisplaySleep(page);DisplayRefresh(page);" in screen
assert "ScreenNavigateTo(WallpaperScreen::CreateForReading);" in sleep
assert 'names[]={LangString_SETTINGS_SLEEP_MONOLEAF,LangString_SETTINGS_SLEEP_COVER,LangString_SETTINGS_SLEEP_PICTURE}' in sleep, "in the order of MlSleepScreen"
pick = sleep[sleep.index("static void SelectSleepScreen("):sleep.index("static void DisplaySleep(")]
assert pick.index("Wallpaper_GetStandbyFilename().empty()") < pick.index("MonoleafSetSleepScreen(mode);"), \
    "without a picture the choice waits until one is chosen"
words = (root.parents[2] / "assets/lang_home.cc").read_text()
for name, text in (("WALLPAPER_SET_STANDBY", "Use for sleep"), ("WALLPAPER_STANDBY_ON", "Sleep selected")):
    assert re.search(rf'X\({name}, "[^"]*", "{text}"\)', words), name
empty = re.search(r'X\(WALLPAPER_EMPTY_FMT, "[^"]*", "([^"]*)"\)', words)[1]
assert empty.count("%s") == 1 and len(empty) + len("metalio/e-ink/wallpaper") < 96, "the picker keeps it in 96 bytes"
print("PASS sleep screen: chosen in Settings, Display")
