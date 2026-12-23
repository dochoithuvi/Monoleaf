#include <algorithm>
#include <cmath>
#include <cstring>
#include <climits>
#include <new>
#include "app_audio_mp3.h"

AppAudioMp3Reader::~AppAudioMp3Reader() {
    mp3dec_ex_close(&decoder_);
}

size_t AppAudioMp3Reader::ReadBytes(void* buffer, size_t bytes, void* context) {
    auto& reader = *static_cast<AppAudioMp3Reader*>(context);
    const size_t count = static_cast<size_t>(std::min<uint64_t>(bytes, reader.size_ - reader.offset_));
    if (count && !reader.read_(reader.context_, reader.offset_, buffer, count)) {
        reader.io_failed_ = true;
        return bytes + 1; // minimp3 将超出请求容量的返回值识别为 I/O 错误
    }
    reader.offset_ += count;
    return count;
}

int AppAudioMp3Reader::SeekBytes(uint64_t position, void* context) {
    auto& reader = *static_cast<AppAudioMp3Reader*>(context);
    if (position > reader.size_) {
        reader.io_failed_ = true;
        return -1;
    }
    reader.offset_ = position;
    return 0;
}

int AppAudioMp3Reader::Open(Read read, void* context, uint64_t size) {
    stream_read_ = nullptr;
    seek_points_.clear();
    index_samples_ = index_step_ = seek_base_ms_ = 0;
    seek_index_ready_ = false;
    fast_seek_ = approximate_position_ = false;
    fast_samples_ = 0; fast_points_.clear(); recent_points_.clear();
    stream_.clear();
    mp3dec_ex_close(&decoder_);
    decoder_ = {};
    read_ = read;
    context_ = context;
    size_ = size;
    offset_ = input_samples_ = next_sample_ = buffer_base_ = 0;
    io_failed_ = ended_ = false;
    mono_.clear();
    if (!read || !size) return XZ_APP_ERR_INVALID;
    io_ = {ReadBytes, this, SeekBytes, this};
    const int result = mp3dec_ex_open_cb(&decoder_, &io_, MP3D_DO_NOT_SCAN);
    if (io_failed_ || result == MP3D_E_IOERROR) return XZ_APP_ERR_IO;
    if (result == MP3D_E_MEMORY) return XZ_APP_ERR_MEMORY;
    if (result || decoder_.info.layer != 3 || decoder_.info.hz < 8000 || decoder_.info.hz > 48000 ||
        (decoder_.info.channels != 1 && decoder_.info.channels != 2)) return XZ_APP_ERR_INVALID;
    ConfigureFilter();
    return XZ_APP_OK;
}

int AppAudioMp3Reader::OpenStream(int (*read)(void*, void*, size_t), void* context) {
    mp3dec_ex_close(&decoder_);
    decoder_ = {};
    seek_points_.clear();
    index_samples_ = index_step_ = seek_base_ms_ = 0;
    seek_index_ready_ = false;
    fast_seek_ = approximate_position_ = false;
    fast_samples_ = 0; fast_points_.clear(); recent_points_.clear();
    stream_read_ = read;
    context_ = context;
    input_samples_ = next_sample_ = buffer_base_ = 0;
    ended_ = io_failed_ = stream_eof_ = false;
    stream_used_ = 0;
    stream_skipped_ = 0;
    mono_.clear();
    stream_.resize(16384);
    if (!read) return XZ_APP_ERR_INVALID;
    // ID3v2 可以远大于输入窗口，逐块跳过而不缓存封面。
    while (stream_used_ < 10) {
        const int count = read(context, stream_.data() + stream_used_, 10 - stream_used_);
        if (count <= 0 || size_t(count) > 10 - stream_used_) return XZ_APP_ERR_IO;
        stream_used_ += count;
    }
    if (std::memcmp(stream_.data(), "ID3", 3) == 0) {
        if ((stream_[6] | stream_[7] | stream_[8] | stream_[9]) & 128) return XZ_APP_ERR_INVALID;
        uint32_t remaining = uint32_t(stream_[6]) << 21 | uint32_t(stream_[7]) << 14 |
            uint32_t(stream_[8]) << 7 | stream_[9];
        if (stream_[3] == 4 && (stream_[5] & 16)) remaining += 10;
        while (remaining) {
            const size_t bytes = std::min<size_t>(stream_.size(), remaining);
            const int count = read(context, stream_.data(), bytes);
            if (count <= 0 || size_t(count) > bytes) return XZ_APP_ERR_IO;
            remaining -= count;
        }
        stream_used_ = 0;
    }
    mp3dec_init(&decoder_.mp3d);
    return XZ_APP_OK;
}

