#pragma once

/**
 * @file monoleaf_epub_import.h
 * @brief Monoleaf: tự tìm file .epub ở bất kỳ đâu trên thẻ nhớ và đưa vào thư viện.
 *
 * Máy không có bộ nhớ trong cho sách: "bộ nhớ máy" chính là thẻ microSD (cũng là ổ USB khi cắm máy tính).
 * Thư viện gốc chỉ đọc thư mục metalio/e-ink/books, nên file chép vào chỗ khác sẽ không hiện ra.
 * Bộ quét này duyệt cả thẻ (bỏ qua thư mục hệ thống) và chuyển các .epub tìm được vào thư mục sách,
 * giữ nguyên tên file; trùng tên thì thêm " (2)", " (3)"…
 */
#include <cstdint>

/**
 * @brief Đặt lịch quét trên luồng Storage nếu thẻ vừa gắn lại hoặc lần quét trước đã quá @p min_interval_ms.
 * @param on_imported gọi trên luồng Storage khi có sách hoặc phông được chuyển vào (số sách, số phông).
 * @return true nếu đã đặt lịch một lần quét mới.
 */
bool MonoleafScheduleEpubImport(uint32_t min_interval_ms, void (*on_imported)(int books, int fonts));
