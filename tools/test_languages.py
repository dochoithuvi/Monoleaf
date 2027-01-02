"""1.9.5: the packed texts of the 20 languages beside English, how they are loaded, and when a reader is asked for one."""
from pathlib import Path
import re
import subprocess
import tempfile
import zlib

import build_locales

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
source = (ROOT / "assets/lang_home.cc").read_text(encoding="utf-8")
packed = (ROOT / "assets/locales/packed_locales.h").read_text(encoding="utf-8")
english = re.findall(r'^    X\(([A-Z0-9_]+), "(?:[^"\\]|\\.)*",\s*"((?:[^"\\]|\\.)*)"\)', source.split("#define LANG_EXTERNAL_LITERAL_LIST")[0], re.M)

# The header is the .inc files. The packed bytes may differ between versions of zlib, the texts may not.
locales = build_locales.load()
ids = build_locales.order(locales)
assert re.findall(r"^    X\((\w+)\)", packed, re.M) == ids, "run tools/build_locales.py"
assert set(ids) <= {key for key, _ in english}
raw = {}
for code, texts in locales.items():
    name = build_locales.symbol(code)
    body = re.search(rf" {name}\[\] = \{{(.*?)\}};", packed, re.S)
    assert body, f"{code}: run tools/build_locales.py"
    raw[code] = zlib.decompress(bytes(map(int, body.group(1).replace("\n", "").strip(",").split(","))))
    assert raw[code] == build_locales.blob(texts, ids), f"{code}: run tools/build_locales.py"
    assert f"{name}Size = {len(raw[code])};" in packed and raw[code].count(0) == len(ids)
assert len(re.findall(r"\[\] = \{", packed)) == len(locales) == 20
size = sum(len(zlib.compress(data, 9)) for data in raw.values())
assert size < 96 * 1024  # in the application, which has to stay below its update size
assert ".inc" not in source
print(f"PASS languages: the header holds the texts of the files, {size // 1024} KB for {len(locales)}")

# Nobody needs to know C to see that a way through the settings is spelled as the screens spell it.
for code, texts in locales.items():
    assert texts["NAV_SETTINGS"] in texts["FIRST_HOME_LATER"] and texts["SETTINGS_CATEGORY_HOME"] in texts["FIRST_HOME_LATER"], code

headers = {
    "config.h": '#define BOARD_DEFAULT_LANGUAGE "en-US"\n',
    "esp_log.h": "inline void Log(const char*, const char*, ...) {}\n#define ESP_LOGE(...) Log(__VA_ARGS__)\n",
    "esp_heap_caps.h": """#include <cstdlib>
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
inline bool no_memory = false;
inline int allocations = 0;
inline void* heap_caps_malloc(size_t size, int) { return no_memory ? nullptr : (++allocations, std::malloc(size)); }
inline void heap_caps_free(void* p) { --allocations; std::free(p); }
""",
    "freertos/FreeRTOS.h": "#define pdMS_TO_TICKS(x) (x)\ninline void vTaskDelay(int) {}\n",
    "freertos/task.h": "",
    "zlib.h": """typedef unsigned long uLongf;
#define Z_OK 0
int uncompress(unsigned char* out, uLongf* size, const unsigned char* in, unsigned long in_size);
""",
    "sysmgmt/tasks/task_executor.h": """#include <functional>
#include <vector>
enum class TaskDomain { Storage };
inline std::vector<std::function<void()>> jobs;
struct TaskExecutor { static bool Schedule(std::function<void()> f, TaskDomain) { jobs.push_back(std::move(f)); return true; } };
""",
    "infra/storage/settings.h": """#include <map>
#include <string>
inline std::map<std::string, std::string> nvs;
inline bool nvs_broken = false;
struct Settings {
    std::string ns;
    Settings(const std::string& n, bool = false) : ns(n + ".") {}
    std::string GetString(const std::string& k, const std::string& d = "") { return nvs_broken || !nvs.count(ns + k) ? d : nvs[ns + k]; }
    bool SetString(const std::string& k, const std::string& v) { if (nvs_broken) return false; nvs[ns + k] = v; return true; }
    int32_t GetInt(const std::string& k, int32_t d = 0) { return nvs_broken || !nvs.count(ns + k) ? d : std::stoi(nvs[ns + k]); }
    bool SetInt(const std::string& k, int32_t v) { return SetString(k, std::to_string(v)); }
    bool Commit() { return !nvs_broken; }
    bool ReadFailed() const { return nvs_broken; }
};
""",
    "business/weather/weather_cache.h": "struct WeatherPhenom { const char *code, *zh, *en_day, *en_night; };\n",
}
declared = (ROOT / "assets/lang_config.h").read_text()
# The declarations of the other lists are in files of the upstream firmware; the definitions are in the file under test.
missing = [key for key, _ in english if f"LangString_{key};" not in declared]
for name in re.findall(r'#include "(assets/lang_\w+\.h)"', source):
    if not (ROOT / name).exists():
        headers[name] = ""
headers["assets/lang_log.h"] = "".join(f"extern const char* LangString_{key};\n" for key in missing)


def c_string(data):
    return "".join(f"\\{byte:03o}" for byte in data)


def check(code):
    rows = "".join(f'    {{"{key}", &LangString_{key}, "{text}", "{c_string(locales[code].get(key, "").encode())}"}},\n' for key, text in english)
    return f"static const Expected k{code.replace('-', '')}[] = {{\n{rows}}};\n"


