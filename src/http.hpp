#pragma once

#include <atomic>
#include <map>
#include <string>
#include <vector>

typedef void CURL;

namespace qqm {

struct HttpResult {
    long status = 0;
    std::string body;
    std::string error;
    std::string location;   // 3xx 的 Location（不跟随跳转时用）

    bool ok() const { return status >= 200 && status < 300; }
    bool success() const { return ok() && !body.empty(); }
};

class HttpClient {
public:
    HttpClient();
    ~HttpClient();

    HttpClient(const HttpClient &) = delete;
    HttpClient &operator=(const HttpClient &) = delete;

    HttpResult get(const std::string &url, const std::string &referer = "");
    // 不跟随跳转（QQ 登录要自己读 Location 里的 code）
    HttpResult getNoRedirect(const std::string &url, const std::string &referer = "");
    HttpResult postFormNoRedirect(const std::string &url, const std::string &form,
                                  const std::string &referer = "");
    HttpResult postJson(const std::string &url, const std::string &json,
                        const std::string &referer = "");
    HttpResult postForm(const std::string &url, const std::string &form,
                        const std::string &referer = "");

    // 大文件下载（音频整曲），可取消
    bool download(const std::string &url, std::vector<unsigned char> &out,
                  const std::string &referer = "", const std::atomic<bool> *cancel = nullptr);

    // 边下边播：每收到一块就交给 fn（返回实际消费字节数，返回 0 表示中止）
    typedef size_t (*StreamWriteFn)(const char *data, size_t bytes, void *ud);
    bool downloadStream(const std::string &url, StreamWriteFn fn, void *ud,
                        const std::atomic<bool> *cancel = nullptr, const std::string &referer = "",
                        size_t *total_bytes = nullptr);

    // Cookie 罐
    std::string cookie(const std::string &name) const;
    void setCookie(const std::string &name, const std::string &value);
    void dropCookie(const std::string &name);
    std::string cookieHeader() const;
    const std::map<std::string, std::string> &cookies() const { return cookies_; }

    void loadCookies(const std::string &path);
    bool saveCookies(const std::string &path) const;

private:
    void prepare(const std::string &url, const std::string &referer);
    void onHeaderLine(const std::string &line);

    CURL *curl_ = nullptr;
    long content_length_ = 0;   // 最近一次响应头里的 Content-Length
    std::map<std::string, std::string> cookies_;
    bool has_ca_ = false;

public:
    std::string last_location_; // 最近一次响应头里的 Location
    static size_t writeToString(char *ptr, size_t size, size_t nmemb, void *ud);
    static size_t writeToVector(char *ptr, size_t size, size_t nmemb, void *ud);
    static size_t headerCallback(char *buf, size_t size, size_t nitems, void *ud);
    static int progressCallback(void *ud, long long dltotal, long long dlnow, long long ultotal,
                                long long ulnow);

private:
};

} // namespace qqm
