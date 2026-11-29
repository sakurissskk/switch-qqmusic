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
    HttpResult postJson(const std::string &url, const std::string &json,
                        const std::string &referer = "");
    HttpResult postForm(const std::string &url, const std::string &form,
                        const std::string &referer = "");

    // 大文件下载（音频整曲），可取消
    bool download(const std::string &url, std::vector<unsigned char> &out,
                  const std::string &referer = "", const std::atomic<bool> *cancel = nullptr);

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
    std::map<std::string, std::string> cookies_;
    bool has_ca_ = false;

public:
    static size_t writeToString(char *ptr, size_t size, size_t nmemb, void *ud);
    static size_t writeToVector(char *ptr, size_t size, size_t nmemb, void *ud);
    static size_t headerCallback(char *buf, size_t size, size_t nitems, void *ud);
    static int progressCallback(void *ud, long long dltotal, long long dlnow, long long ultotal,
                                long long ulnow);

private:
};

} // namespace qqm