int AppAudioMp3Reader::StreamFrame(mp3d_sample_t* frame, mp3dec_frame_info_t& info) {
    for (;;) {
        // 已同步的 MP3 帧至多约 3KiB；保留下一帧所需数据即可解码，避免每帧等待网络填满窗口。
        const size_t minimum = decoder_.info.hz ? 4096 : stream_.size();
        while (!stream_eof_ && stream_used_ < minimum) {
            const size_t bytes = stream_.size() - stream_used_;
            const int count = stream_read_(context_, stream_.data() + stream_used_, bytes);
            if (count < 0 || size_t(count) > bytes) return XZ_APP_ERR_IO;
            if (!count) stream_eof_ = true;
            else stream_used_ += count;
        }
        if (stream_eof_ && stream_used_ >= 128 &&
            !std::memcmp(stream_.data() + stream_used_ - 128, "TAG", 3)) {
            stream_used_ -= 128;
        }
        if (!stream_used_) return 0;
        const int samples = mp3dec_decode_frame(&decoder_.mp3d, stream_.data(), stream_used_, frame, &info);
        if (info.frame_bytes <= 0 || size_t(info.frame_bytes) > stream_used_) return XZ_APP_ERR_INVALID;
        stream_used_ -= info.frame_bytes;
        std::memmove(stream_.data(), stream_.data() + info.frame_bytes, stream_used_);
        if (samples) {
            stream_skipped_ = 0;
            return samples * info.channels;
        }
        stream_skipped_ += info.frame_bytes;
        if (stream_skipped_ > 256 * 1024) return XZ_APP_ERR_INVALID;
        if (stream_eof_ && !stream_used_) return XZ_APP_ERR_INVALID;
    }
}

void AppAudioMp3Reader::ConfigureFilter() {
    filter_.clear();
    if (decoder_.info.hz == 16000) return;
    filter_.resize(kPhases * kTaps);
    constexpr float pi = 3.14159265358979323846f;
    // 窗化 sinc 在降采样前抑制混叠，预留有限长度滤波器的过渡带。
    const float cutoff = 0.9f * std::min(1.0f, 16000.0f / decoder_.info.hz);
    for (int phase = 0; phase < kPhases; ++phase) {
        float sum = 0;
        for (int tap = 0; tap < kTaps; ++tap) {
            const float x = tap - (kTaps / 2 - 1) - float(phase) / kPhases;
            const float sinc = std::abs(x) < 1e-6f ? cutoff : std::sin(pi * cutoff * x) / (pi * x);
            const float window = 0.5f + 0.5f * std::cos(pi * x / (kTaps / 2));
            const float value = sinc * window;
            filter_[phase * kTaps + tap] = value;
            sum += value;
        }
        for (int tap = 0; tap < kTaps; ++tap) {
            filter_[phase * kTaps + tap] /= sum;
        }
    }
}

