#include "decoder.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "stream.hpp"
#include "util.hpp"

#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#include "dr_mp3.h"

#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO
#include "dr_flac.h"

namespace qqm {

// ---------------------------------------------------------------------------
// 探测
// ---------------------------------------------------------------------------

std::string Decoder::sniff(const std::vector<unsigned char> &data) {
    if (data.size() < 16) return "";

    size_t probe = 0;
    // ID3v2 标签：跳过它再找真实帧头
    if (data.size() > 10 && memcmp(data.data(), "ID3", 3) == 0) {
        size_t tag = ((size_t)(data[6] & 0x7F) << 21) | ((size_t)(data[7] & 0x7F) << 14) |
                     ((size_t)(data[8] & 0x7F) << 7) | (size_t)(data[9] & 0x7F);
        probe = 10 + tag;
        if (probe + 8 >= data.size()) probe = 0;
    }

    const unsigned char *p = data.data() + probe;
    size_t n = data.size() - probe;

    // 顺序很重要：m4a 的 box 校验先做，否则 ftyp 头里的某些字节可能被误判成 MP3 帧头
    if (n > 12 && memcmp(p + 4, "ftyp", 4) == 0) return "m4a";
    if (n > 4 && memcmp(p, "fLaC", 4) == 0) return "flac";
    if (n > 2 && p[0] == 0xFF && (p[1] & 0xE0) == 0xE0) return "mp3";
    return "";
}

// ---------------------------------------------------------------------------
// MP3
// ---------------------------------------------------------------------------

namespace {

class Mp3Decoder final : public Decoder {
public:
    ~Mp3Decoder() override { close(); }

    bool open(std::vector<unsigned char> data) override {
        close();
        data_ = std::move(data);
        if (!drmp3_init_memory(&mp3_, data_.data(), data_.size(), nullptr)) {
            error_ = "MP3 解码器初始化失败";
            return false;
        }
        src_rate_ = (int)mp3_.sampleRate;
        src_channels_ = (int)mp3_.channels;
        drmp3_uint64 frames = drmp3_get_pcm_frame_count(&mp3_);
        duration_ms_ = src_rate_ > 0 ? (int64_t)(frames * 1000ULL / (drmp3_uint64)src_rate_) : 0;
        opened_ = true;
        logf("[dec] mp3 %d Hz %d ch, %lld ms", src_rate_, src_channels_,
             (long long)duration_ms_);
        return true;
    }

    void close() override {
        if (opened_) drmp3_uninit(&mp3_);
        opened_ = false;
        data_.clear();
        data_.shrink_to_fit();
    }

    size_t read(int16_t *out, size_t max_frames) override {
        if (!opened_) return 0;
        // dr_mp3 输出交错多声道 s16
        std::vector<int16_t> tmp(max_frames * (size_t)src_channels_);
        drmp3_uint64 got = drmp3_read_pcm_frames_s16(&mp3_, max_frames, tmp.data());
        if (got == 0) return 0;
        if (src_channels_ == 1) {
            for (size_t i = 0; i < (size_t)got; ++i) {
                out[i * 2] = tmp[i];
                out[i * 2 + 1] = tmp[i];
            }
        } else if (src_channels_ == 2) {
            memcpy(out, tmp.data(), (size_t)got * 2 * sizeof(int16_t));
        } else {
            for (size_t i = 0; i < (size_t)got; ++i) {
                out[i * 2] = tmp[i * (size_t)src_channels_];
                out[i * 2 + 1] = tmp[i * (size_t)src_channels_ + 1];
            }
        }
        return (size_t)got;
    }

    bool seekMs(int64_t ms) override {
        if (!opened_ || src_rate_ <= 0) return false;
        drmp3_uint64 frame = (drmp3_uint64)(ms * src_rate_ / 1000);
        return drmp3_seek_to_pcm_frame(&mp3_, frame) != 0;
    }

