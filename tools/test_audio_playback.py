"""Run real MP3/tempo host checks using the pinned firmware's minimp3 component.
Usage: python tools/test_audio_playback.py /path/to/upstream
Requires gcc, g++, and ffmpeg with libmp3lame.
"""
import pathlib, subprocess, sys, tempfile
root=pathlib.Path(__file__).resolve().parents[1]
up=pathlib.Path(sys.argv[1]).resolve()
mp3=up/"components/minimp3"
base=root/"overlay/main/business/app_store"
with tempfile.TemporaryDirectory() as tmp:
    p=pathlib.Path(tmp)
    def run(*args):
        subprocess.run(args,cwd=p,check=True)
    for name,params in (("vbr.mp3",["-ar","44100","-ac","2","-q:a","3"]),
                        ("cbr.mp3",["-ar","22050","-ac","1","-b:a","64k","-write_xing","0"])):
        run("ffmpeg","-loglevel","error","-f","lavfi","-i","sine=frequency=440:duration=15","-c:a","libmp3lame",*params,name)
    # 2.5-hour CBR fixture: duplicate raw frames, excluding ID3 and Xing.
    run("ffmpeg","-loglevel","error","-f","lavfi","-i","sine=frequency=440:duration=30",
        "-ar","24000","-ac","1","-b:a","48k","-id3v2_version","0","-write_xing","0","-c:a","libmp3lame","cbr-block.mp3")
    # Account for encoder padding in repeated block (30 s + small padding).
    (p/"long-cbr.mp3").write_bytes((p/"cbr-block.mp3").read_bytes()*300)
    for name,extra in (("long-vbr.mp3",[]),("long-no-toc.mp3",["-write_xing","0"])):
        run("ffmpeg","-loglevel","error","-f","lavfi","-i","sine=frequency=440:duration=180:sample_rate=44100",
            "-f","lavfi","-i","anoisesrc=color=pink:seed=140:duration=180:sample_rate=44100",
            "-filter_complex","[0:a][1:a]concat=n=2:v=0:a=1","-ac","1","-c:a","libmp3lame","-q:a","2",*extra,name)
    run("gcc","-O2","-c",str(mp3/"minimp3.c"),"-o","minimp3.o")
    run("g++","-std=c++17","-Wall","-Wextra","-Werror","-O2","-I",str(base),"-I",str(mp3),
        "-I",str(up/"main/business/app_store"),str(base/"app_audio_mp3.cc"),
        str(root/"tools/test_audio_playback.cc"),"minimp3.o","-o","test")
    run("./test")
