#include "cover.hpp"

#include <cstdio>
#include <cstring>

#include "cache.hpp"
#include "image.hpp"
#include "util.hpp"

namespace qqm {

CoverLoader::CoverLoader() {}
CoverLoader::~CoverLoader() { shutdown(); }

bool CoverLoader::init(SDL_Renderer *renderer) {
    renderer_ = renderer;
    stop_ = false;
    Result rc = threadCreate(&thread_, &CoverLoader::threadEntry, this, nullptr, 256 * 1024,
                             0x2C, -2);
    if (R_SUCCEEDED(rc)) rc = threadStart(&thread_);
    if (R_FAILED(rc)) {
        logf("[cover] thread start failed 0x%08x", (unsigned)rc);
        return false;
    }
    thread_open_ = true;
    return true;
}

void CoverLoader::shutdown() {
    if (thread_open_) {
        stop_ = true;
        threadWaitForExit(&thread_);
        threadClose(&thread_);
        thread_open_ = false;
    }
    for (auto &kv : textures_)
        if (kv.second) SDL_DestroyTexture(kv.second);
    textures_.clear();
}

void CoverLoader::threadEntry(void *arg) { static_cast<CoverLoader *>(arg)->workerMain(); }

void CoverLoader::request(const std::string &key, const std::string &url) {
    if (key.empty() || url.empty()) return;
    std::lock_guard<std::mutex> lk(mutex_);
    if (textures_.count(key) || ready_.count(key)) return;
    for (const Job &j : queue_)
        if (j.key == key) return;
    for (const std::string &f : failed_)
        if (f == key) return;   // 失败过就不再重试，避免每帧反复请求

    queue_.push_back(Job{key, url});
}

bool CoverLoader::pending(const std::string &key) {
    std::lock_guard<std::mutex> lk(mutex_);
    if (textures_.count(key) || ready_.count(key)) return false;
    for (const Job &j : queue_)
        if (j.key == key) return true;
    return false;
}

void CoverLoader::pump() {
    std::map<std::string, Ready> batch;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        if (ready_.empty()) return;
        batch.swap(ready_);
    }
    for (auto &kv : batch) {
        if (kv.second.dim <= 0 || kv.second.rgba.empty()) continue;
        SDL_Texture *tex = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ABGR8888,
                                             SDL_TEXTUREACCESS_STATIC, kv.second.dim,
                                             kv.second.dim);
        if (!tex) continue;
        SDL_UpdateTexture(tex, nullptr, kv.second.rgba.data(), kv.second.dim * 4);
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        std::lock_guard<std::mutex> lk(mutex_);
        textures_[kv.first] = tex;
    }
}

SDL_Texture *CoverLoader::get(const std::string &key) {
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = textures_.find(key);
    return it == textures_.end() ? nullptr : it->second;
}

void CoverLoader::workerMain() {
    while (!stop_) {
        Job job;
        bool have = false;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            if (!queue_.empty()) {
                job = queue_.front();
                queue_.erase(queue_.begin());
                have = true;
            }
        }
        if (!have) {
            svcSleepThread(60ULL * 1000 * 1000);   // 60ms
            continue;
        }

        std::vector<uint8_t> bytes;
        std::string path = cacheCoverPath(job.key);

        // 1) 先看盘上有没有
        FILE *f = fopen(path.c_str(), "rb");
        if (f) {
            fseek(f, 0, SEEK_END);
            long n = ftell(f);
            fseek(f, 0, SEEK_SET);
            if (n > 0) {
                bytes.resize((size_t)n);
                if (fread(bytes.data(), 1, (size_t)n, f) != (size_t)n) bytes.clear();
            }
            fclose(f);
        }

        // 2) 没有就下载
        if (bytes.empty()) {
            HttpResult r = http_.get(job.url, "https://y.qq.com/");
            if (r.success()) {
                bytes.assign(r.body.begin(), r.body.end());
                FILE *w = fopen(path.c_str(), "wb");
                if (w) {
                    fwrite(bytes.data(), 1, bytes.size(), w);
                    fclose(w);
                }
            } else {
                logf("[cover] %s failed http=%ld %s", job.key.c_str(), r.status, r.error.c_str());
            }
        }

        std::vector<uint8_t> rgba;
        int dim = 0;
        bool ok = !bytes.empty() && decodePngToRgba(bytes, rgba, dim) && dim > 0;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            if (ok) {
                ready_[job.key] = Ready{rgba, dim};
            } else {
                if (failed_.size() < 512) failed_.push_back(job.key);
            }
        }
        if (!ok) logf("[cover] decode failed for %s (%zu bytes)", job.key.c_str(), bytes.size());
    }
}

} // namespace qqm
