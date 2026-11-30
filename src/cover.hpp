#pragma once

#include <atomic>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include <SDL2/SDL.h>
#include <switch.h>

#include "http.hpp"

namespace qqm {

// 封面加载器：后台线程下载/读盘 + 解码成 RGBA，主线程再上传成纹理。
// SDL_Texture 必须在渲染线程创建，所以解码和上传分成两步。
class CoverLoader {
public:
    CoverLoader();
    ~CoverLoader();

    CoverLoader(const CoverLoader &) = delete;
    CoverLoader &operator=(const CoverLoader &) = delete;

    bool init(SDL_Renderer *renderer);
    void shutdown();

    // key 用 album_mid 或歌单 dissid（同时是缓存文件名），url 是图片地址
    void request(const std::string &key, const std::string &url);

    // 每帧调一次：把已解码好的数据上传成纹理
    void pump();

    // 拿纹理，没有返回 nullptr（这时调用方画占位块）
    SDL_Texture *get(const std::string &key);
    bool pending(const std::string &key);

private:
    struct Job {
        std::string key;
        std::string url;
    };
    struct Ready {
        std::vector<uint8_t> rgba;
        int dim = 0;
    };

    void workerMain();
    static void threadEntry(void *arg);

    SDL_Renderer *renderer_ = nullptr;
    HttpClient http_;

    mutable std::mutex mutex_;
    std::vector<Job> queue_;
    std::map<std::string, Ready> ready_;
    std::map<std::string, SDL_Texture *> textures_;
    std::vector<std::string> failed_;
    std::atomic<bool> stop_{false};

    Thread thread_{};
    bool thread_open_ = false;
};

} // namespace qqm
