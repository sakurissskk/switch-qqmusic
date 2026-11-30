#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace qqm {

// 缓存目录：音频与封面分开存，索引单独一个 tsv。
// 没有索引的话离线时只能看到 0039MnYb0qxYhV.flac 这种文件名，没法给人看。
constexpr const char *kCacheRoot = "sdmc:/switch/qqmusic/cache";
constexpr const char *kCacheAudioDir = "sdmc:/switch/qqmusic/cache/audio";
constexpr const char *kCacheCoverDir = "sdmc:/switch/qqmusic/cache/cover";
constexpr const char *kCacheIndex = "sdmc:/switch/qqmusic/cache/index.tsv";

struct CacheEntry {
    std::string mid;
    std::string name;
    std::string singer;
    std::string album;
    std::string album_mid;
    std::string ext;      // mp3 / flac
    int64_t bytes = 0;
    int quality = 0;      // 0=128K 1=320K 2=无损
    int64_t ts = 0;
};

std::string cacheAudioPath(const std::string &mid, const std::string &ext);
std::string cacheCoverPath(const std::string &key);

// 在音频目录里找这首歌，命中返回 true 并给出路径与扩展名
bool cacheFindAudio(const std::string &mid, std::string &path, std::string &ext);

int64_t diskFreeBytes(const char *path);
int64_t fileBytes(const char *path);

class CacheIndex {
public:
    void load();
    void save() const;

    void add(const CacheEntry &e);           // 同 mid 覆盖
    bool remove(const std::string &mid);      // 删文件 + 索引项
    void clearAudio();                        // 删所有音频（封面保留）
    void rescan();                            // 索引丢了的兜底：扫目录重建（文件名无元数据）

    const std::vector<CacheEntry> &entries() const { return entries_; }
    int64_t totalBytes() const;
    bool has(const std::string &mid) const;
    const CacheEntry *find(const std::string &mid) const;

private:
    std::vector<CacheEntry> entries_;
};

} // namespace qqm
