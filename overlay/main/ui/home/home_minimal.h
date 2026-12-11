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

#ifndef METALIO_MINIMAL_UI
#define METALIO_MINIMAL_UI 1
#endif

/** Giao diện mới dùng tiếng Anh cho đồng bộ với các trang gốc. Đặt 1 để dùng tiếng Việt. */
#ifndef METALIO_MINIMAL_UI_VIETNAMESE
#define METALIO_MINIMAL_UI_VIETNAMESE 0
#endif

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

/** @brief Chuỗi giao diện theo ngôn ngữ hệ thống: zh-CN → tiếng Trung, còn lại → tiếng Anh (hoặc Việt). */
const char* HomeMinimal_Text(const char* vi, const char* en, const char* zh);
