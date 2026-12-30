#pragma once

#include <cstddef>
#include <string>
#include <lvgl.h>

/** @brief 异步刷新字体列表，可在打开时定位当前字体所在页 */
void StartReadFontScan(bool locate_current = false);

/** @brief Monoleaf: read the list for the Fonts sheet while another page of the reading menu is open. */
void PrepareReadFontList();

/** @brief Monoleaf: the folders changed (font added or removed): do not show the kept list again. */
void ForgetReadFontList();

/** @brief Monoleaf: the page of the list with the font in use is in memory: the Fonts sheet needs no card to be drawn. */
bool ReadFontListKept();

/** @brief Monoleaf: the sheet was built; its first picture does not have to wait for the list any more. */
void ReadFontListShown();

/** @brief 作废字体扫描并清理未发布结果，后台任务自行收尾。 */
void CancelReadFontScan();

/** @brief Monoleaf: another tab than the fonts is shown. A list that is still being read for the Fonts tab goes on. */
void LeaveReadFontList();

/** @brief 当前选中字体在列表中的下标 */
int CurrentFontIndex();

/** @brief 字体列表总页数 */
int FontListPageCount();

/** @brief 格式化字体列表名称，去掉字体扩展名并保证 UTF-8 完整；显示省略由控件处理。 */
void FormatFontListName(const std::string& file, char* out, size_t out_len);

/** @brief 退出字体多选模式 */
void ExitFontMultiMode(bool paint);

/** @brief 进入字体多选 */
void EnterFontMultiModeSelect(int idx);

/** @brief 刷新字体多选底栏 */
void RefreshFontMultiFooter();

/** @brief 字体项是否已选 */
bool FontItemSelected(int idx);

/** @brief 已选字体数量 */
int FontSelectedCount();

/** @brief 切换字体项选中 */
void ToggleFontItemSelected(int idx);

/** @brief 字体多选取消 */
void OnFontMultiCancel(lv_event_t* e);

/** @brief 字体多选全选/反选 */
void OnFontMultiSelectAll(lv_event_t* e);

/** @brief 字体多选批量移除 */
void OnFontMultiRemove(lv_event_t* e);

/** @brief 设置卡字体项长按 */
void OnSheetFontLongPressed(lv_event_t* e);

/** @brief 设置卡点选字体 */
void OnSheetFontSelect(lv_event_t* e);
