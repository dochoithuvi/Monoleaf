#pragma once
/**
 * @file monoleaf_first_language.h
 * @brief "Choose your language": shown in place of Home while the screens are in English and nobody has chosen that.
 */
#include <lvgl.h>

/** @brief The page. One tap keeps the language and goes on; leaving with Home or Back keeps English. */
lv_obj_t* MonoleafCreateFirstLanguage();
