#pragma once

/**
 * @file image_resample.h
 * @brief Monoleaf: area-averaged (box filter) downscaling of L8 images.
 *
 * The stock decoders shrink images by picking one source pixel per destination pixel (nearest neighbour). Rows and
 * columns in between are dropped, so cover lettering turns jagged and halftones or fine hatching produce moire.
 * Here every source pixel contributes to the destination pixels it overlaps, weighted by the overlapping area.
 *
 * Header-only and free of firmware dependencies, so the host tests compile exactly this code.
 * Flat areas are reproduced exactly: a white margin stays 255 and solid black stays 0.
 */

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>

// Clang does not support GCC's optimize attribute in host builds.
#if defined(__GNUC__) && !defined(__clang__)
#define MONOLEAF_RESAMPLE_OPTIMIZE_O3 __attribute__((optimize("O3")))
#else
#define MONOLEAF_RESAMPLE_OPTIMIZE_O3
#endif
// A small function that a loop above calls for each pixel. Without this it stays a real call where the file has an
// optimize pragma of its own, as image_stream.cc does: the compiler takes the two for functions of different settings.
#if defined(__GNUC__)
#define MONOLEAF_PIXEL_INLINE __attribute__((always_inline))
#else
#define MONOLEAF_PIXEL_INLINE
#endif

/**
 * @brief Exact unsigned division by a divisor chosen at run time, using one multiplication per division.
 * Valid for numerators below 2^29 and divisors from 1 to 2^20 (Granlund and Montgomery, round-up method).
 */
struct ImageReciprocal {
    uint32_t multiplier = 1;  // ceil(2^shift / divisor), at most 2^30
    uint32_t shift = 0;       // 29 + ceil(log2(divisor))

    static ImageReciprocal For(uint32_t divisor) {
        uint32_t bits = 0;
        while ((uint32_t{1} << bits) < divisor) {
            ++bits;
        }
        ImageReciprocal value;
        value.shift = 29 + bits;
        value.multiplier = static_cast<uint32_t>(((uint64_t{1} << value.shift) + divisor - 1) / divisor);
        return value;
    }

    MONOLEAF_PIXEL_INLINE uint32_t Divide(uint32_t numerator) const {
        return static_cast<uint32_t>((static_cast<uint64_t>(numerator) * multiplier) >> shift);
    }
};

/**
 * @brief Streaming area-average downscaler: feed source rows top to bottom, receive destination rows.
 *
 * Works for in-memory images and for decoders that only ever hold one row or one band (PNG rows, JPEG MCU bands).
 * Working memory is six bytes per destination column. Horizontal sums are kept with four fractional bits, so the
 * result differs from the exact area average by less than one grey step.
 */
class ImageAreaScaler {
public:
    /**
     * @brief Prepare for a source of src_w x src_h scaled to dst_w x dst_h.
     * @return false when this is not a downscale, a size is out of range or memory is short; the caller then keeps
     * its previous sampling.
     */
    bool Begin(int src_w, int src_h, int dst_w, int dst_h) {
        ready_ = false;
        if (src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0 || dst_w > src_w || dst_h > src_h ||
            src_w > 65535 || src_h > 65535) {
            return false;
        }
        horizontal_.reset(new (std::nothrow) uint16_t[dst_w]);
        vertical_.reset(new (std::nothrow) uint32_t[dst_w]);
        if (!horizontal_ || !vertical_) {
            horizontal_.reset();
            vertical_.reset();
            return false;
        }
        std::memset(vertical_.get(), 0, sizeof(uint32_t) * static_cast<size_t>(dst_w));
        src_w_ = src_w;
        src_h_ = src_h;
        dst_w_ = dst_w;
        dst_h_ = dst_h;
        filled_ = 0;
        rows_in_ = 0;
        rows_out_ = 0;
        column_divide_ = ImageReciprocal::For(static_cast<uint32_t>(src_w));
        row_divide_ = ImageReciprocal::For(static_cast<uint32_t>(src_h) * 16u);
        ready_ = true;
        return true;
    }

