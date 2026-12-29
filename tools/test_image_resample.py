"""Area-averaged image downscaling: the scaler itself (compiled and run on the host) and its use in every decoder."""
import os
import re
import subprocess
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
ROOT = REPO / "overlay/main"

# The scaler is header-only and has no firmware dependencies, so this is exactly the code the device runs.
with tempfile.TemporaryDirectory() as tmp:
    binary = os.path.join(tmp, "test_image_resample")
    subprocess.run(["g++", "-std=c++17", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-I", str(ROOT),
                    str(REPO / "tools/test_image_resample.cc"), "-o", binary], check=True)
    report = subprocess.run([binary], check=True, capture_output=True, text=True).stdout.strip()

resample = (ROOT / "infra/image/image_resample.h").read_text()
decode = (ROOT / "infra/image/image_decode.cc").read_text()
stream = (ROOT / "infra/image/image_stream.cc").read_text()
progressive = (ROOT / "infra/image/jpeg/progressive_jpeg.cc").read_text()
paged = (ROOT / "infra/image/jpeg/progressive_jpeg_paged.cc").read_text()
home = (ROOT / "ui/home/home_minimal.cc").read_text()
workflow = (REPO / ".github/workflows/build.yml").read_text()

# Working memory comes from new(nothrow): when it is short the caller keeps its previous sampling, never a crash.
assert resample.count("new (std::nothrow)") == 2 and "throw " not in resample.replace("nothrow", "")
assert "dst_w > src_w || dst_h > src_h" in resample  # enlarging is refused; decoders never enlarge


def body(source, start, end):
    return source.split(start, 1)[1].split(end, 1)[0]


# In-memory formats and the thumbnail scaler: averaged, with the nearest-neighbour loop kept as the fallback.
a2i1 = body(decode, "static bool DecodeA2i1ToL8(", "\nstatic ")
ebgr = body(decode, "static bool DecodeEbgrToL8(", "\nstatic ")
rgb565 = body(decode, "static void Rgb565ToL8Scaled(", "\nbool DecodeImageToL8(")
fit = body(decode, "bool ScaleRasterToFit(", "} catch (")
for name, text, call in (("A2I1", a2i1, "ImageDownscaleAreaRows("), ("EBGR", ebgr, "ImageDownscaleAreaL8("),
                         ("RGB565", rgb565, "ImageDownscaleAreaRows("), ("thumbnail", fit, "ImageDownscaleAreaL8(")):
    assert call in text, name
    assert re.search(r"int64_t\(y\) \* src(_h|\.height) / dst_h", text), name  # previous sampling still there
assert "ImageDownscaleAreaL8(data + 8, width, height" in decode  # A2L8
assert "src.pixels.size() >= static_cast<size_t>(src.width) * src.height" in fit

# Baseline JPEG through the ROM decoder: MCU rows are collected and averaged; without the band buffer the previous
# per-MCU sampling runs unchanged.
out_func = body(stream, "static UINT JpegOutFunc(", "\nstatic ")
assert "if (ctx->band) {" in out_func and "JpegFlushBand(*ctx)" in out_func
assert "ctx->dec_h / ctx->out_h - rect->top" in out_func
assert "ctx.scaler.Begin(ctx.dec_w, ctx.dec_h, ctx.out_w, ctx.out_h)" in stream
assert "if (jr == JDR_OK && ctx.band) {\n        JpegFlushBand(ctx);" in stream
assert "band(nullptr, heap_caps_free)" in stream  # freed on every path out of the decoder

# PNG: averaged for pictures; an overlay with its own alpha plane keeps the sampled path (the planes must agree).
assert re.search(r"if \(!alpha && \(dst_w != static_cast<int>\(s\.width\) \|\| dst_h != static_cast<int>\(s\.height\)\) &&\s+"
                 r"s\.height <= UINT16_MAX && FirmwarePsramCanAllocate", stream)
assert "const size_t row_storage_bytes = (row_bytes + 1) * 2;" in stream
assert "gray_row && s.scaler.Begin(" in stream and "s.gray = gray_row.get();" in stream
assert "FirmwarePsramCanAllocate(band_bytes, size_t(ctx.out_w) * 6)" in stream
assert "if (s.gray) {" in stream and "PngRowToGray(s, row" in stream

# Progressive JPEG: the whole-picture decoder and the bounded-memory decoder (banded and work-file order).
assert "ImageDownscaleAreaRows(width, height, out.pixels.data(), w, h" in progressive
assert "!averaged && y < h && !Cancelled(ctx)" in progressive
finish = body(paged, "static bool Finish(JpegProgressiveState& state) {", "\nstatic constexpr unsigned kScanLimit")
assert "state.area->Start(state.input.img_x, state.input.img_y, target_w, target_h)" in finish
assert "state.area->scaler.rows_in() == int(first * 8)" in finish
assert "dx * source_w / target_w - x * 8" in finish  # previous sampling kept as the fallback
entry = body(paged, "bool JpegDecodePagedProgressive(JpegDecodeContext& context) {", "\n}\n")
assert entry.count("Initialize(*state, context);\n    state->area = &area;") == 2  # banded attempt and paged retry

# Home: a cover that must shrink is averaged once; one that must grow is interpolated instead of pixel-doubled.
attach = body(home, "static bool AttachHeroImage(", "\nbool HomeMinimal_AttachCachedCover")
assert "ScaleRasterToFit(*cached,max_w,max_h,*reduced)" in attach
assert "lv_image_set_antialias(obj,scale!=256);" in attach

# These decoders are whole-file copies of upstream's with the changes above. When the upstream pin moves they have
# to be re-imported from the new commit and the changes re-applied.
assert "UPSTREAM_COMMIT: 72f5531fdd5e9a30fecb3559c438a1bcbcf5b03d" in workflow, "re-import the image decoders"

print("PASS area-averaged downscaling: " + report)
