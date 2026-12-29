#pragma once
/**
 * @file settings_icons.h
 * @brief Monoleaf: line icons of the Settings rows, drawn at any size (the icon font has one size, 30 px).
 *        A 24 x 24 grid in tenths. No LVGL here, so tools/test_settings_layout.py checks and draws them on the host.
 */
#include <cstdint>

namespace settings_icons {

struct Stroke {
    enum Kind : uint8_t { kEnd, kLine, kArc, kDot } kind;
    int16_t a, b, c, d, e;  // line: x1 y1 x2 y2; arc: cx cy r from to (degrees, clockwise from the right); dot: cx cy r
};

inline constexpr int kGrid = 240;
#define ML_L(x1, y1, x2, y2) {Stroke::kLine, x1, y1, x2, y2, 0}
#define ML_A(x, y, r, from, to) {Stroke::kArc, x, y, r, from, to}
#define ML_D(x, y, r) {Stroke::kDot, x, y, r, 0, 0}
#define ML_BOX(x1, y1, x2, y2) ML_L(x1, y1, x2, y1), ML_L(x2, y1, x2, y2), ML_L(x2, y2, x1, y2), ML_L(x1, y2, x1, y1)
#define ML_END {Stroke::kEnd, 0, 0, 0, 0, 0}

inline constexpr Stroke kWifi[] = {ML_A(120, 190, 150, 225, 315), ML_A(120, 190, 100, 225, 315),
                                   ML_A(120, 190, 50, 225, 315), ML_D(120, 190, 14), ML_END};
inline constexpr Stroke kBluetooth[] = {ML_L(65, 70, 170, 170), ML_L(170, 170, 120, 220), ML_L(120, 220, 120, 20),
                                        ML_L(120, 20, 170, 70), ML_L(170, 70, 65, 170), ML_END};
inline constexpr Stroke kSignal[] = {ML_L(40, 200, 40, 170), ML_L(93, 200, 93, 130), ML_L(146, 200, 146, 85),
                                     ML_L(200, 200, 200, 40), ML_END};
inline constexpr Stroke kPager[] = {ML_BOX(70, 25, 170, 215), ML_L(95, 95, 120, 65), ML_L(120, 65, 145, 95),
                                    ML_L(95, 145, 120, 175), ML_L(120, 175, 145, 145), ML_END};
inline constexpr Stroke kHome[] = {ML_L(25, 120, 120, 35), ML_L(120, 35, 215, 120), ML_L(55, 95, 55, 205),
                                   ML_L(55, 205, 185, 205), ML_L(185, 205, 185, 95), ML_L(100, 205, 100, 145),
                                   ML_L(100, 145, 140, 145), ML_L(140, 145, 140, 205), ML_END};
inline constexpr Stroke kSun[] = {ML_A(120, 120, 48, 0, 360), ML_L(120, 20, 120, 45), ML_L(120, 195, 120, 220),
                                  ML_L(20, 120, 45, 120), ML_L(195, 120, 220, 120), ML_L(49, 49, 67, 67),
                                  ML_L(173, 173, 191, 191), ML_L(49, 191, 67, 173), ML_L(173, 67, 191, 49), ML_END};
inline constexpr Stroke kButtons[] = {ML_BOX(45, 20, 195, 220), ML_L(45, 165, 195, 165), ML_D(80, 193, 12),
                                      ML_D(120, 193, 12), ML_D(160, 193, 12), ML_END};
inline constexpr Stroke kSync[] = {ML_A(120, 120, 85, 200, 335), ML_A(120, 120, 85, 20, 155), ML_L(197, 45, 197, 84),
                                   ML_L(197, 84, 158, 84), ML_L(43, 195, 43, 156), ML_L(43, 156, 82, 156), ML_END};
inline constexpr Stroke kImport[] = {ML_L(120, 25, 120, 150), ML_L(75, 105, 120, 150), ML_L(165, 105, 120, 150),
                                     ML_L(35, 150, 35, 205), ML_L(35, 205, 205, 205), ML_L(205, 205, 205, 150), ML_END};
inline constexpr Stroke kInfo[] = {ML_A(120, 120, 95, 0, 360), ML_L(120, 110, 120, 170), ML_D(120, 74, 13), ML_END};
inline constexpr Stroke kUpdate[] = {ML_A(120, 120, 95, 0, 360), ML_L(120, 172, 120, 72), ML_L(80, 112, 120, 72),
                                     ML_L(160, 112, 120, 72), ML_END};
inline constexpr Stroke kFont[] = {ML_L(40, 45, 200, 45), ML_L(120, 45, 120, 200), ML_L(40, 45, 40, 80),
                                   ML_L(200, 45, 200, 80), ML_L(90, 200, 150, 200), ML_END};
inline constexpr Stroke kVibrate[] = {ML_BOX(78, 35, 162, 205), ML_L(45, 85, 45, 155), ML_L(195, 85, 195, 155),
                                      ML_L(15, 105, 15, 135), ML_L(225, 105, 225, 135), ML_END};
inline constexpr Stroke kTap[] = {ML_A(110, 80, 60, 150, 30), ML_L(90, 150, 90, 80), ML_A(110, 80, 20, 180, 360),
                                  ML_L(130, 80, 130, 125), ML_L(130, 125, 195, 145), ML_L(195, 145, 185, 215),
                                  ML_L(185, 215, 100, 215), ML_L(100, 215, 55, 155), ML_L(55, 155, 90, 150), ML_END};
inline constexpr Stroke kPower[] = {ML_A(120, 130, 85, 310, 230), ML_L(120, 25, 120, 120), ML_END};
inline constexpr Stroke kGlobe[] = {ML_A(120, 120, 95, 0, 360), ML_L(25, 120, 215, 120), ML_A(240, 120, 158, 143, 217),
                                    ML_A(0, 120, 158, 323, 37), ML_END};
inline constexpr Stroke kClock[] = {ML_A(120, 120, 95, 0, 360), ML_L(120, 60, 120, 120), ML_L(120, 120, 165, 145), ML_END};
inline constexpr Stroke kLog[] = {ML_BOX(45, 25, 195, 215), ML_L(80, 80, 160, 80), ML_L(80, 120, 160, 120),
                                  ML_L(80, 160, 130, 160), ML_END};

inline constexpr Stroke kPicture[] = {ML_BOX(25, 45, 215, 195), ML_A(80, 95, 18, 0, 360), ML_L(25, 175, 95, 125),
                                      ML_L(95, 125, 125, 150), ML_L(125, 150, 165, 105), ML_L(165, 105, 215, 155), ML_END};

inline constexpr Stroke kBook[] = {ML_BOX(50, 25, 190, 215), ML_L(82, 25, 82, 215), ML_L(110, 75, 162, 75),
                                   ML_L(110, 110, 162, 110), ML_END};

#undef ML_L
#undef ML_A
#undef ML_D
#undef ML_BOX
#undef ML_END

}  // namespace settings_icons
