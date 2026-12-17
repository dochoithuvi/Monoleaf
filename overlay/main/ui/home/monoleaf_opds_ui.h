#pragma once

/**
 * @file monoleaf_opds_ui.h
 * @brief Library › Import › OPDS: saved catalogs, browsing, search and downloads.
 */
#include <lvgl.h>

/** @brief Screen factory for ScreenNavigateTo(); opens the saved catalogs list. */
lv_obj_t* MonoleafOpds_Create();