void AppAudioMp3Reader::Resample(std::vector<int16_t>& pcm) {
    // 跨帧保留历史与整数相位；仅在文件结束时以零补齐滤波器尾部。
    uint64_t center = next_sample_ / 16000;
    uint32_t fraction = next_sample_ % 16000;
    const uint32_t step = decoder_.info.hz / 16000;
    const uint32_t remainder = decoder_.info.hz % 16000;
    const uint64_t limit = ended_ ? input_samples_ :
        (input_samples_ > kTaps / 2 ? input_samples_ - kTaps / 2 : 0);
    if (center < limit) {
        const uint64_t distance = (limit - center) * 16000 - fraction;
        pcm.reserve((distance + decoder_.info.hz - 1) / decoder_.info.hz);
    }
    while (center < limit) {
        const size_t phase = fraction * kPhases / 16000;
        const float* coefficients = filter_.data() + phase * kTaps;
        const int64_t first = static_cast<int64_t>(center) - (kTaps / 2 - 1);
        // 每个输出采样只裁剪一次有效区间，内层保留原有浮点累加顺序。
        const int begin = static_cast<int>(std::max<int64_t>(0, static_cast<int64_t>(buffer_base_) - first));
        const int end = static_cast<int>(std::min<int64_t>(kTaps, static_cast<int64_t>(input_samples_) - first));
        float value = 0;
        if (begin < end) {
            const int16_t* input = mono_.data() + static_cast<size_t>(first + begin - buffer_base_);
            for (int tap = begin; tap < end; ++tap) {
                value += *input++ * coefficients[tap];
            }
        }
        pcm.push_back(static_cast<int16_t>(std::clamp(std::lround(value), -32768L, 32767L)));
        center += step;
        fraction += remainder;
        if (fraction >= 16000) {
            fraction -= 16000;
            ++center;
        }
    }
    next_sample_ = center * 16000 + fraction;
    const uint64_t discard_until = std::min(input_samples_, center > kTaps / 2 ? center - kTaps / 2 : 0);
    if (discard_until > buffer_base_) {
        mono_.erase(mono_.begin(), mono_.begin() + static_cast<size_t>(discard_until - buffer_base_));
        buffer_base_ = discard_until;
    }
}

int AppAudioMp3Reader::Next(std::vector<int16_t>& pcm) {
    pcm.clear();
    if (ended_) return 1;
    mp3d_sample_t* frame = nullptr;
    mp3dec_frame_info_t info {};
    mp3d_sample_t stream_frame[MINIMP3_MAX_SAMPLES_PER_FRAME];
    size_t samples;
    if (stream_read_) {
        const int count = StreamFrame(stream_frame, info);
        if (count < 0) return count;
        samples = count;
        frame = stream_frame;
        if (samples && !decoder_.info.hz) {
            if (info.layer != 3 || info.hz < 8000 || info.hz > 48000 ||
                (info.channels != 1 && info.channels != 2)) return XZ_APP_ERR_UNSUPPORTED;
            decoder_.info = info;
            ConfigureFilter();
        }
    } else {
        samples = mp3dec_ex_read_frame(&decoder_, &frame, &info, MINIMP3_MAX_SAMPLES_PER_FRAME);
    }
    if (io_failed_ || decoder_.last_error == MP3D_E_IOERROR) return XZ_APP_ERR_IO;
    if (decoder_.last_error) return XZ_APP_ERR_INVALID;
    if (!samples) {
        if ((!input_samples_ && !approximate_position_) || (decoder_.detected_samples && decoder_.cur_sample < decoder_.detected_samples)) {
            return XZ_APP_ERR_INVALID;
        }
        ended_ = true;
    } else {
        if (info.layer != 3 || info.hz != decoder_.info.hz || info.channels != decoder_.info.channels ||
            samples % info.channels) return XZ_APP_ERR_UNSUPPORTED;
        const size_t previous = mono_.size();
        const size_t count = samples / info.channels;
        mono_.resize(previous + count);
        int16_t* destination = mono_.data() + previous;
        if (info.channels == 1) {
            std::memcpy(destination, frame, count * sizeof(int16_t));
        } else {
            for (size_t i = 0; i < count; ++i) {
                destination[i] = static_cast<int16_t>((int32_t(frame[2 * i]) + frame[2 * i + 1]) / 2);
            }
        }
        input_samples_ += samples / info.channels;
        if (fast_seek_) CaptureRecentPoint();
    }
    if (decoder_.info.hz == 16000) {
        pcm.swap(mono_);
        mono_.clear();
    } else {
        Resample(pcm);
    }
    return ended_ && pcm.empty() ? 1 : XZ_APP_OK;
}

uint64_t AppAudioMp3Reader::DurationMs() const {
    if (ended_ && !approximate_position_) return seek_base_ms_ + input_samples_ * 1000 / decoder_.info.hz;
    if (fast_samples_ && decoder_.info.hz) return fast_samples_ * 1000 / decoder_.info.hz;
    if (!decoder_.info.hz || !decoder_.info.channels) return 0;
    if (decoder_.samples) return decoder_.samples * 1000 / decoder_.info.channels / decoder_.info.hz;
    if (seek_index_ready_) {
        const uint64_t delay = decoder_.start_delay / decoder_.info.channels;
        return (index_samples_ > delay ? index_samples_ - delay : 0) * 1000 / decoder_.info.hz;
    }
    return 0;
}


