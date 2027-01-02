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
        struct RasterImage{std::string file;bool empty()const{return file.empty();}};
        enum class ImageDecodeError:unsigned char{kNone,kInvalidData,kUnsupported,kNoMemory,kFileIo,kCancelled,kInvalidArgument,kFailed};
        using Cancelled=bool(*)(void*);
        inline int decodes=0;inline ImageDecodeError fail=ImageDecodeError::kNone;
        inline bool Fails(ImageDecodeError* error){++decodes;if(fail==ImageDecodeError::kNone)return false;*error=fail;return true;}
        inline bool DecodeImageFileToL8(const char* path,int,int,RasterImage& image,Cancelled=nullptr,void* =nullptr,ImageDecodeError* error=nullptr){
            if(Fails(error))return false;
            if(!std::filesystem::is_regular_file(path))return false;
            image.file=path;return true;
        }
        inline bool DecodeImageToL8(const unsigned char* data,size_t n,int,int,RasterImage& image,Cancelled=nullptr,void* =nullptr,ImageDecodeError* error=nullptr){
            if(Fails(error))return false;
            image.file="inside:"+std::string(reinterpret_cast<const char*>(data),n);return true;
        }
    """)
    write("business/reader/list_thumbnail_cache.h", """
        #pragma once
        #include <map>
        #include <tuple>
        #include "infra/image/image_decode.h"
        inline std::map<std::tuple<std::string,size_t,int64_t>,RasterImage> kept;
        inline bool GetListThumbnail(const char* p,int,int,size_t b,int64_t m,RasterImage& out){auto i=kept.find({p,b,m});if(i==kept.end())return false;out=i->second;return true;}
        inline bool ListThumbnailUnavailable(const char* p,size_t b,int64_t m){auto i=kept.find({p,b,m});return i!=kept.end()&&i->second.empty();}
        inline void CacheListThumbnail(const char* p,int,int,size_t b,int64_t m,const RasterImage& i){kept[{p,b,m}]=i;}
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
    write("assets/lang_config.h", """
        #pragma once
        inline const char* LangString_HOME_AUDIOBOOK="Audiobook";
    """)
    write("sysmgmt/tasks/task_executor.h", """
        #pragma once
        enum class TaskDomain{Storage};
        struct TaskExecutor{
            template<class F> static bool Schedule(F f,TaskDomain){f();return true;}
        };
    """)
    # Synthetic ID3v2 tags in the three versions, with the layouts that real taggers write.
    import struct
    safe = lambda n: bytes((n >> s) & 127 for s in (21, 14, 7, 0))
    unsync = lambda b: b.replace(b"\xff\x00", b"\xff\x00\x00").replace(b"\xff\xe0", b"\xff\x00\xe0")
    def tag(version, body, flags=0): return b"ID3" + bytes([version, 0, flags]) + safe(len(body)) + body + b"\xff\xfbmusic"
    def f3(name, body, flags=0): return name + struct.pack(">IH", len(body), flags) + body
    def f4(name, body, flags=0): return name + safe(len(body)) + struct.pack(">H", flags) + body
    J = b"\xff\xd8\xff"
    def apic(image, kind=3, encoding=0, text=b""): return bytes([encoding]) + b"image/jpeg\0" + bytes([kind]) + text + (b"\0\0" if encoding == 1 else b"\0") + image
    title = b"\0A long enough title"
    pad = bytes(64)
    tags = {
        "v3": (tag(3, f3(b"TIT2", title) + f3(b"APIC", apic(J + b"PICTURE-V3")) + pad), "PICTURE-V3"),
        "v3_front_last": (tag(3, f3(b"APIC", apic(J + b"ICON-FIRST", 1)) + f3(b"APIC", apic(J + b"FRONT-LAST")) + pad), "FRONT-LAST"),
        "v3_utf16": (tag(3, f3(b"APIC", apic(J + b"PICTURE-16", 3, 1, "Bìa".encode("utf-16")))), "PICTURE-16"),
        "v3_extended": (tag(3, struct.pack(">I", 6) + bytes(6) + f3(b"APIC", apic(J + b"PICTURE-EX")), 0x40), "PICTURE-EX"),
        "v3_unsync": (tag(3, unsync(f3(b"TIT2", title) + f3(b"APIC", apic(J + b"\xff\x00JPEG\xff\xe0END"))), 0x80), b"\xff\x00JPEG\xff\xe0END"),
        "v4": (tag(4, f4(b"TIT2", b"\3" + b"x" * 200) + f4(b"APIC", apic(J + b"PICTURE-V4" + b"." * 300))), "PICTURE-V4" + "." * 300),
        "v4_length": (tag(4, f4(b"APIC", safe(40) + unsync(apic(J + b"\xff\xe0PICTURE")), 0x03)), b"\xff\xe0PICTURE"),
        "v2": (tag(2, b"TT2" + b"\0\0\x14" + title[:20] + b"PIC" + b"\0\0\x15" + b"\0JPG\3\0" + J + b"PICTURE-V2.."), "PICTURE-V2.."),
        "link": (tag(3, f3(b"APIC", b"\0-->\0\3\0http://example.com/cover.jpg")), None),
        "gif_then_jpeg": (tag(3, f3(b"APIC", apic(b"GIF89a........")) + f3(b"APIC", apic(J + b"SECOND", 0))), "SECOND"),
        "none": (tag(3, f3(b"TIT2", title) + pad), None),
        "compressed": (tag(3, f3(b"APIC", apic(J + b"SQUEEZED.."), 0x80)), None),
        "too_long": (tag(3, b"APIC" + struct.pack(">IH", 1 << 30, 0) + apic(J + b"CUT.......")), None),
        "cut": (tag(3, f3(b"APIC", apic(J + b"P" * 500)))[:200], None),
        "empty": (b"", None), "no_tag": (b"\xff\xfb" * 40, None), "bad_size": (b"ID3\3\0\0\xff\xff\xff\xff" + pad, None),
        "unended_text": (tag(3, f3(b"APIC", b"\0" + b"m" * 40)), None),
    }
    checks = ""
    (tmp / "tags").mkdir()
    for name, (data, image) in tags.items():
        (tmp / "tags" / (name + ".mp3")).write_bytes(data)
        literal = None if image is None else "".join("\\%03o" % c for c in J + (image.encode() if isinstance(image, str) else image))
        size = 0 if image is None else len(J) + len(image)
        checks += f'fs::copy_file("{tmp}/tags/{name}.mp3",cards+"{name}.mp3");assert(MlAudioDecodeCover(cards+"{name}.mp3",60,80,image)=={str(image is not None).lower()});'
        if image is not None: checks += f'assert(image.file=="inside:"+std::string("{literal}",{size}));'
        checks += "\n"
    # Every truncation of a valid tag is refused or read inside its bytes (built with the address sanitizer).
    whole = tags["v3_unsync"][0]
    for n in range(0, len(whole), 3): (tmp / "tags" / f"t{n}.mp3").write_bytes(whole[:n])
    checks += f'for(int n=0;n<{len(whole)};n+=3){{const auto p=cards+"t"+std::to_string(n)+".mp3";fs::copy_file("{tmp}/tags/t"+std::to_string(n)+".mp3",p);MlAudioDecodeCover(p,60,80,image);}}'
    write("test.cc", """
        #include "monoleaf_audio.h"
        #include "business/reader/list_thumbnail_cache.h"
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
            // Author / Book / chapters: two books, not one; the folder above names the shelf; an ordinary number is a part.
            const std::string cards=SD_MOUNT_POINT "/audiobooks/";
            const std::string x=cards+"Nam Cao/Chí Phèo/01.mp3",y=cards+"Nam Cao/Lão Hạc/Phần 2/01.mp3",z=cards+"Nam Cao/Lão Hạc/Phần 10/01.mp3";
            file(x);file(y);file(z);
            assert(MlAudioTitle(x)=="Chí Phèo"&&MlAudioShelf(x)=="Nam Cao"&&MlAudioTitle(y)=="Lão Hạc"&&MlAudioShelf(z)=="Nam Cao");
            assert(MlAudioShelf(a).empty()&&MlAudioShelf(flat).empty());
            assert((MlAudioChapters(z)==std::vector<std::string>{y,z})&&(MlAudioChapters(x)==std::vector<std::string>{x}));
            // A chapter beside the folders of other books does not take them in, and a part never leaves the root.
            const std::string loose=cards+"Nam Cao/intro.mp3",part=cards+"CD 1/01.mp3";
            file(loose);file(part);
            assert((MlAudioChapters(loose)==std::vector<std::string>{loose})&&MlAudioTitle(part)=="CD 1");
            assert(MlAudioLibrary(MlAudioScan({},&ready)).size()==6);
            // Any picture beside the chapters is the cover, a known name wins; without one the MP3 itself is read.
            file(cards+"Nam Cao/Chí Phèo/zz.png");MlAudioForgetCovers();assert(MlAudioDecodeCover(x,60,80,image)&&image.file.ends_with("/zz.png"));
            file(cards+"Nam Cao/Chí Phèo/Folder.JPG");MlAudioForgetCovers();assert(MlAudioDecodeCover(x,60,80,image)&&image.file.ends_with("/Folder.JPG"));
            assert(!MlAudioDecodeCover(y,60,80,image));
            // A cover, and "no cover", are looked up once; a passing failure is tried again, a damaged picture is not.
            decodes=0;assert(MlAudioDecodeCover(x,60,80,image)&&!MlAudioDecodeCover(y,60,80,image)&&decodes==0);
            const auto entries=kept.size();file(cards+"Nam Cao/Lão Hạc/cover.png");
            assert(!MlAudioDecodeCover(y,60,80,image)&&kept.size()==entries);
            MlAudioForgetCovers();fail=ImageDecodeError::kNoMemory;assert(!MlAudioDecodeCover(y,60,80,image)&&kept.size()==entries&&decodes==1);
            fail=ImageDecodeError::kInvalidData;assert(!MlAudioDecodeCover(y,60,80,image)&&decodes==2&&!MlAudioDecodeCover(y,60,80,image)&&decodes==2);
            fail=ImageDecodeError::kNone;MlAudioForgetCovers();assert(MlAudioDecodeCover(y,60,80,image)&&decodes==3);
            // "No cover" stays out of the picture cache Library shares, however many such books are paged through, and
            // is asked again after the card was mounted anew.
            for(const auto& [k,v]:kept)assert(!v.empty());
            const auto pictures=kept.size();
            for(int i=0;i<300;++i){const auto p=cards+"plain"+std::to_string(i)+"/01.mp3";file(p);assert(!MlAudioDecodeCover(p,60,80,image));}
            assert(kept.size()==pictures);
            const auto last=cards+"plain299";file(last+"/cover.jpg");
            assert(!MlAudioDecodeCover(last+"/01.mp3",60,80,image));++generation;assert(MlAudioDecodeCover(last+"/01.mp3",60,80,image));--generation;
            for(int i=0;i<300;++i)fs::remove_all(cards+"plain"+std::to_string(i));
            // Volumes of a series are books of their own and carry its name; discs and plain numbers are parts.
            const std::string v1=cards+"Kim Dung/Thiên Long/Tập 1/01.mp3",v2=cards+"Kim Dung/Thiên Long/Tập 2/CD 1/01.mp3",n1=cards+"Dune/01/a.mp3",n2=cards+"Dune/02/a.mp3";
            for(const auto& p:{v1,v2,n1,n2})file(p);
            assert(MlAudioTitle(v1)=="Thiên Long · Tập 1"&&MlAudioTitle(v2)=="Thiên Long · Tập 2"&&MlAudioShelf(v2)=="Kim Dung");
            assert((MlAudioChapters(v1)==std::vector<std::string>{v1})&&(MlAudioChapters(n1)==std::vector<std::string>{n1,n2})&&MlAudioTitle(n2)=="Dune");
            const std::string top=cards+"Vol. 3/01.mp3",word=cards+"Tapestry/Volcano 2/01.mp3";file(top);file(word);
            assert(MlAudioTitle(top)=="Vol. 3"&&MlAudioShelf(top).empty()&&MlAudioTitle(word)=="Volcano 2");
            TAGS
            available=false;assert(MlAudioScan({},&ready).empty()&&!ready);
            available=true;quiescing=true;assert(MlAudioScan({},&ready).empty()&&!ready);
            quiescing=false;fs::remove_all(SD_MOUNT_POINT);assert(MlAudioScan({},&ready).empty()&&ready);
        }
    """.replace("TAGS", checks))
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=address,undefined","-fno-sanitize-recover=all","-I",str(tmp),"-I",str(reader),str(reader/"monoleaf_audio.cc"),str(tmp/"test.cc"),"-o",str(tmp/"test")],check=True)
    subprocess.run([str(tmp/"test")],check=True)
print("PASS audiobook dual roots, natural chapter ordering, grouping by author/book/part, cover lookup, covers inside MP3 tags, recent activity and SD unavailable vs empty")
