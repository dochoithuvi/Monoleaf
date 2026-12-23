#include "ui/apps/settings/settings_tabs.h"
#include "assets/lang_config.h"
#include "ui/apps/settings/settings_common.h"

void SettingsLanguageTab_Build(lv_obj_t* page) {
    auto* section = SettingsCreateSection(page, LangString_SETTINGS_LANG_TITLE);
    auto* group = SettingsCreateListGroup(section);
    auto* row = SettingsCreateListRow(group, LangString_SETTINGS_LANG_EN_US, "", nullptr, 0, false);
    SettingsSetListRowCurrent(row, true);
}

void SettingsLanguageTab_Reset() {}