// Scan MPEG frame headers (no PCM decode, no full-frame index). Keep at most
// 8192 checkpoints, doubling the spacing for unusually long audiobooks.
int AppAudioMp3Reader::IndexFrame(void* context, const uint8_t* frame, int,
                                  int, size_t, uint64_t offset, mp3dec_frame_info_t* info) {
    auto& r = *static_cast<AppAudioMp3Reader*>(context);
    if (offset < r.decoder_.start_offset) return 0; // skip Xing/Info tag
    if (info->layer != 3 || info->hz != r.decoder_.info.hz ||
        info->channels != r.decoder_.info.channels) return MP3D_E_DECODE;
    if (r.seek_points_.empty() || r.index_samples_ >= r.seek_points_.back().sample + r.index_step_) {
        if (r.seek_points_.size() >= 8192) {
            for (size_t i = 0; i < r.seek_points_.size()/2; ++i)
                r.seek_points_[i] = r.seek_points_[i*2];
            r.seek_points_.resize(r.seek_points_.size()/2);
            r.index_step_ *= 2;
        }
        if (r.seek_points_.empty() || r.index_samples_ >= r.seek_points_.back().sample + r.index_step_) {
            try { r.seek_points_.push_back({r.index_samples_, offset}); }
            catch (const std::bad_alloc&) { return MP3D_E_MEMORY; }
        }
    }
    // MPEG-1 Layer III has 1152 samples per channel; MPEG-2/2.5 has 576.
    r.index_samples_ += (frame[1] & 8) ? 1152 : 576;
    return 0;
}

int AppAudioMp3Reader::PrepareSeekIndex() {
    if (seek_index_ready_) return XZ_APP_OK;
    if (stream_read_ || !decoder_.info.hz || !decoder_.file.buffer) return XZ_APP_ERR_UNSUPPORTED;
    index_samples_ = 0;
    index_step_ = uint64_t(decoder_.info.hz) * 2;
    seek_points_.clear();
    io_failed_ = false;
    if (SeekBytes(0, this)) return XZ_APP_ERR_IO;
    // Borrow decoder's bounded compressed input window; SeekMs resets it
    // before any subsequent decode. This runs exclusively on the audio worker.
    const int rc = mp3dec_iterate_cb(&io_, const_cast<uint8_t*>(decoder_.file.buffer),
                                    decoder_.file.size, IndexFrame, this);
    if (rc || io_failed_ || seek_points_.empty()) {
        seek_points_.clear();
        index_samples_ = 0;
        return rc == MP3D_E_MEMORY ? XZ_APP_ERR_MEMORY :
            (io_failed_ || rc == MP3D_E_IOERROR) ? XZ_APP_ERR_IO : XZ_APP_ERR_INVALID;
    }
    seek_index_ready_ = true;
    return XZ_APP_OK;
}

