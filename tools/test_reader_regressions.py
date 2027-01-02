"""Compile the actual reader helpers on a host; no device timing claim."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
nav = (root / "overlay/main/ui/apps/book/book_nav.cc").read_text()
raster = (root / "overlay/main/business/reader/page_text_raster.cc").read_text()
mask = nav[nav.index("static uint8_t prefetch_failed_mask"):nav.index("static int prefetch_direction")]
blit = raster[raster.index("static void BlitGlyphA8("):raster.index("// Monoleaf 1.7.9: the Weight setting.")]
types = (root / "overlay/main/business/reader/reader_types.h").read_text()
rules = types[types.index("constexpr int kReaderUnderlineGap"):types.index("struct TextLineLayout")]
underline = raster[raster.index("static void DrawUnderline("):raster.index("static bool DrawUtf8Line(")]
ui = (root / "overlay/main/ui/home/monoleaf_ui.cc").read_text()
firmware_art = ui[ui.index("void MlAtelierFirmwareArt("):ui.index("// Explicit L8 sun")]
art_loop = firmware_art[firmware_art.index("        const auto smooth="):firmware_art.index("        art.BindDsc();")]
settings = (root / "overlay/main/ui/apps/settings/settings_screen.cc").read_text()
assert "MlAtelierFirmwareArt(banner);" in settings and "MlAtelierArt(header,true,0);" not in settings
fallback = (root / "overlay/main/ui/apps/book/reader/book_reader_body.cc").read_text()
assert "ReaderAlignedUnderlineTop(" in raster and "ReaderAlignedUnderlineTop(" in fallback
snapshot = (root / "overlay/main/business/reader/book_home_snapshot.cc").read_text()
streak = snapshot[snapshot.index("static bool IsReadingDate"):snapshot.index("static void AddDayLocked")]
source = f'#include "{root / "overlay/main/infra/mono_ink.h"}"\n' + r'''
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <random>
#include <vector>
#include <iostream>
struct RasterImage { int width, height; std::vector<uint8_t> pixels; };
struct lv_font_t { int line_height, base_line; };
struct lv_font_glyph_dsc_t { int ofs_y; };
constexpr size_t kBookHomeSnapshotDayCount=32;
struct BookHomeSnapshotDayRecord { uint32_t date=0, seconds=0; };
''' + mask + blit + streak + rules + underline + r'''
static RasterImage FirmwareBannerPixels() {
    constexpr int w=300,h=163;
    RasterImage art{w,h,std::vector<uint8_t>(w*h)};
''' + art_loop + r'''
    return art;
}
int main() {
    // Normal glyphs, Vietnamese descenders, extreme saved offsets and compact rows.
    for (int ink : {30, 36, 39}) {
        assert(ReaderAlignedUnderlineTop(42,ink,0,52)==44);
    }
    assert(ReaderAlignedUnderlineTop(42,41,0,46)==44);
    assert(ReaderAlignedUnderlineTop(42,39,-12,46)==42);
    assert(ReaderAlignedUnderlineTop(42,39,12,46)==44);
    assert(ReaderAlignedUnderlineTop(42,46,0,46)==-1);
    assert(ReaderAlignedUnderlineTop(42,-1,0,46)==-1);
    for(int ink=0;ink<56;++ink)for(int offset=-12;offset<=12;++offset)for(int row=42;row<=64;++row){
        const int top=ReaderAlignedUnderlineTop(42,ink,offset,row);
        if(top>=0){assert(top>=42);assert(top>=ink+3);assert(top+2<=row);}
    }
    for(int mode : {0,1,2}){
        RasterImage page{36,10,std::vector<uint8_t>(360,255)};
        DrawUnderline(page,2,30,4,mode);
        for(int y=0;y<10;++y)for(int x=0;x<36;++x){
            const bool ink=mode!=0&&y>=4&&y<6&&x>=2&&x<=30&&(mode==1||(x-2)%16<12);
            assert(page.pixels[y*36+x]==(ink?0:255));
        }
    }
    RasterImage clipped{20,6,std::vector<uint8_t>(120,255)};
    DrawUnderline(clipped,-4,24,2,2);
    for(int x=0;x<20;++x){
        assert(clipped.pixels[2*20+x]==clipped.pixels[3*20+x]);
        assert(clipped.pixels[2*20+x]==((x+4)%16<12?0:255));
    }
    auto before=clipped.pixels;
    DrawUnderline(clipped,0,19,5,1);assert(clipped.pixels==before);
    auto art=FirmwareBannerPixels();
    assert(art.pixels.size()==300*163);
    for(int y=0;y<art.height;++y)for(int x=0;x<art.width;++x){
        const auto v=art.pixels[y*art.width+x];
        assert(v%17==0);
        if(x==0||x==art.width-1||y==0||y==art.height-1)assert(v==255);
    }
    assert(art.pixels[65*300+204]<221);

    std::array<BookHomeSnapshotDayRecord,32> days{};
    assert(CountReadingStreak(days,20261215)==0);
    days[0]={20261214,300};days[1]={20261213,600};days[2]={20261215,299};
    assert(CountReadingStreak(days,20261215)==2);
    days[2].seconds=300;
    assert(CountReadingStreak(days,20261215)==3);
    assert(CountReadingStreak(days,20261217)==0);
    assert(PreviousReadingDate(20280301)==20280229);
    assert(PreviousReadingDate(20270301)==20270228);
    assert(PreviousReadingDate(20270101)==20261231);
    days={};uint32_t day=20270115;
    for(auto& d:days){d={day,300};day=PreviousReadingDate(day);}
    assert(CountReadingStreak(days,20270115)==32);
    // Verify the fast white-pixel path for every possible coverage.
    for(unsigned c=0;c<256;++c){
        RasterImage white{1,1,{255}};uint8_t glyph=static_cast<uint8_t>(c);
        BlitGlyphA8(white,0,0,&glyph,1,1,1,true);
        assert(white.pixels[0]==(255u*(255-c)+127)/255);
    }
    for (int subset=0; subset<64; ++subset) {
        prefetch_failed_mask=0;
        for(int d=-3;d<=3;++d) if(d && (subset & (1 << (d<0?d+3:d+2)))) MarkPrefetchFailed(d);
        for(int d=-3;d<=3;++d) assert(PrefetchFailed(d)==(d!=0 && (subset & (1 << (d<0?d+3:d+2)))));
        assert(!PrefetchFailed(-4) && !PrefetchFailed(4));
    }
    std::mt19937 rng(20261214);
    for(int n=0;n<10000;++n){
        int w=1+rng()%80,h=1+rng()%80,bw=1+rng()%60,bh=1+rng()%60;
        int x=int(rng()%140)-70,y=int(rng()%140)-70,stride=bw+rng()%8;
        bool aa=n%2;
        std::vector<uint8_t> glyph(stride*bh);
        for(auto& v:glyph)v=rng()%256;
        RasterImage actual{w,h,std::vector<uint8_t>(w*h)};
        for(auto& v:actual.pixels)v=rng()%256;
        auto expected=actual;
        for(int gy=0;gy<bh;++gy)for(int gx=0;gx<bw;++gx){
            const int xx=x+gx,yy=y+gy; const unsigned c=glyph[gy*stride+gx];
            if(xx<0||xx>=w||yy<0||yy>=h)continue;
            auto& dst=expected.pixels[yy*w+xx];
            if(aa?c!=0:c>=105)dst=aa?(unsigned(dst)*(255-c)+127)/255:0;
        }
        BlitGlyphA8(actual,x,y,glyph.data(),bw,bh,stride,aa,false,0);
        assert(actual.pixels==expected.pixels);
    }
    // Vertical rotation and stretched dash geometry must also remain identical.
    for(int n=0;n<2000;++n){
        int w=1+rng()%40,h=1+rng()%40,bw=1+rng()%32,bh=1+rng()%32;
        int x=int(rng()%70)-35,y=int(rng()%70)-35,stride=bw+rng()%4;
        int stretched=n%3?0:1+rng()%40, output_w=stretched?stretched:bw;
        bool aa=n%2;
        std::vector<uint8_t> glyph(stride*bh);
        for(auto& v:glyph)v=rng()%256;
        RasterImage actual{w,h,std::vector<uint8_t>(w*h)};
        for(auto& v:actual.pixels)v=rng()%256;
        auto expected=actual;
        for(int gy=0;gy<bh;++gy)for(int gx=0;gx<output_w;++gx){
            const int xx=x+bh-1-gy,yy=y+gx;
            const unsigned c=glyph[gy*stride+(stretched?gx*bw/output_w:gx)];
            if(xx<0||xx>=w||yy<0||yy>=h)continue;
            auto& dst=expected.pixels[yy*w+xx];
            if(aa?c!=0:c>=105)dst=aa?(unsigned(dst)*(255-c)+127)/255:0;
        }
        BlitGlyphA8(actual,x,y,glyph.data(),bw,bh,stride,aa,true,stretched);
        assert(actual.pixels==expected.pixels);
    }
    std::cout<<"PASS: aligned/straight underlines, banner pixel bounds, streak calendar, 256 white blends, 64 masks, 12000 glyph clipping cases\n";
}
'''
with tempfile.TemporaryDirectory() as temp:
    cpp = Path(temp) / "test.cc"
    exe = Path(temp) / "test"
    cpp.write_text(source)
    subprocess.run(["g++", "-std=c++17", "-O2", str(cpp), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)

# A jump to a percentage before the first full layout is published (what a KOReader Sync pull does right after a
# book opens): it must not wait for the page layout of the chapter being left, and must land on the right paragraph.
session = (root / "overlay/main/business/reader/book_session.cc").read_text()
session_h = (root / "overlay/main/business/reader/book_session.h").read_text()
session_nav = (root / "overlay/main/business/reader/book_session_nav.cc").read_text()
resolve = session[session.index("bool BookSession::ResolveProgressPreview("):session.index("bool BookSession::StructureScanInterrupted(")]
handshake = session_h[session_h.index("    bool RequestChapterSizes() {"):session_h.index("    /** @brief Monoleaf: the chapter sizes are known")]
finish = session[session.index("bool BookSession::FinishStructureLayout("):session.index("bool BookSession::FinishLiveRelayout(")]
ready_at = finish.index("structure_sizes_ready_.store(info_.format != BookFormat::kTxt);")
stop_at = finish.index("if (structure_sizes_only_.exchange(false)) {")
assert finish.index("staged.SaveStructureCache(") < ready_at < stop_at < finish.index("staged.PaginateChapter(")
assert session.count("structure_sizes_ready_.store(false);") == session.count("pending_structure_.reset();") == 2
assert "restored_progress_x10_ = cursor.restored_progress_x10_;" in session_nav
assert "cursor->source_sizes_ = pending_structure_->source_sizes_;" in session_nav
request = nav[nav.index("bool RequestReaderNavigation("):nav.index("static void PublishReaderPage(")]
assert "!st.reader.session->RequestChapterSizes();" in request and "idle_after_us = requested_us;" in request
source = f'#include "{root / "overlay/main/business/reader/vertical_text.h"}"\n' + r'''
#include <algorithm>
#include <atomic>
#include <cassert>
#include <functional>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>
#include <iostream>
enum class ContentKind { kText, kImage };
enum class BookReadError { kNone, kCancelled, kInvalidData };
struct ContentBlock { ContentKind kind = ContentKind::kText; std::string text; bool continuation = false; };
using Sink = std::function<bool(ContentBlock&&)>;
struct Doc {
    std::vector<std::vector<ContentBlock>> chapters;
    bool Stream(int c, const Sink& sink) {
        for (auto block : chapters[c]) if (!sink(std::move(block))) return false;
        return true;
    }
    bool StreamChapterBlocks(int c, const Sink& sink, std::nullptr_t = {}, const std::atomic<bool>* = nullptr) { return Stream(c, sink); }
    BookReadError Error() { return BookReadError::kInvalidData; }
    std::string ChapterTitle(int) { return "t"; }
};
static bool insert_title = false;
static std::string FormatChapterOrdinalTitle(int) { return "Chapter"; }
static void EnsureChapterTitleInBlocks(const std::string&, int, std::vector<ContentBlock>& blocks, bool* inserted) {
    if (!insert_title) return;
    blocks.insert(blocks.begin(), ContentBlock{ContentKind::kText, "INSERTED TITLE"});
    *inserted = true;
}
struct LayoutAnchor { bool valid = false; uint32_t source_chapter = 0, source_block = UINT32_MAX, source_offset = 0; bool source_para_start = true; };
struct Protocol {
    std::atomic<bool> structure_sizes_ready_{false}, structure_sizes_only_{false};
''' + handshake + r'''
};
struct BookSession {
    const BookSession* navigation_source_ = nullptr;
    const std::atomic<bool>* navigation_cancelled_ = nullptr;
    std::atomic<bool>* navigation_loading_chapter_ = nullptr;
    std::shared_ptr<const std::vector<uint64_t>> source_sizes_;
    int source_chapter_count_ = 0, restored_progress_x10_ = 0, preview_toc_index_ = 7;
    std::unique_ptr<Doc> epub_, ebook_;
    std::vector<int> ebook_spine_;
    std::vector<LayoutAnchor> source_preview_history_{1};
    mutable std::mutex chapter_io_mu_;
    std::atomic<bool> background_paused_{false};
    mutable std::atomic<BookReadError> error_{BookReadError::kNone};
    bool page_images_mode_ = false;
    LayoutAnchor got;
    bool PrepareSourcePreview(const LayoutAnchor& a) { got = a; return true; }
    bool ResolveProgressPreview(int);
};
''' + resolve + r'''
int main() {
    std::mt19937 rng(20261223);
    for (int round = 0; round < 400; ++round) {
        BookSession s;
        const bool epub = round % 2;
        insert_title = round % 4 < 2;
        auto doc = std::make_unique<Doc>();
        std::vector<uint64_t> sizes{0};
        struct Para { int chapter; uint32_t block; uint64_t begin; std::string text; bool image; };
        std::vector<Para> paras;
        s.source_chapter_count_ = 1 + rng() % 6;
        for (int c = 0; c < s.source_chapter_count_; ++c) {
            s.ebook_spine_.push_back(c);
            doc->chapters.emplace_back();
            uint64_t at = sizes.back();
            uint32_t block = 0;
            const int count = rng() % 12;
            if (count && insert_title) {
                if (!epub) { paras.push_back({c, block, at, "INSERTED TITLE", false}); at += 14; }
                ++block;
            }
            for (int p = 0; p < count; ++p, ++block) {
                const bool image = rng() % 9 == 0;
                std::string text;
                const size_t target = rng() % (rng() % 4 ? 300 : 5000);
                static const char* words[] = {"một ", "tiếng ", "đường ", "page ", "ไทยที่", "漢字", "e\xCC\x81 "};
                do text += words[rng() % 7]; while (text.size() < target);
                paras.push_back({c, block, at, image ? "" : text, image});
                if (image) { doc->chapters[c].push_back({ContentKind::kImage, "", false}); ++at; continue; }
                at += text.size();
                // Long paragraphs arrive in several chunks, cut at character boundaries.
                for (size_t from = 0; from < text.size();) {
                    size_t to = std::min(text.size(), from + 700 + rng() % 900);
                    while (to < text.size() && (static_cast<unsigned char>(text[to]) & 0xC0) == 0x80) ++to;
                    doc->chapters[c].push_back({ContentKind::kText, text.substr(from, to - from), from != 0});
                    from = to;
                }
            }
            sizes.push_back(at);
        }
        if (sizes.back() == 0) continue;
        s.source_sizes_ = std::make_shared<const std::vector<uint64_t>>(sizes);
        (epub ? s.epub_ : s.ebook_) = std::move(doc);
        for (int p = 1; p <= 1000; p += 1 + rng() % 40) {
            assert(s.ResolveProgressPreview(p));
            assert(s.restored_progress_x10_ == p && s.preview_toc_index_ == -1);
            const uint64_t target = (sizes.back() - 1) * p / 1000;
            const Para* want = nullptr;
            for (const auto& para : paras) if (para.begin <= target) want = &para;
            assert(want && int(s.got.source_chapter) == want->chapter && s.got.source_block == want->block);
            const uint64_t into = target - want->begin;
            if (s.got.source_para_start) { assert(s.got.source_offset == 0 && (want->image || into < 400)); continue; }
            const uint32_t o = s.got.source_offset;
            assert(into >= 400 && o < want->text.size() && o <= into + 161 && into <= o + 32u);
            uint32_t cp = 0;
            assert((static_cast<unsigned char>(want->text[o]) & 0xC0) != 0x80);
            ReaderUtf8Decode(want->text, o, &cp);
            assert(!ReaderZeroWidthMark(cp) && !ReaderThaiAttachesLeft(cp));
        }
        std::atomic<bool> cancel{true};
        s.navigation_cancelled_ = &cancel;
        assert(!s.ResolveProgressPreview(500) || s.source_sizes_->back() == 0);
    }
    // The jump and the worker meet without a lock: either the jump sees the sizes, or the worker sees the jump.
    for (int i = 0; i < 4000; ++i) {
        Protocol p;
        bool ready = false, stopped = false;
        std::thread worker([&] { p.structure_sizes_ready_.store(true); stopped = p.structure_sizes_only_.exchange(false); });
        ready = p.RequestChapterSizes();
        worker.join();
        assert(ready || stopped);
        assert(!p.structure_sizes_only_.load());
    }
    std::cout << "PASS: early jump to a percentage lands on the right paragraph, never inside a character, and never waits for the old chapter\n";
}
'''
with tempfile.TemporaryDirectory() as temp:
    cpp = Path(temp) / "test.cc"
    exe = Path(temp) / "test"
    cpp.write_text(source)
    subprocess.run(["g++", "-std=c++17", "-O1", "-g", "-pthread", "-fsanitize=address,undefined",
                    "-fno-sanitize-recover=all", str(cpp), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)

# The settings and the text a change of font waits for belong to the reader's regressions as well.
import runpy
for name in ("test_settings_speed.py", "test_ui_speed.py", "test_chapter_memo.py", "test_reading_network.py", "test_start_screens.py",
             "test_font_speed.py", "test_font_pool.py", "test_page_first.py",
             "test_gauge_touch_start.py", "test_kept_book.py", "test_line_breaks.py", "test_last_page.py", "test_wake_frame.py",
             "test_behind_sheet.py", "test_word_hints.py", "test_step_pace.py", "test_bengali.py",
             "test_font_batch.py", "test_letter_file.py", "test_source_list.py"):
    runpy.run_path(str(Path(__file__).with_name(name)), run_name="__main__")
