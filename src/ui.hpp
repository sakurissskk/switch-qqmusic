#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <switch.h>

#include "api.hpp"
#include "cache.hpp"
#include "cover.hpp"
#include "player.hpp"

namespace qqm {

enum class Screen {
    Home,
    Search,
    Results,
    Playlists,
    PlaylistSongs,
    NowPlaying,
    Cache,
    Login,
    Settings,
};

constexpr int kScreenW = 1280;
constexpr int kScreenH = 720;
constexpr int kNavW = 208;
constexpr int kTopH = 68;
constexpr int kFooterH = 92;

struct Color {
    uint8_t r, g, b, a;
    constexpr Color(uint8_t rr, uint8_t gg, uint8_t bb, uint8_t aa = 255)
        : r(rr), g(gg), b(bb), a(aa) {}
    constexpr Color() : r(0), g(0), b(0), a(255) {}
};

enum TaskKind {
    kTaskNone = 0,
    kTaskSearch,
    kTaskPlaylists,
    kTaskPlaylistSongs,
    kTaskRecommend,
    kTaskQrCreate,
    kTaskQrCheck,
    kTaskLyric,
    kTaskSongUrl,
};

struct Async {
    std::atomic<bool> running{false};
    std::atomic<bool> done{false};
    bool ok = false;
    std::string error;

    std::vector<Song> songs;
    std::vector<Playlist> playlists;
    SongUrl url;
    Song url_song;
    LyricDoc lyric;
    std::vector<uint8_t> qr_rgba;
    int qr_dim = 0;
    std::string qr_sig;
    int qr_state = 0;
    std::string text;
};

class Ui {
public:
    Ui();
    ~Ui();

    bool init();
    void shutdown();
    void frame();
    bool wantQuit() const { return quit_; }

private:
    // ---- 绘制原语 ----
    void clear(Color c);
    void fillRect(int x, int y, int w, int h, Color c);
    void fillRoundRect(int x, int y, int w, int h, int r, Color c);
    void fillCircle(int cx, int cy, int r, Color c);
    void fillVGradient(int x, int y, int w, int h, Color top, Color bottom);
    void strokeRoundRect(int x, int y, int w, int h, int r, Color c);
    void maskCorner(int x, int y, int size, int r, Color bg);
    void text(int x, int y, const std::string &s, Color c, TTF_Font *font);
    int textW(const std::string &s, TTF_Font *font);
    void textClip(int x, int y, int max_w, const std::string &s, Color c, TTF_Font *font);
    void textCenter(int cx, int y, const std::string &s, Color c, TTF_Font *font);

    // 封面：有纹理画图，没有画占位块
    void drawCover(int x, int y, int size, const std::string &key, const std::string &url);

    // ---- 结构件 ----
    void drawNav();
    void drawTopBar(const std::string &title);
    void drawFooterPlayer();
    void drawStatus();
    void drawPlayGlyph(int cx, int cy, bool playing);

    // ---- 屏幕 ----
    void drawHome();
    void drawSearch();
    void drawResults();
    void drawPlaylists();
    void drawPlaylistSongs();
    void drawNowPlaying();
    void drawCache();
    void drawLogin();
    void drawSettings();

    // ---- 输入 / 异步 ----
    void handleInput();
    void pollAsync();
    void setStatus(const std::string &s, double seconds = 3.0);
    void launch(TaskKind kind, const std::string &param = "", const Song *song = nullptr);
    static void taskEntry(void *arg);

    // ---- 业务 ----
    void doSearch();
    void doLoadPlaylists();
    void doLoadPlaylistSongs(const Playlist &pl);
    void doPlaySong(const Song &song);
    void doOpenLogin();
    void doPollLogin();
    void doLoadLyric(const std::string &mid);
    void doRecommend();
    void openScreen(int nav_index);
    void addCacheFromPlayer();

    int navCount() const;
    std::string navLabel(int i) const;

    // ---- 数据 ----
    std::string keyword_;
    std::vector<Song> results_;
    int result_cursor_ = 0;
    int result_scroll_ = 0;

    std::vector<Playlist> playlists_;
    int pl_cursor_ = 0;
    std::vector<Song> pl_songs_;
    int pl_song_cursor_ = 0;
    int pl_song_scroll_ = 0;
    std::string pl_title_;
    std::string pl_dissid_;

    std::vector<Song> recommend_;
    int rec_cursor_ = 0;
    bool recommend_loaded_ = false;

    LyricDoc lyric_;
    std::string lyric_mid_;

    // 登录
    std::vector<uint8_t> qr_rgba_;
    int qr_dim_ = 0;
    std::string qr_sig_;
    int qr_state_ = 0;
    double qr_next_poll_ = 0.0;

    // 状态
    Screen screen_ = Screen::Home;
    bool quit_ = false;
    int nav_cursor_ = 0;
    bool nav_focus_ = true;
    int cache_cursor_ = 0;
    int settings_cursor_ = 0;
    std::string status_;
    double status_until_ = 0.0;
    bool busy_ = false;
    TaskKind pending_kind_ = kTaskNone;

    HttpClient http_;
    QQMusicApi api_;
    Player player_;
    CacheIndex cache_;
    CoverLoader covers_;

    Thread async_thread_{};
    bool thread_open_ = false;
    Async async_;

    SDL_Window *window_ = nullptr;
    SDL_Renderer *renderer_ = nullptr;
    PlFontData pl_font_{};
    TTF_Font *font_xs_ = nullptr;
    TTF_Font *font_s_ = nullptr;
    TTF_Font *font_m_ = nullptr;
    TTF_Font *font_l_ = nullptr;
    TTF_Font *font_xl_ = nullptr;
    PadState pad_{};
    uint64_t last_repeat_tick_ = 0;
};

} // namespace qqm
