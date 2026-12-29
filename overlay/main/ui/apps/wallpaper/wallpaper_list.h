#pragma once

#include <lvgl.h>

/** @brief 禁止在 LVGL 任务读 NVS：只用内存缓存 / SD 回退；NVS 由后台 hydrate。 */
void RefreshActiveName();

/** @brief 活动壁纸水合完成回调 */
void OnActiveHydrated(void* user);

/** @brief 收集 SD 壁纸文件列表 */
void CollectWallpapers();

/** @brief Monoleaf: read the folder again and stay on the page that is shown, as after a picture was looked at. */
void Wallpaper_ReloadPage();

/**
 * @brief Monoleaf: a picture is opened. The reader of the folder stops, after it has counted the pictures if it has not yet:
 *        the number is what the arrows below the picture go by.
 */
void Wallpaper_PauseDirectory();

/** @brief Monoleaf: open the picture before (-1) or after (1) the one shown, also across pages. False when there is none. */
bool Wallpaper_StepPicture(int delta);

/** @brief Monoleaf: the arrows at the bottom, for the pages of the list and for the pictures one by one. */
void Wallpaper_RefreshPager();

/** @brief 取消目录分页并释放句柄 */
void CancelWallpaperDirectory();

/** @brief 壁纸列表总页数 */
int Wallpaper_ListPageCount();

/** @brief 钳制壁纸列表页码 */
void Wallpaper_ClampListPage();

/** @brief 先拆掉引用 RasterImage 的控件；缩略图缓存在进程内复用，下次进 app 免白屏 */
void DetachRasterUsers();

/** @brief 更新当前网格的勾选框和角标位置，启用状态变化时同步更新角标内容。 */
void RefreshWallpaperOverlays(bool refresh_tips = false);

/** @brief 按缩略图或加载状态刷新一个单元格，后台回填时可标记补充帧。 */
void PaintCellThumb(int index, bool details = false);

/** @brief 重建壁纸列表当前页 */
void RebuildListPage();

/** @brief 合并壁纸翻页请求并提交页面切换。 */
void RequestWallpaperListRebuild();

/** @brief 提交壁纸应用的页面切换，面板按当前设置选择过渡。 */
void Wallpaper_RequestPageRefresh();

/** @brief 构建列表主体 */
void BuildListBody(lv_obj_t* scr, lv_coord_t status_h);

/** @brief 作废在飞缩略图解码，丢弃尚未开始的队列。 */
void CancelThumbFill();

/** @brief 后台逐张解码当前页缺的缩略图。 */
void ScheduleThumbFill();
