"""Library covers saved at the size of their tile: read back as they were, not used when the book, the layout or the file
changed, and made again after a write that was cut short. Compiles the real monoleaf_cover_tile.cc. Host check only."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
sidecar = (ROOT / "business/reader/book_cover_sidecar.cc").read_text()
save = sidecar[sidecar.index("bool SaveBookCoverSidecarFromL8("):sidecar.index("void DeleteBookCoverSidecar(")]
assert save.index("WriteSidecarBytes(") < save.index("MlCoverTileRemove(book_path);"), "a new cover has no tile yet"
assert "MlCoverTileRemove(book_path);" in sidecar[sidecar.index("void DeleteBookCoverSidecar("):][:1200]

TEST = r'''
#include "business/reader/monoleaf_cover_tile.h"
#include "business/reader/book_cover_sidecar.h"
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
namespace fs = std::filesystem;
static fs::path Only() {
    fs::path found; int n = 0;
    for (auto& e : fs::recursive_directory_iterator("cache")) if (e.is_regular_file()) found = e.path(), ++n;
    assert(n == 1); return found;
}
int main() {
    fs::create_directory("cache");
    RasterImage image, out; image.width = 188; image.height = 282;
    for (int i = 0; i < 188 * 282; ++i) image.pixels.push_back(uint8_t(i * 7 + i / 188));
    const std::string path = "/books/Truyện Kiều.epub", other = "/books/b.epub";
    const auto key = [&](const std::string& p) { return MlCoverTileKey{p, 1234, 99, 188, 282, ThumbnailFit::Cover}; };
    assert(!MlCoverTileLoad(key(path), out) && !MlCoverTileExists(key(path)));
    assert(MlCoverTileSave(key(path), image) && MlCoverTileExists(key(path)));
    assert(MlCoverTileLoad(key(path), out) && out.pixels == image.pixels && out.width == 188 && out.height == 282);
    const auto name = Only().filename().string(); assert(name.size() == 12);  // no long name: one entry in its folder
    // Another book, a replaced book, another layout.
    assert(!MlCoverTileLoad(key(other), out) && out.empty());
    auto k = key(path); k.bytes = 1235; assert(!MlCoverTileLoad(k, out) && !MlCoverTileExists(k));
    k = key(path); k.mtime = 98; assert(!MlCoverTileLoad(k, out) && !MlCoverTileExists(k));
    k = key(path); k.fit = ThumbnailFit::Contain; assert(!MlCoverTileLoad(k, out) && !MlCoverTileExists(k));
    k = key(path); k.width = 189; assert(!MlCoverTileLoad(k, out) && !MlCoverTileExists(k));
    k = key(path); k.width = 40; assert(!MlCoverTileLoad(k, out) && !MlCoverTileSave(k, image) && MlCoverTileExists(key(path)));
    // Cut short, one byte wrong, or empty: not used, and written again.
    const auto file = Only(); const auto size = fs::file_size(file);
    for (const size_t cut : {size - 1, size - 48, size / 2, size_t(10), size_t(0)}) {
        fs::resize_file(file, cut); assert(!MlCoverTileLoad(key(path), out) && !MlCoverTileExists(key(path)) && out.empty());
        assert(MlCoverTileSave(key(path), image) && MlCoverTileLoad(key(path), out));
    }
    { std::fstream f(file, std::ios::in | std::ios::out | std::ios::binary); f.seekp(5000); f.put(char(image.pixels[5000] ^ 1)); }
    assert(!MlCoverTileLoad(key(path), out)); assert(MlCoverTileSave(key(path), image));
    // Whole covers are smaller than their tile.
    RasterImage small; small.width = 50; small.height = 82; small.pixels.assign(50 * 82, 9);
    k = key(path); k.width = 69; k.height = 82; k.fit = ThumbnailFit::Contain;
    assert(MlCoverTileSave(k, small) && MlCoverTileLoad(k, out) && out.width == 50 && out.height == 82);
    Only(); assert(!MlCoverTileExists(key(path)));  // one for each book
    // A line that a book names as its cover, saved by an earlier version, is not shown.
    RasterImage line; line.width = 69; line.height = 2; line.pixels.assign(69 * 2, 0);
    assert(MlCoverTileSave(k, line) && !MlCoverTileLoad(k, out) && !MlCoverTileExists(k) && MlCoverTileSave(k, small));
    static_assert(!BookCoverLooksReal(194, 2) && !BookCoverLooksReal(2, 194) && !BookCoverLooksReal(0, 0) &&
                  BookCoverLooksReal(404, 592) && BookCoverLooksReal(300, 300) && BookCoverLooksReal(600, 300));
    MlCoverTileRemove(path); assert(!MlCoverTileExists(k)); MlCoverTileRemove(path);
    assert(!MlCoverTileSave(k, RasterImage{}));
    std::puts("PASS cover tiles: read back as saved, outdated and damaged ones not used");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    stubs = {
        "esp_log.h": "#pragma once\n#define ESP_LOGW(...) ((void)0)\n",
        "infra/storage/sd_paths.h": '#pragma once\n#define SD_PATH_BOOK_CACHE "cache"\n',
        "business/reader/list_thumbnail_cache.h": """#pragma once
#include <cstdint>
#include <vector>
struct RasterImage { std::vector<uint8_t> pixels; uint16_t width = 0, height = 0; void BindDsc() {}
    void Reset() { pixels.clear(); width = height = 0; } bool empty() const { return pixels.empty() || !width || !height; } };
enum class ThumbnailFit : uint8_t { Contain, Cover };
""",
    }
    for name, text in stubs.items():
        (tmp / name).parent.mkdir(parents=True, exist_ok=True)
        (tmp / name).write_text(text)
    real = (ROOT / "business/reader/book_cover_sidecar.h").read_text()
    (tmp / "business/reader/book_cover_sidecar.h").write_text(
        "#pragma once\n" + real[real.index("constexpr bool BookCoverLooksReal("):].split("\n}\n")[0] + "\n}\n")
    for name in ("h", "cc"):
        (tmp / f"business/reader/monoleaf_cover_tile.{name}").write_text(
            (ROOT / f"business/reader/monoleaf_cover_tile.{name}").read_text())
    (tmp / "t.cc").write_text(TEST)
    subprocess.run(["g++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-g", "-fsanitize=address,undefined",
                    "-fno-sanitize-recover=all", f"-I{tmp}", "business/reader/monoleaf_cover_tile.cc", "t.cc", "-o", "t"],
                   check=True, cwd=tmp)
    subprocess.run(["./t"], check=True, cwd=tmp)
