#pragma once
/**
 * @file monoleaf_letter_file.h
 * @brief Monoleaf 1.9.4: the letters that were drawn with a font, kept on the card (SD_PATH_BOOK_CACHE/letters).
 *
 * Drawing the letters of a page takes most of the time between choosing a font and seeing it. The pictures only depend on the
 * file of the font and on the size, so the next time they are read instead: one file for each, a few tens of KB. A file that is
 * damaged, or belongs to another font, is not used, and the letters are drawn as before. Nothing is lost when the folder is
 * deleted. The number of files and their size are bounded.
 *
 * Letters are written in the background: TtfRuntimeKeepLetters() leaves them here and WriteKept() puts them on the card.
 */
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace letter_file {

/** @brief The font file whose letters these are, and their size in pixels. */
struct Font {
    std::string path;
    uint64_t bytes = 0;
    int64_t modified = 0;
    int pixels = 0;
};

/** @brief One letter; `glyph` is the number of its picture in this font file, and `picture` has width x height bytes. */
struct Letter {
    uint32_t codepoint = 0, glyph = 0;
    uint16_t advance = 0, width = 0, height = 0;
    int16_t left = 0, bottom = 0;
    const uint8_t* picture = nullptr;
};

inline constexpr size_t kMostLetters = 320;
inline constexpr size_t kMostBytes = 256 * 1024;

/** @brief Letters that come again on other pages. Not those of scripts with thousands, nor the ones put together here. */
bool IsKept(uint32_t codepoint);

/** @brief The contents of a file. The pictures of its letters are inside. */
class File {
public:
    /** @brief Null when there are no letters, or no memory. Letters beyond the limits are left out. */
    static std::shared_ptr<const File> Make(const Font& font, const std::vector<Letter>& letters);

    std::vector<Letter> Letters() const;
    const uint8_t* Data() const { return data_; }
    size_t Bytes() const { return size_; }
    uint64_t Key() const;

    ~File();
    File(const File&) = delete;
    File& operator=(const File&) = delete;

private:
    friend std::shared_ptr<const File> Read(const Font& font);
    File() = default;
    static std::shared_ptr<File> New(size_t size);
    bool Good(const Font& font) const;
    uint8_t* data_ = nullptr;
    size_t size_ = 0;
};

/** @brief The letters kept for a font, or null. Reads the card, unless they are still waiting to be written. */
std::shared_ptr<const File> Read(const Font& font);

/** @brief Whether there are letters for a font, without reading them. */
bool Exists(const Font& font);

/** @brief Leaves letters to be written. Returns false when there is no file, or too much is waiting already. */
bool Keep(const Font& font, std::shared_ptr<const File> file);

/**
 * @brief Writes what is waiting, together with the letters the files have already. Not for the UI task.
 * @param stop asked between two files; the others wait then
 */
void WriteKept(const std::function<bool()>& stop);

/** @brief Whether letters wait to be written. */
bool Waiting();

}  // namespace letter_file