codes = list(locales)
code = r'''
#include <cassert>
#include <cstdio>
#include "assets/lang_home.cc"
struct Expected { const char* key; const char* const* slot; const char* english; const char* text; };
CHECKS
struct Locale { const char* code; const unsigned char* packed; const char* plain; size_t size; const Expected* expected; size_t count; };
PLAIN
static const Locale kAll[] = {ALL};
static int broken = 0;
int uncompress(unsigned char* out, uLongf* size, const unsigned char* in, unsigned long) {
    for (const auto& locale : kAll) if (locale.packed == in) {
        assert(*size == locale.size);
        std::memcpy(out, locale.plain, locale.size);
        if (broken == 1) return -3;
        if (broken == 2) *size -= 1;
        if (broken == 3) out[locale.size - 1] = 'x';
        if (broken == 4) out[0] = '\0';
        return Z_OK;
    }
    std::abort();
}
static void Shown(const Locale* locale) {
    const auto* rows = locale ? locale->expected : kAll[0].expected;
    for (size_t i = 0; i < kAll[0].count; ++i) {
        const char* want = locale && rows[i].text[0] ? rows[i].text : rows[i].english;
        if (std::strcmp(*rows[i].slot, want) != 0) { std::printf("%s %s: %s\n", LangCurrent(), rows[i].key, *rows[i].slot); std::abort(); }
    }
}
static void Work() { auto todo = std::move(jobs); jobs.clear(); for (auto& f : todo) f(); }
static bool Start() { LangInitFromNvs(); return LangNeverChosen(); }
int main() {
    assert(std::strcmp(LangCurrent(), "en-US") == 0 && allocations == 0); Shown(nullptr);
    size_t count = 0; while (LangLanguageAt(count)) ++count;
    assert(count == 21 && sizeof(kAll) / sizeof(kAll[0]) == 20);

    // Texts that cannot be had: English, whole, and the next try works.
    for (int fault = 0; fault <= 4; ++fault) {
        no_memory = fault == 0; broken = fault;
        LangSetLanguage("ja-JP", false);
        assert(std::strcmp(LangCurrent(), "en-US") == 0 && std::strcmp(LangCurrentName(), "English") == 0 && allocations == 0); Shown(nullptr);
    }
    // The choice itself is kept for the next start.
    no_memory = true; LangSetLanguage("sv-SE", true); Work(); no_memory = false; broken = 0;
    assert(nvs["ui.language"] == "sv-SE" && !LangNeverChosen() && std::strcmp(LangCurrent(), "en-US") == 0);

    // Every language twice: all texts, English where one is missing, unpacked once; texts of earlier languages stay readable.
    const char* before[20] = {};
    for (int round = 0; round < 2; ++round) for (size_t i = 0; i < 20; ++i) {
        const uint32_t revision = LangRevision();
        assert(LangSetLanguage(kAll[i].code, false) && LangRevision() == revision + 1 && std::strcmp(LangCurrent(), kAll[i].code) == 0);
        Shown(&kAll[i]);
        assert(!LangSetLanguage(kAll[i].code, false) && LangRevision() == revision + 1);
        if (!round) before[i] = LangString_NAV_SETTINGS; else assert(before[i] == LangString_NAV_SETTINGS);
        assert(allocations == (round ? 20 : static_cast<int>(i) + 1));
    }
    for (const char* text : before) assert(std::strlen(text) > 0);
    LangSetLanguage("xx-XX", false); assert(std::strcmp(LangCurrent(), "en-US") == 0); Shown(nullptr);

    // Asked: a new reader, and one whose settings file says "en-US", which it does for everyone. Not asked: another language.
    nvs.clear(); assert(Start());
    nvs["ui.language"] = "en-US"; assert(Start());
    nvs["ui.language"] = "zh-CN"; assert(Start());  // no longer a language of the menu
    nvs["ui.language"] = "de-DE"; assert(!Start() && std::strcmp(LangCurrent(), "de-DE") == 0);
    // Settings that cannot be read are not "never chosen".
    nvs.clear(); nvs_broken = true; assert(!Start()); nvs_broken = false;
    // Answered once, English included.
    assert(Start()); LangSetLanguage("en-US", true); assert(!LangNeverChosen()); Work();
    assert(nvs["ui.language"] == "en-US" && !Start());
    // Loading without a choice settles nothing; a choice that could not be saved is asked again at the next start.
    nvs.clear(); Start(); LangSetLanguage("fr-FR", false); assert(LangNeverChosen());
    nvs_broken = true; LangSetLanguage("fr-FR", true); assert(!LangNeverChosen()); Work(); nvs_broken = false; assert(nvs.empty() && Start());
    LangSetLanguage("zh-Hans", true); LangSetLanguage("cs-CZ", true); assert(jobs.size() == 1); Work();
    assert(nvs["ui.language"] == "cs-CZ" && nvs["ui.lang_chosen"] == "1" && !Start() && std::strcmp(LangCurrentName(), "Čeština") == 0);
    std::puts("PASS languages: every text of 21, English after a failure, asked once");
}
'''
names = [c.replace("-", "") for c in codes]
code = code.replace("CHECKS", "".join(check(c) for c in codes)).replace(
    "PLAIN", "".join(f'static const char kPlain{n}[] = "{c_string(raw[c])}";\n' for c, n in zip(codes, names))).replace(
    "ALL}", ", ".join(f'{{"{c}", packed_locales::{build_locales.symbol(c)}, kPlain{n}, {len(raw[c])}, k{n}, {len(english)}}}'
                      for c, n in zip(codes, names)) + "}")
with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    for name, text in headers.items():
        path = tmp / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("#pragma once\n" + text, encoding="utf-8")
    (tmp / "test.cc").write_text(code, encoding="utf-8")
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-Wno-unused-const-variable", "-fsanitize=address,undefined",
                    "-fno-sanitize-recover=all", f"-I{tmp}", f"-I{ROOT}", str(tmp / "test.cc"), "-o", str(tmp / "test")], check=True)
    # What is kept until the next start is no leak.
    subprocess.run([str(tmp / "test")], check=True)
