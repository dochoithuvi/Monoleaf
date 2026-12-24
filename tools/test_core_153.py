"""Regression checks for the 1.5.3 firmware candidate (host; no hardware claims)."""
from pathlib import Path
import struct
from build_font_data import load_pack, write_pack, FONTPACK_MAX, PARTITION_SIZE
from build_ui_fallback import UI_FALLBACK_KEY, jis, cjk

repo=Path(__file__).resolve().parents[1]
root=repo/"overlay/main"
bank=load_pack(repo/"fonts/fallback/NotoSans-UI-30.ef")
keys={k>>32 for k in bank}
assert 8000 <= len(bank) <= 10000
assert all((k & 0xffffffff) == UI_FALLBACK_KEY<<16 | 2 for k in bank)
assert {cp for cp in jis() if cjk(cp)} <= keys
for letter in "เจ้าชายน้อย星の王子さま日本語カタカナ":
    assert ord(letter) in keys, letter
for mark in (0xe31,0xe34,0xe47,0xe48,0xe49,0xe4c):
    data=bank[(mark<<32)|(UI_FALLBACK_KEY<<16)|2]
    w,h,x,y,adv=struct.unpack("<HHhhH",data[:10])
    assert adv == 0 and w and h and x < 0
for data in bank.values():
    w,h,x,y,adv=struct.unpack("<HHhhH",data[:10])
    assert len(data)==10+(w*h*2+7)//8
assert len(write_pack(bank)) < FONTPACK_MAX//2

# The offline fallback must cover Russian and Ukrainian at every UI/title size.
font_image=load_pack(repo/"overlay/main/assets/fonts/font.fontpack")
for cp in (0x0410,0x0430,0x0404,0x0454,0x0406,0x0456,0x0407,0x0457,0x0490,0x0491):
    for size,bpp in ((18,2),(25,2),(28,2),(30,2),(34,2),(36,2),(42,2),
                     (23|0x8000,2),(25|0x8000,2),(30|0x8000,2),(34|0x8000,2),
                     (42|0x8000,2),(56|0x8000,2),(25,4),(30,4)):
        assert ((cp<<32)|(size<<16)|bpp) in font_image, (hex(cp),size,bpp)
assert len(write_pack(font_image)) <= FONTPACK_MAX
assert (repo/"overlay/main/assets/fonts/font.fontpack").stat().st_size <= PARTITION_SIZE
font=(root/"ui/common/drawing/font/fontpack_lvgl.cc").read_text()
assert "slot->lv.fallback = &slot->unicode" in font
assert "slot->unicode.fallback = &slot->sd" in font
assert "slot->unicode.static_bitmap = 0" in font
assert "out->adv_w = ScaleUnicode(source.advance" in font
assert "get_glyph(dsc->gid.index, kUnicodeSourceKey, 2" in font

ui=(root/"ui/home/monoleaf_audiobooks.cc").read_text()
play=ui.split("void Play(lv_event_t*){",1)[1].split("void SeekTo",1)[0]
tick=ui.split("void Tick(lv_timer_t*){",1)[1].split("void Play",1)[0]
assert "player.mount!=SdAccessMountGeneration()" not in play+tick
assert "SdAccessStatus()" in play and "SaveProgress()" in play
assert "if(SdAccessIsQuiescing())return;" in tick
audio=(root/"business/app_store/app_audio_player.cc").read_text()
assert "awake_.emplace(PowerNeed::StandbyInhibit)" in audio
assert "awake_.reset()" in audio
assert "(opened_ && (size != file_size_ || info.st_mtime != modified_))" in audio
assert "(opened_ && header != header_)" in audio
assert "if (!suspended)" in audio and "pdMS_TO_TICKS(50)" in audio

lang=(root/"assets/lang_home.cc").read_text()
assert "kLangZh" not in lang
assert 'return "en-US";' in lang
assert 'saved != "en-US"' in lang
assert '{"zh-CN",' not in (root/"ui/apps/settings/settings_language_tab.cc").read_text()
sync=(root/"ui/apps/book/reader/monoleaf_kosync_reader.cc").read_text()
assert "ScreenShowChoiceDialog" not in sync
assert "s_revision != result->revision" in sync
assert "st.reader.open_token.load() != result->token" in sync
assert "RequestReaderNavigation(BookSession::NavigationKind::kProgress, result->remote.permille)" in sync
assert "s_open.revision = s_revision;" in sync
assert "s_open.revision == s_revision" in sync
assert "result->remote.network_unavailable && !s_open.retry_used" in sync
assert "s_open.closing || s_open.path != result->path" in sync
assert "s_open.retry_pending=false;" in sync
assert "s_open.retry_used=true;" in sync
assert "st.reader.open_token.load()!=s_open.token || s_revision!=s_open.revision" in sync
kosync=(root/"business/reader/monoleaf_kosync.cc").read_text()
assert "&remote.network_unavailable" in kosync
assert "if(network_unavailable) *network_unavailable=true;" in kosync
adapter=(root/"ui/common/drawing/adapter/epdiy/lv_adapter_epdiy.cc").read_text()
assert "monoleaf_network::NotifyOnline(network_view);" in adapter
assert 'ui/apps/book/reader/monoleaf_kosync_reader.h' not in adapter
assert "SetOnlineObserver(MonoleafKosyncOnNetworkReady)" in sync
# Kept uploads also go out after the book is closed, so the observer stays registered.
assert "SetOnlineObserver(nullptr)" not in sync and "KosyncRetryPushes();" in sync
assert "MonoleafKosyncOnReaderNavigation();" in (root/"ui/apps/book/book_nav.cc").read_text()
print("PASS UI bank: JIS coverage & Thai marks; audio remount/idle, English-only, automatic sync source regressions")

