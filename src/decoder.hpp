#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace qqm {

class StreamSource;

// 统一解码器接口：输入整块音频字节（MP3 或 FLAC），输出 48 kHz 立体声 s16。
// 支持 seek。所有实现都从内存解码，因为 QQ 音乐直链不支持 Range 且要边下边播。
class Decoder {
public:
    virtual ~Decoder() = default;

    // 探测容器/编码：返回 "mp3" / "flac" / ""（未知）
    static std::string sniff(const std::vector<unsigned char> &data);

    // 打开：成功返回 true，填充 duration_ms
    virtual bool open(std::vector<unsigned char> data) = 0;
    // 流式打开：数据由 StreamSource 按需供给（边下边播）
    virtual bool openStream(StreamSource *src) = 0;
    virtual void close() = 0;

    // 读一帧批次到 out（交错立体声 s16），返回实际帧数；0 = 结束
    virtual size_t read(int16_t *out, size_t max_frames) = 0;

    // 跳转到毫秒位置
    virtual bool seekMs(int64_t ms) = 0;

    virtual int64_t durationMs() const { return duration_ms_; }
    virtual int sourceRate() const { return src_rate_; }
    virtual int sourceChannels() const { return src_channels_; }
    virtual bool ok() const { return opened_; }
    virtual std::string error() const { return error_; }

protected:
    std::vector<unsigned char> data_;
    int64_t duration_ms_ = 0;
    int src_rate_ = 44100;
    int src_channels_ = 2;
    bool opened_ = false;
    std::string error_;
};

Decoder *createMp3Decoder();
Decoder *createFlacDecoder();
// 按 sniff 结果建流式解码器（随后调用者要 openStream）
Decoder *createStreamDecoder(const std::string &kind, StreamSource *src);

// 简易线性重采样器：44.1k → 48k 之类。保持立体声交错。
class Resampler {
public:
    void configure(int src_rate, int dst_rate, int channels);
    // 返回写入 out 的帧数（out 容量按 dst 帧数给）
    size_t process(const int16_t *in, size_t in_frames, int16_t *out, size_t out_capacity);
    void reset();
    int dstRate() const { return dst_rate_; }

private:
    int src_rate_ = 48000;
    int dst_rate_ = 48000;
    int channels_ = 2;
    double pos_ = 0.0;             // 上一个输入块的读取位置（以输入帧为单位）
    std::vector<int16_t> tail_;    // 跨块保留的最后 1 帧
};

} // namespace qqm
