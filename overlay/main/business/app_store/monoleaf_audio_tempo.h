#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

// Bounded 16 kHz mono waveform-similarity overlap/add. Reuse local windows,
// keep the original pitch, and change the spacing between analysis windows.
// Only the Monoleaf audiobook path uses this; other app audio stays unchanged.
class MlAudioTempo {
public:
    static bool Valid(unsigned percent) {
        return percent==75||percent==100||percent==125||percent==150||percent==175||percent==200;
    }
    void Reset() {
        input_.clear(); tail_.fill(0); base_=next_=total_in_=total_out_=0; primed_=false;
    }
    void Process(const std::vector<int16_t>& pcm,unsigned speed,std::vector<int16_t>& out,bool finish=false) {
        out.clear();
        if (!Valid(speed)) speed=100;
        if (speed!=speed_) {Reset();speed_=speed;}
        if (speed==100) {out=pcm;return;}
        input_.insert(input_.end(),pcm.begin(),pcm.end());
        total_in_+=pcm.size();
        const uint64_t limit=finish?(total_in_*100+speed-1)/speed:UINT64_MAX;
        while(total_out_<limit) {
            const uint64_t expected=next_/100;
            const uint64_t lo=primed_?std::max(base_,expected>kSearch?expected-kSearch:0):expected;
            const uint64_t hi=primed_?expected+kSearch:expected;
            if(!finish && hi+kWindow>total_in_)break;
            if(expected>=total_in_ && !finish)break;
            uint64_t start=expected;
            if(primed_) {
                double best=-1e100;
                // Normalized, decimated correlation avoids preferring merely
                // louder speech. Favor the expected offset on flat/silent input.
                for(uint64_t at=lo;at<=hi;at+=4) {
                    int64_t ab=0,aa=0,bb=0;
                    for(unsigned i=0;i<kOverlap;i+=4) {
                        const int64_t a=tail_[i],b=Sample(at+i);
                        ab+=a*b;aa+=a*a;bb+=b*b;
                    }
                    double score=aa&&bb?double(ab)/std::sqrt(double(aa)*double(bb)):0;
                    score-=0.0005*std::abs(double(at)-double(expected));
                    if(score>best){best=score;start=at;}
                }
            }
            const auto count=static_cast<unsigned>(std::min<uint64_t>(kHop,limit-total_out_));
            for(unsigned i=0;i<count;++i){
                int32_t value=Sample(start+i);
                if(primed_&&i<kOverlap)
                    value=(int32_t(tail_[i])*int32_t(kOverlap-i)+value*int32_t(i))/int32_t(kOverlap);
                out.push_back(static_cast<int16_t>(value));
            }
            for(unsigned i=0;i<kOverlap;++i)tail_[i]=Sample(start+kHop+i);
            primed_=true;total_out_+=count;next_+=uint64_t(kHop)*speed;
            const uint64_t keep=next_/100>kSearch?next_/100-kSearch:0;
            const auto drop=std::min<uint64_t>(input_.size(),keep>base_?keep-base_:0);
            input_.erase(input_.begin(),input_.begin()+static_cast<size_t>(drop));
            base_+=drop;
        }
        if(finish)Reset();
    }
private:
    static constexpr unsigned kHop=320,kOverlap=160,kWindow=kHop+kOverlap,kSearch=80;
    int16_t Sample(uint64_t at) const {
        return at>=base_&&at-base_<input_.size()?input_[static_cast<size_t>(at-base_)]:0;
    }
    unsigned speed_=100;
    uint64_t base_=0,next_=0,total_in_=0,total_out_=0;
    bool primed_=false;
    std::vector<int16_t> input_;
    std::array<int16_t,kOverlap> tail_{};
};