# Compile and execute the real Unicode scaler/bitmap callbacks with representative
# glyphs from the committed bank and stand-ins for the LVGL draw-buffer types.
import subprocess
import tempfile

headers = r"""
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cassert>
#include <cstddef>
#include <vector>
struct GlyphInfo { uint16_t width,height; int16_t x_offset,y_offset; uint16_t advance,bmp_len; const uint8_t* bitmap; };
struct FontpackLvglFontpackLvFont {uint16_t size;};
struct lv_font_t {const void* dsc; int16_t line_height,base_line;};
enum {LV_FONT_GLYPH_FORMAT_A8=8, LV_COLOR_FORMAT_A8=8};
struct lv_font_glyph_dsc_t {
 uint16_t adv_w,box_w,box_h; int16_t ofs_x,ofs_y; unsigned stride,format,is_placeholder;
 struct {uint32_t index;} gid; bool req_raw_bitmap;
};
struct lv_draw_buf_t {
 struct {unsigned stride,w,h,cf;} header;
 unsigned data_size; uint8_t* data;
};
static unsigned lv_draw_buf_width_to_stride(unsigned w,int){return (w+3)&~3u;}
static void lv_draw_buf_flush_cache(lv_draw_buf_t*,void*){}
"""
samples=[]
for ch in "日語カเจ้า":
    cp=ord(ch)
    raw=bank[(cp<<32)|(UI_FALLBACK_KEY<<16)|2]
    w,h,x,y,adv=struct.unpack("<HHhhH",raw[:10])
    arr="g"+str(cp)
    headers+=f"static const uint8_t {arr}[]={{"+",".join(map(str,raw[10:]))+"};\n"
    samples.append(f"case {cp}: *out={{{w},{h},{x},{y},{adv},{len(raw)-10},{arr}}}; return true;")
headers+="static bool get_glyph(uint32_t cp,uint16_t key,uint16_t bpp,GlyphInfo* out){if(key!=(0x4000|30)||bpp!=2)return false; switch(cp){"+''.join(samples)+"default:return false;}}\n"
implementation=font[font.index("static constexpr uint16_t kUnicodeSourceSize"):font.index("static void EstimateMetrics")]
main=r"""
int main(){
 for(unsigned px:{23u,25u,30u,34u,42u,56u}){
   FontpackLvglFontpackLvFont f{static_cast<uint16_t>(px|0x8000)};
   lv_font_t lv{&f,static_cast<int16_t>(px+px/5),static_cast<int16_t>(px/5)};
   for(auto cp:{0x65e5u,0x8a9eu,0x30abu,0x0e40u,0x0e08u,0x0e49u,0x0e32u}){
     lv_font_glyph_dsc_t dsc{};
     assert(UnicodeGlyph(&lv,&dsc,cp,0));
     assert(dsc.box_h<=lv.line_height && dsc.ofs_y>=-lv.base_line);
     if(cp==0x0e49u) assert(!dsc.adv_w);
     unsigned stride=lv_draw_buf_width_to_stride(dsc.box_w,8);
     unsigned n=stride*dsc.box_h;
     std::vector<uint8_t> bytes(n+16,0xfe);
     lv_draw_buf_t buf{{stride,0,0,0},n,bytes.data()};
     assert(UnicodeBitmap(&dsc,&buf)==&buf);
     assert(buf.header.w==dsc.box_w && buf.header.h==dsc.box_h && buf.header.cf==8);
     assert(std::any_of(bytes.begin(),bytes.begin()+n,[](auto x){return x>0;}));
     assert(std::all_of(bytes.begin()+n,bytes.end(),[](auto x){return x==0xfe;}));
     buf.data_size=n-1;
     assert(!UnicodeBitmap(&dsc,&buf));
     dsc.req_raw_bitmap=true;
     assert(!UnicodeBitmap(&dsc,&buf));
   }
   lv_font_glyph_dsc_t missing{};
   assert(!UnicodeGlyph(&lv,&missing,'A',0));
 }
}
"""
with tempfile.TemporaryDirectory() as tmp:
    cpp=Path(tmp)/"glyph.cc"
    exe=Path(tmp)/"glyph"
    cpp.write_text(headers+implementation+main)
    subprocess.run(["c++","-std=c++17","-Wall","-Wextra","-Werror",str(cpp),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS actual Unicode bitmap scaler: six interface sizes, glyph bounds, zero advance and buffer safety")
