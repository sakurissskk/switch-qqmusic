#include "util.hpp"

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace qqm {

namespace {
std::mutex g_log_mutex;
FILE *g_log_file = nullptr;
} // namespace

double nowSeconds() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

void logInit() {
    std::lock_guard<std::mutex> lock(g_log_mutex);
    if (g_log_file) return;
    // 目录由调用方提前建好
    g_log_file = fopen("sdmc:/switch/qqmusic/logs/app.log", "a");
    if (g_log_file) {
        fprintf(g_log_file, "\n===== boot %.3f =====\n", nowSeconds());
        fflush(g_log_file);
    }
}

void logf(const char *fmt, ...) {
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    std::lock_guard<std::mutex> lock(g_log_mutex);
    if (g_log_file) {
        fprintf(g_log_file, "%s\n", buf);
        fflush(g_log_file);
    }
    // 走 nxlink 时也能在 PC 终端看到
    printf("%s\n", buf);
}

std::string urlEncode(const std::string &s) {
    static const char *hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 3);
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back((char)c);
        } else {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 0xF]);
        }
    }
    return out;
}

std::string jsonEscape(const std::string &s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char b[8];
                    snprintf(b, sizeof(b), "\\u%04X", c);
                    out += b;
                } else {
                    out.push_back((char)c);
                }
        }
    }
    return out;
}

std::string toLower(std::string s) {
    for (char &c : s) {
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    }
    return s;
}

std::string trim(const std::string &s) {
    size_t a = 0;
    size_t b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

bool startsWith(const std::string &s, const std::string &prefix) {
    return s.size() >= prefix.size() && memcmp(s.data(), prefix.data(), prefix.size()) == 0;
}

bool endsWith(const std::string &s, const std::string &suffix) {
    return s.size() >= suffix.size() &&
           memcmp(s.data() + s.size() - suffix.size(), suffix.data(), suffix.size()) == 0;
}

std::vector<std::string> split(const std::string &s, char sep) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == sep) {
            out.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    out.push_back(cur);
    return out;
}

size_t utf8Length(const std::string &s) {
    size_t n = 0;
    for (unsigned char c : s) {
        if ((c & 0xC0) != 0x80) ++n;
    }
    return n;
}

std::string utf8Truncate(const std::string &s, size_t maxChars) {
    size_t n = 0;
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = (unsigned char)s[i];
        size_t len = (c < 0x80) ? 1 : ((c >> 5) == 0x6) ? 2 : ((c >> 4) == 0xE) ? 3 : ((c >> 3) == 0x1E) ? 4 : 1;
        if (n + 1 > maxChars) break;
        i += len;
        ++n;
    }
    return s.substr(0, i);
}

std::string formatMs(int64_t ms) {
    if (ms < 0) ms = 0;
    int64_t sec = ms / 1000;
    int64_t m = sec / 60;
    int64_t s = sec % 60;
    char buf[32];
    if (m >= 60) {
        int64_t h = m / 60;
        m %= 60;
        snprintf(buf, sizeof(buf), "%lld:%02lld:%02lld", (long long)h, (long long)m, (long long)s);
    } else {
        snprintf(buf, sizeof(buf), "%lld:%02lld", (long long)m, (long long)s);
    }
    return buf;
}

std::string jstr(const std::string &s) {
    return "\"" + jsonEscape(s) + "\"";
}

std::string jint(int64_t v) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%lld", (long long)v);
    return buf;
}

std::string jarr(const std::vector<std::string> &items) {
    std::string out = "[";
    for (size_t i = 0; i < items.size(); ++i) {
        if (i) out += ",";
        out += items[i];
    }
    out += "]";
    return out;
}

// ---------------------------------------------------------------------------
// JsonView：手写扫描器。不验证整体结构合法性，只负责"按 key 抠值"。
// ---------------------------------------------------------------------------

