#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <switch.h>

#include "api.hpp"
#include "player.hpp"

namespace qqm {

enum class Screen {
    Home,
    Search,
    Results,
    Playlists,
    PlaylistSongs,
    NowPlaying,
    Login,
    Settings,
};

constexpr int kScreenW = 1280;
constexpr int kScreenH = 720;

struct Color {
    uint8_t r, g, b, a;
    constexpr Color(uint8_t rr, uint8_t gg, uint8_t bb, uint8_t aa = 255)
        : r(rr), g(gg), b(bb), a(aa) {}
    constexpr Color() : r(0), g(0), b(0), a(255) {}
};

// 异步任务种类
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

// 后台任务结果槽：工作线程只写，主线程消费后清 done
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
    void borderRect(int x, int y, int w, int h, Color c);
    void text(int x, int y, const std::string &s, Color c, TTF_Font *font);
    int textW(const std::string &s, TTF_Font *font);
    void textClip(int x, int y, int max_w, const std::string &s, Color c, TTF_Font *font);

    // ---- 屏幕 ----
    void drawChrome(const std::string &title, const std::string &hint);
    void drawHome();
    void drawSearch();
    void drawResults();
    void drawPlaylists();
    void drawPlaylistSongs();
    void drawNowPlaying();
    void drawLogin();
    void drawSettings();
    void drawFooter();
    void drawStatus();

    // ---- 输入 / 异步 ----
    void handleInput();
    void pollAsync();
    void setStatus(const std::string &s, double seconds = 3.0);

    // ---- 后台任务派发 ----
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
    int home_cursor_ = 0;
    int settings_cursor_ = 0;
    bool search_typing_ = false;
    std::string status_;
    double status_until_ = 0.0;
    bool busy_ = false;
    TaskKind pending_kind_ = kTaskNone;

    HttpClient http_;
    QQMusicApi api_;
    Player player_;

    // 后台线程（一次只有一个任务在跑）
    Thread async_thread_{};
    bool thread_open_ = false;
    Async async_;

    // SDL
    SDL_Window *window_ = nullptr;
    SDL_Renderer *renderer_ = nullptr;
    PlFontData *pl_font_ = nullptr;
    TTF_Font *font_s_ = nullptr;
    TTF_Font *font_m_ = nullptr;
    TTF_Font *font_l_ = nullptr;
    TTF_Font *font_xl_ = nullptr;
    PadState pad_{};
    uint64_t last_repeat_tick_ = 0;
};

} // namespace qqm
