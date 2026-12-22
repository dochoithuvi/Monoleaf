"""Home cover after power-on (1.5.7, 1.5.8): the cover loads off the busy storage queue, falls back to the saved cover, and
asks again at once when the card was mounted while it was decoding."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
home = (ROOT / "ui/home/home_minimal.cc").read_text()

request = home[home.index("static void RequestHero("):home.index("void HomeMinimal_PrewarmCover(")]
assert "},TaskDomain::Image);" in request, "hero cover runs beside the boot-time storage jobs"
assert "TaskDomain::Storage" not in request
# Every early exit before the decode is named in the log line.
for outcome in ("card_unavailable", "card_quiescing", "card_remounted", "book_missing", '"ok"'):
    assert outcome in request, outcome
assert 'ESP_LOGI(kTag,"hero cover %s' in request
# The saved cover is the last resort for EPUB too, read from the saved file without opening the book again.
last = request[request.index("if(result->image.empty()){\n                    if(decoded||known_missing"):]
assert "LoadSavedCover(path,max_w,max_h,result->image)" in last.split("}else{", 1)[0]
assert request.count("DecodeCoverImageToL8(") == 1 and request.count("BookCoverLoader_LoadBookDetailCover(") == 1

# 1.5.8: a cover the book does not have, or a small one already saved at its own size, is not decoded again.
assert 'SD_PATH_BOOK_CACHE "/ml_cover_memo.tsv"' in home
assert "FindCoverMemo(path,st,mount,memo)" in request
decode_at = request.index("epub.DecodeCoverImageToL8(")
assert request.rindex("&&!known_missing){", 0, decode_at) > request.index("bool known_missing="), "known missing skips decode"
assert "PutCoverMemo(path,st,mount,'n',0,0);" in request and "small?'s':0" in request
assert "CoverFailureIsDefinite()" in request  # running out of memory is not taken as "no cover"
assert "result->final=true;" in request
recent = home[home.index("static void LoadRecentCovers("):home.index("static void OnRecentClicked(")]
assert recent.index("LoadCoverFromMemo(") < recent.index("BookCoverLoader_LoadBookDetailCover(")
loads = home[home.index("static void LoadCovers("):]
loads = loads[:loads.index("\n}\n")]
assert loads.index("CoverKnownMissing(s.path)") < loads.index("RequestHero(")
known = home[home.index("static bool CoverKnownMissing("):]
assert "std::try_to_lock" in known[:known.index("\n}\n")], "the UI thread never waits on the memo file"

apply = home[home.index("static void ApplyCover("):home.index("static void RequestHero(")]
remount = apply[apply.index("if(result->mount!=SdAccessMountGeneration()){"):]
assert remount.index("s.cover_retry_us=0;") < remount.index("return;"), "retry at once after a remount"
assert "s.cover_retry_us=result->final?INT64_MAX:" in apply, "no timer retries for a settled cover"
print("home cover boot ok")