    bool openStream(StreamSource *src) override {
        close();
        if (!src) {
            error_ = "音频流为空";
            return false;
        }
        stream_ = src;
        if (!drmp3_init(&mp3_, &Mp3Decoder::cbRead, &Mp3Decoder::cbSeek, &Mp3Decoder::cbTell,
                        nullptr, this, nullptr)) {
            error_ = "MP3 流式解码失败";
            stream_ = nullptr;
            return false;
        }
        src_rate_ = (int)mp3_.sampleRate;
        src_channels_ = (int)mp3_.channels;
        // 流式下拿不到尾部，CBR 帧数常常是未知（DRMP3_UINT64_MAX），此时交给上层用接口时长
        drmp3_uint64 frames = mp3_.totalPCMFrameCount;
        bool frames_known = frames > 0 && frames < (drmp3_uint64)1 << 40;
        duration_ms_ = (src_rate_ > 0 && frames_known)
                           ? (int64_t)(frames * 1000ULL / (drmp3_uint64)src_rate_)
                           : 0;
        opened_ = true;
        logf("[dec] mp3 流式 %d Hz %d ch, %lld ms", src_rate_, src_channels_,
             (long long)duration_ms_);
        return true;
    }

private:
    static size_t cbRead(void *ud, void *out, size_t n) {
        auto *self = static_cast<Mp3Decoder *>(ud);
        return self->stream_ ? self->stream_->read(out, n) : 0;
    }
    static drmp3_bool32 cbSeek(void *ud, int offset, drmp3_seek_origin origin) {
        auto *self = static_cast<Mp3Decoder *>(ud);
        if (!self->stream_) return 0;
        int64_t base = 0;
        if (origin == DRMP3_SEEK_CUR) {
            base = self->stream_->tell();
        } else if (origin == DRMP3_SEEK_END) {
            return 0;   // 总长未知，不做尾部跳转
        }
        return self->stream_->seek(base + offset) ? 1 : 0;
    }
    static drmp3_bool32 cbTell(void *ud, drmp3_int64 *cursor) {
        auto *self = static_cast<Mp3Decoder *>(ud);
        if (!self->stream_ || !cursor) return 0;
        *cursor = (drmp3_int64)self->stream_->tell();
        return 1;
    }

    drmp3 mp3_ {};
    StreamSource *stream_ = nullptr;
};

// ---------------------------------------------------------------------------
// FLAC
// ---------------------------------------------------------------------------

class FlacDecoder final : public Decoder {
public:
    ~FlacDecoder() override { close(); }

    bool open(std::vector<unsigned char> data) override {
        close();
        data_ = std::move(data);
        flac_ = drflac_open_memory(data_.data(), data_.size(), nullptr);
        if (!flac_) {
            error_ = "FLAC 解码器初始化失败";
            return false;
        }
        src_rate_ = (int)flac_->sampleRate;
        src_channels_ = (int)flac_->channels;
        drflac_uint64 frames = flac_->totalPCMFrameCount;
        duration_ms_ = src_rate_ > 0 ? (int64_t)(frames * 1000ULL / (drflac_uint64)src_rate_) : 0;
        opened_ = true;
        logf("[dec] flac %d Hz %d ch, %lld ms", src_rate_, src_channels_,
             (long long)duration_ms_);
        return true;
    }

    void close() override {
        if (flac_) drflac_close(flac_);
        flac_ = nullptr;
        opened_ = false;
        data_.clear();
        data_.shrink_to_fit();
    }

    size_t read(int16_t *out, size_t max_frames) override {
        if (!opened_ || !flac_) return 0;
        std::vector<int16_t> tmp(max_frames * (size_t)src_channels_);
        drflac_uint64 got = drflac_read_pcm_frames_s16(flac_, max_frames, tmp.data());
        if (got == 0) return 0;
        if (src_channels_ == 1) {
            for (size_t i = 0; i < (size_t)got; ++i) {
                out[i * 2] = tmp[i];
                out[i * 2 + 1] = tmp[i];
            }
        } else if (src_channels_ == 2) {
            memcpy(out, tmp.data(), (size_t)got * 2 * sizeof(int16_t));
        } else {
            for (size_t i = 0; i < (size_t)got; ++i) {
                out[i * 2] = tmp[i * (size_t)src_channels_];
                out[i * 2 + 1] = tmp[i * (size_t)src_channels_ + 1];
            }
        }
        return (size_t)got;
    }

    bool seekMs(int64_t ms) override {
        if (!flac_ || src_rate_ <= 0) return false;
        drflac_uint64 frame = (drflac_uint64)(ms * src_rate_ / 1000);
        return drflac_seek_to_pcm_frame(flac_, frame) != 0;
    }

