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
    run("gcc","-O2","-c",str(mp3/"minimp3.c"),"-o","minimp3.o")
    run("g++","-std=c++17","-Wall","-Wextra","-Werror","-O2","-I",str(base),"-I",str(mp3),
        "-I",str(up/"main/business/app_store"),str(base/"app_audio_mp3.cc"),
        str(root/"tools/test_audio_playback.cc"),"minimp3.o","-o","test")
    run("./test")