int AppAudioMp3Reader::SeekMs(uint64_t position_ms, uint64_t& actual_ms) {
    if (stream_read_ || !decoder_.info.hz || !decoder_.info.channels) return XZ_APP_ERR_UNSUPPORTED;
    if (position_ms && !seek_index_ready_ && !fast_seek_) {
        const int rc = size_>2*1024*1024?PrepareFastSeek():PrepareSeekIndex();
        if (rc != XZ_APP_OK) return rc;
    }
    const uint64_t rate = decoder_.info.hz, channels = decoder_.info.channels;
    const uint64_t duration = DurationMs();
    // Keep at least a short tail when dragging to the end so the decoder can
    // produce actual samples and finish normally.
    if (duration) position_ms = std::min(position_ms, duration > 100 ? duration-100 : 0);
    else position_ms = 0;
    const uint64_t target = position_ms * rate / 1000;
    const uint64_t raw_target = target + decoder_.start_delay / channels;
    SeekPoint point{0, decoder_.start_offset};
    bool approximate=false,local=false;
    if (target && fast_seek_) {
        const int rc=FastSeek(target,raw_target,point,approximate,local);
        if (rc!=XZ_APP_OK) return rc;
    } else if (target && !seek_points_.empty()) {
        // Decode from a checkpoint before the requested time to refill the
        // Layer III bit reservoir. A half-second minimum preroll is ample.
        const auto preroll = raw_target > rate/2 ? raw_target-rate/2 : 0;
        auto it = std::upper_bound(seek_points_.begin(), seek_points_.end(), preroll,
            [](uint64_t sample, const SeekPoint& p){ return sample < p.sample; });
        if (it != seek_points_.begin()) point = *--it;
    }
    const uint64_t skip = (raw_target - point.sample) * channels;
    if (skip > INT_MAX) return XZ_APP_ERR_LIMIT;
    io_failed_ = false;
    // Open uses byte-seek, avoiding minimp3's per-frame sample index.
    if (mp3dec_ex_seek(&decoder_, point.offset) != 0 || io_failed_) return XZ_APP_ERR_IO;
    // Approximate long-range anchors must not use gapless end truncation
    // against a guessed byte position; the physical EOF is authoritative.
    approximate_position_=approximate;
    decoder_.detected_samples=approximate?0:decoder_.samples;
    decoder_.cur_sample = target * channels;
    decoder_.to_skip = static_cast<int>(skip);
    input_samples_ = next_sample_ = buffer_base_ = 0;
    mono_.clear();
    ended_ = false;
    actual_ms = target * 1000 / rate;
    seek_base_ms_ = actual_ms;
    if (fast_seek_) {
        if(!local)recent_points_.clear();
        else while(!recent_points_.empty()&&recent_points_.back().sample>=point.sample)
            recent_points_.pop_back();
        recent_points_.push_back(point);
        if(recent_points_.size()>40)recent_points_.erase(recent_points_.begin());
    }
    return XZ_APP_OK;
}

namespace {
constexpr size_t kFastWindow=32768;
constexpr unsigned kFastBins=12;
constexpr uint64_t kExactLimit=2*1024*1024;

// Read only frame headers. minimp3 validates MPEG sync against neighbouring
// frames, so a sampled offset need not lie at a frame boundary.
struct FastProbe {
    int hz,channels;
    uint64_t samples=0,bytes=0,first=UINT64_MAX;
    uint64_t tag_offset=UINT64_MAX,tag_bytes=0;
    uint8_t toc[100]{};
    bool has_toc=false,info_tag=false;
    static uint32_t BE32(const uint8_t* p) {
        return uint32_t(p[0])<<24|uint32_t(p[1])<<16|uint32_t(p[2])<<8|p[3];
    }
    static int Count(void* context,const uint8_t* frame,int size,int,size_t,uint64_t offset,mp3dec_frame_info_t* info) {
        auto& p=*static_cast<FastProbe*>(context);
        if(info->layer!=3||info->hz!=p.hz||info->channels!=p.channels)return 0;
        if(p.first==UINT64_MAX)p.first=offset;
        p.samples+=(frame[1]&8)?1152:576;p.bytes+=size;
        return 0;
    }
    static int First(void* context,const uint8_t*,int,int,size_t,uint64_t offset,mp3dec_frame_info_t* info) {
        auto& p=*static_cast<FastProbe*>(context);
        if(info->layer!=3||info->hz!=p.hz||info->channels!=p.channels)return 0;
        p.first=offset;return MP3D_E_USER;
    }
    static int Tag(void* context,const uint8_t* f,int size,int,size_t,uint64_t off,mp3dec_frame_info_t* info) {
        auto& p=*static_cast<FastProbe*>(context);
        if(info->layer!=3||info->hz!=p.hz||info->channels!=p.channels)return 0;
        const size_t start=4+((f[1]&1)?0:2)+((f[1]&8)?(p.channels==1?17:32):(p.channels==1?9:17));
        if(size_t(size)<start+8)return 0;
        const uint8_t* q=f+start;
        const bool xing=std::memcmp(q,"Xing",4)==0,info_tag=std::memcmp(q,"Info",4)==0;
        if(!xing&&!info_tag)return 0;
        const uint32_t flags=BE32(q+4);size_t pos=start+8;
        if(flags&1)pos+=4;
        if(flags&2){
            if(pos+4>size_t(size))return 0;
            p.tag_bytes=BE32(f+pos);pos+=4;
        }
        if((flags&4)&&pos+100<=size_t(size)){
            std::memcpy(p.toc,f+pos,100);
            p.has_toc=std::is_sorted(p.toc,p.toc+100)&&p.toc[99]>p.toc[0];
        }
        p.tag_offset=off;p.info_tag=info_tag;
        return MP3D_E_USER;
    }
};
}