    bool openStream(StreamSource *src) override {
        close();
        if (!src) {
            error_ = "音频流为空";
            return false;
        }
        stream_ = src;
        flac_ = drflac_open(&FlacDecoder::cbRead, &FlacDecoder::cbSeek, &FlacDecoder::cbTell, this,
                            nullptr);
        if (!flac_) {
            error_ = "FLAC 流式解码失败";
            stream_ = nullptr;
            return false;
        }
        src_rate_ = (int)flac_->sampleRate;
        src_channels_ = (int)flac_->channels;
        drflac_uint64 frames = flac_->totalPCMFrameCount;
        duration_ms_ = (src_rate_ > 0 && frames > 0)
                           ? (int64_t)(frames * 1000ULL / (drflac_uint64)src_rate_)
                           : 0;
        opened_ = true;
        logf("[dec] flac 流式 %d Hz %d ch, %lld ms", src_rate_, src_channels_,
             (long long)duration_ms_);
        return true;
    }

private:
    static size_t cbRead(void *ud, void *out, size_t n) {
        auto *self = static_cast<FlacDecoder *>(ud);
        return self->stream_ ? self->stream_->read(out, n) : 0;
    }
    static drflac_bool32 cbSeek(void *ud, int offset, drflac_seek_origin origin) {
        auto *self = static_cast<FlacDecoder *>(ud);
        if (!self->stream_) return 0;
        int64_t base = 0;
        if (origin == DRFLAC_SEEK_CUR) {
            base = self->stream_->tell();
        } else if (origin == DRFLAC_SEEK_END) {
            return 0;
        }
        return self->stream_->seek(base + offset) ? 1 : 0;
    }
    static drflac_bool32 cbTell(void *ud, drflac_int64 *cursor) {
        auto *self = static_cast<FlacDecoder *>(ud);
        if (!self->stream_ || !cursor) return 0;
        *cursor = (drflac_int64)self->stream_->tell();
        return 1;
    }

    drflac *flac_ = nullptr;
    StreamSource *stream_ = nullptr;
};

} // namespace

Decoder *createMp3Decoder() { return new Mp3Decoder(); }
Decoder *createFlacDecoder() { return new FlacDecoder(); }

Decoder *createStreamDecoder(const std::string &kind, StreamSource *src) {
    if (kind == "flac") return new FlacDecoder();
    if (kind == "mp3") return new Mp3Decoder();
    (void)src;
    return nullptr;
}

// ---------------------------------------------------------------------------
// 线性插值重采样
// ---------------------------------------------------------------------------

void Resampler::configure(int src_rate, int dst_rate, int channels) {
    src_rate_ = src_rate > 0 ? src_rate : 48000;
    dst_rate_ = dst_rate > 0 ? dst_rate : 48000;
    channels_ = channels > 0 ? channels : 2;
    reset();
}

void Resampler::reset() {
    pos_ = 0.0;
    tail_.clear();
}

size_t Resampler::process(const int16_t *in, size_t in_frames, int16_t *out,
                          size_t out_capacity) {
    if (in_frames == 0) return 0;

    if (src_rate_ == dst_rate_) {
        size_t n = std::min(in_frames, out_capacity);
        memcpy(out, in, n * (size_t)channels_ * sizeof(int16_t));
        return n;
    }

    // 跨块插值：把上一块的最后一帧拼到前面
    std::vector<int16_t> buf;
    buf.reserve((in_frames + 1) * (size_t)channels_);
    bool had_tail = !tail_.empty();
    if (had_tail) {
        buf.insert(buf.end(), tail_.begin(), tail_.end());
    }
    buf.insert(buf.end(), in, in + in_frames * (size_t)channels_);

    size_t total = buf.size() / (size_t)channels_;
    const double step = (double)src_rate_ / (double)dst_rate_;

    size_t produced = 0;
    while (produced < out_capacity) {
        size_t i0 = (size_t)pos_;
        if (i0 + 1 >= total) break;
        double frac = pos_ - (double)i0;

        for (int c = 0; c < channels_; ++c) {
            double a = (double)buf[i0 * (size_t)channels_ + (size_t)c];
            double b = (double)buf[(i0 + 1) * (size_t)channels_ + (size_t)c];
            double v = a + (b - a) * frac;
            if (v > 32767.0) v = 32767.0;
            if (v < -32768.0) v = -32768.0;
            out[produced * (size_t)channels_ + (size_t)c] = (int16_t)v;
        }
        ++produced;
        pos_ += step;
    }

    // 下一块的坐标原点变成"本块的最后一帧"，所以减去 (total - 1)
    tail_.assign(buf.end() - (ptrdiff_t)channels_, buf.end());
    pos_ -= (double)(total - 1);
    if (pos_ < 0.0) pos_ = 0.0;

    // 若声道不是 2，调用方需要自己转立体声；本播放器统一按 2 声道使用
    return produced;
}

} // namespace qqm
