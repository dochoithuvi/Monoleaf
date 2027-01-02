"""Regression checks for the 1.5.3 firmware candidate (host; no hardware claims)."""
from pathlib import Path
import os
import struct
from build_font_data import load_pack, write_pack, FONTPACK_MAX, LATIN
from build_ui_fallback import UI_FALLBACK_KEY, jis, cjk
import re
import subprocess
import tempfile


def parse_english_catalog(source):
    macro = source.split("#define LANG_STRING_LIST(X)", 1)[1].split("// 构建时导出", 1)[0]
    entries = re.findall(r'\bX\(([A-Z0-9_]+),\s*"(?:[^"\\]|\\.)*",\s*"((?:[^"\\]|\\.)*)"\)', macro, re.S)
    assert entries and len(entries) == len({name for name, _ in entries}), "duplicate English IDs"
    return dict(entries)


def parse_sparse_locale(source):
    entries = re.findall(r'\{\s*LangStringId::([A-Z0-9_]+)\s*,\s*(nullptr|"(?:[^"\\]|\\.)*")\s*\}', source, re.S)
    assert len(entries) == len({name for name, _ in entries}), "duplicate locale IDs"
    return dict(entries)


def printf_signature(text):
    signature = []
    for match in re.finditer(r'%(?:[-+ #0]*)(?:\d+|\*)?(?:\.(?:\d+|\*))?(?:hh|h|ll|l|j|z|t|L)?(.)', text):
        conversion = match.group(1)
        if conversion != '%':
            signature.append(match.group(0))
    return signature


