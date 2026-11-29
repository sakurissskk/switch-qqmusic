#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace qqm {

// ---- 时间 ----
double nowSeconds();

// ---- 日志 ----
void logInit();
void logf(const char *fmt, ...);

// ---- 字符串 ----
std::string urlEncode(const std::string &s);
std::string jsonEscape(const std::string &s);
std::string toLower(std::string s);
std::string trim(const std::string &s);
bool startsWith(const std::string &s, const std::string &prefix);
bool endsWith(const std::string &s, const std::string &suffix);
std::vector<std::string> split(const std::string &s, char sep);

// UTF-8 辅助：按字符（码点）截断，避免把汉字切一半
size_t utf8Length(const std::string &s);
std::string utf8Truncate(const std::string &s, size_t maxChars);

// 毫秒 -> "3:07"
std::string formatMs(int64_t ms);

// ---- JSON 插值（只用于我们自己拼请求体）----
std::string jstr(const std::string &s);      // 带引号的字符串
std::string jint(int64_t v);
std::string jarr(const std::vector<std::string> &items);   // 元素需已序列化

// ---- 极简 JSON 取值器 ----
// 只做一件事：在 json 文本里按 key 找值。够用、零依赖、不会抛异常。
// path 语法： "key/key/key"，数组用 "key/0/key"。
class JsonView {
public:
    explicit JsonView(const std::string &text) : text_(text) {}
    const std::string &raw() const { return text_; }

    // 找到 path 指向的值，返回其原始片段（字符串会去掉引号并反转义）
    bool get(const std::string &path, std::string &out) const;
    std::string str(const std::string &path, const std::string &def = "") const;
    int64_t num(const std::string &path, int64_t def = 0) const;
    bool boolean(const std::string &path, bool def = false) const;

    // 取出 path 指向的数组的所有元素（每个元素是原始片段文本）
    bool array(const std::string &path, std::vector<std::string> &out) const;

    // 从某个片段文本创建子视图
    static JsonView sub(const std::string &fragment) { return JsonView(fragment); }

private:
    const std::string &text_;
};

} // namespace qqm