bool AppAudioMp3Reader::ReadWindow(uint64_t off,size_t count,std::vector<uint8_t>& data) {
    if(off>=size_)return false;
    count=static_cast<size_t>(std::min<uint64_t>(count,size_-off));
    data.resize(count);
    return read_(context_,off,data.data(),count);
}

int AppAudioMp3Reader::PrepareFastSeek() {
    if(fast_seek_||seek_index_ready_)return XZ_APP_OK;
    if(stream_read_||!decoder_.info.hz||!decoder_.info.channels||decoder_.start_offset>=size_)
        return XZ_APP_ERR_UNSUPPORTED;
    // Small chapters retain sample-exact seeking; only long tracks use a
    // sparse estimate. The first open/seek is independent of file length.
    if(size_<=kExactLimit) {
        if(decoder_.samples)return XZ_APP_OK;
        const int rc=PrepareSeekIndex();
        uint64_t actual=0;
        return rc==XZ_APP_OK?SeekMs(0,actual):rc;
    }
    // A failed SD read can leave a partial map. Never reuse it on retry.
    fast_points_.clear();
    const uint64_t start=decoder_.start_offset,channels=decoder_.info.channels;
    const uint64_t known=decoder_.samples/channels,delay=decoder_.start_delay/channels;
    uint64_t end=size_;
    std::vector<uint8_t> bytes;
    if(!ReadWindow(size_-128,128,bytes))return XZ_APP_ERR_IO;
    if(std::memcmp(bytes.data(),"TAG",3)==0)end-=128;
    if(end<=start)return XZ_APP_ERR_INVALID;
    FastProbe tag{decoder_.info.hz,decoder_.info.channels};
    // The Xing/Info frame immediately precedes minimp3's audio start. Avoid
    // reading a potentially huge embedded ID3 cover or scanning to EOF.
    if(decoder_.vbr_tag_found&&known){
        const uint64_t near=start>4096?start-4096:0;
        if(!ReadWindow(near,8192,bytes))return XZ_APP_ERR_IO;
        mp3dec_iterate_buf(bytes.data(),bytes.size(),FastProbe::Tag,&tag);
        if(tag.tag_offset!=UINT64_MAX){
            const uint64_t base=near+tag.tag_offset;
            if(tag.tag_bytes&&tag.tag_bytes<=size_-base&&base+tag.tag_bytes>start)
                end=base+tag.tag_bytes;
            if(tag.has_toc&&!tag.info_tag){
                fast_points_.push_back({0,start});
                for(unsigned i=1;i<100;++i){
                    const uint64_t offset=std::clamp<uint64_t>(base+(end-base)*tag.toc[i]/256,start,end);
                    fast_points_.push_back({(known+delay)*i/100,offset});
                }
                fast_points_.push_back({known+delay,end});fast_samples_=known;
            }else if(tag.info_tag){
                fast_points_={{0,start},{known+delay,end}};fast_samples_=known;
            }
        }
    }
    // Missing/unusable TOC: at most twelve short, evenly distributed
    // header samples. Piecewise byte-to-time mapping also handles tagless VBR.
    if(fast_points_.empty()){
        uint64_t estimated=0;
        fast_points_.push_back({0,start});
        for(unsigned i=0;i<kFastBins;++i){
            const uint64_t a=start+(end-start)*i/kFastBins,b=start+(end-start)*(i+1)/kFastBins;
            const uint64_t mid=a+(b-a)/2,off=mid>start+kFastWindow/2?mid-kFastWindow/2:start;
            if(!ReadWindow(off,kFastWindow,bytes))return XZ_APP_ERR_IO;
            FastProbe probe{decoder_.info.hz,decoder_.info.channels};
            mp3dec_iterate_buf(bytes.data(),bytes.size(),FastProbe::Count,&probe);
            if(!probe.samples||!probe.bytes)return XZ_APP_ERR_INVALID;
            estimated+=(b-a)*probe.samples/probe.bytes;
            fast_points_.push_back({estimated,b});
        }
        if(!estimated)return XZ_APP_ERR_INVALID;
        if(known){
            for(auto& point:fast_points_)point.sample=uint64_t(double(point.sample)*double(known+delay)/double(estimated));
            fast_samples_=known;
        }else fast_samples_=estimated;
    }
    fast_seek_=true;recent_points_.push_back({0,start});
    return XZ_APP_OK;
}

