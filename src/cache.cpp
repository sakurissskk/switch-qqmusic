#include "cache.hpp"

#include <dirent.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "util.hpp"

namespace qqm {

std::string cacheAudioPath(const std::string &mid, const std::string &ext) {
    return std::string(kCacheAudioDir) + "/" + mid + "." + ext;
}

std::string cacheCoverPath(const std::string &key) {
    return std::string(kCacheCoverDir) + "/" + key + ".jpg";
}

int64_t fileBytes(const char *path) {
    struct stat st{};
    if (stat(path, &st) != 0) return 0;
    return (int64_t)st.st_size;
}

int64_t diskFreeBytes(const char *path) {
    struct statvfs vfs{};
    if (statvfs(path, &vfs) != 0) return 0;
    return (int64_t)vfs.f_bavail * (int64_t)vfs.f_frsize;
}

bool cacheFindAudio(const std::string &mid, std::string &path, std::string &ext) {
    if (mid.empty()) return false;
    const char *exts[] = {"flac", "mp3"};
    for (const char *e : exts) {
        std::string p = cacheAudioPath(mid, e);
        if (fileBytes(p.c_str()) > 0) {
            path = p;
            ext = e;
            return true;
        }
    }
    return false;
}

// ---------------- CacheIndex ----------------

void CacheIndex::load() {
    entries_.clear();
    FILE *f = fopen(kCacheIndex, "rb");
    if (!f) return;
    char line[1024];
    while (fgets(line, sizeof(line), f)) {
        std::string s = trim(line);
        if (s.empty() || s[0] == '#') continue;
        // mid \t name \t singer \t album \t album_mid \t ext \t bytes \t quality \t ts
        std::vector<std::string> f2 = split(s, '\t');
        if (f2.size() < 9) continue;
        CacheEntry e;
        e.mid = f2[0];
        e.name = f2[1];
        e.singer = f2[2];
        e.album = f2[3];
        e.album_mid = f2[4];
        e.ext = f2[5];
        e.bytes = atoll(f2[6].c_str());
        e.quality = atoi(f2[7].c_str());
        e.ts = atoll(f2[8].c_str());
        // 文件被手工删了就别留在列表里
        if (fileBytes(cacheAudioPath(e.mid, e.ext).c_str()) <= 0) continue;
        entries_.push_back(e);
    }
    fclose(f);
    logf("[cache] index loaded, %zu entries", entries_.size());
}

void CacheIndex::save() const {
    FILE *f = fopen(kCacheIndex, "wb");
    if (!f) {
        logf("[cache] index save failed");
        return;
    }
    fputs("#mid\tname\tsinger\talbum\talbum_mid\text\tbytes\tquality\tts\n", f);
    for (const CacheEntry &e : entries_) {
        fprintf(f, "%s\t%s\t%s\t%s\t%s\t%s\t%lld\t%d\t%lld\n", e.mid.c_str(), e.name.c_str(),
                e.singer.c_str(), e.album.c_str(), e.album_mid.c_str(), e.ext.c_str(),
                (long long)e.bytes, e.quality, (long long)e.ts);
    }
    fclose(f);
}

void CacheIndex::add(const CacheEntry &e) {
    for (CacheEntry &x : entries_) {
        if (x.mid == e.mid) {
            x = e;
            return;
        }
    }
    entries_.push_back(e);
}

bool CacheIndex::remove(const std::string &mid) {
    bool removed_file = false;
    for (auto it = entries_.begin(); it != entries_.end(); ++it) {
        if (it->mid == mid) {
            std::string p = cacheAudioPath(it->mid, it->ext);
            if (remove(p.c_str()) == 0) removed_file = true;
            entries_.erase(it);
            return removed_file;
        }
    }
    // 索引里没有也试着删文件（索引可能刚丢）
    std::string path, ext;
    if (cacheFindAudio(mid, path, ext)) return remove(path.c_str()) == 0;
    return false;
}

void CacheIndex::clearAudio() {
    for (const CacheEntry &e : entries_) remove(cacheAudioPath(e.mid, e.ext).c_str());
    entries_.clear();
}

void CacheIndex::rescan() {
    DIR *d = opendir(kCacheAudioDir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != nullptr) {
        std::string n = de->d_name;
        if (n == "." || n == "..") continue;
        size_t dot = n.rfind('.');
        if (dot == std::string::npos) continue;
        std::string mid = n.substr(0, dot);
        std::string ext = n.substr(dot + 1);
        if (ext != "mp3" && ext != "flac") continue;
        if (has(mid)) continue;
        CacheEntry e;
        e.mid = mid;
        e.ext = ext;
        e.bytes = fileBytes((std::string(kCacheAudioDir) + "/" + n).c_str());
        e.name = mid;   // 元数据丢了，只能先显示 mid
        entries_.push_back(e);
    }
    closedir(d);
}

int64_t CacheIndex::totalBytes() const {
    int64_t t = 0;
    for (const CacheEntry &e : entries_) t += e.bytes;
    return t;
}

bool CacheIndex::has(const std::string &mid) const { return find(mid) != nullptr; }

const CacheEntry *CacheIndex::find(const std::string &mid) const {
    for (const CacheEntry &e : entries_)
        if (e.mid == mid) return &e;
    return nullptr;
}

} // namespace qqm
