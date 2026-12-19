#pragma once

/** @brief Monoleaf status bar preferences (NVS namespace "monoleaf"). */

/** Battery percentage next to the battery icon. Off by default: less to look at while reading. */
bool MonoleafShowBatteryPercent();
void MonoleafSetShowBatteryPercent(bool show);
