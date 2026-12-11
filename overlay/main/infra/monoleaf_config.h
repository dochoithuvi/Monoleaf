#pragma once

/**
 * @file monoleaf_config.h
 * @brief Monoleaf build switches (no dependencies, includable from every layer).
 */

/** 1 = Monoleaf minimal firmware; 0 = stock Cloud Zao behaviour. */
#ifndef METALIO_MINIMAL_UI
#define METALIO_MINIMAL_UI 1
#endif

/** New Monoleaf screens in Vietnamese (1) or English (0, default, matches the stock screens). */
#ifndef METALIO_MINIMAL_UI_VIETNAMESE
#define METALIO_MINIMAL_UI_VIETNAMESE 0
#endif
