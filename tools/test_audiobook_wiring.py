from pathlib import Path
r=Path(__file__).resolve().parents[1]/"overlay/main"
home=(r/"ui/home/home_minimal.cc").read_text()
library=(r/"ui/home/monoleaf_library.cc").read_text()
audio=(r/"ui/home/monoleaf_audiobooks.cc").read_text()
model=(r/"business/reader/monoleaf_audio.cc").read_text()
snapshot=(r/"business/reader/book_home_snapshot.cc").read_text()
assert 'ScreenNavigateReplace(MonoleafAudiobooks_Create)' in library
assert 'MlActivityRecent(activity)' in home and 'CONTINUE LISTENING' in home
assert 'MlActivityRecent(recent_paths)' in home and 'MonoleafAudioPlayer_CreateForPath(path)' in home
assert 'MlActivityNote(book_abs_path)' in snapshot
assert 'AppAudioPlay(player.audio,&cfg)' in audio and 'XZ_APP_AUDIO_MP3' in audio
assert 'LV_EVENT_SCREEN_UNLOADED' in audio and 'AppAudioStop(player.audio)' in audio
assert 'SdAccessMountGeneration()' in audio and 'r->generation==list_gen.load()' in audio
assert 'SdIsValidRelativePath' in model and 'SdAccessTransaction transaction' in model
assert 'MlAudioDecodeCover' in home
assert 'Play chapter from beginning' in audio
print("PASS audiobook source wiring (not hardware playback)")
