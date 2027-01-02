"""1.9.4: the letters of a page are drawn together. The same pixels as one by one, and as FreeType draws them."""
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
ROOT = REPO / "overlay/main"
FONT = ROOT / "ui/common/drawing/font"
FREETYPE = Path("/usr/include/freetype2")
fonts = sorted(map(str, (REPO / "fonts/library").glob("*.ttf"))) + sorted(map(str, (REPO / "tools/testdata/bengali").glob("*.ttf")))
runtime = (FONT / "ttf_runtime.cc").read_text(encoding="utf-8")

# One kind of work after the other, and the way back when there is no memory for it.
batch = runtime.split("    bool Run() {", 1)[1].split("\nprivate:", 1)[0]
assert batch.index("LoadAdvance(") < batch.index("Load(request_.codepoints[i]") < batch.index("return Draw();")
assert "return LetterBatch(font, request).Run();\n        } catch (const std::bad_alloc&) {" in runtime
assert "SdAccessIsQuiescing()" in runtime.split("    bool Continue() {", 1)[1][:200]

if not (FREETYPE / "ft2build.h").exists():
    print("no FreeType headers here: only the source was checked")
else:
    with tempfile.TemporaryDirectory() as folder, ThreadPoolExecutor() as pool:
        binary = str(Path(folder) / "batch")
        subprocess.run([
            "c++", "-std=c++20", "-O1", "-g", "-Wall", "-Wextra", "-fsanitize=address,undefined",
            "-fno-sanitize-recover=undefined", "-Wno-unused-parameter", "-Wno-missing-field-initializers", "-pthread",
            "-I", str(REPO / "tools/stubs_ttf"), "-I", str(ROOT), "-I", str(FREETYPE), str(REPO / "tools/test_font_batch.cc"),
            str(FONT / "ttf_runtime.cc"), str(FONT / "ttf_face.cc"), str(FONT / "monoleaf_letter_file.cc"), str(FONT / "monoleaf_shaper.cc"), "-lfreetype",
            "-o", binary], check=True)

        def run(arguments):
            result = subprocess.run([binary, *arguments], timeout=280, capture_output=True, text=True)
            assert result.returncode == 0, result.stderr[-3000:]
            return result.stdout.strip()

        some = [name for name in fonts if Path(name).stem in ("Source_Serif_4-Regular", "IBM_Plex_Serif-Italic")]
        assert len(some) == 2
        jobs = [["trouble", *some]] + [fonts[i::4] for i in range(4)]
        for line in pool.map(run, jobs):
            print(line)
