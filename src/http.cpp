#include "http.hpp"

#include <cctype>
#include <cstdio>
#include <cstring>

#include <curl/curl.h>
#include <sys/stat.h>

#include "util.hpp"

namespace qqm {

namespace {

const char *kUserAgent =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
    "Chrome/120.0.0.0 Safari/537.36";

const char *kCaPath = "romfs:/cacert.pem";

std::string lowerCopy(const std::string &s) {
    std::string r = s;
    for (char &c : r) c = (char)tolower((unsigned char)c);
    return r;
}

} // namespace

HttpClient::HttpClient() {
    curl_ = curl_easy_init();
    struct stat st {};
    has_ca_ = stat(kCaPath, &st) == 0;
    if (!has_ca_) logf("[http] %s 缺失，降级为不校验 TLS", kCaPath);
}

HttpClient::~HttpClient() {
    if (curl_) curl_easy_cleanup(curl_);
}

void HttpClient::prepare(const std::string &url, const std::string &referer) {
    curl_easy_reset(curl_);
    curl_easy_setopt(curl_, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl_, CURLOPT_USERAGENT, kUserAgent);
    curl_easy_setopt(curl_, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl_, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl_, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl_, CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(curl_, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl_, CURLOPT_ACCEPT_ENCODING, "");   // 让 curl 自己解 gzip/deflate
    if (!referer.empty()) curl_easy_setopt(curl_, CURLOPT_REFERER, referer.c_str());

    if (has_ca_) {
        curl_easy_setopt(curl_, CURLOPT_CAINFO, kCaPath);
        curl_easy_setopt(curl_, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(curl_, CURLOPT_SSL_VERIFYHOST, 2L);
    } else {
        curl_easy_setopt(curl_, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl_, CURLOPT_SSL_VERIFYHOST, 0L);
    }
}

size_t HttpClient::writeToString(char *ptr, size_t size, size_t nmemb, void *ud) {
    size_t total = size * nmemb;
    static_cast<std::string *>(ud)->append(ptr, total);
    return total;
}

size_t HttpClient::writeToVector(char *ptr, size_t size, size_t nmemb, void *ud) {
    size_t total = size * nmemb;
    auto *out = static_cast<std::vector<unsigned char> *>(ud);
    out->insert(out->end(), (unsigned char *)ptr, (unsigned char *)ptr + total);
    return total;
}

size_t HttpClient::headerCallback(char *buf, size_t size, size_t nitems, void *ud) {
    size_t total = size * nitems;
    static_cast<HttpClient *>(ud)->onHeaderLine(std::string(buf, total));
    return total;
}

int HttpClient::progressCallback(void *ud, long long, long long dlnow, long long, long long) {
    const auto *flag = static_cast<const std::atomic<bool> *>(ud);
    if (flag && flag->load()) return 1;   // 非 0 = 中止
    (void)dlnow;
    return 0;
}

void HttpClient::onHeaderLine(const std::string &line) {
    std::string l = lowerCopy(line);
    if (l.rfind("content-length:", 0) == 0) {
        long n = atol(line.c_str() + 15);
        if (n > 0) content_length_ = n;
        return;
    }
    if (l.rfind("location:", 0) == 0) {
        last_location_ = trim(line.substr(9));
        return;
    }
    if (l.rfind("set-cookie:", 0) != 0) return;

    std::string value = line.substr(11);
    while (!value.empty() && (value[0] == ' ' || value[0] == '\t')) value.erase(value.begin());
    size_t semi = value.find(';');
    if (semi != std::string::npos) value = value.substr(0, semi);
    size_t eq = value.find('=');
    if (eq == std::string::npos || eq == 0) return;

    std::string name = trim(value.substr(0, eq));
    std::string val = trim(value.substr(eq + 1));
    if (name.empty()) return;

    std::string ln = lowerCopy(name);
    if (ln == "path" || ln == "domain" || ln == "expires" || ln == "max-age" || ln == "samesite" ||
        ln == "secure" || ln == "httponly") {
        return;
    }
    cookies_[name] = val;
}

std::string HttpClient::cookie(const std::string &name) const {
    auto it = cookies_.find(name);
    return it == cookies_.end() ? std::string() : it->second;
}

void HttpClient::setCookie(const std::string &name, const std::string &value) {
    if (value.empty()) {
        cookies_.erase(name);
    } else {
        cookies_[name] = value;
    }
}

void HttpClient::dropCookie(const std::string &name) {
    cookies_.erase(name);
}

std::string HttpClient::cookieHeader() const {
    std::string out;
    for (const auto &kv : cookies_) {
        if (kv.second.empty()) continue;
        if (!out.empty()) out += "; ";
        out += kv.first;
        out += "=";
        out += kv.second;
    }
    return out;
}

static HttpResult perform(CURL *curl, const std::string &url,
                          const std::map<std::string, std::string> &cookies, bool post,
                          const std::string &payload, const std::string &content_type,
                          const std::string &referer, HttpClient *self, bool follow = true);

HttpResult HttpClient::get(const std::string &url, const std::string &referer) {
    return perform(curl_, url, cookies_, false, "", "", referer, this, true);
}

HttpResult HttpClient::getNoRedirect(const std::string &url, const std::string &referer) {
    return perform(curl_, url, cookies_, false, "", "", referer, this, false);
}

HttpResult HttpClient::postFormNoRedirect(const std::string &url, const std::string &form,
                                          const std::string &referer) {
    return perform(curl_, url, cookies_, true, form, "application/x-www-form-urlencoded", referer,
                   this, false);
}

HttpResult HttpClient::postJson(const std::string &url, const std::string &json,
                                const std::string &referer) {
    return perform(curl_, url, cookies_, true, json, "application/json", referer, this, true);
}

HttpResult HttpClient::postForm(const std::string &url, const std::string &form,
                                const std::string &referer) {
    return perform(curl_, url, cookies_, true, form, "application/x-www-form-urlencoded", referer,
                   this, true);
}

namespace {
std::string cookieHeaderOf(const std::map<std::string, std::string> &cookies) {
    std::string out;
    for (const auto &kv : cookies) {
        if (kv.second.empty()) continue;
        if (!out.empty()) out += "; ";
        out += kv.first;
        out += "=";
        out += kv.second;
    }
    return out;
}
} // namespace

static HttpResult perform(CURL *curl, const std::string &url,
                          const std::map<std::string, std::string> &cookies, bool post,
                          const std::string &payload, const std::string &content_type,
                          const std::string &referer, HttpClient *self, bool follow) {
    HttpResult result;
    if (self) self->last_location_.clear();

    curl_easy_reset(curl);
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_USERAGENT, kUserAgent);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, follow ? 1L : 0L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    if (!referer.empty()) curl_easy_setopt(curl, CURLOPT_REFERER, referer.c_str());

    struct stat st {};
    bool has_ca = stat(kCaPath, &st) == 0;
    if (has_ca) {
        curl_easy_setopt(curl, CURLOPT_CAINFO, kCaPath);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
    } else {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    }

    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, &HttpClient::writeToString);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &result.body);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, &HttpClient::headerCallback);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, self);

    curl_slist *hdrs = nullptr;
    std::string ck = cookieHeaderOf(cookies);
    if (!ck.empty()) hdrs = curl_slist_append(hdrs, ("Cookie: " + ck).c_str());
    if (post) {
        hdrs = curl_slist_append(hdrs, "Expect:");
        if (!content_type.empty()) {
            hdrs = curl_slist_append(hdrs, ("Content-Type: " + content_type).c_str());
        }
    }
    if (hdrs) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);

    if (post) {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload.c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)payload.size());
    }

    CURLcode code = curl_easy_perform(curl);
    if (hdrs) curl_slist_free_all(hdrs);

    if (code != CURLE_OK) {
        result.error = curl_easy_strerror(code);
        result.status = 0;
        return result;
    }
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    result.status = status;
    if (self) result.location = self->last_location_;
    return result;
}

