"""Compile and exercise the actual catalog model with host filesystem/SD stubs."""
from pathlib import Path
import subprocess
import tempfile
from textwrap import dedent
root = Path(__file__).resolve().parents[1]
reader = root / "overlay/main/business/reader"
with tempfile.TemporaryDirectory() as d:
    tmp = Path(d)
    def write(name, data):
        target = tmp / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(dedent(data))
    write("boards/common/storage/sd_access.h", """
        #pragma once
        inline bool available=true, quiescing=false;
        inline unsigned generation=1;
        struct SdAccessTransaction { explicit operator bool() const {return available;} };
        inline bool SdAccessIsQuiescing(){return quiescing;}
        inline unsigned SdAccessMountGeneration(){return generation;}
    """)
    write("business/reader/book_home_snapshot.h", """
        #pragma once
        #include <vector>
        #include <string>
        inline void BookHomeSnapshotLoadRecentAbsPaths(std::vector<std::string>&){}
    """)
    write("infra/image/image_decode.h", """
        #pragma once
        #include <filesystem>
        struct RasterImage{std::string file;};
        inline bool DecodeImageFileToL8(const char* path,int,int,RasterImage& image){
            if(!std::filesystem::is_regular_file(path))return false;
            image.file=path;return true;
        }
    """)
    write("infra/storage/sd_paths.h", f'''
        #pragma once
        #include <cstring>
        #include <string>
        #define SD_MOUNT_POINT "{d}/card"
        #define SD_APP_ROOT SD_MOUNT_POINT "/metalio/e-ink"
        #define SD_PATH_BOOKS SD_APP_ROOT "/books"
        inline bool SdIsValidFileName(const char* p){{return p&&*p&&!strpbrk(p,"/\\\\:");}}
        inline bool SdIsValidRelativePath(const char* p,size_t max){{
            if(!p||!*p||strlen(p)>max||*p=='/'||strpbrk(p,"\\\\:"))return false;
            std::string s(p);
            return s!=".."&&s!="."&&s.find("/../")==std::string::npos&&s.find("/./")==std::string::npos&&s.find("//")==std::string::npos;
        }}
    ''')
    write("infra/storage/settings.h", """
        #pragma once
        #include <string>
        struct Settings{
            Settings(const char*,bool){}
            std::string GetString(const std::string&){return {};}
            int GetInt(const char*,int n){return n;}
            bool ReadFailed(){return false;}
            bool SetString(const std::string&,const std::string&){return true;}
            bool SetInt(const char*,int){return true;}
            bool Commit(){return true;}
        };
    """)
    write("sysmgmt/tasks/task_executor.h", """
        #pragma once
        enum class TaskDomain{Storage};
        struct TaskExecutor{
            template<class F> static bool Schedule(F f,TaskDomain){f();return true;}
        };
    """)
    write("test.cc", """
        #include "monoleaf_audio.h"
        #include "boards/common/storage/sd_access.h"
        #include "infra/image/image_decode.h"
        #include "infra/storage/sd_paths.h"
        #include <cassert>
        #include <fstream>
        #include <algorithm>
        namespace fs=std::filesystem;
        void file(const std::string& p){fs::create_directories(fs::path(p).parent_path());std::ofstream(p).put('x');}
        int main(){
            const std::string flat=SD_MOUNT_POINT "/audiobooks/Cho tôi xin một vé đi tuổi thơ.MP3";
            const std::string book=SD_APP_ROOT "/audiobooks/Book";
            const std::string a=book+"/Disc 1/Chapter 2.mp3",b=book+"/Disc 1/Chapter 10.mp3",c=book+"/Disc 2/Chapter 1.mp3";
            file(flat);file(a);file(b);file(c);file(book+"/cover.jpeg");file(SD_APP_ROOT "/audiobooks/other.txt");
            assert(MlAudioIsPath(flat)&&MlAudioTitle(flat)==MlAudioChapter(flat)&&MlAudioSubtitle(flat)=="Audiobook");
            assert(MlAudioPlaybackPath(flat)=="/audiobooks/Cho tôi xin một vé đi tuổi thơ.MP3");
            assert(MlAudioPlaybackPath(a)=="audiobooks/Book/Disc 1/Chapter 2.mp3");
            assert(!MlAudioIsPath(SD_MOUNT_POINT "/audiobooks/../bad.mp3"));
            assert(!MlAudioIsPath(SD_MOUNT_POINT "/audiobooks-other/test.mp3"));
            assert(MlAudioTitle(a)=="Book"&&MlAudioSubtitle(a)=="Chapter 2");
            bool ready=false;
            const auto tracks=MlAudioScan({},&ready);assert(ready&&tracks.size()==4);
            assert((MlAudioChapters(a)==std::vector<std::string>{a,b,c}));
            assert((MlAudioChapters(flat)==std::vector<std::string>{flat}));
            assert(MlAudioLibrary(tracks).size()==2);
            MlActivityNote(a);MlActivityNote(b);const auto books=MlAudioLibrary(tracks);
            assert(std::find(books.begin(),books.end(),b)!=books.end());
            uint64_t pos=0,dur=0;MlAudioSaveProgress(b,32000,80000);assert(MlAudioResume(b,pos,dur)&&pos==32000&&dur==80000);
            assert(!MlAudioResume(a,pos,dur));
            RasterImage image;assert(MlAudioDecodeCover(c,60,80,image)&&image.file==book+"/cover.jpeg");
            assert(!MlAudioDecodeCover(flat,60,80,image));
            available=false;assert(MlAudioScan({},&ready).empty()&&!ready);
            available=true;quiescing=true;assert(MlAudioScan({},&ready).empty()&&!ready);
            quiescing=false;fs::remove_all(SD_MOUNT_POINT);assert(MlAudioScan({},&ready).empty()&&ready);
        }
    """)
    subprocess.run(["g++","-std=c++17","-Wall","-Wextra","-Werror","-I",str(tmp),"-I",str(reader),str(reader/"monoleaf_audio.cc"),str(tmp/"test.cc"),"-o",str(tmp/"test")],check=True)
    subprocess.run([str(tmp/"test")],check=True)
print("PASS audiobook dual roots, natural chapter ordering, grouping, cover lookup, recent activity and SD unavailable vs empty")
