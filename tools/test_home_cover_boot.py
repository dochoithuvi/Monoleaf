"""Home cover after power-on (1.5.7): the cover loads off the busy storage queue, falls back to the saved cover, and
asks again at once when the card was mounted while it was decoding."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
home = (ROOT / "ui/home/home_minimal.cc").read_text()

request = home[home.index("static void RequestHero("):home.index("void HomeMinimal_PrewarmCover(")]
jobs = (ROOT / "business/reader/monoleaf_epub_jobs.cc").read_text()
library = (ROOT / "ui/home/monoleaf_library.cc").read_text()
assert "cover_options.generation = &s_cover_gen" in request
assert "cover_options.expected_generation = gen" in request
assert "cover_options.decode_at_requested_size = true" in request
assert "cover_options.generation = &s_cover_epoch" in library
assert "EpubCoverGenerationChanged(options)" in jobs
assert jobs.rindex("EpubCoverGenerationChanged(options)") < jobs.index("SaveBookCoverSidecarFromL8")
assert "},TaskDomain::Image);" in request, "hero cover runs beside the boot-time storage jobs"
assert "TaskDomain::Storage" not in request
# Every early exit before the decode is named in the log line.
for outcome in ("card_unavailable", "card_quiescing", "card_remounted", "book_missing", '"ok"'):
    assert outcome in request, outcome
assert 'ESP_LOGI(kTag,"hero cover %s' in request
# The saved cover is the last resort for EPUB too, without loading it twice.
assert "if(result->image.empty()&&(!tried_saved||info.format!=BookFormat::kEpub))" in request
assert "info.format!=BookFormat::kEpub)\n                    BookCoverLoader" not in request.replace(
    "(!tried_saved||info.format!=BookFormat::kEpub))", "")

apply = home[home.index("static void ApplyCover("):home.index("static void RequestHero(")]
remount = apply[apply.index("if(result->mount!=SdAccessMountGeneration()){"):]
assert remount.index("s.cover_retry_us=0;") < remount.index("return;"), "retry at once after a remount"
print("home cover boot ok")
