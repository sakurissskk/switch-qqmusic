#include "player.hpp"

#include "cache.hpp"
#include "stream.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <unistd.h>

#include <sys/stat.h>

#include "util.hpp"

namespace qqm {

namespace {

bool fileExists(const std::string &p) {
    struct stat st {};
    return stat(p.c_str(), &st) == 0 && st.st_size > 0;
}

bool readWholeFile(const std::string &path, std::vector<unsigned char> &out) {
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size > 0) {
        out.resize((size_t)size);
        size_t got = fread(out.data(), 1, out.size(), f);
        out.resize(got);
    }
    fclose(f);
    return !out.empty();
}

} // namespace

Player::Player() = default;

Player::~Player() {
    stopThread();
    audio_.shutdown();
}

bool Player::init(HttpClient *http) {
    http_ = http;
    // 把登录态同步给音频专用句柄（直链一般不带鉴权，但保底）
    if (http) {
        for (const auto &kv : http->cookies()) audio_http_.setCookie(kv.first, kv.second);
    }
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
    // 已缓存就直接播本地文件，连请求都省了
    std::string cached, cext;
    if (!song.mid.empty() && cacheFindAudio(song.mid, cached, cext)) {
        logf("[player] 命中缓存 %s", cached.c_str());
        playFile(cached, song);
        return;
    }
    startThread(url, false, song);
}

void Player::fail(const std::string &msg) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (error_.empty()) error_ = msg;
    state_ = PlayState::Error;
    logf("[player] 失败：%s", msg.c_str());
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

    if (is_file) {
        std::vector<unsigned char> bytes;
        if (!readWholeFile(url, bytes)) {
            fail("缓存文件打不开");
            return;
        }
        logf("[player] 本地 %zu 字节", bytes.size());
        runBytes(std::move(bytes), song);
        return;
    }

    // ---- 1) 优先边下边播 ----
    std::string part;
    if (!song.mid.empty()) part = std::string(kCacheAudioDir) + "/" + song.mid + ".part";

    bool fell_back = false;
    {
        StreamSource src;
        if (src.start(&audio_http_, url, "https://y.qq.com/", part, &cancel_)) {
            bool ready = src.waitForBytes(16 * 1024, 10000);
            if (ready) {
                unsigned char headbuf[512];
                size_t hn = src.peek(headbuf, sizeof(headbuf));
                std::string kind = Decoder::sniff(std::vector<unsigned char>(headbuf, headbuf + hn));
                logf("[player] 流式探测 %s（已收 %zu / %zu 字节）", kind.c_str(), src.received(),
                     src.totalSize());

                if (kind == "flac") {
                    src.waitForBytes(384 * 1024, 6000);   // 先攒到 STREAMINFO 之后若干帧
                } else if (kind == "mp3") {
                    src.waitForBytes(160 * 1024, 6000);
                } else if (kind == "m4a") {
                    src.cancel();
                    if (!part.empty()) unlink(part.c_str());
                    fail("只拿到 m4a（AAC），请在设置里改用 MP3 音质");
                    return;
                }

                if (kind == "flac" || kind == "mp3") {
                    Decoder *dec = createStreamDecoder(kind, &src);
                    if (dec && dec->openStream(&src)) {
                        current_cached_ = false;
                        logf("[player] 流式起播 %s", kind.c_str());
                        decodeAndPlay(dec, song, true, &src);
                        dec->close();
                        delete dec;

                        // 下载完成 → 落盘成正式缓存
                        if (src.completed() && !part.empty() && !song.mid.empty()) {
                            unsigned char hb[512];
                            size_t h2 = src.peek(hb, sizeof(hb));
                            std::string k2 =
                                Decoder::sniff(std::vector<unsigned char>(hb, hb + h2));
                            std::string ext = k2 == "flac" ? "flac" : "mp3";
                            std::string path = cacheAudioPath(song.mid, ext);
                            if (!fileExists(path) && rename(part.c_str(), path.c_str()) == 0) {
                                logf("[player] 边下边播已存档 %s (%zu 字节)", path.c_str(),
                                     src.received());
                                std::lock_guard<std::mutex> lock(mutex_);
                                cached_path_ = path;
                                cached_ext_ = ext;
                                cache_event_ = true;
                            } else if (!fileExists(path)) {
                                unlink(part.c_str());
                            }
                        } else if (!part.empty() && !src.completed()) {
                            unlink(part.c_str());
                        }
                        return;
                    }
                    if (dec) {
                        logf("[player] 流式解码失败：%s，回退整曲下载", dec->error().c_str());
                        delete dec;
                    }
                }
            } else {
                logf("[player] 流式缓冲超时（%zu 字节），回退整曲下载", src.received());
            }
            src.cancel();
            if (!part.empty()) unlink(part.c_str());
            fell_back = true;
        }
    }
    if (cancel_.load()) return;

    // ---- 2) 回退：整曲下载后解码（老路径，保证不比以前差）----
    if (fell_back) logf("[player] 使用整曲下载模式");
    std::vector<unsigned char> bytes;
    if (!audio_http_.download(url, bytes, "https://y.qq.com/", &cancel_)) {
        if (cancel_.load()) return;
        fail("下载失败（网络或版权限制）");
        return;
    }
    logf("[player] 下载完成 %zu 字节", bytes.size());

    if (!song.mid.empty() && !bytes.empty()) {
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

    if (cancel_.load()) return;
    runBytes(std::move(bytes), song);
}

