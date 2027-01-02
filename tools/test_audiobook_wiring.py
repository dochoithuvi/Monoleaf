from pathlib import Path
r=Path(__file__).resolve().parents[1]/"overlay/main"
home=(r/"ui/home/home_minimal.cc").read_text()
library=(r/"ui/home/monoleaf_library.cc").read_text()
audio=(r/"ui/home/monoleaf_audiobooks.cc").read_text()
model=(r/"business/reader/monoleaf_audio.cc").read_text()
snapshot=(r/"business/reader/book_home_snapshot.cc").read_text()
assert 'ScreenNavigateReplace(MonoleafAudiobooks_Create)' in library
assert 'MlActivityRecent(activity)' in home and 'LangString_HOME_CONTINUE_LISTENING' in home
assert 'MlActivityRecent(recent_paths)' in home and 'MonoleafAudioPlayer_CreateForPath(path)' in home
assert 'MlActivityNote(book_abs_path)' in snapshot
assert 'AppAudioPlay(player.audio,&cfg)' in audio and 'XZ_APP_AUDIO_MP3' in audio
assert 'LV_EVENT_SCREEN_UNLOADED' in audio and 'AppAudioStop(player.audio)' in audio
assert 'SdAccessMountGeneration()' in audio and 'r->generation==list_gen.load()' in audio
assert 'SdIsValidRelativePath' in model and 'SdAccessTransaction transaction' in model
assert 'MlAudioDecodeCover' in home
assert 'lv_slider_create' in audio and 'LV_EVENT_RELEASED' in audio and 'AppAudioSeek(player.audio' in audio
assert 'AppAudioSetSpeed' in audio and 'MlAudioResume' in audio and 'MlAudioSaveProgress' in audio
assert 'body_h-MlD(196)' in audio and 'fit_w+4,fit_h+4' in audio
assert 'player.prev=chapter_icon(false)' in audio and 'player.next=chapter_icon(true)' in audio
assert 'lv_line_set_points' in audio and 'fixed("Prev"' not in audio and 'fixed("Next"' not in audio
player=(r/"business/app_store/app_audio_player.cc").read_text()
mp3=(r/"business/app_store/app_audio_mp3.cc").read_text()
assert 'reader.PrepareFastSeek()' in player and 'file_position_!=absolute' in player
assert 'kFastBins=12' in mp3 and 'FastProbe::Tag' in mp3 and 'CaptureRecentPoint' in mp3
print("PASS audiobook source wiring (not hardware playback)")

# Keep unload and delete cleanup distinct; the firmware enables -Werror.
unload=audio[audio.index("// Unload only stops playback."):audio.index("},LV_EVENT_SCREEN_UNLOADED,nullptr);")]
assert "lv_event_get_code(e)==LV_EVENT_DELETE" not in unload
assert "Stop();" in unload
assert "if(player.tick)lv_timer_delete(player.tick);player_gen" not in audio
assert "if(player.tick) {\n            lv_timer_delete(player.tick);\n        }" in audio
print("PASS audiobook unload/delete separation")


# Every text of the two pages is in the language of the screens; what is left in quotes is no text.
import re
quoted=set(re.findall(r'"((?:[^"\\]|\\.)*)"',re.sub(r"//[^\n]*|#include[^\n]*","",audio)))
assert {q for q in quoted if re.search("[A-Za-z]{2}",re.sub("%[0-9]*(llu|d)","",q))}=={"ml_audiobooks","ml_audio_player","vk_next","vk_prev"},quoted
assert 'std::string("Audio' not in home and '"Audiobook"' not in model
print("PASS audiobook pages: no text outside the languages")

# Test the real catalog implementation against a temporary host filesystem.
import runpy
runpy.run_path(str(Path(__file__).with_name("test_audio_catalog.py")), run_name="__main__")
