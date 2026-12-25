#pragma once

#include "ui/common/drawing/display.h"

/**
 * @brief 创建 EPDiy LVGL 显示并画出欢迎页
 * @param cellular_hardware 板级已确认的蜂窝硬件能力
 * @return Display*（LvAdapterEpdiy），由 Board 持有
 */
Display* DisplaySetup_Create(bool cellular_hardware);

/**
 * @brief 标记系统准备完成并刷新顶部状态（无 Display 时为 no-op）
 */
void DisplaySetup_SetSystemReady(Display* display);

/**
 * @brief Monoleaf start screen: hand the leaf to the panel, before LVGL, fonts and Home exist.
 *
 * It refreshes on the panel's own task while the rest of the start goes on, so Home does not come later for it. Needs the
 * settings (imported from the card on a first start). Only a real start passes here, waking from sleep does not.
 */
bool DisplaySetup_ShowStartLeaf();

/** @brief Wait until the refresh of the leaf has ended. @return true when the leaf is on the panel */
bool DisplaySetup_StartLeafShown();
