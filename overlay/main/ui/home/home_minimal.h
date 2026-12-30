#pragma once

/**
 * @file home_minimal.h
 * @brief Monoleaf — giao diện tối giản cho Metalio 4 Plus: một thanh 5 biểu tượng
 *        (Thư viện · Đọc · Chép sách · Cài đặt · Chờ) và danh sách sách đọc gần đây.
 *
 * Bật bằng METALIO_MINIMAL_UI. Khi bật, firmware chỉ còn Đọc sách, Chép sách và Cài đặt;
 * các ứng dụng khác (trợ lý AI, việc hằng ngày, hình nền, điện thoại, kho ứng dụng) bị chặn ở
 * mọi lối vào giao diện.
 */
#include <lvgl.h>

#include "infra/monoleaf_config.h"

/** @brief Dựng trang chủ tối giản bên dưới thanh trạng thái. */
void HomeMinimal_Build(lv_obj_t* screen, lv_coord_t status_height);

/** @brief Dừng hẹn giờ và xoá tham chiếu điều khiển; gọi lại nhiều lần vẫn an toàn. */
void HomeMinimal_Stop();

/** @brief Phím ảo / phím cứng ngắn: vk_next mở lại sách đang đọc, vk_prev về đầu danh sách. */
bool HomeMinimal_OnVkKey(const char* key);

/** @brief Phím lật trang (cả giữ lâu) trên trang chủ. */
bool HomeMinimal_OnPageKey(const char* key, bool long_press);

/** @brief Ứng dụng được phép mở trong bản tối giản. */
bool HomeMinimal_AppAllowed(int ui_app_id);

/** @brief English-only UI: keep the legacy call signature for existing call sites. */
const char* HomeMinimal_Text(const char* vi, const char* en, const char* zh);

// Home short-click actions share the same map as the on-screen icons.
bool HomeMinimal_HandleBottomKey(int index);
// Settings > Buttons: adds the three front keys and what each opens on Home.
void HomeMinimal_BuildKeyRows(lv_obj_t* page);

#include <string>
// UI thread only; never reads SD during standby.
bool HomeMinimal_AttachCachedCover(lv_obj_t* parent,const std::string& path,int max_w,int max_h);
// All cover snapshot functions require the display lock; no SD access or decoding.
bool HomeMinimal_AttachStandbyCover(lv_obj_t* parent,const std::string& path,int max_w,int max_h);
// The cover of the book that is being read, enlarged to the frame. False when none is in memory that is sharp enough.
bool HomeMinimal_AttachSleepCover(lv_obj_t* parent,int max_w,int max_h,bool powered_off=false);
void HomeMinimal_ClearStandbyCover();
void HomeMinimal_PinPowerOffCover(bool from_standby);
bool HomeMinimal_AttachPoweredOffCover(lv_obj_t* parent,const std::string& path,int max_w,int max_h);
void HomeMinimal_ClearPowerOffCover();
// The title and author to show for a book, from memory only; the title is the file's name when nothing is known.
void HomeMinimal_BookNames(const std::string& path,std::string& title,std::string& author);

/**
 * @brief At power-on, when the settings are read and before the display exists: a worker gets the cover of Home ready
 *        while the panel, the touch controller and the charger are set up.
 */
void HomeMinimal_PrepareFirstCover();
/**
 * @brief UI task, at power-on only, before the first picture is drawn: wait at most `max_ms` for the cover of Home.
 * @return true when Home has its cover, so that the first picture is the whole page.
 */
bool HomeMinimal_TakeFirstCover(int max_ms);

// UI task: a book is about to be opened. Covers of Home that are being decoded stop; they are asked for again when Home is
// built or with HomeMinimal_PrewarmCover.
void HomeMinimal_PauseCovers();
// Call on UI task after reader first page is presented; no synchronous SD I/O.
void HomeMinimal_PrewarmCover(const std::string& path,const std::string& title,const std::string& author);
// UI task: a book is on screen again after a standby. Asks for its cover when there is none for the next standby.
void HomeMinimal_OnReaderAwake(const std::string& path,const std::string& title,const std::string& author);

// Home style defaults to Minimal; Classic preserves the previous Atelier layout.
bool HomeMinimal_IsClassic();
// One book: a single cover on Home, and a cover grid in the Library.
bool HomeMinimal_IsOneBook();
// UI task: the next Home asks for its cover again, at the size the new style shows.
void HomeMinimal_OnStyleChanged();
// UI task: another sleep screen was chosen. For the cover, the one in memory is loaded again as large as the panel.
void HomeMinimal_OnSleepScreenChanged();
// UI task: the last book is ready to be opened; the first page of the Library is prepared next, without waiting for the
// next look of the timer.
void HomeMinimal_GetReadyNext();
