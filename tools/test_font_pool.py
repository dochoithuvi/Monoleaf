"""1.7.6: changing the font or its size takes a font that was opened, with the letters of the page, before the tap."""
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
ROOT = REPO / "overlay/main"
TEST = str(REPO / "tools/test_font_pool.cc")
FONTS = REPO / "fonts/library"


def run(name, flags, arguments, folder):
    binary = str(Path(folder) / name)
    subprocess.run(["c++", "-std=c++20", "-O1", "-g", "-Wall", "-Wextra", *flags, "-pthread", "-o", binary], check=True)
    result = subprocess.run([binary, *arguments], timeout=100, capture_output=True, text=True)
    if "-fsanitize=thread" in flags and "unexpected memory mapping" in result.stderr:
        # Some kernels place memory where this sanitizer cannot follow: the same test without it.
        return run(name, [flag for flag in flags if flag != "-fsanitize=thread"], arguments, folder)
    assert result.returncode == 0, result.stderr
    return result.stdout.strip()


with tempfile.TemporaryDirectory() as folder, ThreadPoolExecutor() as pool:
    jobs = [pool.submit(run, "logic", ["-Werror", "-fsanitize=thread", "-I", str(ROOT), TEST], [], folder)]
    freetype = Path("/usr/include/freetype2")
    if (freetype / "ft2build.h").exists():
        font = ROOT / "ui/common/drawing/font"
        jobs.append(pool.submit(run, "fonts", [
            "-DFONTS", "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined", "-Wno-unused-parameter",
            "-Wno-missing-field-initializers", "-I", str(REPO / "tools/stubs_ttf"), "-I", str(ROOT), "-I", str(freetype),
            TEST, str(font / "ttf_runtime.cc"), str(font / "ttf_face.cc"), str(font / "monoleaf_letter_file.cc"), str(font / "monoleaf_shaper.cc"), "-lfreetype"],
            [str(FONTS / "Alegreya-Regular.ttf"), str(FONTS / "BeVietnamPro-Regular.ttf"), folder], folder))
    else:
        print("no FreeType headers here: the part with real fonts was not run")
    for job in jobs:
        print(job.result())