namespace {

// 从 pos（应指向 '{' 或 '['）跳到配对结束位置的下一个字符
size_t skipValue(const std::string &t, size_t pos);

size_t skipString(const std::string &t, size_t pos) {
    // t[pos] == '"'
    ++pos;
    while (pos < t.size()) {
        char c = t[pos];
        if (c == '\\') {
            pos += 2;
            continue;
        }
        if (c == '"') return pos + 1;
        ++pos;
    }
    return t.size();
}

size_t skipWs(const std::string &t, size_t pos) {
    while (pos < t.size()) {
        char c = t[pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            ++pos;
        } else {
            break;
        }
    }
    return pos;
}

size_t skipValue(const std::string &t, size_t pos) {
    pos = skipWs(t, pos);
    if (pos >= t.size()) return pos;
    char c = t[pos];
    if (c == '"') return skipString(t, pos);
    if (c == '{' || c == '[') {
        char open = c;
        char close = (c == '{') ? '}' : ']';
        int depth = 0;
        while (pos < t.size()) {
            char ch = t[pos];
            if (ch == '"') {
                pos = skipString(t, pos);
                continue;
            }
            if (ch == open) {
                ++depth;
            } else if (ch == close) {
                --depth;
                if (depth == 0) return pos + 1;
            }
            ++pos;
        }
        return t.size();
    }
    // 数字 / true / false / null
    while (pos < t.size()) {
        char ch = t[pos];
        if (ch == ',' || ch == '}' || ch == ']' || ch == ' ' || ch == '\n' || ch == '\r' || ch == '\t') break;
        ++pos;
    }
    return pos;
}

std::string unescapeJson(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c != '\\') {
            out.push_back(c);
            continue;
        }
        ++i;
        if (i >= s.size()) break;
        char e = s[i];
        switch (e) {
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'u': {
                if (i + 4 >= s.size()) break;
                unsigned cp = 0;
                for (int k = 1; k <= 4; ++k) {
                    char h = s[i + k];
                    cp <<= 4;
                    if (h >= '0' && h <= '9') cp |= (unsigned)(h - '0');
                    else if (h >= 'a' && h <= 'f') cp |= (unsigned)(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') cp |= (unsigned)(h - 'A' + 10);
                }
                i += 4;
                // 代理对
                if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 < s.size() && s[i + 1] == '\\' &&
                    s[i + 2] == 'u') {
                    unsigned lo = 0;
                    bool ok = true;
                    for (int k = 3; k <= 6; ++k) {
                        char h = s[i + k];
                        lo <<= 4;
                        if (h >= '0' && h <= '9') lo |= (unsigned)(h - '0');
                        else if (h >= 'a' && h <= 'f') lo |= (unsigned)(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') lo |= (unsigned)(h - 'A' + 10);
                        else ok = false;
                    }
                    if (ok && lo >= 0xDC00 && lo <= 0xDFFF) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        i += 6;
                    }
                }
                // 编码为 UTF-8
                if (cp < 0x80) {
                    out.push_back((char)cp);
                } else if (cp < 0x800) {
                    out.push_back((char)(0xC0 | (cp >> 6)));
                    out.push_back((char)(0x80 | (cp & 0x3F)));
                } else if (cp < 0x10000) {
                    out.push_back((char)(0xE0 | (cp >> 12)));
                    out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                    out.push_back((char)(0x80 | (cp & 0x3F)));
                } else {
                    out.push_back((char)(0xF0 | (cp >> 18)));
                    out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
                    out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                    out.push_back((char)(0x80 | (cp & 0x3F)));
                }
                break;
            }
            default: out.push_back(e);
        }
    }
    return out;
}

