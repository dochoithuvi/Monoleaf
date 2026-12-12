#pragma once

/**
 * @file monoleaf_library.h
 * @brief Monoleaf: "Thư viện" — every book on the card as a numbered list, six per page (option C).
 */
#include <lvgl.h>

/** @brief Screen factory for ScreenNavigateTo. */
lv_obj_t* MonoleafLibrary_Create();
