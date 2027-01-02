#pragma once

/**
 * @file monoleaf_ui.h
 * @brief Monoleaf option C building blocks: outlined cards, pill buttons, the black pill tab bar.
 *
 * Sizes are given in design units (360 wide), scaled to the panel by MlD().
 */
#include <lvgl.h>
#include "ui/home/monoleaf_fonts.h"

// Visible brand only; firmware identifiers and release asset names remain unchanged.
inline constexpr char kMlWordmark[] = "monoleaf.";
enum class MlTab { Home = 0, Library, Transfer, Settings };

/** @brief Design units (360 px wide) to panel pixels. */
lv_coord_t MlD(int value);

/** @brief Plain rectangle without styles; black or white fill. */
lv_obj_t* MlBox(lv_obj_t* parent, bool black = false);

/** @brief Column container without background; children are laid out top to bottom. */
lv_obj_t* MlColumn(lv_obj_t* parent, int gap_du);

/** @brief Row container without background. */
lv_obj_t* MlRow(lv_obj_t* parent, int gap_du);

/** @brief Outlined card (1.5 du border, 20 du radius) as a column; width = parent width minus margins. */
lv_obj_t* MlCard(lv_obj_t* parent, int pad_du = 16);

/** @brief Text label; width 0 = size to content, otherwise fixed width with the given long mode. */
lv_obj_t* MlLabel(lv_obj_t* parent, const char* text, MlText style, lv_coord_t width = 0,
                  lv_label_long_mode_t mode = LV_LABEL_LONG_DOT, bool inverse = false);

/** @brief Rounded black button with white text (filled) or outlined, height in du. */
lv_obj_t* MlPillButton(lv_obj_t* parent, const char* text, bool filled, int height_du, lv_event_cb_t cb,
                       void* user_data = nullptr);

/** @brief A word that acts as a button: no frame; the caller gives it a finger-sized area. Child 0 is the label. */
lv_obj_t* MlWordButton(lv_obj_t* parent, const char* text, lv_event_cb_t cb, intptr_t arg = 0);

/** @brief Progress bar (grey track drawn as outline, black fill); returns the fill object. */
lv_obj_t* MlProgress(lv_obj_t* parent, lv_coord_t width, int height_du, int permille);

/** @brief Set the fill of a bar made by MlProgress. */
void MlProgressSet(lv_obj_t* fill, int permille);

/** @brief Black pill tab bar centred at the bottom of parent (absolute position). */
lv_obj_t* MlPillNav(lv_obj_t* parent, MlTab active);

/** @brief Run a tab's navigation (from an event, deferred with lv_async_call). */
void MlOpenTab(MlTab tab);

/** @brief "Thứ Bảy, 12 tháng 12" for today, or an empty string when the clock is not set. */
const char* MlTodayText();

/** @brief "1 giờ 23 phút" / "12 phút" / "0 phút". */
void MlFormatDuration(uint32_t seconds, char* out, size_t size);

/** @brief Whether decorative Atelier artwork is hidden by the user. */
bool UiDecorativeArtHidden();

/** @brief Persist the decorative artwork visibility preference. */
bool UiSetDecorativeArtHidden(bool hidden);

void MlAtelierArt(lv_obj_t* parent, bool header, int y);

void MlAtelierSun(lv_obj_t* parent,int x,int y);

/** @brief Compact portrait firmware banner art; right aligned, no title artwork. */
void MlAtelierFirmwareArt(lv_obj_t* parent);
