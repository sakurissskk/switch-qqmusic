#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

#include <switch.h>

namespace qqm {

class HttpClient;

// 边下边播数据源。
//
// 生产者线程：curl 边收边追加到分块缓冲（1 MiB 一块，避免大 vector 反复重分配），
// 同时把字节写进 .part 缓存文件；收完由播放器改名成正式缓存。
// 消费者（解码器回调）：read/seek 在数据没到时短睡等待，因此 dr_mp3 / dr_flac
// 可以像读本地文件一样流式解码。
//
// 全曲字节一直保留在内存里，所以回退 seek 不需要重新请求网络。
class StreamSource {
public:
    StreamSource() = default;
    ~StreamSource();

    StreamSource(const StreamSource &) = delete;
    StreamSource &operator=(const StreamSource &) = delete;

    // part_path 非空则边下边写；返回 false 表示线程没起来
    // external_cancel：播放器自己的取消标志，置位后立即停止等待（切歌时不卡 UI）
    bool start(HttpClient *http, const std::string &url, const std::string &referer,
               const std::string &part_path, const std::atomic<bool> *external_cancel = nullptr);
    void cancel();

    // 等“从起点算”至少 need 字节可用，超时返回 false（数据仍会继续下）
    bool waitForBytes(size_t need, int timeout_ms);
    // 从起点复制 n 字节，不动读指针；返回实际复制字节数
    size_t peek(unsigned char *out, size_t n);

    // 解码器回调用：阻塞式读，数据不够就等
    size_t read(void *out, size_t bytes);
    bool seek(int64_t absolute);
    int64_t tell() const { return (int64_t)read_pos_.load(); }

    size_t received() const { return received_.load(); }
    size_t totalSize() const { return total_.load(); }
    size_t buffered() const;
    bool completed() const { return completed_.load(); }   // 全部收完且无错
    bool failed() const;
    bool done() const { return done_.load(); }
    std::string error() const;

private:
    static void threadEntry(void *arg);
    void run();
    size_t onData(const char *data, size_t bytes);
    void setError(const std::string &e);

    // 在持有 mu_ 时调用：把 [pos, pos+n) 复制出来，调用方保证范围合法
    size_t copyOut(size_t pos, void *out, size_t n) const;

    bool cancelled() const {
        return cancel_.load() || (ext_cancel_ && ext_cancel_->load());
    }

    HttpClient *http_ = nullptr;
    const std::atomic<bool> *ext_cancel_ = nullptr;
    std::string url_;
    std::string referer_;
    std::string part_path_;

    Thread thread_ {};
    bool thread_started_ = false;

    std::atomic<bool> cancel_{false};
    std::atomic<bool> done_{false};
    std::atomic<bool> completed_{false};
    std::atomic<bool> eof_{false};
    std::atomic<size_t> received_{0};
    std::atomic<size_t> total_{0};
    std::atomic<size_t> read_pos_{0};

    mutable std::mutex mu_;
    std::vector<std::vector<unsigned char>> chunks_;
    size_t stored_ = 0;          // 已存入 chunks_ 的字节数（== received_）
    std::string err_;
    FILE *part_ = nullptr;
};

} // namespace qqm
