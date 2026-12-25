#pragma once
#include <stdbool.h>

/**
 * @brief 在网络初始化前复位 FT6336U、按需升级固件并设置中断模式
 * @return 芯片可用于触摸采样时返回 true
 * @note Monoleaf 1.7.7: from CloudZao 2.0.94. One reset instead of two on every start; a chip that does not answer is
 *       reset and asked again, and one that answers with other numbers than expected is still used, as before
 */
bool TouchFirmware_PrepareOnBoot();