void AppAudioMp3Reader::CaptureRecentPoint() {
    if(decoder_.buffer_consumed!=decoder_.buffer_samples||decoder_.offset>=size_)return;
    const uint64_t sample=(decoder_.cur_sample+decoder_.start_delay)/decoder_.info.channels;
    if(!recent_points_.empty()&&sample<recent_points_.back().sample+uint64_t(decoder_.info.hz)*2)return;
    if(recent_points_.size()>=40)recent_points_.erase(recent_points_.begin());
    recent_points_.push_back({sample,decoder_.offset});
}

int AppAudioMp3Reader::FastSeek(uint64_t target,uint64_t raw_target,SeekPoint& point,bool& approximate,bool& local) {
    const uint64_t rate=decoder_.info.hz;
    const uint64_t preroll=raw_target>rate/2?raw_target-rate/2:0;
    if(!preroll)return XZ_APP_OK;
    // Nearby seeks: scan only headers between a recent frame boundary and the
    // requested point, not PCM or the whole file. Bounded by 48 s and 2 MiB.
    auto it=std::upper_bound(recent_points_.begin(),recent_points_.end(),preroll,
        [](uint64_t t,const SeekPoint& p){return t<p.sample;});
    std::vector<uint8_t> data;
    if(it!=recent_points_.begin()){
        auto anchor=*--it;
        if(preroll-anchor.sample<=rate*48){
            struct LocalScan{
                int hz,channels;
                uint64_t sample,wanted,base,frame_end=0;
                SeekPoint point;
                static int Frame(void* ctx,const uint8_t* f,int n,int,size_t,uint64_t off,mp3dec_frame_info_t* info){
                    auto& s=*static_cast<LocalScan*>(ctx);
                    if(info->hz!=s.hz||info->channels!=s.channels||info->layer!=3)return MP3D_E_DECODE;
                    s.point={s.sample,s.base+off};s.frame_end=off+n;
                    if(s.sample>=s.wanted)return MP3D_E_USER;
                    s.sample+=(f[1]&8)?1152:576;return 0;
                }
            } scan{decoder_.info.hz,decoder_.info.channels,anchor.sample,preroll,anchor.offset,0,anchor};
            const uint64_t limit=std::min<uint64_t>(size_,anchor.offset+kExactLimit);
            while(scan.base<limit){
                if(!ReadWindow(scan.base,kFastWindow,data))return XZ_APP_ERR_IO;
                scan.frame_end=0;
                const int rc=mp3dec_iterate_buf(data.data(),data.size(),LocalScan::Frame,&scan);
                if(rc==MP3D_E_USER){
                    // The first frame at/after the desired preroll is still
                    // before the target by almost half a second.
                    if(scan.point.sample<=raw_target){
                        point=scan.point;approximate=approximate_position_;local=true;
                        return XZ_APP_OK;
                    }
                    break;
                }
                if(rc||!scan.frame_end)break;
                scan.base+=scan.frame_end;
            }
        }
    }
    // Far seek: interpolate coarse metadata/sample map, re-sync to a valid
    // MPEG frame, and decode only a short preroll to fill the bit reservoir.
    const auto upper=std::upper_bound(fast_points_.begin(),fast_points_.end(),preroll,
        [](uint64_t t,const SeekPoint& p){return t<p.sample;});
    if(upper==fast_points_.begin()||!target)return XZ_APP_OK;
    const auto& a=*(upper-1);const auto& b=upper==fast_points_.end()?a:*upper;
    uint64_t off=a.offset;
    if(b.sample>a.sample)off+=(b.offset-a.offset)*(preroll-a.sample)/(b.sample-a.sample);
    off=std::min(off,size_>4096?size_-4096:decoder_.start_offset);
    if(!ReadWindow(off,kFastWindow,data))return XZ_APP_ERR_IO;
    FastProbe probe{decoder_.info.hz,decoder_.info.channels};
    mp3dec_iterate_buf(data.data(),data.size(),FastProbe::First,&probe);
    if(probe.first==UINT64_MAX)return XZ_APP_ERR_INVALID;
    point={preroll,off+probe.first};approximate=true;
    return XZ_APP_OK;
}
