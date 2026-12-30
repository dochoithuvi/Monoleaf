#include "ui/apps/settings/settings_tabs.h"
#include "assets/lang_config.h"
#include "ui/apps/settings/settings_common.h"
#include "ui/apps/settings/settings_screen.h"
#include <cstdint>
#include <cstring>

namespace {
void OnLanguageSelected(lv_event_t* event) {
    const auto* code = static_cast<const char*>(lv_event_get_user_data(event));
    if (LangSetLanguage(code, true)) {
        SettingsScreen::RefreshLanguage();
    }
}
}

void SettingsLanguageTab_Build(lv_obj_t* page) {
    auto* section = SettingsCreateSection(page, LangString_SETTINGS_TAB_LANGUAGE);
    auto* group = SettingsCreateListGroup(section);
    for (size_t i = 0; const auto* choice = LangLanguageAt(i); ++i) {
        const char* code = choice->code;
        auto* row = SettingsCreateListRow(group, choice->name, "", OnLanguageSelected,
                                          reinterpret_cast<intptr_t>(const_cast<char*>(code)), false);
        SettingsSetListRowCurrent(row, std::strcmp(LangCurrent(), code) == 0);
    }
}

void SettingsLanguageTab_Reset() {}
