#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "http.hpp"

namespace qqm {

// 歌曲信息（QQ 音乐 songmid 是字符串，不是数字）
struct Song {
    std::string mid;        // songmid，播放/取直链的主键
    std::string media_mid;  // 取 vkey 用的 media_mid（旧接口可能要这个）
    std::string name;
    std::string singer;
    std::string album;
    std::string album_mid;
    int64_t duration_ms = 0;   // interval * 1000
    int64_t file_size = 0;     // 其它码率下的文件大小（字节），用于估算
    bool has_lossless = false; // 有 sq/flac 档
    int pay_play = 0;          // 0 表示免费可播，非 0 时多为 VIP

    std::string display() const { return name + " - " + singer; }
};

struct Playlist {
    std::string dissid;
    std::string name;
    std::string cover;
    std::string creator;
    int64_t song_count = 0;
};

struct LyricLine {
    int64_t time_ms = 0;
    std::string text;
    std::string translation;
};

struct LyricDoc {
    bool timed = false;              // true = LRC 带时间轴
    std::vector<LyricLine> lines;

    int indexAt(double seconds) const;
};

// 音质档：104/320/128/96/48(flac)
enum class Quality { Lossless, High, Standard };

struct SongUrl {
    std::string url;
    int bitrate = 0;
    std::string format;
    int64_t size = 0;
    int result_code = 0;
    std::string error;
    bool ok() const { return !url.empty(); }
};

class QQMusicApi {
public:
    explicit QQMusicApi(HttpClient &http);

    // ---------- 登录 ----------
    // 生成二维码：返回二维码图片(png)原始字节 + 内部 qrsig
    bool qrCreate(std::vector<unsigned char> &png, std::string &qrsig,
                  std::string *err = nullptr);
    // 轮询：0 等待扫码｜1 已扫待确认｜2 登录成功｜3 二维码过期
    // err 非空表示这一轮登录链路出错（会显示在界面上）
    int qrCheck(const std::string &qrsig, std::string *err = nullptr);

    bool loggedIn() const;
    long long musicid() const { return musicid_; }
    std::string uin() const { return uin_; }
    void setUin(const std::string &uin) { uin_ = uin; }
    void logout();

    // 头像/昵称（由 API 直接 dump cookie；失败不影响使用）
    std::string nickname() const { return nickname_; }

    // ---------- 数据 ----------
    bool search(const std::string &keyword, int page, int page_size, std::vector<Song> &out,
                std::string &error);
    bool dailyRecommend(std::vector<Song> &out, std::string &error);
    bool playlistSongs(const std::string &dissid, std::vector<Song> &out, std::string &error);
    bool myPlaylists(std::vector<Playlist> &out, std::string &error);

    // 取直链：按 Quality 请求，失败自动往下降一档
    SongUrl songUrl(const Song &song, Quality quality);

    bool lyric(const std::string &songmid, LyricDoc &out);

    // ---------- 持久化 ----------
    void loadSession(const std::string &cookies_path);
    void saveSession(const std::string &cookies_path);

    // 封面地址：专辑小图（300x300），key 就是 album_mid
    static std::string coverUrl(const std::string &album_mid);
    // 歌单封面可能是 http:// 或带 ?param=，统一成可用的 https 地址
    static std::string normalizeCoverUrl(const std::string &raw, int size = 300);

    HttpClient &http() { return http_; }

    static Song parseSong(const std::string &song_object_fragment);

private:
    std::string uinFromCookie() const;
    std::string commObject(bool with_login) const;
    std::string requestUrl() const { return "https://u.y.qq.com/cgi-bin/musicu.fcg"; }

    HttpClient &http_;
    std::string uin_;
    std::string nickname_;
    std::string g_tk_;
    long long musicid_ = 0;
    std::string musickey_;
    std::string p_skey_;
};

// LRC 解析："[mm:ss.xx]歌词"
LyricDoc parseLrc(const std::string &lrc, const std::string &translated);

} // namespace qqm
