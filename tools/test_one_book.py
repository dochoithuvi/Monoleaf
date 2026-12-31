"""One book interface: geometry on the 684 x 1216 panel, page edges against progress, and the saved style value.
Host check only; it says nothing about how the panel looks or refreshes."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1] / "overlay/main"
home = (root / "ui/home/home_minimal.cc").read_text()
library = (root / "ui/home/monoleaf_library.cc").read_text()
settings = (root / "ui/apps/settings/settings_screen.cc").read_text()
snap = (root / "business/reader/book_home_snapshot.cc").read_text()
header = (root / "business/reader/book_home_snapshot.h").read_text()

# The older styles keep their stored values: 0 Minimal, 1 Classic. Firmware before One book reads 2 as Minimal (== 1).
assert "enum class HomeStyle : int { Minimal = 0, Classic = 1, OneBook = 2 };" in header
assert "saved==1?HomeStyle::Classic:saved==2?HomeStyle::OneBook:HomeStyle::Minimal" in snap
assert 'kHomeStyles[]={&LangString_SETTINGS_HOME_MINIMAL,&LangString_SETTINGS_HOME_CLASSIC,&LangString_SETTINGS_HOME_ONE_BOOK};' in settings
# A new style asks for its cover again, and only after the setting was saved.
assert "if(arg)HomeMinimal_OnStyleChanged();" in settings
# Each style has its own builder; the two older ones are reached exactly as before.
build = home[home.index("void HomeMinimal_Build("):]
assert "if(HomeMinimal_IsOneBook())BuildOneBook(s.root,cover_w,cover_h);\n    else if(status_height==0)BuildReadingHome(" in build
# The cover for One book is prepared at its own size, so it is not a stretched Minimal cover.
prewarm = home[home.index("void HomeMinimal_PrewarmCover("):]
assert "RequestHero(path,one_book::kCoverW,one_book::kCoverH,title,author);" in prewarm[:400]
# Library: the title label dies with the card that the cover replaces, so its pointer is dropped first.
apply = library[library.index("static bool PlaceCover("):library.index("struct CoverSize {")]
assert apply.index("if(s.one)row.title=nullptr;") < apply.index("lv_obj_clean(row.cover);")
assert "SetTextIfNew(row.title," in apply and "SetTextIfNew(row.author," in apply and "if(label&&text!=" in apply
page = library[library.index("static void ShowOneBookPage("):library.index("static void ShowPage() {")]
assert page.index("tile.title=nullptr;") < page.index("lv_obj_clean(tile.cover);")
# Everything the list form offers is still reachable.
grid = library[library.index("static void MakeRowClickable("):library.index("static void FinishCreate(")]
for action in ("OnFilter", "LeaveGroup();", "OnSearch", "ListenToRow(target, i);", "MonoleafAudiobooks_Create", "OnTransfer", "OnNext", "OnPrev"):
    assert action in grid, action
assert "MakeRowClickable(row.row, i);" in grid and "MakeRowClickable(name, i);" in grid and "s.names_parent = root;" in grid

# Home: a clock that touches the panel once a minute, and three words that do what the front keys under them do.
clock = home[home.index("static void RefreshClock() {"):home.index("static void OnTimer(")]
assert "if(std::strcmp(lv_label_get_text(s.clock),text)!=0)lv_label_set_text(s.clock,text);" in clock
assert "RefreshClock();" in home[home.index("static void OnTimer("):home.index("static constexpr int kKeyCenter")]
one = home[home.index("static void BuildOneBook("):home.index("static void BuildAtelier(")]
assert "s.key_labels[i]=MlLabel(word,*kKeyCaptions[KeyAction(i)],MlText::Body);" in one
assert "lv_label_set_text(s.key_labels[i],*kKeyCaptions[KeyAction(i)]);" in home
assert "lv_obj_add_event_cb(word,OnHomeKeyClick," in one
assert one.index("OnHomeKeyClick") < one.index("if(s.path.empty())return;"), "the words also show without a book"
assert "RefreshClock" not in home[home.index("static void BuildAtelier("):]

# The streak shares the clock's line at the right margin, and the page about a new release is one line that starts hidden.
assert "lv_obj_align(s.streak,LV_ALIGN_TOP_RIGHT,-kMargin,kClockY);" in one
assert one.index("s.streak=MlRow(root,4);") < one.index("if(s.path.empty())return;")
assert "AddNotice(root,0,DetailY(0),kPanelW-kMargin-kPercentW,kNoticeH," in one
# Audio is the fourth word of the line, spaced like the others, and the Audio page draws the same line.
assert "MonoleafLibrary_OneBookWords(root, s.filter," in grid and "lv_obj_set_pos(search, kMargin, kPagerY);" in grid
assert 'names[kWords] = {&LangString_LIBRARY_BOOKS, &LangString_LIBRARY_AUTHORS, &LangString_LIBRARY_COLLECTIONS, &LangString_LIBRARY_AUDIO}' in library
audio = (root / "ui/home/monoleaf_audiobooks.cc").read_text()
listing = audio[audio.index("void BuildOneBookList("):audio.index("bool OnListKey(")]
for action in ("MonoleafLibrary_OneBookWords(root,3,", "MonoleafLibrary_OpenList(", "OpenBooks", "Rescan", "TurnList", "MlTab::Transfer"):
    assert action in listing, action

# Library: the real fitting code fills the tile for every shape of cover, so the covers of a row have one height.
assert "if(one)return {one_book::kTileW,one_book::kTileH,ThumbnailFit::Cover};" in library
load = library[library.index("static cover_page::Step LoadCover("):library.index("static void ShowOneBookPage(")]
assert load.count("result.image,fit") == 5 and "options.fit=fit;" in load and "info.mtime,w,h,fit};" in load
sidecar = (root / "business/reader/book_cover_sidecar.cc").read_text()
fit_code = sidecar[sidecar.index("static bool HasGrayPixels("):sidecar.index("bool BookCoverFitImage(")]
fit_source = r"""
#include "monoleaf_one_book.h"
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <new>
#include <utility>
#include <vector>
#define ESP_LOGW(...) ((void)0)
static constexpr bool kGrayCover = true;
enum class ThumbnailFit : uint8_t { Contain, Cover };
struct RasterImage {
    int width = 0, height = 0; std::vector<uint8_t> pixels;
    bool empty() const { return pixels.empty(); }
    void Reset() { *this = {}; }
    void BindDsc() {}
};
static bool FitImageSize(int, int, int, int, int*, int*) { return false; }
static bool ScaleRasterToFit(const RasterImage&, int, int, RasterImage&) { return false; }
""" + fit_code + r"""
// Each pixel added up by itself, as FitBookCover did at first.
static std::vector<uint8_t> Reference(const RasterImage& source, int width, int height, bool binary) {
    int step_x = source.width, step_y = source.height, dx = 2 * width, dy = 2 * height;
    if (source.width * height <= source.height * width) { step_y = step_x; dy = dx; } else { step_x = step_y; dx = dy; }
    const int half_w = std::max(step_x, binary ? dx : dx / 2), half_h = std::max(step_y, binary ? dy : dy / 2);
    std::vector<uint8_t> out;
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
        const int cy = source.height * (dy / 2) + (2 * y + 1 - height) * step_y, cx = source.width * (dx / 2) + (2 * x + 1 - width) * step_x;
        const int top = std::max(0, cy - half_h), bottom = std::min(source.height * dy, cy + half_h);
        const int left = std::max(0, cx - half_w), right = std::min(source.width * dx, cx + half_w);
        unsigned sum = 0;
        for (int sy = top / dy; sy * dy < bottom; ++sy) {
            unsigned row_sum = 0;
            for (int sx = left / dx; sx * dx < right; ++sx)
                row_sum += source.pixels[size_t(sy) * source.width + sx] * (std::min(right, (sx + 1) * dx) - std::max(left, sx * dx));
            sum += row_sum * (std::min(bottom, (sy + 1) * dy) - std::max(top, sy * dy));
        }
        const unsigned area = (right - left) * (bottom - top);
        out.push_back((sum + area / 2) / area);
    }
    return out;
}
int main() {
    using namespace one_book;
    unsigned seed = 1;
    for (const auto& size : {std::pair{320, 428}, {285, 428}, {320, 320}, {320, 200}, {61, 97}, {188, 283}, {1, 1}, {188, 1}})
        for (const bool binary : {false, true}) {
            RasterImage in, out; in.width = size.first; in.height = size.second;
            for (int i = 0; i < in.width * in.height; ++i) {
                const uint8_t v = (seed = seed * 1103515245 + 12345) >> 16;
                in.pixels.push_back(binary ? (v & 1) * 255 : v);
            }
            if (!binary) in.pixels[0] = 7;
            const RasterImage copy = in;
            assert(FitBookCover(in, kTileW, kTileH, out, ThumbnailFit::Cover, nullptr));
            assert(out.pixels == Reference(copy, kTileW, kTileH, binary));
        }
    const int sizes[][2] = {{600, 900}, {600, 800}, {500, 900}, {900, 900}, {1000, 500}, {90, 140}, {40, 40}, {188, 282}};
    for (const auto& size : sizes) for (int binary = 0; binary < 2; ++binary) {
        RasterImage in, out;
        in.width = size[0]; in.height = size[1];
        // Left half black, right half white: an even crop keeps the edge in the middle.
        for (int y = 0; y < in.height; ++y) for (int x = 0; x < in.width; ++x) in.pixels.push_back(x < in.width / 2 ? 0 : (binary ? 255 : 200));
        assert(FitBookCover(in, kTileW, kTileH, out, ThumbnailFit::Cover, nullptr));
        assert(out.width == kTileW && out.height == kTileH && out.pixels.size() == size_t(kTileW) * kTileH);
        assert(out.pixels[size_t(kTileH / 2) * kTileW + 20] < 20 && out.pixels[size_t(kTileH / 2) * kTileW + kTileW - 20] > 180);
    }
}
"""

source = r"""
#include "monoleaf_one_book.h"
#include <cassert>
using namespace one_book;
static bool Inside(Box b) { return b.x >= 0 && b.y >= 0 && b.w > 0 && b.h > 0 && b.x + b.w <= kPanelW && b.y + b.h <= kPanelH; }
static bool Apart(Box a, Box b) { return a.x + a.w <= b.x || b.x + b.w <= a.x || a.y + a.h <= b.y || b.y + b.h <= a.y; }
int main() {
    // Unread or unknown: all edges. Finished: none. In between it only ever gets thinner, and never vanishes early.
    assert(PageEdges(-2) == kEdges && PageEdges(-1) == kEdges && PageEdges(0) == kEdges);
    assert(PageEdges(410) == 7 && PageEdges(994) == 1 && PageEdges(995) == 0 && PageEdges(1000) == 0 && PageEdges(5000) == 0);
    for (int p = 1; p <= 1000; ++p) assert(PageEdges(p) <= PageEdges(p - 1));
    // Page edges stay beside the cover, inside the right margin, for full, narrow, wide and tiny covers.
    const int covers[][2] = {{kCoverW, kCoverH}, {300, kCoverH}, {kCoverW, 300}, {kCoverW, kCoverW}, {97, 97}, {40, 8}};
    for (const auto& c : covers) for (int i = 0; i < kEdges; ++i) {
        const Box e = PageEdge(i, c[0], c[1]);
        assert(e.h >= 1 && e.x >= kMargin + c[0] && e.x + e.w <= kPanelW - kMargin);
        if (c[1] > 2 * (kEdgeInset + kEdges)) {
            assert(e.y > kCoverY + kCoverH - c[1] && e.y + e.h < kCoverY + kCoverH);
            assert(Inside(e));
        }
    }
    // Clock, cover, title, author and words follow each other down the page without touching (42 and 30 px fonts).
    assert(kClockY >= 0 && kClockY + 50 <= kCoverY);
    assert(kCoverY + kCoverH < kCaptionY && kTitleW == kPanelW - 2 * kMargin);
    // Line heights of the fonts on the device: one line of 78, two of 59 or 48, three of 43 px. The line below the title
    // follows it, clear of the words, and the note about a new release in it is tall enough to touch.
    for (const int title : {0, 78, 2 * 59, 2 * 48, 3 * 43}) {
        assert(title <= kTitleMaxH && DetailY(title) == kCaptionY + title);
        assert(kDetailH >= 59 && kNoticeH >= 70 && DetailY(title) + kDetailH <= kPagerY && DetailY(title) + kNoticeH <= kPagerY);
    }
    assert(DetailY(1000) == DetailY(kTitleMaxH));
    // One word per front key: on the panel, apart, tall and wide enough to touch, and over its own key.
    const int key_x[] = {70, 439, 614};
    for (int i = 0; i < 3; ++i) {
        const Box w = KeyWord(i);
        assert(Inside(w) && w.h >= 80 && w.w >= 150 && w.x < key_x[i] && key_x[i] < w.x + w.w);
        for (int j = 0; j < i; ++j) assert(Apart(w, KeyWord(j)));
    }
    // Library: tiles and names stay on the panel, clear of each other, the words above and the pager below.
    for (int i = 0; i < kPerPage; ++i) {
        for (const Box b : {Tile(i), GroupRow(i)}) {
            assert(Inside(b) && b.x >= kMargin && b.x + b.w <= kPanelW - kMargin);
            assert(b.y >= kTabsY + kTabsH && b.y + b.h <= kPagerY);
        }
        for (int j = 0; j < i; ++j) assert(Apart(Tile(i), Tile(j)) && Apart(GroupRow(i), GroupRow(j)));
    }
    assert(kPagerY + kPagerH <= kPanelH);
    // The four words: margins kept, equal space between them, room to touch.
    const int words[] = {90, 121, 172, 86}; int x[4];
    const int gap = SpreadWords(words, 4, x);
    assert(x[0] == kMargin && x[3] + words[3] == kPanelW - kMargin && gap >= 24);
    for (int i = 0; i < 3; ++i) { const int space = x[i + 1] - x[i] - words[i]; assert(space >= gap && space <= gap + 2); }
    // Audiobooks: rows between the words and the pager, cover inside its row, room for two lines of text (42 + 25 px fonts).
    for (int i = 0; i < kAudioRows; ++i) {
        const Box b = AudioRow(i);
        assert(Inside(b) && b.y >= kTabsY + kTabsH && b.y + b.h <= kPagerY && b.h >= 84 && kAudioArtH < b.h && kAudioArtW < b.w / 4);
        for (int j = 0; j < i; ++j) assert(Apart(b, AudioRow(j)));
    }
    // Pager: Search | previous | 1 / 6 | next | Import, touch areas about 7 mm (84 px) or more.
    assert(kMargin + kWordW <= ArrowX(0) && ArrowX(0) + kArrowW <= ArrowX(1) && ArrowX(1) + kArrowW <= kPanelW - kMargin - kWordW);
    assert(kArrowW >= 80 && kPagerH >= 80 && kTabsH >= 80 && kWordW >= 80 && kTileW >= 80);
}
"""
for code in (source, fit_source):
  with tempfile.TemporaryDirectory() as tmp:
    cc, exe = Path(tmp) / "one_book.cc", Path(tmp) / "one_book"
    cc.write_text(code)
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", str(root / "ui/home"), str(cc), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("PASS One book: geometry, page edges, saved style value, Library actions, even cover height, clock and key words")
