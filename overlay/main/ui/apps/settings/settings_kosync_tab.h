#pragma once

/**
 * @file settings_kosync_tab.h
 * @brief Monoleaf: Settings → KOReader Sync tab.
 */
#include <lvgl.h>

/** @brief Build the KOReader Sync settings page. */
void SettingsKosyncTab_Build(lv_obj_t* page);
/** @brief Close the editor and forget widget pointers when the tab is left. */
void SettingsKosyncTab_Reset();
