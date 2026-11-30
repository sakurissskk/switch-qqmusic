#include "audio_out.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "util.hpp"

namespace qqm {

AudioOut::~AudioOut() { shutdown(); }

bool AudioOut::init() {
    if (initialized_) return true;

    Result rc = audoutInitialize();
    if (R_FAILED(rc)) {
        logf("[audio] audoutInitialize failed 0x%x", rc);
        return false;
    }

    u32 rate = 0;
    u32 channels = 0;
    PcmFormat format = PcmFormat_Int16;
    AudioOutState state = AudioOutState_Stopped;

    rc = audoutOpenAudioOut(nullptr, nullptr, kSampleRate, kChannels, &rate, &channels, &format,
                            &state);
    if (R_FAILED(rc)) {
        logf("[audio] audoutOpenAudioOut failed 0x%x", rc);
        audoutExit();
        return false;
    }
    logf("[audio] opened: rate=%u ch=%u fmt=%d state=%d", rate, channels, (int)format, (int)state);

    if (rate != kSampleRate || channels != kChannels) {
        logf("[audio] device does not match %u Hz / %u ch — 音频可能变速", kSampleRate, kChannels);
    }

    // 4 个 4096 字节的 0x1000 对齐缓冲
    for (uint32_t i = 0; i < kBufferCount; ++i) {
        void *raw = aligned_alloc(0x1000, kBufferBytes);
        if (!raw) {
            logf("[audio] memalign failed");
            audoutStopAudioOut();
            audoutExit();
            return false;
        }
        memset(raw, 0, kBufferBytes);
        buffers_.push_back((int16_t *)raw);
    }
    next_buffer_ = 0;
    released_ = 0;

    rc = audoutStartAudioOut();
    if (R_FAILED(rc)) {
        logf("[audio] audoutStartAudioOut failed 0x%x", rc);
        audoutStopAudioOut();
        audoutExit();
        return false;
    }

    initialized_ = true;
    return true;
}

void AudioOut::shutdown() {
    if (!initialized_) return;
    // libnx 没有 audoutCloseAudioOut：audout 是单一全局会话，
    // 停止播放后由 audoutExit() 关闭。
    audoutStopAudioOut();
    audoutExit();
    initialized_ = false;
    for (auto *p : buffers_) free(p);
    buffers_.clear();
    released_ = 0;
}

void AudioOut::setVolume(float v) { volume_ = std::clamp(v, 0.0f, 1.0f); }

bool AudioOut::waitForBuffer(int timeout_ms) {
    if (!initialized_) return false;
    // 先回收已播完的缓冲
    AudioOutBuffer *rel = nullptr;
    u32 count = 0;
    if (R_SUCCEEDED(audoutGetReleasedAudioOutBuffer(&rel, &count)) && count > 0) {
        released_ -= (int)count;
        if (released_ < 0) released_ = 0;
        return true;
    }
    if (released_ < (int)kBufferCount) return true;

    u64 deadline = svcGetSystemTick() + armGetSystemTickFreq() * (u64)timeout_ms / 1000ULL;
    while (svcGetSystemTick() < deadline) {
        svcSleepThread(1000000ULL);   // 1 ms
        count = 0;
        if (R_SUCCEEDED(audoutGetReleasedAudioOutBuffer(&rel, &count)) && count > 0) {
            released_ -= (int)count;
            if (released_ < 0) released_ = 0;
            return true;
        }
    }
    return false;
}

bool AudioOut::submit(const int16_t *frames, size_t frame_count) {
    if (!initialized_ || frame_count == 0) return false;
    if (frame_count > kFrameSamples) frame_count = kFrameSamples;

    int16_t *buf = buffers_[next_buffer_];
    next_buffer_ = (next_buffer_ + 1) % buffers_.size();

    // 应用音量并填充（不足部分补静音）
    float vol = volume_.load();
    size_t samples = frame_count * kChannels;
    for (size_t i = 0; i < samples; ++i) {
        int32_t v = (int32_t)((float)frames[i] * vol);
        buf[i] = (int16_t)std::clamp(v, -32768, 32767);
    }
    const size_t buf_samples = kBufferBytes / sizeof(int16_t);
    if (samples < buf_samples) {
        memset(buf + samples, 0, (buf_samples - samples) * sizeof(int16_t));
    }

    // buffer 指针与 buffer_size 都必须 0x1000 对齐（memalign 由构造保证）
    AudioOutBuffer ab {};
    ab.next = nullptr;
    ab.buffer = buf;
    ab.buffer_size = kBufferBytes;
    ab.data_size = kBufferBytes;
    ab.data_offset = 0;

    Result rc = audoutAppendAudioOutBuffer(&ab);
    if (R_FAILED(rc)) {
        logf("[audio] append failed 0x%x", rc);
        return false;
    }
    ++released_;
    return true;
}

} // namespace qqm
