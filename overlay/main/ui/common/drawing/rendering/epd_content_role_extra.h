#pragma once
#include <lvgl.h>

// Monoleaf: query and remove an explicit content role (see epd_content_policy.h).

/** @brief True when the object itself has an explicit content role. */
bool EpdHasContentRole(lv_obj_t* object);

/** @brief Remove the object's own explicit role; it then follows its parents or the default again. */
void EpdClearContentRole(lv_obj_t* object);