def compile_cpp(source, *include_dirs):
    with tempfile.TemporaryDirectory() as tmp:
        cpp = Path(tmp) / "check.cc"
        exe = Path(tmp) / ("check.exe" if os.name == "nt" else "check")
        cpp.write_text(source, encoding="utf-8")
        command = ["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror"]
        command += [f"-I{path}" for path in include_dirs]
        subprocess.run(command + [str(cpp), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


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
font=(root/"ui/common/drawing/font/fontpack_lvgl.cc").read_text()
assert "slot->lv.fallback = &slot->unicode" in font
assert "slot->unicode.fallback = &slot->sd" in font
assert "slot->unicode.static_bitmap = 0" in font
assert "out->adv_w = ScaleUnicode(source.advance" in font
assert font.count("UnicodeSource(") == 3, "metrics and picture must come from the same glyph"
assert "font == &f->lv && RussianIndex(letter) >= 0" in font, "the thin letters of the pack must not win"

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

lang=(root/"assets/lang_home.cc").read_text(encoding="utf-8")
assert "kLangZh" not in lang
assert 'std::strcmp(code, locale.choice.code) == 0' in lang
assert 'return kLangLocales[0];' in lang and '{{"en-US", "English"}, nullptr, 0, 0}' in lang
assert 'const auto& locale = LangFindLocale(code);' in lang
assert 'LangSetLanguage(saved.c_str(), false);' in lang
assert 'saved != "en-US"' not in lang
assert 'LangApplyLiterals(kLangEn);' in lang
assert 'LangStringId::kCount' in lang
assert 's_language_revision' in lang and '++s_language_revision;' in lang
assert 'uint32_t LangRevision()' in lang
persist = lang.split("static void LangPersistTask(void*)", 1)[1].split("const char* LangCurrent()", 1)[0]
assert "lv_" not in persist and "Screen" not in persist
assert 's_pending_language = normalized;' in lang and 's_language_writer' in lang
assert 'if (code != s_pending_language)' in persist and 'failures >= 3' in persist
english = parse_english_catalog(lang)
languages = {
    "id-ID": ("Bahasa Indonesia", "Bahasa"),
    "cs-CZ": ("Čeština", "Jazyky"),
    "da-DK": ("Dansk", "Sprog"),
    "de-DE": ("Deutsch", "Sprachen"),
    "es-ES": ("Español", "Idiomas"),
    "fr-FR": ("Français", "Langues"),
    "it-IT": ("Italiano", "Lingue"),
    "hu-HU": ("Magyar", "Nyelvek"),
    "nl-NL": ("Nederlands", "Talen"),
    "nb-NO": ("Norsk bokmål", "Språk"),
    "pl-PL": ("Polski", "Języki"),
    "pt-BR": ("Português (Brasil)", "Idiomas"),
    "fi-FI": ("Suomi", "Kielet"),
    "sv-SE": ("Svenska", "Språk"),
    "vi-VN": ("Tiếng Việt", "Ngôn ngữ"),
    "tr-TR": ("Türkçe", "Diller"),
    "ru-RU": ("Русский", "Языки"),
    "uk-UA": ("Українська", "Мови"),
    "zh-Hans": ("简体中文", "语言"),
    "ja-JP": ("日本語", "言語"),
}
# Letters every reader has: the program brings the Russian ones, the bank of the font pack has Chinese and Japanese.
letters_source = (root/"ui/common/drawing/font/monoleaf_russian_letters.h").read_text()
from build_russian_letters import LETTERS, FACES
assert "kLetters[] = {" + ", ".join(map(hex, LETTERS)) + "}" in letters_source, "run tools/build_russian_letters.py"
assert "kFaceSize[] = {" + ", ".join(str(size) for _, size in FACES) + "}" in letters_source
RUSSIAN = set(LETTERS)
def has_glyph(code, char):
    cp = ord(char)
    return any(lo <= cp <= hi for lo, hi in LATIN) or (code in ("ru-RU", "uk-UA") and cp in RUSSIAN) or cp in keys
catalogs = {}
lang_headers = "\n".join(path.read_text(encoding="utf-8") for path in (root/"assets").glob("*.h"))
names_in_order = [entry for entry in re.findall(r'LANG_LOCALE\("([^"]+)", "([^"]+)", (k\w+)\),', lang)]
assert names_in_order == [(code, name, "k" + code.replace("-", "").capitalize()) for code, (name, _) in languages.items()]
for code, (name, title) in languages.items():
    assert all(has_glyph(code, char) for char in name if char.isalpha()), name
    catalog = parse_sparse_locale((root/f"assets/locales/{code}.inc").read_text(encoding="utf-8"))
    assert catalog["SETTINGS_TAB_LANGUAGE"] == f'"{title}"', code
    assert set(catalog) <= set(english), (code, set(catalog) - set(english))
    for key, translated in catalog.items():
        assert f"LangString_{key};" in lang_headers, f"missing declaration: {key}"
        if translated not in ("nullptr", '""'):
            assert printf_signature(english[key]) == printf_signature(translated[1:-1]), (code, key)
            assert all(
                has_glyph(code, char)
                for char in translated[1:-1] if char.isalpha() or ord(char) >= 0x2E80
            ), (code, key)
    catalogs[code] = catalog

polish = catalogs["pl-PL"]
settings_labels = {
    "SETTINGS_KEY_HOME_KEY", "SETTINGS_KEY_BOTTOM_PREVIOUS_KEY", "SETTINGS_KEY_BOTTOM_NEXT_KEY",
    "SETTINGS_KEYS_GESTURE_SWITCH", "SETTINGS_KEYS_GESTURE_RECOGNITION",
    "SETTINGS_KEYS_FUNCTION_HELP", "SETTINGS_TAB_HAPTIC", "SETTINGS_TAB_FRONTLIGHT",
    "SETTINGS_ABOUT_MODEL", "SETTINGS_ABOUT_CORES_FMT", "SETTINGS_DEVICE_INFORMATION",
}
settings_labels.update(key for key in english if key.startswith(("SETTINGS_UPDATE_", "SETTINGS_SYNC_")))
assert settings_labels <= polish.keys(), settings_labels - polish.keys()
for code in languages.keys() - {"pl-PL"}:
    for key in polish.keys() | {"LIBRARY_BOOK_COUNT_ONE", "LIBRARY_BOOK_COUNT_OTHER"}:
        assert catalogs[code].get(key) not in (None, '""', "nullptr"), (code, key)

# Model the exact static-slot contract: English is restored before every nonempty override.
def effective_slots(sparse):
    slots = dict(english)
    for key, value in sparse.items():
        if value not in (None, "nullptr", '""'):
            slots[key] = value[1:-1]
    return slots
for code, catalog in catalogs.items():
    slots = effective_slots(catalog)
    assert slots["SETTINGS_TAB_LANGUAGE"] == languages[code][1]
    for key in english.keys() - catalog.keys():
        assert slots[key] == english[key], (code, key)
assert effective_slots({}) == english
for empty in ('""', "nullptr"):
    assert effective_slots({"NAV_HOME": empty})["NAV_HOME"] == english["NAV_HOME"]
assert parse_sparse_locale('{LangStringId::NAV_HOME, nullptr}') == {"NAV_HOME": "nullptr"}
assert printf_signature("%u h %u min and %.60s") == ["%u", "%u", "%.60s"]
print("PASS localization catalogs: twenty-one languages, coverage, fallback, format signatures and boot wiring")

# Exercise the validation shared by NVS export and SD import with the menu's language codes.
config = (root/"sysmgmt/storage/user_config.cc").read_text(encoding="utf-8")
language_validation = config.split('if (HasKey(field, "language")) {', 1)[1].split('if (HasKey(field, "tap_zones"))', 1)[0]
choice_codes = ", ".join(f'{{"{code}"}}' for code in ("en-US", *languages))
# The same limit guards the settings file on the card; a code it cuts off would be English again at the next start.
language_limit = int(re.search(r'CFG_TEXT\("ui", "language", LANG_DEFAULT_CODE, (\d+)\)', config).group(1))
assert max(map(len, languages)) <= language_limit
compile_cpp(r'''
#include <cassert>
#include <cstddef>
#include <cstring>

struct LangLanguageChoice { const char* code; };
static constexpr LangLanguageChoice choices[] = {''' + choice_codes + r'''};

const LangLanguageChoice* LangLanguageAt(size_t index) {
    return index < sizeof(choices) / sizeof(choices[0]) ? &choices[index] : nullptr;
}

static bool ValidLanguage(const char* text) {''' + language_validation + r'''

int main() {
    for (const auto& choice : choices) {
        assert(ValidLanguage(choice.code));
    }
    assert(!ValidLanguage(""));
    assert(!ValidLanguage("zz-ZZ"));
    assert(!ValidLanguage("PL-pl"));
}
''')
print("PASS settings synchronization accepts all menu languages and rejects unknown codes")

plural_test = r'''
#include "lang_plural.h"
#include <cassert>
#include <cstring>
#include <string>
#include <utility>
static const char* active = "en-US";
const char* LangCurrent() { return active; }
const char* LangString_LIBRARY_BOOK_COUNT_ONE = "book";
const char* LangString_LIBRARY_BOOK_COUNT_OTHER = "books";
static std::string Count(unsigned value, size_t size = 64) {
    char out[64];
    std::memset(out, 0x5a, sizeof(out));
    LangFormatBookCount(value, out, size);
    assert(out[sizeof(out) - 1] == 0x5a);
    return out;
}
int main() {
    for (unsigned n : {0u, 1u, 2u, 4u, 5u, 11u, 12u, 13u, 14u, 21u, 22u, 23u, 24u, 25u,
                       111u, 112u, 113u, 114u, 122u, 123u, 124u}) {
        active = "en-US";
        const std::string english = Count(n);
        assert(english == std::to_string(n) + (n == 1 ? " book" : " books"));
        active = "pl-PL";
        const char* form = n == 1 ? " książka" :
            (n % 10 >= 2 && n % 10 <= 4 && (n % 100 < 12 || n % 100 > 14) ? " książki" : " książek");
        assert(Count(n) == std::to_string(n) + form);
    }
    active = "pl-PL";
    assert(Count(1) == "1 książka");
    assert(Count(2) == "2 książki");
    assert(Count(5) == "5 książek");
    struct BookNouns {
        const char* code;
        const char* one;
        const char* other;
        const char* zero;
    };
    for (const auto& nouns : {
             BookNouns{"fr-FR", "livre", "livres", "0 livre"},
             BookNouns{"de-DE", "Buch", "Bücher", "0 Bücher"},
             BookNouns{"es-ES", "libro", "libros", "0 libros"},
             BookNouns{"it-IT", "libro", "libri", "0 libri"},
             BookNouns{"nl-NL", "boek", "boeken", "0 boeken"},
             BookNouns{"pt-BR", "livro", "livros", "0 livro"},
             BookNouns{"vi-VN", "cuốn", "cuốn", "0 cuốn"},
             BookNouns{"ja-JP", "冊", "冊", "0 冊"},
             BookNouns{"sv-SE", "bok", "böcker", "0 böcker"},
             BookNouns{"fi-FI", "kirja", "kirjaa", "0 kirjaa"},
             BookNouns{"hu-HU", "könyv", "könyv", "0 könyv"},
             BookNouns{"tr-TR", "kitap", "kitap", "0 kitap"},
         }) {
        active = nouns.code;
        LangString_LIBRARY_BOOK_COUNT_ONE = nouns.one;
        LangString_LIBRARY_BOOK_COUNT_OTHER = nouns.other;
        assert(Count(0) == nouns.zero);
        assert(Count(1) == std::string("1 ") + nouns.one);
        assert(Count(2) == std::string("2 ") + nouns.other);
    }
    active = "cs-CZ";
    LangString_LIBRARY_BOOK_COUNT_ONE = "kniha";
    LangString_LIBRARY_BOOK_COUNT_OTHER = "knih";
    assert(Count(0) == "0 knih" && Count(1) == "1 kniha" && Count(2) == "2 knihy" && Count(4) == "4 knihy" && Count(5) == "5 knih" &&
           Count(21) == "21 knih" && Count(22) == "22 knih");
    for (const char* cyrillic : {"ru-RU", "uk-UA"}) for (const auto& form : {std::pair<unsigned, const char*>{0, "книг"}, {1, "книга"}, {2, "книги"}, {4, "книги"}, {5, "книг"},
                             {11, "книг"}, {12, "книг"}, {14, "книг"}, {21, "книга"}, {22, "книги"}, {111, "книг"}, {121, "книга"}}) {
        active = cyrillic;
        assert(Count(form.first) == std::to_string(form.first) + " " + form.second);
    }
    const auto date = [](const char* language, bool month) {
        active = language;
        char out[48];
        month ? LangFormatMonthYear("M", 2027, out, sizeof(out)) : LangFormatDay("D", 31, 1, out, sizeof(out));
        return std::string(out);
    };
    assert(date("en-US", true) == "M 2027" && date("en-US", false) == "D, 31/1");
    assert(date("ru-RU", true) == "M 2027" && date("vi-VN", true) == "M, 2027" && date("vi-VN", false) == "D, 31/1");
    for (const char* code : {"zh-Hans", "ja-JP"}) {
        assert(date(code, true) == "2027年M" && date(code, false) == "1月31日 D");
    }
    assert(date("hu-HU", true) == "2027. M" && date("hu-HU", false) == "01. 31., D" && date("sv-SE", false) == "D, 31/1");
    active = "pl-PL";
    char guarded[8];
    std::memset(guarded, 0x5a, sizeof(guarded));
    LangFormatBookCount(122, guarded, 4);
    assert(guarded[3] == '\0' && guarded[4] == 0x5a);
    guarded[0] = 0x5a;
    LangFormatBookCount(5, guarded, 0);
    assert(guarded[0] == 0x5a);
}
'''
compile_cpp(plural_test, root/"assets")
print("PASS actual plural helper: twenty-one languages and bounded output")

settings_language = (root/"ui/apps/settings/settings_language_tab.cc").read_text()
assert '{"zh-CN",' not in settings_language
assert 'LangSetLanguage(code, true)' in settings_language
assert 'std::strcmp(LangCurrent(), code) == 0' in settings_language
assert 'SettingsScreen::RefreshLanguage();' in settings_language
settings_source = (root/"ui/apps/settings/settings_screen.cc").read_text()
assert 'void SettingsScreen::RefreshLanguage()' in settings_source
assert 'CreateCurrent()' in settings_source and 'ScreenLoadReplace' in settings_source
assert 'LangRevision()' in settings_source
book_nav = (root/"ui/apps/book/book_nav.cc").read_text()
assert 'language_revision' in book_nav and 'LangRevision()' in book_nav
print("PASS localization wiring: UI-thread refresh, active rows, revision-gated reader reconstruction")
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
print("PASS UI bank: JIS coverage & Thai marks; audio remount/idle and automatic sync source regressions")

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
struct FontpackLvglFontpackLvFont {uint16_t size,bpp=2; uint8_t embolden=0;};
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
headers+="static bool PackGlyph(uint32_t cp,uint16_t key,uint16_t bpp,GlyphInfo* out){if(key!=(0x4000|30)||bpp!=2)return false; switch(cp){"+''.join(samples)+"default:return false;}}\n"
implementation=font[font.index("static constexpr uint16_t kUnicodeSourceSize"):font.index("static void EstimateMetrics")]
main=r"""
int main(){
 for(unsigned px:{23u,25u,30u,34u,42u,56u}){
   FontpackLvglFontpackLvFont f{static_cast<uint16_t>(px|0x8000)};
   lv_font_t lv{&f,static_cast<int16_t>(px+px/5),static_cast<int16_t>(px/5)};
   for(auto cp:{0x65e5u,0x8a9eu,0x30abu,0x0e40u,0x0e08u,0x0e49u,0x0e32u,0x42fu}){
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
compile_cpp(letters_source.replace("#pragma once","")+headers+implementation+main)
# Every Russian letter at every size of the screens: the right face, its picture untouched at its own size, inside the line.
main=r"""
int main(){
 using namespace russian_letters;
 struct Case{unsigned size,bpp,embolden,face;};
 for(const Case& c:{Case{25,2,0,0},{30,2,0,1},{34,2,0,1},{42,2,0,1},{18,2,0,0},{23|0x8000,2,0,2},{25|0x8000,2,0,2},{30|0x8000,2,0,2},
                    {34|0x8000,4,0,3},{42|0x8000,4,0,3},{56|0x8000,4,0,3},{25,4,0,2},{30,4,0,2},{42,4,0,1},{30,2,1,2}}){
   FontpackLvglFontpackLvFont f{static_cast<uint16_t>(c.size),static_cast<uint16_t>(c.bpp),static_cast<uint8_t>(c.embolden)};
   const int px=c.size&0x7fff;
   lv_font_t lv{&f,static_cast<int16_t>(px*7/5),static_cast<int16_t>(px*3/10)};  // about what EstimateMetrics() finds
   assert(RussianFace(&f)==c.face);
   for(unsigned i=0;i<kLetterCount;++i){
     assert(RussianIndex(kLetters[i])==int(i));
     lv_font_glyph_dsc_t dsc{};
     assert(UnicodeGlyph(&lv,&dsc,kLetters[i],0));
     assert((dsc.gid.index&0xffffff)==kLetters[i] && dsc.adv_w>0 && dsc.adv_w<=px+px/4);
     assert(dsc.ofs_y>=-lv.base_line && dsc.ofs_y+dsc.box_h<=lv.line_height-lv.base_line);
     const unsigned stride=lv_draw_buf_width_to_stride(dsc.box_w,8),n=stride*dsc.box_h;
     std::vector<uint8_t> bytes(n+16,0xfe);
     lv_draw_buf_t buf{{stride,0,0,0},n,bytes.data()};
     assert(UnicodeBitmap(&dsc,&buf)==&buf);
     assert(std::all_of(bytes.begin()+n,bytes.end(),[](auto x){return x==0xfe;}));
     if(px==kFaceSize[c.face]){
       const auto& g=kGlyphs[c.face][i];
       assert(dsc.box_w==g.width && dsc.box_h==g.height && dsc.ofs_x==g.x && dsc.ofs_y==g.y && dsc.adv_w==g.advance);
       for(unsigned k=0;k<unsigned(g.width)*g.height;++k)
         assert(bytes[k/g.width*stride+k%g.width]==((kBits[g.bits+k/4]>>(6-2*(k%4)))&3)*85);
     }
   }
   for(auto cp:{0x40fu,0x452u,0x3ffu,0x492u,0x41u}) assert(RussianIndex(cp)<0);
   lv_font_glyph_dsc_t bad{};bad.box_w=bad.box_h=4;bad.gid.index=0x410u|9u<<24;uint8_t pixels[64];
   lv_draw_buf_t buf{{8,0,0,0},64,pixels};
   assert(!UnicodeBitmap(&bad,&buf));
 }
}
"""
compile_cpp(letters_source.replace("#pragma once","")+headers+implementation+main)
print("PASS Russian letters: %d letters at every size of the screens, bold where the Latin ones are" % len(LETTERS))
print("PASS actual Unicode bitmap scaler: six interface sizes, glyph bounds, zero advance and buffer safety")
