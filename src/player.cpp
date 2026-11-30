#include "player.hpp"

#include "cache.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include <sys/stat.h>

#include "util.hpp"

namespace qqm {

namespace {

bool fileExists(const std::string &p) {
    struct stat st {};
    return stat(p.c_str(), &st) == 0 && st.st_size > 0;
}

} // namespace

Player::Player() = default;

Player::~Player() {
    stopThread();
    audio_.shutdown();
}

bool Player::init(HttpClient *http) {
    http_ = http;
    mkdir("sdmc:/switch/qqmusic", 0777);
    mkdir(kCacheAudioDir, 0777);
    return audio_.init();
}

void Player::shutdown() {
    stopThread();
    audio_.shutdown();
}

std::string Player::error() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return error_;
}

std::string Player::lastErrorText() const { return error(); }

double Player::position() const { return (double)pos_ms_.load() / 1000.0; }
double Player::duration() const { return (double)dur_ms_.load() / 1000.0; }

Song Player::currentSong() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return song_;
}

bool Player::currentIsCached() const { return current_cached_; }

bool Player::takeCacheEvent(std::string &path, std::string &ext) {
    if (!cache_event_.exchange(false)) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    path = cached_path_;
    ext = cached_ext_;
    return !path.empty();
}

void Player::playUrl(const std::string &url, const Song &song) {
    if (url.empty()) {
        std::lock_guard<std::mutex> lock(mutex_);
        error_ = "播放地址为空";
        state_ = PlayState::Error;
        return;
    }
    startThread(url, false, song);
}

void Player::playFile(const std::string &path, const Song &song) { startThread(path, true, song); }

void Player::stop() {
    stopThread();
    audio_.shutdown();
    audio_.init();
    state_ = PlayState::Idle;
    pos_ms_ = 0;
    dur_ms_ = 0;
}

void Player::stopThread() {
    cancel_ = true;
    paused_ = false;
    if (thread_running_) {
        threadWaitForExit(&thread_);
        threadClose(&thread_);
        thread_running_ = false;
    }
    cancel_ = false;
}

void Player::startThread(const std::string &url, bool is_file, const Song &song) {
    stopThread();

    {
        std::lock_guard<std::mutex> lock(mutex_);
        song_ = song;
        error_.clear();
        current_url_ = url;
    }
    current_cached_ = is_file;
    pos_ms_ = 0;
    dur_ms_ = song.duration_ms;
    src_rate_ = 44100;
    paused_ = false;
    finished_ = false;
    seek_request_ = -1;
    state_ = PlayState::Loading;

    auto *job = new ThreadJob{this, url, is_file, song};

    // cpuid 给 -2：不绑定核心，由内核自行调度。
    // 之前写死 core 3 会撞上系统保留核，threadCreate 直接失败。
    Result trc = threadCreate(&thread_, &Player::threadEntry, job, nullptr,
                              512 * 1024, 0x2C, -2);
    if (R_SUCCEEDED(trc)) trc = threadStart(&thread_);
    if (R_FAILED(trc)) {
        logf("[player] thread create/start failed 0x%08x", (unsigned)trc);
        delete job;
        std::lock_guard<std::mutex> lock(mutex_);
        error_ = "播放线程启动失败";
        state_ = PlayState::Error;
        return;
    }
    thread_running_ = true;
}

void Player::togglePause() {
    PlayState s = state_.load();
    if (s == PlayState::Playing) {
        paused_ = true;
        state_ = PlayState::Paused;
    } else if (s == PlayState::Paused) {
        paused_ = false;
        state_ = PlayState::Playing;
    }
}

void Player::seek(double seconds) {
    if (seconds < 0) seconds = 0;
    seek_request_ = (int64_t)(seconds * 1000.0);
}

void Player::seekRatio(double ratio) {
    if (ratio < 0.0) ratio = 0.0;
    if (ratio > 1.0) ratio = 1.0;
    double d = duration();
    if (d <= 0.0) return;
    seek(d * ratio);
}

void Player::adjustVolume(float delta) {
    audio_.setVolume(audio_.volume() + delta);
}

void Player::tick() {
    PlayState s = state_.load();
    if (s == PlayState::Playing && dur_ms_.load() > 0 && pos_ms_.load() >= dur_ms_.load() - 200) {
        // 让线程自己走完最后一点缓冲
    }
}

// ---------------------------------------------------------------------------
// 播放线程主体
// ---------------------------------------------------------------------------

void Player::threadEntry(void *arg) {
    auto *job = static_cast<ThreadJob *>(arg);
    job->self->threadMain(job->url, job->is_file, job->song);
    delete job;
}

