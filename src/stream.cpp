#include "stream.hpp"

#include <algorithm>
#include <cstring>
#include <unistd.h>

#include "http.hpp"
#include "util.hpp"

namespace qqm {

namespace {
constexpr size_t kChunk = 1024 * 1024;   // 1 MiB
constexpr size_t kChunkMax = 64;         // 最多 64 MiB（无损长曲也够）
} // namespace

StreamSource::~StreamSource() {
    cancel();
    if (thread_started_) {
        threadWaitForExit(&thread_);
        threadClose(&thread_);
        thread_started_ = false;
    }
    if (part_) {
        fclose(part_);
        part_ = nullptr;
    }
    if (!part_path_.empty() && !completed_.load()) unlink(part_path_.c_str());
}

bool StreamSource::start(HttpClient *http, const std::string &url, const std::string &referer,
                         const std::string &part_path, const std::atomic<bool> *external_cancel) {
    if (!http || url.empty()) return false;
    http_ = http;
    ext_cancel_ = external_cancel;
    url_ = url;
    referer_ = referer;
    part_path_ = part_path;

    if (!part_path_.empty()) {
        part_ = fopen(part_path_.c_str(), "wb");
        if (!part_) logf("[stream] 无法写临时缓存 %s", part_path_.c_str());
    }

    // cpuid -2：由内核调度；core 3 是系统保留核，绑上去会直接失败
    Result rc = threadCreate(&thread_, &StreamSource::threadEntry, this, nullptr, 256 * 1024,
                             0x2C, -2);
    if (R_SUCCEEDED(rc)) rc = threadStart(&thread_);
    if (R_FAILED(rc)) {
        logf("[stream] 线程创建失败 0x%08x", (unsigned)rc);
        if (part_) {
            fclose(part_);
            part_ = nullptr;
        }
        if (!part_path_.empty()) unlink(part_path_.c_str());
        return false;
    }
    thread_started_ = true;
    return true;
}

void StreamSource::cancel() { cancel_ = true; }

void StreamSource::threadEntry(void *arg) { static_cast<StreamSource *>(arg)->run(); }

void StreamSource::setError(const std::string &e) {
    std::lock_guard<std::mutex> lk(mu_);
    if (err_.empty()) err_ = e;
}

void StreamSource::run() {
    logf("[stream] 开始拉流 %s", url_.c_str());

    auto sink = [](const char *data, size_t bytes, void *ud) -> size_t {
        return static_cast<StreamSource *>(ud)->onData(data, bytes);
    };
    size_t total = 0;
    bool ok = http_->downloadStream(url_, sink, this, &cancel_, referer_, &total);
    if (total > 0) total_ = total;

    if (part_) {
        fclose(part_);
        part_ = nullptr;
    }
    if (!ok && !cancel_.load()) setError("网络中断");
    completed_ = ok && !cancel_.load();
    eof_ = true;
    done_ = true;
    logf("[stream] 结束 ok=%d 收到 %zu 字节%s%s", (int)ok, received_.load(),
         total_.load() ? " / " : "", total_.load() ? std::to_string(total_.load()).c_str() : "");
}

size_t StreamSource::onData(const char *data, size_t bytes) {
    if (cancelled()) return 0;   // 让 curl 中止

    {
        std::lock_guard<std::mutex> lk(mu_);
        size_t off = 0;
        while (off < bytes) {
            if (chunks_.empty() || chunks_.back().size() == kChunk) {
                if (chunks_.size() >= kChunkMax) {
                    // 超出上限：丢弃新数据（不再增长内存），但仍继续写盘
                    off = bytes;
                    break;
                }
                chunks_.emplace_back();
                chunks_.back().reserve(kChunk);
            }
            size_t room = kChunk - chunks_.back().size();
            size_t n = std::min(room, bytes - off);
            chunks_.back().insert(chunks_.back().end(), (const unsigned char *)data + off,
                                  (const unsigned char *)data + off + n);
            off += n;
            stored_ += n;
        }
        received_ = stored_;
        if (part_) {
            fwrite(data, 1, bytes, part_);
        }
    }
    return bytes;
}

size_t StreamSource::copyOut(size_t pos, void *out, size_t n) const {
    // 调用方持有 mu_
    auto *dst = static_cast<unsigned char *>(out);
    size_t done = 0;
    while (done < n) {
        size_t idx = (pos + done) / kChunk;
        size_t off = (pos + done) % kChunk;
        if (idx >= chunks_.size()) break;
        const auto &c = chunks_[idx];
        if (off >= c.size()) break;
        size_t avail = c.size() - off;
        size_t take = std::min(avail, n - done);
        memcpy(dst + done, c.data() + off, take);
        done += take;
    }
    return done;
}

bool StreamSource::waitForBytes(size_t need, int timeout_ms) {
    int waited = 0;
    for (;;) {
        if (received_.load() >= need) return true;
        if (failed() || (eof_.load() && done_.load())) return received_.load() >= need;
        if (waited >= timeout_ms) return false;
        svcSleepThread(5000000ULL);   // 5 ms
        waited += 5;
    }
}

size_t StreamSource::peek(unsigned char *out, size_t n) {
    std::lock_guard<std::mutex> lk(mu_);
    return copyOut(0, out, std::min(n, stored_));
}

size_t StreamSource::read(void *out, size_t bytes) {
    if (bytes == 0) return 0;
    constexpr int kReadTimeoutMs = 20000;

    for (;;) {
        {
            std::lock_guard<std::mutex> lk(mu_);
            size_t pos = read_pos_.load();
            if (stored_ > pos) {
                size_t avail = stored_ - pos;
                if (avail >= bytes || eof_.load()) {
                    size_t n = std::min(bytes, avail);
                    size_t got = copyOut(pos, out, n);
                    read_pos_ = pos + got;
                    return got;
                }
            } else if (eof_.load()) {
                return 0;   // 真到尾部
            }
            if (!err_.empty()) return 0;
        }
        if (cancelled()) return 0;

        // 数据没到位：等一会儿再来（生产者在别的线程里补数据）
        int waited = 0;
        while (waited < kReadTimeoutMs) {
            svcSleepThread(5000000ULL);
            waited += 5;
            if (cancelled()) return 0;
            std::lock_guard<std::mutex> lk(mu_);
            if (stored_ > read_pos_.load() || eof_.load() || !err_.empty()) break;
        }
        if (waited >= kReadTimeoutMs) {
            setError("缓冲超时");
            logf("[stream] 读超时 pos=%zu received=%zu", (size_t)read_pos_.load(),
                 received_.load());
            return 0;
        }
    }
}

bool StreamSource::seek(int64_t absolute) {
    if (absolute < 0) return false;
    size_t target = (size_t)absolute;
    constexpr int kSeekTimeoutMs = 20000;

    int waited = 0;
    for (;;) {
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (stored_ >= target) {
                read_pos_ = target;
                return true;
            }
            if (eof_.load()) return false;   // 超出总长
            if (!err_.empty()) return false;
        }
        if (cancelled()) return false;
        if (waited >= kSeekTimeoutMs) {
            logf("[stream] 跳转等数据超时，目标 %zu，已有 %zu", target, received_.load());
            return false;
        }
        svcSleepThread(5000000ULL);
        waited += 5;
    }
}

size_t StreamSource::buffered() const {
    std::lock_guard<std::mutex> lk(mu_);
    size_t pos = read_pos_.load();
    return stored_ > pos ? stored_ - pos : 0;
}

bool StreamSource::failed() const {
    std::lock_guard<std::mutex> lk(mu_);
    return !err_.empty();
}

std::string StreamSource::error() const {
    std::lock_guard<std::mutex> lk(mu_);
    return err_;
}

} // namespace qqm
