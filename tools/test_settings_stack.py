"""Settings opened on a task whose stack is in PSRAM answers with defaults and saves nothing: the flash driver would
restart the device for it (power off with a book open, 1.5.9 to 1.6.7). Compiles the real settings.cc."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
source = (ROOT / "infra/storage/settings.cc").read_text()
header = r'''#pragma once
#include <cstdint>
#include <string>
#include <nvs_flash.h>
class Settings { public:
    Settings(const std::string& ns, bool read_write = false); ~Settings();
    std::string GetString(const std::string&, const std::string& = ""); bool SetString(const std::string&, const std::string&);
    int32_t GetInt(const std::string&, int32_t = 0); bool SetInt(const std::string&, int32_t);
    bool GetBool(const std::string&, bool = false); bool SetBool(const std::string&, bool);
    bool ReadFailed() const { return read_failed_; } bool EraseKey(const std::string&); bool EraseAll(); bool Commit();
private:
    void RecordReadFailure(const char*, esp_err_t); void MarkChanged(const char*);
    std::string namespace_; bool changed_ = false; nvs_handle_t nvs_handle_ = 0; bool read_write_ = false,
    read_failed_ = false, dirty_ = false, write_failed_ = false, commit_failed_ = false;
};
'''
nvs = r'''#pragma once
#include <cstddef>
#include <cstdint>
using esp_err_t = int; using nvs_handle_t = uint32_t;
enum { ESP_OK = 0, ESP_ERR_NVS_NOT_FOUND = 0x1102, NVS_READONLY = 0, NVS_READWRITE = 1 };
inline int flash = 0;
inline int nvs_open(const char*, int, nvs_handle_t* h) { ++flash; *h = 7; return 0; }
inline void nvs_close(nvs_handle_t) {}
inline int nvs_get_str(nvs_handle_t, const char*, char*, size_t*) { ++flash; return ESP_ERR_NVS_NOT_FOUND; }
inline int nvs_set_str(nvs_handle_t, const char*, const char*) { ++flash; return 0; }
inline int nvs_get_i32(nvs_handle_t, const char*, int32_t* v) { ++flash; *v = 42; return 0; }
inline int nvs_set_i32(nvs_handle_t, const char*, int32_t) { ++flash; return 0; }
inline int nvs_get_u8(nvs_handle_t, const char*, uint8_t* v) { ++flash; *v = 1; return 0; }
inline int nvs_set_u8(nvs_handle_t, const char*, uint8_t) { ++flash; return 0; }
inline int nvs_erase_key(nvs_handle_t, const char*) { ++flash; return 0; }
inline int nvs_erase_all(nvs_handle_t) { ++flash; return 0; }
inline int nvs_commit(nvs_handle_t) { ++flash; return 0; }
'''
main = source + r'''
#include <cassert>
#include <cstdio>
int main() {
    { Settings s("x", true); assert(s.GetInt("a", 1) == 42 && s.SetInt("a", 2) && s.Commit() && !s.ReadFailed()); }
    assert(flash > 0);
    stack_in_psram = true; flash = 0;
    { Settings s("x", true); assert(s.ReadFailed() && s.GetInt("a", 1) == 1 && s.GetBool("b", true) && s.GetString("c", "d") == "d");
      assert(!s.SetInt("a", 2) && !s.SetBool("b", true) && !s.SetString("c", "e") && !s.EraseKey("a") && !s.EraseAll() && !s.Commit()); }
    { Settings s("x"); assert(s.ReadFailed()); }
    assert(flash == 0);
    std::puts("PASS settings refuse a task stack in PSRAM");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    for name, text in (("settings.h", header), ("nvs_flash.h", nvs), ("t.cc", main),
                       ("esp_log.h", "#pragma once\n#define ESP_LOGE(t, ...) ((void)0)\n"),
                       ("esp_memory_utils.h", "#pragma once\ninline bool stack_in_psram = false;\n"
                                              "inline bool esp_ptr_external_ram(const void*) { return stack_in_psram; }\n")):
        (tmp / name).write_text(text)
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Werror", f"-I{tmp}", str(tmp / "t.cc"), "-o", str(tmp / "t")], check=True)
    subprocess.run([str(tmp / "t")], check=True)

# The Software update page names a release as such, and only a release.
about = (ROOT / "ui/apps/settings/settings_about_tab.cc").read_text()
assert 'release?"Stable · A quieter way to read.":"Test build"' in about and "Test channel" not in about
print("PASS release line on the Software update page")
