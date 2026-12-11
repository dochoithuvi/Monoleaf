# Monoleaf

Firmware đọc sách tối giản cho **Metalio E-Ink 4 Plus**, dựa trên firmware gốc của Cloud Zao.

Repo này **không chứa toàn bộ mã nguồn**. Nó chỉ chứa những file đã sửa hoặc thêm (thư mục `overlay/`).
Khi build, GitHub Actions tải firmware gốc của Cloud Zao
([CloudZao/Metalio-E-INK4-Plus](https://github.com/CloudZao/Metalio-E-INK4-Plus), giấy phép MIT,
commit `6ef40d7`, bản v2.0.90), chép `overlay/` đè lên rồi build bằng ESP-IDF 6.1 cho ESP32-S31.

## Giao diện

Theo bản thiết kế 5 biểu tượng:

| Biểu tượng | Việc làm |
| --- | --- |
| Sách (đang chọn) | Trang chủ = Thư viện: tối đa 4 cuốn đọc gần đây, % và thanh tiến độ, nút **Tất cả sách** mở kệ sách gốc |
| Aa | Đọc tiếp cuốn gần nhất |
| Mây | Chép sách (Wi-Fi / USB / đẩy từ đám mây của firmware gốc) |
| Bánh răng | Cài đặt gốc |
| Trăng | Vào màn hình chờ |

- Màn hình chờ mới: chữ MONOLEAF, ngày cỡ lớn, một câu ngắn, thẻ **Đang đọc** với % tiến độ. Không hiện đồng hồ vì màn
  E-Ink đóng băng khi chờ, giờ sẽ sai ngay.
- Trên trang chủ: nút **trang sau** = đọc tiếp, nút **trang trước** = mở kệ sách.
- Toàn bộ giao diện bằng tiếng Anh, đồng bộ với các trang gốc (máy đặt tiếng Trung thì hiện tiếng Trung).
  Muốn bật tiếng Việt cho trang chủ và màn hình chờ: build với `-DMETALIO_MINIMAL_UI_VIETNAMESE=1`.

## Đã bỏ

Trợ lý AI Baiwen, Việc hằng ngày, Hình nền, Gọi điện 4G, Kho ứng dụng, WorkBuddy: mọi lối vào giao diện
đều bị chặn (`UiOpenApp` từ chối, giữ BOOT không còn mở AI, phím gán "Mở AI" không làm gì).
Mã của chúng vẫn được biên dịch để không phá phần lõi; các dịch vụ nền (đồng bộ việc hằng ngày, kích hoạt
tài khoản đám mây) vẫn chạy như bản gốc.

## File đã sửa

| File | Thay đổi |
| --- | --- |
| `main/ui/home/home_minimal.h/.cc` | Mới: trang chủ tối giản |
| `main/ui/home/home_screen.cc` | Dựng trang chủ tối giản thay lưới ứng dụng |
| `main/ui/application_ui.cc` | Chỉ cho mở Đọc sách, Chép sách, Cài đặt |
| `main/ui/apps/assistant/assistant_screen.cc` | `RequestOpen()` không làm gì |
| `main/ui/apps/book/book_screen.h/.cc` | Thêm `BookScreen::CreateForPath()` để mở sách từ trang chủ |
| `main/ui/apps/book/book_vk.cc` | Giữ BOOT trong khi đọc không mở AI |
| `main/ui/apps/standby/standby_classic.cc` | Màn hình chờ tối giản |

Tắt cả bản tối giản: thêm `-DMETALIO_MINIMAL_UI=0` khi build.

## Tải và nạp

1. Vào tab **Actions** của repo, mở lần chạy mới nhất của **Monoleaf**, tải artifact `monoleaf`.
2. Giải nén, lấy `monoleaf-full-<mã>.bin` (bản gộp đầy đủ, nạp ở địa chỉ `0x0`).
3. Cắm máy vào máy tính bằng cáp USB-C, rồi:

```bash
pip install esptool
esptool --chip esp32s31 --port <cổng> write-flash 0x0 monoleaf-full-<mã>.bin
```

Muốn giữ cài đặt (Wi-Fi, ngôn ngữ…), chỉ nạp phần ứng dụng:

```bash
esptool --chip esp32s31 --port <cổng> write-flash 0xd000 ota_data_initial.bin 0x80000 Metalio-E-Ink4-Plus.bin
```

Nạp bản gộp ghi đè cả phân vùng phông chữ và có thể xoá cài đặt lưu trong máy (Wi-Fi, ngôn ngữ…), nhưng **không đụng tới thẻ nhớ** (sách, tiến độ đọc, phông trên thẻ vẫn giữ).
Muốn quay về firmware gốc: nạp lại file `metalio-e-ink4-plus.bin` từ repo Cloud Zao theo cùng cách.

> Bản này mới build được, **chưa chạy thử trên máy thật**. Hãy sao lưu thẻ nhớ trước khi nạp.

## Giấy phép

Phần của Monoleaf (thư mục `overlay/` và workflow) theo GPL-3.0, xem `LICENSE`.
Firmware gốc là của Cloud Zao, giấy phép MIT, xem `NOTICE.md`.