    /**
     * @brief Add the next source row (src_w grey values).
     * @return true when `out` (dst_w bytes) received the next destination row. A downscale completes at most one
     * destination row per source row.
     */
    MONOLEAF_RESAMPLE_OPTIMIZE_O3 bool Push(const uint8_t* source, uint8_t* out) {
        if (!ready_ || rows_in_ >= src_h_ || rows_out_ >= dst_h_) {
            return false;
        }
        ++rows_in_;
        uint16_t* const horizontal = horizontal_.get();
        const int sw = src_w_, dw = dst_w_;
        if (dw == sw) {
            for (int x = 0; x < dw; ++x) {
                horizontal[x] = static_cast<uint16_t>(source[x] << 4);
            }
        } else {
            // In units of 1/dw source pixel: a source pixel is dw wide, a destination pixel is sw wide.
            const uint32_t round = static_cast<uint32_t>(sw) >> 1;
            const ImageReciprocal divide = column_divide_;
            uint32_t sum = 0;
            int filled = 0, dx = 0;
            for (int sx = 0; sx < sw; ++sx) {
                const uint32_t grey = source[sx];
                const int room = sw - filled;
                if (dw < room) {
                    sum += static_cast<uint32_t>(dw) * grey;
                    filled += dw;
                } else {
                    sum += static_cast<uint32_t>(room) * grey;
                    horizontal[dx++] = static_cast<uint16_t>(divide.Divide(sum * 16u + round));
                    filled = dw - room;
                    sum = static_cast<uint32_t>(filled) * grey;
                }
            }
        }
        // Vertically a source row is dst_h units tall and a destination row is src_h units tall.
        uint32_t* const vertical = vertical_.get();
        const int room = src_h_ - filled_;
        if (dst_h_ < room) {
            const uint32_t weight = static_cast<uint32_t>(dst_h_);
            for (int x = 0; x < dw; ++x) {
                vertical[x] += weight * horizontal[x];
            }
            filled_ += dst_h_;
            return false;
        }
        const uint32_t weight = static_cast<uint32_t>(room);
        const uint32_t rest = static_cast<uint32_t>(dst_h_ - room);
        const uint32_t round = static_cast<uint32_t>(src_h_) * 8u;
        const ImageReciprocal divide = row_divide_;
        for (int x = 0; x < dw; ++x) {
            const uint32_t value = horizontal[x];
            out[x] = static_cast<uint8_t>(divide.Divide(vertical[x] + weight * value + round));
            vertical[x] = rest * value;
        }
        filled_ = static_cast<int>(rest);
        ++rows_out_;
        return true;
    }

    int rows_in() const {
        return rows_in_;
    }

    int rows_out() const {
        return rows_out_;
    }

    int source_width() const {
        return src_w_;
    }

    int source_height() const {
        return src_h_;
    }

private:
    std::unique_ptr<uint16_t[]> horizontal_;  // current source row reduced to dst_w columns, value * 16
    std::unique_ptr<uint32_t[]> vertical_;    // weighted sum of the rows inside the open destination row
    ImageReciprocal column_divide_, row_divide_;
    int src_w_ = 0, src_h_ = 0, dst_w_ = 0, dst_h_ = 0;
    int filled_ = 0;                  // units of the open destination row already covered (of src_h)
    int rows_in_ = 0, rows_out_ = 0;  // rows consumed and produced
    bool ready_ = false;
};

/**
 * @brief Shrink an image whose grey rows are produced one at a time (converted from RGB565, unpacked from bits...).
 * `row(y)` is called for y = 0..src_h-1 in order and returns src_w grey values, or nullptr to stop early.
 * Destination rows are tightly packed (dst_w bytes each).
 * @return false when this is not a downscale, working memory is unavailable (destination untouched in both cases)
 * or the row source stopped; the caller then falls back to its previous sampling.
 */
template <typename RowSource>
inline bool ImageDownscaleAreaRows(int src_w, int src_h, uint8_t* destination, int dst_w, int dst_h,
                                   RowSource&& row) {
    ImageAreaScaler scaler;
    if (!destination || !scaler.Begin(src_w, src_h, dst_w, dst_h)) {
        return false;
    }
    for (int y = 0; y < src_h; ++y) {
        const uint8_t* source = row(y);
        if (!source) {
            return false;
        }
        scaler.Push(source, destination + static_cast<size_t>(scaler.rows_out()) * static_cast<size_t>(dst_w));
    }
    return scaler.rows_out() == dst_h;
}

/**
 * @brief Shrink a whole L8 image held in memory; destination rows are tightly packed (dst_w bytes each).
 * @return false (destination untouched) when this is not a downscale or working memory is unavailable.
 */
inline bool ImageDownscaleAreaL8(const uint8_t* source, int src_w, int src_h, size_t source_stride,
                                 uint8_t* destination, int dst_w, int dst_h) {
    if (!source || src_w <= 0 || source_stride < static_cast<size_t>(src_w)) {
        return false;
    }
    return ImageDownscaleAreaRows(src_w, src_h, destination, dst_w, dst_h,
                                  [source, source_stride](int y) { return source + static_cast<size_t>(y) * source_stride; });
}
