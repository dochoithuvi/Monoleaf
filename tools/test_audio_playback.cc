#include "app_audio_mp3.h"
#include "monoleaf_audio_tempo.h"
#include <cstdio>
#include <cassert>
#include <cmath>
#include <fstream>
struct File {std::vector<unsigned char> data;};
bool read(void* ctx,uint64_t offset,void* out,size_t count){
    auto& d=static_cast<File*>(ctx)->data;
    if(offset>d.size()||count>d.size()-offset)return false;
    std::copy(d.begin()+offset,d.begin()+offset+count,static_cast<unsigned char*>(out));return true;
}
void check(const char* name){
    std::ifstream f(name,std::ios::binary);File file;
    file.data={std::istreambuf_iterator<char>(f),{}};
    AppAudioMp3Reader r;
    assert(r.Open(read,&file,file.data.size())==0);
    printf("%s initial dur=%llu\n",name,(unsigned long long)r.DurationMs());
    if(!r.DurationMs()){assert(!r.PrepareSeekIndex());uint64_t v;assert(!r.SeekMs(0,v));}
    auto duration=r.DurationMs();assert(duration>14800&&duration<15300);
    std::vector<int16_t> p; uint64_t actual;
    for(auto target:{7000u,2000u,0u,13000u}) {
        assert(r.SeekMs(target,actual)==0);
        assert(actual<=target&&target-actual<=1);
        unsigned n=0;int ret;
        do{ret=r.Next(p);n+=p.size();}while(!ret);
        printf("seek %u at %llu remaining %u samples duration %llu result %d\n",target,(unsigned long long)actual,n,(unsigned long long)r.DurationMs(),ret);
        assert(ret==1);assert(std::llabs((long long)n-(long long)(duration-actual)*16)<1800);
    }
}
int main(){check("vbr.mp3");check("cbr.mp3");
    for(unsigned speed:{75u,100u,125u,150u,175u,200u}){
        MlAudioTempo t;std::vector<int16_t> p,out,all;
        for(unsigned pos=0;pos<160000;pos+=400){
            p.clear();for(unsigned i=0;i<400;i++)p.push_back(int16_t(10000*std::sin(2*3.14159265358979*440*(pos+i)/16000.0)));
            t.Process(p,speed,out);all.insert(all.end(),out.begin(),out.end());
        }
        p.clear();t.Process(p,speed,out,true);all.insert(all.end(),out.begin(),out.end());
        assert(std::llabs((long long)all.size()-(long long)160000*100/speed)<=1);
        int crossings=0;for(unsigned i=1000;i+1000<all.size();i++)if(all[i]<=0&&all[i+1]>0)crossings++;
        double freq=double(crossings)*16000/(all.size()-2000);
        printf("speed %u duration %zu freq %.1f\n",speed,all.size(),freq);
        assert(std::abs(freq-440)<10);
    }
}