void Player::threadMain(std::string url, bool is_file, Song song) {
    logf("[player] start %s: %s", is_file ? "file" : "url", url.c_str());

    std::vector<unsigned char> bytes;

    if (is_file) {
        FILE *f = fopen(url.c_str(), "rb");
        if (!f) {
            std::lock_guard<std::mutex> lock(mutex_);
            error_ = "缓存文件打不开";
            state_ = PlayState::Error;
            return;
        }
        fseek(f, 0, SEEK_END);
        long size = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (size > 0) {
            bytes.resize((size_t)size);
            size_t got = fread(bytes.data(), 1, bytes.size(), f);
            bytes.resize(got);
        }
        fclose(f);
        logf("[player] local %zu bytes", bytes.size());
    } else {
        if (!http_ || !http_->download(url, bytes, "https://y.qq.com/", &cancel_)) {
            if (cancel_.load()) return;
            std::lock_guard<std::mutex> lock(mutex_);
            error_ = "下载失败（网络或版权限制）";
            state_ = PlayState::Error;
            return;
        }
        logf("[player] downloaded %zu bytes", bytes.size());

        // 完整字节到手才落盘，避免半截文件被当成缓存
        if (!song.mid.empty()) {
            std::string ext = Decoder::sniff(bytes) == "flac" ? "flac" : "mp3";
            std::string path = cacheAudioPath(song.mid, ext);
            if (!fileExists(path)) {
                FILE *f = fopen(path.c_str(), "wb");
                if (f) {
                    fwrite(bytes.data(), 1, bytes.size(), f);
                    fclose(f);
                    logf("[player] cached -> %s (%zu bytes)", path.c_str(), bytes.size());
                    std::lock_guard<std::mutex> lock(mutex_);
                    cached_path_ = path;
                    cached_ext_ = ext;
                    cache_event_ = true;
                }
            }
        }
    }

    if (cancel_.load()) return;
    if (bytes.empty()) {
        std::lock_guard<std::mutex> lock(mutex_);
        error_ = "音频为空";
        state_ = PlayState::Error;
        return;
    }

    std::string kind = Decoder::sniff(bytes);
    Decoder *dec = nullptr;
    if (kind == "flac") {
        dec = createFlacDecoder();
    } else if (kind == "mp3") {
        dec = createMp3Decoder();
    } else {
        // 兜底：QQ 音乐 m4a 我们不解码，直接报错并提示换音质
        std::lock_guard<std::mutex> lock(mutex_);
        error_ = kind == "m4a" ? "只拿到 m4a（AAC），请在设置里改用 MP3 音质"
                               : "无法识别的音频格式";
        state_ = PlayState::Error;
        return;
    }

    if (!dec->open(std::move(bytes))) {
        std::lock_guard<std::mutex> lock(mutex_);
        error_ = dec->error();
        state_ = PlayState::Error;
        delete dec;
        return;
    }

    src_rate_ = dec->sourceRate();
    if (dec->durationMs() > 0) dur_ms_ = dec->durationMs();

    Resampler resampler;
    resampler.configure(dec->sourceRate(), (int)AudioOut::kSampleRate, 2);

    // 一次解码 1024 帧 → 重采样到 48k（最多约 1115 帧）
    std::vector<int16_t> pcm(1024 * 2);
    std::vector<int16_t> out(4096 * 2);

    state_ = PlayState::Playing;

    while (!cancel_.load()) {
        if (paused_.load()) {
            svcSleepThread(10000000ULL);   // 10 ms
            continue;
        }

        int64_t want_seek = seek_request_.exchange(-1);
        if (want_seek >= 0) {
            if (dec->seekMs(want_seek)) {
                resampler.reset();
                pos_ms_ = want_seek;
                logf("[player] seek -> %lld ms", (long long)want_seek);
            }
        }

        size_t got = dec->read(pcm.data(), 1024);
        if (got == 0) break;

        size_t produced = resampler.process(pcm.data(), got, out.data(), 4096);

        // 分块推给音频输出，每块 1024 帧
        size_t offset = 0;
        while (offset < produced && !cancel_.load()) {
            size_t chunk = std::min<size_t>(1024, produced - offset);
            if (!audio_.waitForBuffer(60)) {
                continue;   // 缓冲满，等硬件吃掉
            }
            audio_.submit(out.data() + offset * 2, chunk);
            offset += chunk;

            // 位置按已提交的帧推进
            int64_t advanced = (int64_t)((double)chunk * 1000.0 / (double)AudioOut::kSampleRate);
            pos_ms_ = pos_ms_.load() + advanced;
        }
    }

    // 等缓冲区放完
    for (int i = 0; i < 100 && !cancel_.load(); ++i) {
        if (audio_.queuedBuffers() <= 0) break;
        audio_.waitForBuffer(50);
    }

    dec->close();
    delete dec;

    if (!cancel_.load()) {
        pos_ms_ = dur_ms_.load();
        state_ = PlayState::Finished;
        finished_ = true;
        logf("[player] finished");
    }
}

} // namespace qqm
