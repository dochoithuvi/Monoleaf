"""1.9.4: letters that were drawn once are read from the card the next time: the same pixels, never those of another font, and
nothing breaks when the file is damaged, old, full or cannot be written."""
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
ROOT = REPO / "overlay/main"
FONT = ROOT / "ui/common/drawing/font"
FREETYPE = Path("/usr/include/freetype2")
fonts = {path.stem: str(path) for path in (REPO / "fonts/library").glob("*.ttf")}
runtime = (FONT / "ttf_runtime.cc").read_text(encoding="utf-8")
letters = (FONT / "monoleaf_letter_file.cc").read_text(encoding="utf-8")
screens = (ROOT / "ui/apps/book/book_font_runtime.cc").read_text(encoding="utf-8")


def body(text, start):
    return text.split(start, 1)[1].split("\n}\n", 1)[0]


# The system font has no such file, and nothing is thrown out of memory for one.
assert "if (!font || font->system_ui)" in body(runtime, "void TtfRuntimeKeepLetters(TtfRuntime* font) {")
assert "FirmwareAllocatePsram" not in letters and "FirmwarePsramCanAllocate(size)" in letters
# They are written in the background only: after the fonts that are wanted, never between a tap and its picture.
load = body(screens, "static void LoadFont(void* data) {")
assert "WriteKept" not in load and "WriteLetters" not in load and "KeepLetters" not in load
assert screens.count("letter_file::WriteKept(") == 1
write = body(screens, "static void WriteLetters() {")
assert write.index("picture_first::WaitSeen();") < write.index("letter_file::WriteKept(")
for waits_for in ("s_spare_fonts.Busy()", "SdAccessIsQuiescing()", "picture_first::Showing()", "reader.opening.load()"):
    assert waits_for in write
task = body(screens, "static void OpenSpareFonts(void* open) {")
assert task.index("s_spare_fonts.Work(work)") < task.index("WriteLetters();") < task.index("DrawFontsAhead();") < task.index("s_font_tasks.fetch_sub(1)")
assert "TtfRuntimeKeepLetters(font);" in body(screens, "struct SpareFontWork {")
# What is drawn for later gives way to a finger, to sleep and to leaving the book, and its files are closed by then.
for start in ("bool StartBookFontReload() {", "void ReleaseSpareBookFonts() {", "static void CloseFonts(void (*close)(TtfRuntime*)) {"):
    assert "StopFontsAhead();" in body(screens, start)
assert "if (!shown || !idle) {\n        StopFontsAhead();" in body(screens, "void PollSpareBookFonts(bool shown, bool idle) {")
poll = body(screens, "void PollSpareBookFonts(bool shown, bool idle) {")
assert poll.rindex("StopFontsAhead();  // the list was scrolled") < poll.index("s_spare_fonts.Want(") < poll.index("s_ahead.swap(ahead)")
assert "s_font_tasks.load() != 0" in body(screens, "bool SpareBookFontsBusy() {")
ahead = body(screens, "static void DrawFontsAhead() {")
assert ahead.index("letter_file::Exists(") < ahead.index("work.open(key)") < ahead.index("stop.get()") < ahead.index("work.close(font)")

if not (FREETYPE / "ft2build.h").exists():
    print("no FreeType headers here: only the source was checked")
else:
    with tempfile.TemporaryDirectory() as folder, ThreadPoolExecutor() as pool:
        binary = str(Path(folder) / "letters")
        subprocess.run([
            "c++", "-std=c++20", "-O1", "-g", "-Wall", "-Wextra", "-fsanitize=address,undefined",
            "-fno-sanitize-recover=undefined", "-Wno-unused-parameter", "-Wno-missing-field-initializers", "-pthread",
            "-DSD_PATH_BOOK_CACHE=\"cache\"", "-I", str(REPO / "tools/stubs_ttf"), "-I", str(ROOT), "-I", str(FREETYPE),
            str(REPO / "tools/test_letter_file.cc"), str(FONT / "ttf_runtime.cc"), str(FONT / "ttf_face.cc"),
            str(FONT / "monoleaf_letter_file.cc"), str(FONT / "monoleaf_shaper.cc"), "-lfreetype",
            "-Wl,--wrap=FT_Load_Glyph", "-o", binary], check=True)

        def run(part):
            name, arguments = part
            work = Path(folder) / name
            (work / "cache").mkdir(parents=True)
            result = subprocess.run([binary, *arguments], timeout=280, capture_output=True, text=True, cwd=work)
            assert result.returncode == 0, name + result.stdout[-500:] + result.stderr[-3000:]
            return result.stdout.strip()

        every = sorted(fonts.values())
        parts = [(f"same{i}", ["same", *every[i::3]]) for i in range(3)]
        parts += [(name, [name, fonts["Alegreya-Regular"], fonts["BeVietnamPro-Regular"]])
                  for name in ("spare", "fallback", "damage", "trouble", "files")]
        jobs = [pool.submit(run, part) for part in parts]
        for job in jobs:
            print(job.result())