void Player::runBytes(std::vector<unsigned char> bytes, const Song &song) {
    if (bytes.empty()) {
        fail("音频为空");
        return;
    }
    std::string kind = Decoder::sniff(bytes);
    Decoder *dec = nullptr;
    if (kind == "flac") {
        dec = createFlacDecoder();
    } else if (kind == "mp3") {
        dec = createMp3Decoder();
    } else {
        fail(kind == "m4a" ? "只拿到 m4a（AAC），请在设置里改用 MP3 音质" : "无法识别的音频格式");
        return;
    }
    if (!dec->open(std::move(bytes))) {
        std::string e = dec->error();
        delete dec;
        fail(e);
        return;
    }
    decodeAndPlay(dec, song, false, nullptr);
    dec->close();
    delete dec;
}

void Player::decodeAndPlay(Decoder *dec, const Song &song, bool is_stream, StreamSource *src) {
    src_rate_ = dec->sourceRate();
    if (dec->durationMs() > 0) {
        dur_ms_ = dec->durationMs();
    } else if (song.duration_ms > 0) {
        dur_ms_ = song.duration_ms;
    }

    Resampler resampler;
    resampler.configure(dec->sourceRate(), (int)AudioOut::kSampleRate, 2);

    std::vector<int16_t> pcm(1024 * 2);
    std::vector<int16_t> out(4096 * 2);

    bool started = false;
    while (!cancel_.load()) {
        if (paused_.load()) {
            svcSleepThread(10000000ULL);
            continue;
        }
        if (!started && state_.load() == PlayState::Loading) {
            // 还在等第一批数据，UI 显示“加载中”
        }

        int64_t want_seek = seek_request_.exchange(-1);
        if (want_seek >= 0) {
            if (dec->seekMs(want_seek)) {
                resampler.reset();
                pos_ms_ = want_seek;
                logf("[player] seek -> %lld ms", (long long)want_seek);
            } else {
                logf("[player] seek 失败 %lld ms（流还没到那段？）", (long long)want_seek);
            }
        }

        size_t got = dec->read(pcm.data(), 1024);
        if (got == 0) {
            if (is_stream && src && !src->completed() && !cancel_.load()) {
                std::string e = src->error();
                fail(e.empty() ? "缓冲中断，网络可能断了" : ("缓冲中断：" + e));
            }
            break;
        }

        size_t produced = resampler.process(pcm.data(), got, out.data(), 4096);

        size_t offset = 0;
        while (offset < produced && !cancel_.load()) {
            size_t chunk = std::min<size_t>(1024, produced - offset);
            if (!audio_.waitForBuffer(60)) continue;
            audio_.submit(out.data() + offset * 2, chunk);
            offset += chunk;

            int64_t advanced = (int64_t)((double)chunk * 1000.0 / (double)AudioOut::kSampleRate);
            pos_ms_ = pos_ms_.load() + advanced;

            if (!started) {
                started = true;
                state_ = PlayState::Playing;
                logf("[player] 首帧出声");
            }
        }
    }

    for (int i = 0; i < 100 && !cancel_.load(); ++i) {
        if (audio_.queuedBuffers() <= 0) break;
        audio_.waitForBuffer(50);
    }

    if (!cancel_.load() && state_.load() != PlayState::Error) {
        pos_ms_ = dur_ms_.load();
        state_ = PlayState::Finished;
        finished_ = true;
        logf("[player] finished");
    }
}

} // namespace qqm
