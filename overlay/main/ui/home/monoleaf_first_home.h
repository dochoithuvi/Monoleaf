#pragma once
/**
 * @file monoleaf_first_home.h
 * @brief "Choose your Home": shown in place of Home until a layout has been chosen once.
 */
#include <lvgl.h>

/** @brief True while no Home layout was ever saved. A failed read of the settings does not count as that. */
bool MonoleafFirstHomeDue();

/** @brief The page. One tap keeps the layout and opens it; leaving with Home or Back keeps Minimal. */
lv_obj_t* MonoleafCreateFirstHome();
