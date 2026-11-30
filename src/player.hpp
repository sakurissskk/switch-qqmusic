#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "api.hpp"
#include "audio_out.hpp"
#include "decoder.hpp"

namespace qqm {

class StreamSource;

enum class PlayState { Idle, Loading, Playing, Paused, Finished, Error };

// 播放线程：下载 → 解码 → 重采样 → 推 audioout。
// 所有 GUI 都能安全调用的方法都加了锁 / atomic。
class Player {
public:
    Player();
    ~Player();

    Player(const Player &) = delete;
    Player &operator=(const Player &) = delete;

    bool init(HttpClient *http);
    void shutdown();

    // 播放一条音频：url 可为 http(s) 直链或 sdmc:/ 本地文件
    void playUrl(const std::string &url, const Song &song);
    void playFile(const std::string &path, const Song &song);

    void togglePause();
    void stop();
    void seek(double seconds);
    void seekRatio(double ratio);        // 0..1
    void adjustVolume(float delta);

    PlayState state() const { return state_.load(); }
    bool finished() { return finished_.exchange(false); }
    bool hasError() const { return state_.load() == PlayState::Error; }
    std::string error() const;
    std::string lastErrorText() const;

    double position() const;
    double duration() const;
    Song currentSong() const;
    bool currentIsCached() const;
    float volume() const { return audio_.volume(); }

    void setQuality(Quality q) { quality_ = q; }
    Quality quality() const { return quality_; }

    // 每帧由 GUI 调用：检测播放结束并推进
    void tick();

    // 刚写入缓存时返回 true，GUI 用它更新缓存索引
    bool takeCacheEvent(std::string &path, std::string &ext);

private:
    void startThread(const std::string &url, bool is_file, const Song &song);
    void stopThread();
    void threadMain(std::string url, bool is_file, Song song);
    // 解码循环：is_stream 时 src 负责供数，读不到数据说明断流
    void decodeAndPlay(Decoder *dec, const Song &song, bool is_stream, StreamSource *src);
    void runBytes(std::vector<unsigned char> bytes, const Song &song);
    void fail(const std::string &msg);

    struct ThreadJob {
        Player *self;
        std::string url;
        bool is_file;
        Song song;
    };
    static void threadEntry(void *arg);

    HttpClient *http_ = nullptr;
    HttpClient audio_http_;   // 音频专用句柄：不能和 UI 的 http_ 并发用同一个 CURL*
    AudioOut audio_;

    Thread thread_ {};
    bool thread_running_ = false;
    std::atomic<bool> cancel_{false};
    std::atomic<bool> cache_event_{false};
    std::string cached_path_;
    std::string cached_ext_;

    mutable std::mutex mutex_;
    Song song_ {};
    std::string error_;
    std::string current_url_;

    std::atomic<PlayState> state_{PlayState::Idle};
    std::atomic<bool> paused_{false};
    std::atomic<bool> finished_{false};
    std::atomic<int64_t> seek_request_{-1};

    // 由播放线程维护，GUI 只读
    std::atomic<int64_t> pos_ms_{0};
    std::atomic<int64_t> dur_ms_{0};
    std::atomic<int> src_rate_{44100};

    Quality quality_ = Quality::Standard;
    bool current_cached_ = false;
};

} // namespace qqm