bool HttpClient::download(const std::string &url, std::vector<unsigned char> &out,
                          const std::string &referer, const std::atomic<bool> *cancel) {
    if (!curl_) return false;
    out.clear();

    curl_easy_reset(curl_);
    curl_easy_setopt(curl_, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl_, CURLOPT_USERAGENT, kUserAgent);
    curl_easy_setopt(curl_, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl_, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl_, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl_, CURLOPT_TIMEOUT, 180L);
    curl_easy_setopt(curl_, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl_, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl_, CURLOPT_TCP_KEEPALIVE, 1L);
    if (!referer.empty()) curl_easy_setopt(curl_, CURLOPT_REFERER, referer.c_str());

    struct stat st {};
    bool has_ca = stat(kCaPath, &st) == 0;
    if (has_ca) {
        curl_easy_setopt(curl_, CURLOPT_CAINFO, kCaPath);
        curl_easy_setopt(curl_, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(curl_, CURLOPT_SSL_VERIFYHOST, 2L);
    } else {
        curl_easy_setopt(curl_, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl_, CURLOPT_SSL_VERIFYHOST, 0L);
    }

    curl_easy_setopt(curl_, CURLOPT_WRITEFUNCTION, &HttpClient::writeToVector);
    curl_easy_setopt(curl_, CURLOPT_WRITEDATA, &out);
    curl_easy_setopt(curl_, CURLOPT_HEADERFUNCTION, &HttpClient::headerCallback);
    curl_easy_setopt(curl_, CURLOPT_HEADERDATA, this);

    if (cancel) {
        curl_easy_setopt(curl_, CURLOPT_XFERINFOFUNCTION, &HttpClient::progressCallback);
        curl_easy_setopt(curl_, CURLOPT_XFERINFODATA, (void *)cancel);
        curl_easy_setopt(curl_, CURLOPT_NOPROGRESS, 0L);
    }

    curl_slist *hdrs = nullptr;
    std::string ck = cookieHeader();
    if (!ck.empty()) hdrs = curl_slist_append(hdrs, ("Cookie: " + ck).c_str());
    if (hdrs) curl_easy_setopt(curl_, CURLOPT_HTTPHEADER, hdrs);

    CURLcode code = curl_easy_perform(curl_);
    if (hdrs) curl_slist_free_all(hdrs);

    if (code != CURLE_OK) {
        logf("[http] download failed: %s", curl_easy_strerror(code));
        return false;
    }
    long status = 0;
    curl_easy_getinfo(curl_, CURLINFO_RESPONSE_CODE, &status);
    if (status < 200 || status >= 300) {
        logf("[http] download status %ld", status);
        return false;
    }
    return !out.empty();
}

namespace {
struct StreamSink {
    HttpClient::StreamWriteFn fn;
    void *ud;
};

size_t streamWriteTrampoline(char *ptr, size_t size, size_t nmemb, void *ud) {
    auto *sink = static_cast<StreamSink *>(ud);
    size_t total = size * nmemb;
    if (!sink || !sink->fn) return 0;
    return sink->fn(ptr, total, sink->ud);
}
} // namespace

bool HttpClient::downloadStream(const std::string &url, StreamWriteFn fn, void *ud,
                                const std::atomic<bool> *cancel,
                                const std::string &referer, size_t *total_bytes) {
    if (!curl_ || !fn) return false;

    curl_easy_reset(curl_);
    content_length_ = 0;
    curl_easy_setopt(curl_, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl_, CURLOPT_USERAGENT, kUserAgent);
    curl_easy_setopt(curl_, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl_, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl_, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl_, CURLOPT_TIMEOUT, 300L);
    curl_easy_setopt(curl_, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl_, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl_, CURLOPT_TCP_KEEPALIVE, 1L);
    if (!referer.empty()) curl_easy_setopt(curl_, CURLOPT_REFERER, referer.c_str());

    struct stat st {};
    bool has_ca = stat(kCaPath, &st) == 0;
    if (has_ca) {
        curl_easy_setopt(curl_, CURLOPT_CAINFO, kCaPath);
        curl_easy_setopt(curl_, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(curl_, CURLOPT_SSL_VERIFYHOST, 2L);
    } else {
        curl_easy_setopt(curl_, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl_, CURLOPT_SSL_VERIFYHOST, 0L);
    }

    StreamSink sink{fn, ud};
    curl_easy_setopt(curl_, CURLOPT_WRITEFUNCTION, &streamWriteTrampoline);
    curl_easy_setopt(curl_, CURLOPT_WRITEDATA, &sink);
    curl_easy_setopt(curl_, CURLOPT_HEADERFUNCTION, &HttpClient::headerCallback);
    curl_easy_setopt(curl_, CURLOPT_HEADERDATA, this);

    if (cancel) {
        curl_easy_setopt(curl_, CURLOPT_XFERINFOFUNCTION, &HttpClient::progressCallback);
        curl_easy_setopt(curl_, CURLOPT_XFERINFODATA, (void *)cancel);
        curl_easy_setopt(curl_, CURLOPT_NOPROGRESS, 0L);
    }

    curl_slist *hdrs = nullptr;
    std::string ck = cookieHeader();
    if (!ck.empty()) hdrs = curl_slist_append(hdrs, ("Cookie: " + ck).c_str());
    if (hdrs) curl_easy_setopt(curl_, CURLOPT_HTTPHEADER, hdrs);

    CURLcode code = curl_easy_perform(curl_);
    if (hdrs) curl_slist_free_all(hdrs);

    if (total_bytes && content_length_ > 0) *total_bytes = (size_t)content_length_;

    if (code != CURLE_OK) {
        logf("[http] stream aborted: %s", curl_easy_strerror(code));
        return false;
    }
    long status = 0;
    curl_easy_getinfo(curl_, CURLINFO_RESPONSE_CODE, &status);
    if (status < 200 || status >= 300) {
        logf("[http] stream status %ld", status);
        return false;
    }
    return true;
}

void HttpClient::loadCookies(const std::string &path) {
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return;
    std::string all;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) all.append(buf, n);
    fclose(f);

    // 支持两种格式：
    //   1) key=value; key2=value2      （单行或换行分隔）
    //   2) 每行 key<TAB>value  /  key=value
    for (auto &raw : split(all, '\n')) {
        std::string line = trim(raw);
        if (line.empty() || line[0] == '#') continue;
        // 一行里可能有多个 ; 分隔的分号对
        for (auto &part : split(line, ';')) {
            std::string p = trim(part);
            if (p.empty()) continue;
            size_t tab = p.find('\t');
            size_t eq = p.find('=');
            if (tab != std::string::npos && (eq == std::string::npos || tab < eq)) {
                cookies_[trim(p.substr(0, tab))] = trim(p.substr(tab + 1));
            } else if (eq != std::string::npos && eq > 0) {
                cookies_[trim(p.substr(0, eq))] = trim(p.substr(eq + 1));
            }
        }
    }
    logf("[http] loaded %zu cookies from %s", cookies_.size(), path.c_str());
}

bool HttpClient::saveCookies(const std::string &path) const {
    FILE *f = fopen(path.c_str(), "wb");
    if (!f) return false;
    for (const auto &kv : cookies_) {
        if (kv.second.empty()) continue;
        fprintf(f, "%s=%s;\n", kv.first.c_str(), kv.second.c_str());
    }
    fclose(f);
    return true;
}

} // namespace qqm