// 在对象片段里查找某个直接子键的原始值片段
bool findKey(const std::string &obj, const std::string &key, size_t &value_start, size_t &value_end) {
    size_t pos = skipWs(obj, 0);
    if (pos >= obj.size() || obj[pos] != '{') return false;
    ++pos;
    while (pos < obj.size()) {
        pos = skipWs(obj, pos);
        if (pos >= obj.size() || obj[pos] == '}') return false;
        if (obj[pos] != '"') return false;
        size_t key_end = skipString(obj, pos);
        std::string k = unescapeJson(obj.substr(pos + 1, key_end - pos - 2));
        pos = skipWs(obj, key_end);
        if (pos >= obj.size() || obj[pos] != ':') return false;
        ++pos;
        pos = skipWs(obj, pos);
        size_t vs = pos;
        size_t ve = skipValue(obj, pos);
        if (k == key) {
            value_start = vs;
            value_end = ve;
            return true;
        }
        pos = skipWs(obj, ve);
        if (pos < obj.size() && obj[pos] == ',') ++pos;
    }
    return false;
}

bool arrayNth(const std::string &arr, size_t index, size_t &value_start, size_t &value_end) {
    size_t pos = skipWs(arr, 0);
    if (pos >= arr.size() || arr[pos] != '[') return false;
    ++pos;
    size_t i = 0;
    while (pos < arr.size()) {
        pos = skipWs(arr, pos);
        if (pos >= arr.size() || arr[pos] == ']') return false;
        size_t vs = pos;
        size_t ve = skipValue(arr, pos);
        if (i == index) {
            value_start = vs;
            value_end = ve;
            return true;
        }
        ++i;
        pos = skipWs(arr, ve);
        if (pos < arr.size() && arr[pos] == ',') ++pos;
    }
    return false;
}

} // namespace

bool JsonView::get(const std::string &path, std::string &out) const {
    if (text_.empty()) return false;
    std::string cur = text_;          // 逐段下钻，每段持有自己的拷贝
    std::vector<std::string> segs = split(path, '/');

    size_t vs = 0, ve = 0;
    for (size_t i = 0; i < segs.size(); ++i) {
        bool numeric = !segs[i].empty();
        for (char c : segs[i]) {
            if (c < '0' || c > '9') {
                numeric = false;
                break;
            }
        }
        bool found = numeric ? arrayNth(cur, (size_t)atoll(segs[i].c_str()), vs, ve)
                             : findKey(cur, segs[i], vs, ve);
        if (!found) return false;
        if (i + 1 == segs.size()) break;
        cur = cur.substr(vs, ve - vs);
    }

    std::string frag = cur.substr(vs, ve - vs);
    if (!frag.empty() && frag[0] == '"') {
        out = unescapeJson(frag.substr(1, frag.size() - 2));
    } else {
        out = frag;
    }
    return true;
}

std::string JsonView::str(const std::string &path, const std::string &def) const {
    std::string out;
    if (!get(path, out)) return def;
    if (out == "null") return def;
    return out;
}

int64_t JsonView::num(const std::string &path, int64_t def) const {
    std::string out;
    if (!get(path, out)) return def;
    if (out.empty() || out == "null") return def;
    return atoll(out.c_str());
}

bool JsonView::boolean(const std::string &path, bool def) const {
    std::string out;
    if (!get(path, out)) return def;
    if (out == "true") return true;
    if (out == "false") return false;
    return def;
}

bool JsonView::array(const std::string &path, std::vector<std::string> &out) const {
    out.clear();
    std::string frag;
    // 直接取原始片段：get() 对数组返回原文
    if (!get(path, frag)) return false;
    size_t pos = skipWs(frag, 0);
    if (pos >= frag.size() || frag[pos] != '[') return false;
    ++pos;
    while (pos < frag.size()) {
        pos = skipWs(frag, pos);
        if (pos >= frag.size() || frag[pos] == ']') break;
        size_t vs = pos;
        size_t ve = skipValue(frag, pos);
        out.push_back(frag.substr(vs, ve - vs));
        pos = skipWs(frag, ve);
        if (pos < frag.size() && frag[pos] == ',') ++pos;
    }
    return true;
}

} // namespace qqm
