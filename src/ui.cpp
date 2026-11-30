#include "ui.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <tuple>

#include "image.hpp"
#include "util.hpp"

namespace qqm {

namespace {

// 官方客户端配色：近黑底 + 一抹绿
const Color kBg{13, 13, 15};
const Color kNav{18, 18, 21};
const Color kPanel{26, 26, 30};
const Color kPanelHi{38, 38, 44};
const Color kPanelSoft{22, 22, 26};
const Color kAccent{31, 196, 126};
const Color kAccentDim{22, 92, 64};
const Color kText{240, 240, 245};
const Color kSub{150, 152, 162};
const Color kDim{96, 98, 108};
const Color kWarn{232, 88, 88};
const Color kGold{226, 180, 78};

constexpr int kPadX = 36;
constexpr int kRowH = 64;
constexpr int kGridCols = 5;
constexpr int kGridGap = 20;

int measureFont(TTF_Font *font, const std::string &s) {
    int w = 0, h = 0;
    if (font && !s.empty() && TTF_SizeUTF8(font, s.c_str(), &w, &h) == 0) return w;
    return 0;
}

void clipText(TTF_Font *font, std::string &s, int max_w) {
    if (measureFont(font, s) <= max_w) return;
    size_t n = utf8Length(s);
    while (n > 1) {
        --n;
        std::string cand = utf8Truncate(s, n) + "…";
        if (measureFont(font, cand) <= max_w) {
            s = cand;
            return;
        }
    }
}

std::string qualityLabel(Quality q) {
    switch (q) {
        case Quality::Lossless: return "无损";
        case Quality::High: return "320K";
        default: return "128K";
    }
}

std::string qualityLabelInt(int q) {
    if (q >= 2) return "无损";
    if (q == 1) return "320K";
    return "128K";
}

std::string sizeText(int64_t bytes) {
    char buf[64];
    if (bytes >= 1024LL * 1024 * 1024)
        snprintf(buf, sizeof(buf), "%.2f GB", (double)bytes / (1024.0 * 1024 * 1024));
    else if (bytes >= 1024 * 1024)
        snprintf(buf, sizeof(buf), "%.1f MB", (double)bytes / (1024.0 * 1024));
    else
        snprintf(buf, sizeof(buf), "%lld KB", (long long)(bytes / 1024));
    return buf;
}

} // namespace

// ---------------------------------------------------------------------------
// 生命周期
// ---------------------------------------------------------------------------

Ui::Ui() : api_(http_) {}
Ui::~Ui() { shutdown(); }

bool Ui::init() {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        logf("[ui] SDL_Init failed: %s", SDL_GetError());
        return false;
    }
    if (TTF_Init() != 0) logf("[ui] TTF_Init failed: %s", TTF_GetError());

    window_ = SDL_CreateWindow("QQMusic", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, kScreenW,
                               kScreenH, SDL_WINDOW_SHOWN);
    if (!window_) {
        logf("[ui] CreateWindow failed: %s", SDL_GetError());
        return false;
    }
    renderer_ = SDL_CreateRenderer(window_, -1,
                                   SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer_) renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
    if (!renderer_) {
        logf("[ui] CreateRenderer failed: %s", SDL_GetError());
        return false;
    }
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);

    // 系统共享字体，省掉 romfs 里 8MB 字体
    if (R_SUCCEEDED(plGetSharedFontByType(&pl_font_, PlSharedFontType_ChineseSimplified))) {
        auto open = [&](int pt) -> TTF_Font * {
            SDL_RWops *rw = SDL_RWFromConstMem(pl_font_.address, (int)pl_font_.size);
            if (!rw) return nullptr;
            return TTF_OpenFontRW(rw, 1, pt);
        };
        font_xs_ = open(14);
        font_s_ = open(17);
        font_m_ = open(21);
        font_l_ = open(27);
        font_xl_ = open(44);
        logf("[ui] shared font: %s", font_s_ ? "ok" : "fail");
    }
    if (!font_s_) {
        logf("[ui] 共享字体不可用，文字会缺字");
        font_xs_ = font_s_ = font_m_ = font_l_ = font_xl_ = nullptr;
    }

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad_);
    hidInitializeTouchScreen();

    player_.init(&http_);
    api_.loadSession("sdmc:/switch/qqmusic/cookies.txt");
    cache_.load();

    FILE *f = fopen("sdmc:/switch/qqmusic/quality.txt", "rb");
    if (f) {
        char buf[16] = {0};
        if (fgets(buf, sizeof(buf), f)) {
            int q = atoi(buf);
            if (q >= 0 && q <= 2) player_.setQuality((Quality)q);
        }
        fclose(f);
    }

    covers_.init(renderer_);

    logf("[ui] init ok, loggedIn=%d, cache=%zu", (int)api_.loggedIn(), cache_.entries().size());
    return true;
}

void Ui::shutdown() {
    covers_.shutdown();
    player_.shutdown();
    if (thread_open_) {
        threadWaitForExit(&async_thread_);
        threadClose(&async_thread_);
        thread_open_ = false;
    }
    if (font_xs_) TTF_CloseFont(font_xs_);
    if (font_s_) TTF_CloseFont(font_s_);
    if (font_m_) TTF_CloseFont(font_m_);
    if (font_l_) TTF_CloseFont(font_l_);
    if (font_xl_) TTF_CloseFont(font_xl_);
    font_xs_ = font_s_ = font_m_ = font_l_ = font_xl_ = nullptr;
    TTF_Quit();
    if (renderer_) SDL_DestroyRenderer(renderer_);
    if (window_) SDL_DestroyWindow(window_);
    renderer_ = nullptr;
    window_ = nullptr;
    SDL_Quit();
}

// ---------------------------------------------------------------------------
// 绘制原语
// ---------------------------------------------------------------------------

void Ui::clear(Color c) {
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    SDL_RenderClear(renderer_);
}

void Ui::fillRect(int x, int y, int w, int h, Color c) {
    if (w <= 0 || h <= 0) return;
    SDL_Rect r{x, y, w, h};
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    SDL_RenderFillRect(renderer_, &r);
}

void Ui::fillCircle(int cx, int cy, int r, Color c) {
    if (r <= 0) return;
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    for (int dy = -r; dy <= r; ++dy) {
        int dx = (int)(sqrtf((float)(r * r - dy * dy)) + 0.5f);
        SDL_Rect row{cx - dx, cy + dy, dx * 2 + 1, 1};
        SDL_RenderFillRect(renderer_, &row);
    }
}

void Ui::fillRoundRect(int x, int y, int w, int h, int r, Color c) {
    if (w <= 0 || h <= 0) return;
    if (r <= 0) {
        fillRect(x, y, w, h, c);
        return;
    }
    if (r * 2 > h) r = h / 2;
    if (r * 2 > w) r = w / 2;
    fillRect(x + r, y, w - 2 * r, h, c);
    fillRect(x, y + r, r, h - 2 * r, c);
    fillRect(x + w - r, y + r, r, h - 2 * r, c);
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    for (int dy = 0; dy < r; ++dy) {
        int dx = (int)(sqrtf((float)(r * r - (r - dy - 1) * (r - dy - 1))) + 0.5f);
        if (dx <= 0) continue;
        SDL_Rect a{x + r - dx, y + dy, dx, 1};
        SDL_Rect b{x + w - r, y + dy, dx, 1};
        SDL_Rect d{x + r - dx, y + h - dy - 1, dx, 1};
        SDL_Rect e{x + w - r, y + h - dy - 1, dx, 1};
        SDL_RenderFillRect(renderer_, &a);
        SDL_RenderFillRect(renderer_, &b);
        SDL_RenderFillRect(renderer_, &d);
        SDL_RenderFillRect(renderer_, &e);
    }
}

void Ui::fillVGradient(int x, int y, int w, int h, Color top, Color bottom) {
    for (int i = 0; i < h; ++i) {
        float t = h > 1 ? (float)i / (float)(h - 1) : 0.f;
        Color c{(uint8_t)(top.r + (bottom.r - top.r) * t),
                (uint8_t)(top.g + (bottom.g - top.g) * t),
                (uint8_t)(top.b + (bottom.b - top.b) * t), 255};
        fillRect(x, y + i, w, 1, c);
    }
}

void Ui::strokeRoundRect(int x, int y, int w, int h, int r, Color c) {
    // 只用于 1px 描边，四角用点近似
    fillRect(x + r, y, w - 2 * r, 1, c);
    fillRect(x + r, y + h - 1, w - 2 * r, 1, c);
    fillRect(x, y + r, 1, h - 2 * r, c);
    fillRect(x + w - 1, y + r, 1, h - 2 * r, c);
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    for (int dy = 0; dy < r; ++dy) {
        int dx = (int)(sqrtf((float)(r * r - (r - dy - 1) * (r - dy - 1))) + 0.5f);
        SDL_Rect p{x + r - dx, y + dy, 1, 1};
        SDL_Rect q{x + w - r + dx - 1, y + dy, 1, 1};
        SDL_Rect s{x + r - dx, y + h - dy - 1, 1, 1};
        SDL_Rect t{x + w - r + dx - 1, y + h - dy - 1, 1, 1};
        SDL_RenderDrawRect(renderer_, &p);
        SDL_RenderDrawRect(renderer_, &q);
        SDL_RenderDrawRect(renderer_, &s);
        SDL_RenderDrawRect(renderer_, &t);
    }
}

void Ui::maskCorner(int x, int y, int size, int r, Color bg) {
    if (r <= 0) return;
    for (int dy = 0; dy < r; ++dy) {
        int dx = (int)(sqrtf((float)(r * r - (r - dy - 1) * (r - dy - 1))) + 0.5f);
        int cut = r - dx;
        if (cut <= 0) continue;
        fillRect(x, y + dy, cut, 1, bg);
        fillRect(x + size - cut, y + dy, cut, 1, bg);
        fillRect(x, y + size - dy - 1, cut, 1, bg);
        fillRect(x + size - cut, y + size - dy - 1, cut, 1, bg);
    }
}

void Ui::text(int x, int y, const std::string &s, Color c, TTF_Font *font) {
    if (!font || s.empty()) return;
    SDL_Color sc{c.r, c.g, c.b, c.a};
    SDL_Surface *surf = TTF_RenderUTF8_Blended(font, s.c_str(), sc);
    if (!surf) return;
    SDL_Texture *tex = SDL_CreateTextureFromSurface(renderer_, surf);
    if (tex) {
        SDL_Rect dst{x, y, surf->w, surf->h};
        SDL_RenderCopy(renderer_, tex, nullptr, &dst);
        SDL_DestroyTexture(tex);
    }
    SDL_FreeSurface(surf);
}

int Ui::textW(const std::string &s, TTF_Font *font) { return measureFont(font, s); }

void Ui::textClip(int x, int y, int max_w, const std::string &s, Color c, TTF_Font *font) {
    std::string out = s;
    clipText(font, out, max_w);
    text(x, y, out, c, font);
}

void Ui::textCenter(int cx, int y, const std::string &s, Color c, TTF_Font *font) {
    text(cx - measureFont(font, s) / 2, y, s, c, font);
}

// ---------------------------------------------------------------------------
// 背景任务
// ---------------------------------------------------------------------------

void Ui::setStatus(const std::string &s, double seconds) {
    status_ = s;
    status_until_ = nowSeconds() + seconds;
    logf("[ui] %s", s.c_str());
}

void Ui::launch(TaskKind kind, const std::string &param, const Song *song) {
    if (busy_) return;
    if (thread_open_) {
        threadWaitForExit(&async_thread_);
        threadClose(&async_thread_);
        thread_open_ = false;
    }

    async_.ok = false;
    async_.error.clear();
    async_.songs.clear();
    async_.playlists.clear();
    async_.url = SongUrl();
    async_.lyric = LyricDoc();
    async_.qr_rgba.clear();
    async_.qr_dim = 0;
    async_.qr_sig.clear();
    async_.qr_state = 0;
    async_.text.clear();
    if (song) async_.url_song = *song;
    async_.done = false;
    async_.running = true;

    pending_kind_ = kind;
    busy_ = true;

    auto *ctx = new std::tuple<Ui *, TaskKind, std::string>(this, kind, param);
    // cpuid = -2 不绑核：Switch 只允许 core 0/1/2，绑 3 会被内核拒绝
    Result rc =
        threadCreate(&async_thread_, &Ui::taskEntry, ctx, nullptr, 512 * 1024, 0x2C, -2);
    if (R_SUCCEEDED(rc)) rc = threadStart(&async_thread_);
    if (R_FAILED(rc)) {
        char buf[96];
        snprintf(buf, sizeof(buf), "后台线程启动失败 0x%08x", (unsigned)rc);
        logf("[ui] thread for kind=%d failed: 0x%08x", (int)kind, (unsigned)rc);
        delete ctx;
        async_.running = false;
        busy_ = false;
        pending_kind_ = kTaskNone;
        setStatus(buf);
        return;
    }
    thread_open_ = true;
}

void Ui::taskEntry(void *arg) {
    auto *ctx = static_cast<std::tuple<Ui *, TaskKind, std::string> *>(arg);
    Ui *self = std::get<0>(*ctx);
    TaskKind kind = std::get<1>(*ctx);
    std::string param = std::get<2>(*ctx);
    delete ctx;

    Async &a = self->async_;
    switch (kind) {
        case kTaskSearch: a.ok = self->api_.search(param, 1, 40, a.songs, a.error); break;
        case kTaskPlaylists: a.ok = self->api_.myPlaylists(a.playlists, a.error); break;
        case kTaskPlaylistSongs: a.ok = self->api_.playlistSongs(param, a.songs, a.error); break;
        case kTaskRecommend: a.ok = self->api_.dailyRecommend(a.songs, a.error); break;
        case kTaskQrCreate: {
            std::vector<unsigned char> png;
            a.ok = self->api_.qrCreate(png, a.qr_sig, &a.error);
            if (a.ok) {
                a.ok = decodePngToRgba(png, a.qr_rgba, a.qr_dim);
                if (!a.ok)
                    a.error = "二维码图片解码失败（不是 PNG？" + std::to_string(png.size()) +
                              " 字节）";
            }
            break;
        }
        case kTaskQrCheck: a.qr_state = self->api_.qrCheck(param, &a.error); a.ok = true; break;
        case kTaskLyric: a.ok = self->api_.lyric(param, a.lyric); break;
        case kTaskSongUrl:
            a.url = self->api_.songUrl(a.url_song, self->player_.quality());
            a.ok = a.url.ok();
            if (!a.url.ok()) a.error = a.url.error;
            break;
        default: break;
    }
    a.running = false;
    a.done = true;
}

void Ui::pollAsync() {
    if (!async_.done.load()) return;
    async_.done = false;

    TaskKind kind = pending_kind_;
    pending_kind_ = kTaskNone;
    busy_ = false;

    switch (kind) {
        case kTaskSearch:
            if (async_.ok) {
                results_ = async_.songs;
                result_cursor_ = 0;
                result_scroll_ = 0;
                screen_ = Screen::Results;
                nav_focus_ = false;
                setStatus("找到 " + std::to_string(results_.size()) + " 首");
            } else {
                setStatus(async_.error.empty() ? "搜索失败" : async_.error);
            }
            break;

        case kTaskPlaylists:
            if (async_.ok) {
                playlists_ = async_.playlists;
                pl_cursor_ = 0;
                screen_ = Screen::Playlists;
                nav_focus_ = false;
            } else {
                setStatus(async_.error.empty() ? "歌单加载失败" : async_.error);
            }
            break;

        case kTaskPlaylistSongs:
            if (async_.ok) {
                pl_songs_ = async_.songs;
                pl_song_cursor_ = 0;
                pl_song_scroll_ = 0;
                screen_ = Screen::PlaylistSongs;
                nav_focus_ = false;
                setStatus(pl_title_ + "：" + std::to_string(pl_songs_.size()) + " 首");
            } else {
                setStatus(async_.error.empty() ? "歌单读取失败" : async_.error);
            }
            break;

        case kTaskRecommend:
            recommend_loaded_ = true;
            if (async_.ok) {
                recommend_ = async_.songs;
                rec_cursor_ = 0;
                setStatus("每日推荐 " + std::to_string(recommend_.size()) + " 首");
            } else {
                setStatus(async_.error.empty() ? "推荐加载失败（可能未登录）" : async_.error);
            }
            break;

        case kTaskQrCreate:
            if (async_.ok) {
                qr_rgba_ = async_.qr_rgba;
                qr_dim_ = async_.qr_dim;
                qr_sig_ = async_.qr_sig;
                qr_state_ = 0;
                qr_next_poll_ = nowSeconds() + 2.0;
                setStatus("用手机 QQ 扫码登录");
            } else {
                setStatus(async_.error.empty() ? "二维码获取失败" : async_.error);
            }
            break;

        case kTaskQrCheck:
            qr_state_ = async_.qr_state;
            if (qr_state_ == 0 && !async_.error.empty()) setStatus(async_.error);
            if (qr_state_ == 2) {
                api_.saveSession("sdmc:/switch/qqmusic/cookies.txt");
                setStatus("登录成功");
                screen_ = Screen::Home;
                nav_cursor_ = 0;
                nav_focus_ = true;
                recommend_loaded_ = false;
            } else if (qr_state_ == 3) {
                setStatus("二维码已过期，按 Y 刷新");
            } else if (qr_state_ == 1) {
                setStatus("已扫码，请在手机上点确认");
                qr_next_poll_ = nowSeconds() + 2.0;
            } else {
                qr_next_poll_ = nowSeconds() + 2.0;
            }
            break;

        case kTaskLyric:
            if (async_.ok) lyric_ = async_.lyric;
            break;

        case kTaskSongUrl:
            if (async_.ok && async_.url.ok()) {
                lyric_mid_.clear();
                lyric_ = LyricDoc();
                player_.playUrl(async_.url.url, async_.url_song);
                screen_ = Screen::NowPlaying;
                doLoadLyric(async_.url_song.mid);
                setStatus("正在缓冲…", 20.0);
            } else {
                setStatus(async_.url.error.empty() ? "取播放地址失败" : async_.url.error, 5.0);
            }
            break;

        default: break;
    }
}

// ---------------------------------------------------------------------------
// 业务
// ---------------------------------------------------------------------------

void Ui::doSearch() {
    if (keyword_.empty()) {
        setStatus("关键词为空");
        return;
    }
    launch(kTaskSearch, keyword_);
}

void Ui::doLoadPlaylists() {
    if (!api_.loggedIn()) {
        setStatus("请先登录");
        doOpenLogin();
        return;
    }
    launch(kTaskPlaylists);
}

void Ui::doLoadPlaylistSongs(const Playlist &pl) {
    pl_title_ = pl.name;
    pl_dissid_ = pl.dissid;
    launch(kTaskPlaylistSongs, pl.dissid);
}

void Ui::doPlaySong(const Song &song) {
    if (song.mid.empty()) return;

    std::string path, ext;
    if (cacheFindAudio(song.mid, path, ext)) {
        lyric_mid_.clear();
        lyric_ = LyricDoc();
        player_.playFile(path, song);
        screen_ = Screen::NowPlaying;
        nav_focus_ = false;
        doLoadLyric(song.mid);
        setStatus("离线缓存播放");
        return;
    }
    launch(kTaskSongUrl, "", &song);
}

void Ui::doOpenLogin() {
    screen_ = Screen::Login;
    nav_focus_ = false;
    qr_rgba_.clear();
    qr_dim_ = 0;
    qr_sig_.clear();
    qr_state_ = 0;
    launch(kTaskQrCreate);
}

void Ui::doPollLogin() {
    if (qr_sig_.empty() || busy_) return;
    launch(kTaskQrCheck, qr_sig_);
}

void Ui::doLoadLyric(const std::string &mid) {
    if (mid.empty() || mid == lyric_mid_) return;
    lyric_mid_ = mid;
    LyricDoc doc;
    if (api_.lyric(mid, doc)) lyric_ = doc;
}

void Ui::doRecommend() {
    if (busy_) return;
    launch(kTaskRecommend);
}

void Ui::addCacheFromPlayer() {
    std::string path, ext;
    if (!player_.takeCacheEvent(path, ext)) return;
    Song s = player_.currentSong();
    if (s.mid.empty()) return;

    CacheEntry e;
    e.mid = s.mid;
    e.name = s.name;
    e.singer = s.singer;
    e.album = s.album;
    e.album_mid = s.album_mid;
    e.ext = ext;
    e.bytes = fileBytes(path.c_str());
    e.quality = (int)player_.quality();
    e.ts = (int64_t)nowSeconds();
    cache_.add(e);
    cache_.save();
    setStatus("已缓存：" + s.name);
}

int Ui::navCount() const { return api_.loggedIn() ? 5 : 6; }

std::string Ui::navLabel(int i) const {
    int base = api_.loggedIn() ? 0 : 1;
    if (base == 1 && i == 0) return "扫码登录";
    switch (i - base) {
        case 0: return "推荐";
        case 1: return "搜索";
        case 2: return "我的歌单";
        case 3: return "缓存";
        case 4: return "设置";
        default: return "";
    }
}

void Ui::openScreen(int i) {
    int base = api_.loggedIn() ? 0 : 1;
    if (base == 1 && i == 0) {
        doOpenLogin();
        return;
    }
    switch (i - base) {
        case 0:
            screen_ = Screen::Home;
            nav_focus_ = true;
            if (!recommend_loaded_) doRecommend();
            break;
        case 1:
            screen_ = Screen::Search;
            nav_focus_ = false;
            break;
        case 2:
            screen_ = Screen::Playlists;
            nav_focus_ = false;
            doLoadPlaylists();
            break;
        case 3:
            screen_ = Screen::Cache;
            nav_focus_ = false;
            cache_cursor_ = 0;
            break;
        case 4:
            screen_ = Screen::Settings;
            nav_focus_ = false;
            settings_cursor_ = 0;
            break;
        default: break;
    }
}

// ---------------------------------------------------------------------------
// 输入
// ---------------------------------------------------------------------------

void Ui::handleInput() {
    padUpdate(&pad_);
    u64 down = padGetButtonsDown(&pad_);
    u64 held = padGetButtons(&pad_);

    const uint64_t now = svcGetSystemTick();
    const uint64_t freq = armGetSystemTickFreq();
    bool repeat = (now - last_repeat_tick_) > freq / 9;
    bool go_up = (down & HidNpadButton_Up) || ((held & HidNpadButton_Up) && repeat);
    bool go_dn = (down & HidNpadButton_Down) || ((held & HidNpadButton_Down) && repeat);
    bool go_lt = (down & HidNpadButton_Left) || ((held & HidNpadButton_Left) && repeat);
    bool go_rt = (down & HidNpadButton_Right) || ((held & HidNpadButton_Right) && repeat);

    // 全局播放控制
    if (down & HidNpadButton_Plus) player_.togglePause();
    if ((down & HidNpadButton_L) && player_.duration() > 0)
        player_.seek(player_.position() - 10.0);
    if ((down & HidNpadButton_R) && player_.duration() > 0)
        player_.seek(player_.position() + 10.0);
    if (down & HidNpadButton_ZL) player_.adjustVolume(-0.1f);
    if (down & HidNpadButton_ZR) player_.adjustVolume(+0.1f);

    // 左导航
    if (nav_focus_) {
        if (go_up) {
            if (nav_cursor_ > 0) --nav_cursor_;
            last_repeat_tick_ = now;
        }
        if (go_dn) {
            if (nav_cursor_ + 1 < navCount()) ++nav_cursor_;
            last_repeat_tick_ = now;
        }
        if (down & HidNpadButton_A) openScreen(nav_cursor_);
        // 首页按右键进入推荐网格
        if ((down & HidNpadButton_Right) && screen_ == Screen::Home && !recommend_.empty())
            nav_focus_ = false;
    }

    switch (screen_) {
        case Screen::Home: {
            if (!nav_focus_) {
                if (go_lt) {
                    if (recommend_.empty() || rec_cursor_ % kGridCols == 0)
                        nav_focus_ = true;
                    else
                        --rec_cursor_;
                    last_repeat_tick_ = now;
                }
                if (go_rt) {
                    if (rec_cursor_ + 1 < (int)recommend_.size()) ++rec_cursor_;
                    last_repeat_tick_ = now;
                }
                if (go_up && rec_cursor_ - kGridCols >= 0) {
                    rec_cursor_ -= kGridCols;
                    last_repeat_tick_ = now;
                }
                if (go_dn && rec_cursor_ + kGridCols < (int)recommend_.size()) {
                    rec_cursor_ += kGridCols;
                    last_repeat_tick_ = now;
                }
                if ((down & HidNpadButton_A) && rec_cursor_ < (int)recommend_.size())
                    doPlaySong(recommend_[rec_cursor_]);
                if (down & HidNpadButton_Right && recommend_.empty()) nav_focus_ = true;
            }
            break;
        }
        case Screen::Results: {
            if (go_up) {
                if (result_cursor_ > 0) --result_cursor_;
                last_repeat_tick_ = now;
            }
            if (go_dn && result_cursor_ + 1 < (int)results_.size()) {
                ++result_cursor_;
                last_repeat_tick_ = now;
            }
            if (go_lt) nav_focus_ = true;
            if ((down & HidNpadButton_A) && result_cursor_ < (int)results_.size())
                doPlaySong(results_[result_cursor_]);
            break;
        }
        case Screen::Playlists: {
            if (go_up && pl_cursor_ > 0) --pl_cursor_;
            if (go_dn && pl_cursor_ + 1 < (int)playlists_.size()) ++pl_cursor_;
            if (go_up || go_dn) last_repeat_tick_ = now;
            if (go_lt) nav_focus_ = true;
            if ((down & HidNpadButton_A) && pl_cursor_ < (int)playlists_.size())
                doLoadPlaylistSongs(playlists_[pl_cursor_]);
            break;
        }
        case Screen::PlaylistSongs: {
            if (go_up && pl_song_cursor_ > 0) --pl_song_cursor_;
            if (go_dn && pl_song_cursor_ + 1 < (int)pl_songs_.size()) ++pl_song_cursor_;
            if (go_up || go_dn) last_repeat_tick_ = now;
            if (go_lt) nav_focus_ = true;
            if ((down & HidNpadButton_A) && pl_song_cursor_ < (int)pl_songs_.size())
                doPlaySong(pl_songs_[pl_song_cursor_]);
            break;
        }
        case Screen::Cache: {
            const int n = (int)cache_.entries().size();
            if (go_up && cache_cursor_ > 0) --cache_cursor_;
            if (go_dn && cache_cursor_ + 1 < n) ++cache_cursor_;
            if (go_up || go_dn) last_repeat_tick_ = now;
            if (go_lt) nav_focus_ = true;
            if (down & HidNpadButton_X) {
                if (cache_cursor_ < n) {
                    CacheEntry e = cache_.entries()[cache_cursor_];
                    if (e.mid == player_.currentSong().mid && player_.state() != PlayState::Idle) {
                        setStatus("正在播放这首，先换一首再删");
                    } else {
                        cache_.remove(e.mid);
                        cache_.save();
                        if (cache_cursor_ >= (int)cache_.entries().size())
                            cache_cursor_ = std::max(0, (int)cache_.entries().size() - 1);
                        setStatus("已删除：" + (e.name.empty() ? e.mid : e.name));
                    }
                }
            }
            if ((down & HidNpadButton_A) && cache_cursor_ < n) {
                const CacheEntry e = cache_.entries()[cache_cursor_];
                Song s;
                s.mid = e.mid;
                s.name = e.name;
                s.singer = e.singer;
                s.album = e.album;
                s.album_mid = e.album_mid;
                lyric_mid_.clear();
                lyric_ = LyricDoc();
                player_.playFile(cacheAudioPath(e.mid, e.ext), s);
                screen_ = Screen::NowPlaying;
                nav_focus_ = false;
                doLoadLyric(s.mid);
                setStatus("离线播放：" + (e.name.empty() ? e.mid : e.name));
            }
            if (down & HidNpadButton_Y) {
                if (!cache_.entries().empty()) {
                    cache_.clearAudio();
                    cache_.save();
                    cache_cursor_ = 0;
                    setStatus("缓存已清空");
                }
            }
            break;
        }
        case Screen::Settings: {
            if (go_up && settings_cursor_ > 0) --settings_cursor_;
            if (go_dn && settings_cursor_ + 1 < 7) ++settings_cursor_;
            if (go_up || go_dn) last_repeat_tick_ = now;
            if (go_lt) nav_focus_ = true;
            if (down & HidNpadButton_A) {
                switch (settings_cursor_) {
                    case 0: {
                        if (api_.loggedIn()) {
                            api_.logout();
                            api_.saveSession("sdmc:/switch/qqmusic/cookies.txt");
                            recommend_loaded_ = false;
                            recommend_.clear();
                            setStatus("已退出登录");
                        } else {
                            doOpenLogin();
                        }
                        break;
                    }
                    case 1: {
                        Quality q = player_.quality();
                        q = q == Quality::Lossless ? Quality::High
                            : q == Quality::High   ? Quality::Standard
                                                   : Quality::Lossless;
                        player_.setQuality(q);
                        FILE *f = fopen("sdmc:/switch/qqmusic/quality.txt", "wb");
                        if (f) {
                            fprintf(f, "%d", (int)q);
                            fclose(f);
                        }
                        setStatus(std::string("音质：") + qualityLabel(q));
                        break;
                    }
                    case 2:
                        api_.loadSession("sdmc:/switch/qqmusic/cookies.txt");
                        setStatus(api_.loggedIn() ? "cookies.txt 已重新加载"
                                                  : "cookies.txt 里没有有效 cookie");
                        break;
                    case 3:
                        covers_.shutdown();
                        covers_.init(renderer_);
                        setStatus("封面缓存已刷新");
                        break;
                    case 4:
                        setStatus("日志：sdmc:/switch/qqmusic/logs/app.log");
                        break;
                    case 5: {
                        int64_t free_b = diskFreeBytes("sdmc:/");
                        setStatus("SD 剩余 " + sizeText(free_b) + " / 缓存 " +
                                  sizeText(cache_.totalBytes()));
                        break;
                    }
                    case 6: quit_ = true; break;
                    default: break;
                }
            }
            break;
        }
        case Screen::NowPlaying:
        case Screen::Login:
        case Screen::Search:
            if (go_lt) nav_focus_ = true;
            if (screen_ == Screen::Search && (down & HidNpadButton_A)) {
                SwkbdConfig kbd;
                if (R_SUCCEEDED(swkbdCreate(&kbd, 0))) {
                    swkbdConfigMakePresetDefault(&kbd);
                    swkbdConfigSetGuideText(&kbd, "搜索歌曲 / 歌手 / 专辑");
                    char buf[256] = {0};
                    if (keyword_.size() < sizeof(buf))
                        strncpy(buf, keyword_.c_str(), sizeof(buf) - 1);
                    swkbdConfigSetInitialText(&kbd, buf);
                    char out[256] = {0};
                    Result rc = swkbdShow(&kbd, out, sizeof(out));
                    swkbdClose(&kbd);
                    if (R_SUCCEEDED(rc)) {
                        keyword_ = trim(out);
                        if (!keyword_.empty()) doSearch();
                    }
                }
            }
            break;
        default: break;
    }

    // 返回
    if (down & HidNpadButton_B) {
        switch (screen_) {
            case Screen::Home: break;
            case Screen::Results: screen_ = Screen::Search; nav_focus_ = false; break;
            case Screen::PlaylistSongs: screen_ = Screen::Playlists; nav_focus_ = false; break;
            case Screen::NowPlaying:
            case Screen::Settings:
            case Screen::Playlists:
            case Screen::Search:
            case Screen::Cache:
                screen_ = Screen::Home;
                nav_focus_ = true;
                break;
            case Screen::Login:
                screen_ = Screen::Settings;
                nav_focus_ = false;
                break;
        }
    }

    // X：切播放页 / 进设置
    if (down & HidNpadButton_X) {
        if (screen_ != Screen::Cache) {
            if (screen_ == Screen::NowPlaying) {
                screen_ = Screen::Home;
                nav_focus_ = true;
            } else if (player_.state() != PlayState::Idle) {
                screen_ = Screen::NowPlaying;
                nav_focus_ = false;
            } else {
                screen_ = Screen::Settings;
                nav_focus_ = false;
            }
        }
    }

    // Y：刷新 / 重输关键词
    if (down & HidNpadButton_Y) {
        if (screen_ == Screen::Results) {
            screen_ = Screen::Search;
            nav_focus_ = false;
        } else if (screen_ == Screen::Login) {
            doOpenLogin();
        } else if (screen_ == Screen::Playlists) {
            doLoadPlaylists();
        } else if (screen_ == Screen::Home) {
            recommend_loaded_ = false;
            doRecommend();
        }
    }
}

// ---------------------------------------------------------------------------
// 主循环
// ---------------------------------------------------------------------------

void Ui::frame() {
    handleInput();
    pollAsync();
    player_.tick();
    addCacheFromPlayer();
    covers_.pump();

    if (screen_ == Screen::Login && qr_state_ != 2 && !busy_ && nowSeconds() >= qr_next_poll_)
        doPollLogin();

    // 首页第一次进来就把推荐拉起来
    if (screen_ == Screen::Home && !recommend_loaded_ && !busy_ && api_.loggedIn()) {
        recommend_loaded_ = true;
        doRecommend();
    }

    if (screen_ == Screen::NowPlaying) {
        drawNowPlaying();
    } else {
        fillRect(0, 0, kScreenW, kScreenH, kBg);
        drawNav();
        switch (screen_) {
            case Screen::Home: drawHome(); break;
            case Screen::Search: drawSearch(); break;
            case Screen::Results: drawResults(); break;
            case Screen::Playlists: drawPlaylists(); break;
            case Screen::PlaylistSongs: drawPlaylistSongs(); break;
            case Screen::Cache: drawCache(); break;
            case Screen::Login: drawLogin(); break;
            case Screen::Settings: drawSettings(); break;
            default: break;
        }
        drawFooterPlayer();
    }

    drawStatus();
    SDL_RenderPresent(renderer_);
}

// ---------------------------------------------------------------------------
// 复用构件
// ---------------------------------------------------------------------------

void Ui::drawNav() {
    fillRect(0, 0, kNavW, kScreenH, kNav);

    // 图标：绿底圆角 + 音符
    fillRoundRect(20, 24, 40, 40, 12, kAccent);
    fillCircle(36, 46, 9, Color{255, 255, 255});
    fillCircle(36, 46, 5, kAccent);
    fillRect(44, 30, 4, 18, Color{255, 255, 255});
    fillRect(44, 30, 12, 4, Color{255, 255, 255});
    fillRect(52, 30, 4, 10, Color{255, 255, 255});

    text(70, 32, "QQ音乐", kText, font_m_);

    int y = 104;
    for (int i = 0; i < navCount(); ++i) {
        bool sel = nav_focus_ && i == nav_cursor_;
        if (sel) {
            fillRoundRect(14, y, kNavW - 28, 52, 12, kPanelHi);
            fillRoundRect(14, y + 14, 3, 24, 2, kAccent);
        }
        // 高亮当前屏幕对应的导航项（即使焦点在内容区）
        int base = api_.loggedIn() ? 0 : 1;
        int idx = i - base;
        bool active = (base == 0 || i > 0) &&
                      ((screen_ == Screen::Home && idx == 0) ||
                       (screen_ == Screen::Search && idx == 1) ||
                       (screen_ == Screen::Results && idx == 1) ||
                       (screen_ == Screen::Playlists && idx == 2) ||
                       (screen_ == Screen::PlaylistSongs && idx == 2) ||
                       (screen_ == Screen::Cache && idx == 3) ||
                       (screen_ == Screen::Settings && idx == 4) ||
                       (screen_ == Screen::Login && i == 0));

        std::string label = navLabel(i);
        Color c = sel ? kText : (active ? kAccent : kSub);
        text(36, y + 15, label, c, font_m_);
        y += 56;
    }

    // 底部：音量 + 版本
    int by = kScreenH - 96;
    fillRect(24, by - 18, kNavW - 48, 1, kPanelHi);
    char vol[32];
    snprintf(vol, sizeof(vol), "音量 %d%%", (int)(player_.volume() * 100));
    text(24, by, vol, kDim, font_xs_);
    text(24, by + 22, "ZL / ZR 调节", kDim, font_xs_);
    text(24, by + 46, "v0.2.0", kDim, font_xs_);
}

void Ui::drawTopBar(const std::string &title) {
    fillRect(kNavW, 0, kScreenW - kNavW, kTopH, kBg);
    text(kNavW + kPadX, 20, title, kText, font_l_);

    std::string who = api_.loggedIn() ? "已登录" : "未登录";
    Color dot = api_.loggedIn() ? kAccent : kWarn;
    int right = kScreenW - kPadX;
    int tw = textW(who, font_xs_);
    fillCircle(right - tw - 14, 34, 4, dot);
    text(right - tw, 26, who, kSub, font_xs_);
}

void Ui::drawPlayGlyph(int cx, int cy, bool playing) {
    fillCircle(cx, cy, 22, kAccent);
    if (playing) {
        fillRoundRect(cx - 7, cy - 9, 5, 18, 2, Color{12, 12, 14});
        fillRoundRect(cx + 2, cy - 9, 5, 18, 2, Color{12, 12, 14});
    } else {
        // 三角形用逐行填充
        for (int i = 0; i < 16; ++i) {
            int w = 16 - i;
            fillRect(cx - 5 + i, cy - 8 + i / 2, w / 2 + 1, 1, Color{12, 12, 14});
        }
    }
}

void Ui::drawCover(int x, int y, int size, const std::string &key, const std::string &url) {
    if (!key.empty() && !url.empty()) covers_.request(key, url);
    SDL_Texture *tex = key.empty() ? nullptr : covers_.get(key);
    if (tex) {
        SDL_Rect dst{x, y, size, size};
        SDL_RenderCopy(renderer_, tex, nullptr, &dst);
    } else {
        fillRoundRect(x, y, size, size, 6, kPanelHi);
        int cx = x + size / 2, cy = y + size / 2;
        int r = size / 6;
        fillCircle(cx - r / 2, cy + r / 2, r / 2 + 2, kDim);
        fillRect(cx - r / 2 + r / 2 + 2, cy - r, 3, r + r / 2 + 2, kDim);
        fillRect(cx - r / 2 + r / 2 + 2, cy - r, r / 2 + 2, 3, kDim);
    }
}

void Ui::drawStatus() {
    if (status_.empty() || nowSeconds() > status_until_) return;
    int w = textW(status_, font_s_);
    int pad = 22;
    int bw = w + pad * 2;
    if (bw > kScreenW - 80) bw = kScreenW - 80;
    int x = (kScreenW - bw) / 2;
    int y = kScreenH - 150;
    fillRoundRect(x + 2, y + 3, bw, 44, 22, Color{0, 0, 0, 120});
    fillRoundRect(x, y, bw, 44, 22, kPanelHi);
    textClip(x + pad, y + 11, bw - pad * 2, status_, kText, font_s_);
}

void Ui::drawFooterPlayer() {
    int top = kScreenH - kFooterH;
    fillRect(kNavW, top, kScreenW - kNavW, kFooterH, kPanel);
    fillRect(kNavW, top, kScreenW - kNavW, 1, kPanelHi);

    Song s = player_.currentSong();
    bool has = player_.state() != PlayState::Idle;

    // 封面 + 曲名
    int cx = kNavW + 24;
    if (has && !s.album_mid.empty())
        drawCover(cx, top + 18, 56, s.album_mid, QQMusicApi::coverUrl(s.album_mid));
    else
        drawCover(cx, top + 18, 56, "", "");

    std::string name = has ? (s.name.empty() ? "未知曲目" : s.name) : "未在播放";
    std::string singer = has ? s.singer : "选一首歌开始";
    textClip(cx + 72, top + 20, 300, name, has ? kText : kSub, font_s_);
    textClip(cx + 72, top + 46, 300, singer, kSub, font_xs_);

    // 进度
    int bar_x = kNavW + 420;
    int bar_w = 520;
    int bar_y = top + 46;
    fillRoundRect(bar_x, bar_y, bar_w, 4, 2, kPanelHi);
    double pos = player_.position(), dur = player_.duration();
    double ratio = dur > 0 ? pos / dur : 0.0;
    if (ratio < 0) ratio = 0;
    if (ratio > 1) ratio = 1;
    fillRoundRect(bar_x, bar_y, (int)(bar_w * ratio), 4, 2, kAccent);
    fillCircle(bar_x + (int)(bar_w * ratio), bar_y + 2, 5, kAccent);

    text(bar_x, top + 18, formatMs((int64_t)(pos * 1000)), kDim, font_xs_);
    text(bar_x + bar_w - textW(formatMs((int64_t)(dur * 1000)), font_xs_), top + 18,
         formatMs((int64_t)(dur * 1000)), kDim, font_xs_);

    // 控制按钮
    int by = top + 46;
    fillCircle(bar_x + bar_w + 40, by, 14, kPanelHi);
    for (int i = 0; i < 5; ++i) fillRect(bar_x + bar_w + 37 - 6 + i, by - 8 + i, 1, 16 - i * 2, kSub);
    drawPlayGlyph(bar_x + bar_w + 92, by, player_.state() == PlayState::Playing);
    fillCircle(bar_x + bar_w + 144, by, 14, kPanelHi);
    for (int i = 0; i < 5; ++i) fillRect(bar_x + bar_w + 136 + i, by - 8 + i, 1, 16 - i * 2, kSub);

    textClip(bar_x + bar_w + 168, by - 10, 90, qualityLabel(player_.quality()), kDim, font_xs_);
}

// ---------------------------------------------------------------------------
// 首页
// ---------------------------------------------------------------------------

void Ui::drawHome() {
    drawTopBar("推荐");

    int x0 = kNavW + kPadX;
    int y0 = kTopH + 16;
    int w = kScreenW - kNavW - kPadX * 2;

    // 正在播放 / 欢迎卡
    Song s = player_.currentSong();
    bool has = player_.state() != PlayState::Idle;
    fillRoundRect(x0, y0, w, 132, 14, kPanel);
    if (has && !s.album_mid.empty())
        drawCover(x0 + 16, y0 + 14, 104, s.album_mid, QQMusicApi::coverUrl(s.album_mid));
    else
        drawCover(x0 + 16, y0 + 14, 104, "", "");

    textClip(x0 + 140, y0 + 26, w - 300, has ? s.name : "欢迎使用 QQ 音乐", kText, font_l_);
    textClip(x0 + 140, y0 + 66, w - 300, has ? s.singer + " · " + s.album : "扫码登录后可看每日推荐与歌单",
             kSub, font_s_);
    text(x0 + 140, y0 + 96,
         has ? (player_.state() == PlayState::Playing ? "正在播放" : "已暂停") : "ZR 音量 · Plus 暂停 · X 播放页",
         kDim, font_xs_);

    // 右侧按钮提示
    text(x0 + w - 150, y0 + 50, has ? "X 打开播放页" : "设置里扫码登录", kAccent, font_xs_);

    // 每日推荐
    int gy = y0 + 152;
    text(x0, gy, "每日推荐", kText, font_m_);
    std::string hint = recommend_.empty() ? "Y 重新加载" : std::to_string(recommend_.size()) + " 首";
    text(x0 + w - textW(hint, font_xs_), gy + 6, hint, kDim, font_xs_);

    gy += 40;
    if (recommend_.empty()) {
        fillRoundRect(x0, gy, w, 180, 14, kPanelSoft);
        textCenter(x0 + w / 2, gy + 76,
                   api_.loggedIn() ? "正在获取每日推荐…" : "登录后才会有每日推荐", kSub, font_s_);
        return;
    }

    const int card_w = (w - (kGridCols - 1) * kGridGap) / kGridCols;
    const int cover = card_w;
    const int card_h = cover + 46;

    int start = 0;
    int rows = 2;
    int total = (int)recommend_.size();
    int visible = kGridCols * rows;
    if (rec_cursor_ >= start + visible) start = rec_cursor_ - visible + 1;
    if (start > total - 1) start = std::max(0, total - 1);
    start -= start % kGridCols;

    int max_y = kScreenH - kFooterH - 8;
    for (int i = start; i < total && i < start + visible; ++i) {
        int rel = i - start;
        int col = rel % kGridCols;
        int row = rel / kGridCols;
        int cx = x0 + col * (card_w + kGridGap);
        int cy = gy + row * (card_h + 12);
        if (cy + card_h > max_y) break;

        bool sel = !nav_focus_ && i == rec_cursor_;
        if (sel) fillRoundRect(cx - 6, cy - 6, card_w + 12, card_h + 12, 14, kPanelHi);

        SDL_Texture *tex = nullptr;
        if (!recommend_[i].album_mid.empty()) {
            covers_.request(recommend_[i].album_mid,
                            QQMusicApi::coverUrl(recommend_[i].album_mid));
            tex = covers_.get(recommend_[i].album_mid);
        }
        if (tex) {
            SDL_Rect dst{cx, cy, cover, cover};
            SDL_RenderCopy(renderer_, tex, nullptr, &dst);
        } else {
            fillRoundRect(cx, cy, cover, cover, 10, kPanelHi);
            fillCircle(cx + cover / 2, cy + cover / 2, cover / 6, kPanelSoft);
        }
        textClip(cx, cy + cover + 8, card_w, recommend_[i].name, sel ? kText : kText, font_s_);
        textClip(cx, cy + cover + 28, card_w, recommend_[i].singer, kSub, font_xs_);
    }
}

// ---------------------------------------------------------------------------
// 搜索 / 结果
// ---------------------------------------------------------------------------

void Ui::drawSearch() {
    drawTopBar("搜索");

    int x0 = kNavW + kPadX;
    int y0 = kTopH + 28;
    int w = kScreenW - kNavW - kPadX * 2;

    fillRoundRect(x0, y0, w, 62, 31, kPanel);
    fillCircle(x0 + 34, y0 + 31, 11, kDim);
    fillCircle(x0 + 34, y0 + 31, 7, kPanel);
    fillRect(x0 + 41, y0 + 38, 12, 3, kDim);
    textClip(x0 + 62, y0 + 18, w - 180,
             keyword_.empty() ? "搜索歌曲 / 歌手 / 专辑" : keyword_, keyword_.empty() ? kDim : kText,
             font_m_);
    text(x0 + w - 130, y0 + 20, "A 输入关键词", kAccent, font_xs_);

    int ty = y0 + 100;
    text(x0, ty, "提示", kText, font_m_);
    const char *tips[] = {
        "搜索结果里按 A 直接播放，缓存过的歌离线也能放",
        "Plus 暂停 / L R 快退快进 10 秒 / ZL ZR 音量",
        "缓存页可以单首删除，也可以一次清空",
        "如果没有登录，只能在搜索结果里播放免费曲目",
    };
    int yy = ty + 40;
    for (const char *t : tips) {
        fillCircle(x0 + 5, yy + 10, 3, kAccent);
        text(x0 + 20, yy, t, kSub, font_s_);
        yy += 34;
    }
}

void Ui::drawResults() {
    drawTopBar("搜索：" + keyword_);

    int x0 = kNavW + kPadX;
    int y0 = kTopH + 12;
    int w = kScreenW - kNavW - kPadX * 2;
    int list_h = kScreenH - kFooterH - y0 - 12;
    int visible = list_h / kRowH;
    if (visible < 1) visible = 1;

    if (result_cursor_ < result_scroll_) result_scroll_ = result_cursor_;
    if (result_cursor_ >= result_scroll_ + visible) result_scroll_ = result_cursor_ - visible + 1;

    if (results_.empty()) {
        textCenter(kNavW + (kScreenW - kNavW) / 2, y0 + 120, busy_ ? "正在搜索…" : "没有结果",
                   kSub, font_m_);
        return;
    }

    for (int i = result_scroll_; i < (int)results_.size() && i < result_scroll_ + visible; ++i) {
        int ry = y0 + (i - result_scroll_) * kRowH;
        bool sel = !nav_focus_ && i == result_cursor_;
        if (sel) {
            fillRoundRect(x0 - 10, ry, w + 20, kRowH - 8, 10, kPanelHi);
            fillRoundRect(x0 - 10, ry + 12, 3, kRowH - 32, 2, kAccent);
        }

        const Song &s = results_[i];
        int cover = 44;
        if (!s.album_mid.empty())
            drawCover(x0 + 4, ry + 6, cover, s.album_mid, QQMusicApi::coverUrl(s.album_mid));
        else
            drawCover(x0 + 4, ry + 6, cover, "", "");

        textClip(x0 + 62, ry + 8, w - 420, s.name, kText, font_s_);
        textClip(x0 + 62, ry + 32, w - 420, s.singer + " · " + s.album, kSub, font_xs_);

        std::string dur = formatMs(s.duration_ms);
        text(x0 + w - 90, ry + 20, dur, kDim, font_xs_);
        if (s.has_lossless) text(x0 + w - 150, ry + 22, "SQ", kGold, font_xs_);
        if (cache_.has(s.mid)) text(x0 + w - 200, ry + 22, "离线", kAccent, font_xs_);
    }

    std::string foot = std::to_string(result_cursor_ + 1) + " / " +
                       std::to_string(results_.size()) + "   A 播放   ← 返回导航";
    text(x0, kScreenH - kFooterH - 24, foot, kDim, font_xs_);
}

// ---------------------------------------------------------------------------
// 歌单
// ---------------------------------------------------------------------------

void Ui::drawPlaylists() {
    drawTopBar("我的歌单");

    int x0 = kNavW + kPadX;
    int y0 = kTopH + 12;
    int w = kScreenW - kNavW - kPadX * 2;

    if (playlists_.empty()) {
        textCenter(kNavW + (kScreenW - kNavW) / 2, y0 + 120,
                   busy_ ? "正在读取歌单…" : "没有歌单，Y 重新加载", kSub, font_m_);
        return;
    }

    int list_h = kScreenH - kFooterH - y0 - 12;
    int visible = list_h / kRowH;
    int scroll = 0;
    if (pl_cursor_ >= visible) scroll = pl_cursor_ - visible + 1;

    for (int i = scroll; i < (int)playlists_.size() && i < scroll + visible; ++i) {
        int ry = y0 + (i - scroll) * kRowH;
        bool sel = !nav_focus_ && i == pl_cursor_;
        if (sel) {
            fillRoundRect(x0 - 10, ry, w + 20, kRowH - 8, 10, kPanelHi);
            fillRoundRect(x0 - 10, ry + 12, 3, kRowH - 32, 2, kAccent);
        }
        const Playlist &pl = playlists_[i];
        std::string url = QQMusicApi::normalizeCoverUrl(pl.cover, 150);
        if (!url.empty())
            drawCover(x0 + 4, ry + 6, 44, pl.dissid, url);
        else
            drawCover(x0 + 4, ry + 6, 44, "", "");

        textClip(x0 + 62, ry + 8, w - 300, pl.name, kText, font_s_);
        textClip(x0 + 62, ry + 32, w - 300, std::to_string(pl.song_count) + " 首 · " + pl.creator,
                 kSub, font_xs_);
    }
}

void Ui::drawPlaylistSongs() {
    drawTopBar(pl_title_.empty() ? "歌单" : pl_title_);

    int x0 = kNavW + kPadX;
    int y0 = kTopH + 12;
    int w = kScreenW - kNavW - kPadX * 2;
    int list_h = kScreenH - kFooterH - y0 - 12;
    int visible = list_h / kRowH;
    if (visible < 1) visible = 1;

    if (pl_song_cursor_ < pl_song_scroll_) pl_song_scroll_ = pl_song_cursor_;
    if (pl_song_cursor_ >= pl_song_scroll_ + visible)
        pl_song_scroll_ = pl_song_cursor_ - visible + 1;

    if (pl_songs_.empty()) {
        textCenter(kNavW + (kScreenW - kNavW) / 2, y0 + 120,
                   busy_ ? "正在读取…" : "歌单为空", kSub, font_m_);
        return;
    }

    for (int i = pl_song_scroll_; i < (int)pl_songs_.size() && i < pl_song_scroll_ + visible; ++i) {
        int ry = y0 + (i - pl_song_scroll_) * kRowH;
        bool sel = !nav_focus_ && i == pl_song_cursor_;
        if (sel) {
            fillRoundRect(x0 - 10, ry, w + 20, kRowH - 8, 10, kPanelHi);
            fillRoundRect(x0 - 10, ry + 12, 3, kRowH - 32, 2, kAccent);
        }
        const Song &s = pl_songs_[i];
        if (!s.album_mid.empty())
            drawCover(x0 + 4, ry + 6, 44, s.album_mid, QQMusicApi::coverUrl(s.album_mid));
        else
            drawCover(x0 + 4, ry + 6, 44, "", "");

        textClip(x0 + 62, ry + 8, w - 420, s.name, kText, font_s_);
        textClip(x0 + 62, ry + 32, w - 420, s.singer, kSub, font_xs_);
        text(x0 + w - 90, ry + 20, formatMs(s.duration_ms), kDim, font_xs_);
        if (cache_.has(s.mid)) text(x0 + w - 160, ry + 22, "离线", kAccent, font_xs_);
    }
}

// ---------------------------------------------------------------------------
// 缓存页
// ---------------------------------------------------------------------------

void Ui::drawCache() {
    drawTopBar("缓存");

    int x0 = kNavW + kPadX;
    int y0 = kTopH + 12;
    int w = kScreenW - kNavW - kPadX * 2;
    int list_h = kScreenH - kFooterH - y0 - 52;
    int visible = list_h / kRowH;
    if (visible < 1) visible = 1;

    const auto &list = cache_.entries();
    if (cache_cursor_ >= (int)list.size()) cache_cursor_ = std::max(0, (int)list.size() - 1);

    int scroll = 0;
    if (cache_cursor_ >= visible) scroll = cache_cursor_ - visible + 1;

    if (list.empty()) {
        textCenter(kNavW + (kScreenW - kNavW) / 2, y0 + 100, "还没有缓存", kSub, font_m_);
        textCenter(kNavW + (kScreenW - kNavW) / 2, y0 + 140,
                   "播放过的歌会自动存到 sdmc:/switch/qqmusic/cache/audio", kDim, font_s_);
    }

    for (int i = scroll; i < (int)list.size() && i < scroll + visible; ++i) {
        int ry = y0 + (i - scroll) * kRowH;
        bool sel = !nav_focus_ && i == cache_cursor_;
        if (sel) {
            fillRoundRect(x0 - 10, ry, w + 20, kRowH - 8, 10, kPanelHi);
            fillRoundRect(x0 - 10, ry + 12, 3, kRowH - 32, 2, kAccent);
        }
        const CacheEntry &e = list[i];
        std::string url =
            e.album_mid.empty() ? "" : QQMusicApi::coverUrl(e.album_mid);
        if (!url.empty())
            drawCover(x0 + 4, ry + 6, 44, e.album_mid, url);
        else
            drawCover(x0 + 4, ry + 6, 44, "", "");

        textClip(x0 + 62, ry + 8, w - 380, e.name.empty() ? e.mid : e.name, kText, font_s_);
        textClip(x0 + 62, ry + 32, w - 380, e.singer + " · " + e.album, kSub, font_xs_);
        text(x0 + w - 210, ry + 22, qualityLabelInt(e.quality), kGold, font_xs_);
        text(x0 + w - 150, ry + 22, sizeText(e.bytes), kDim, font_xs_);
        text(x0 + w - 66, ry + 22, e.ext == "flac" ? "FLAC" : "MP3", kDim, font_xs_);
    }

    // 底部统计
    int64_t free_b = diskFreeBytes("sdmc:/");
    std::string stat = "共 " + std::to_string(list.size()) + " 首 · " +
                       sizeText(cache_.totalBytes()) + " · SD 剩余 " + sizeText(free_b);
    text(x0, kScreenH - kFooterH - 74, stat, kSub, font_s_);
    text(x0, kScreenH - kFooterH - 44, "A 离线播放   X 删除选中   Y 清空全部   ← 返回导航", kDim, font_xs_);
}

// ---------------------------------------------------------------------------
// 登录
// ---------------------------------------------------------------------------

void Ui::drawLogin() {
    fillRect(0, 0, kScreenW, kScreenH, kBg);
    fillRect(0, 0, kScreenW, 4, kAccent);

    text(kPadX, 56, "扫码登录", kText, font_xl_);
    text(kPadX, 118, "用手机 QQ 扫右侧二维码，和登录 QQ 音乐 App 一样", kSub, font_s_);

    // 二维码
    int qx = 96, qy = 190, qs = 340;
    fillRoundRect(qx - 16, qy - 16, qs + 32, qs + 32, 20, Color{250, 250, 252});
    if (qr_dim_ > 0 && !qr_rgba_.empty()) {
        SDL_Texture *tex =
            SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC,
                              qr_dim_, qr_dim_);
        if (tex) {
            SDL_UpdateTexture(tex, nullptr, qr_rgba_.data(), qr_dim_ * 4);
            SDL_Rect dst{qx, qy, qs, qs};
            SDL_RenderCopy(renderer_, tex, nullptr, &dst);
            SDL_DestroyTexture(tex);
        }
    } else {
        textCenter(qx + qs / 2, qy + qs / 2 - 12, busy_ ? "正在获取二维码…" : "初始化中…", kSub,
                   font_s_);
    }

    // 右侧状态
    int tx = 520;
    const char *state_txt = "等待扫码";
    Color state_col = kSub;
    if (qr_state_ == 1) {
        state_txt = "已扫码，请在手机上确认";
        state_col = kAccent;
    } else if (qr_state_ == 2) {
        state_txt = "登录成功";
        state_col = kAccent;
    } else if (qr_state_ == 3) {
        state_txt = "二维码已过期";
        state_col = kWarn;
    }
    fillRoundRect(tx, 190, 640, 88, 14, kPanel);
    fillCircle(tx + 32, 234, 6, state_col);
    text(tx + 52, 216, state_txt, state_col, font_m_);
    text(tx + 52, 246, status_.empty() ? "打开手机 QQ → 扫一扫" : status_, kSub, font_xs_);

    const char *steps[] = {
        "1  手机 QQ 右上角 “+” → 扫一扫",
        "2  对着左侧二维码扫描",
        "3  手机上点“确认登录”，Switch 会自动跳回首页",
        "",
        "登录后 cookie 存在 sdmc:/switch/qqmusic/cookies.txt，下次免登录",
        "备用登录：把 qm_keyst 写进 cookies.txt 后到设置页点“重新加载”",
    };
    int sy = 320;
    for (const char *s : steps) {
        if (*s) text(tx, sy, s, kSub, font_s_);
        sy += 38;
    }

    text(tx, 600, "Y 刷新二维码      B 返回设置", kDim, font_xs_);
}

// ---------------------------------------------------------------------------
// 设置
// ---------------------------------------------------------------------------

void Ui::drawSettings() {
    drawTopBar("设置");

    int x0 = kNavW + kPadX;
    int y0 = kTopH + 16;
    int w = kScreenW - kNavW - kPadX * 2;

    struct Item {
        std::string label;
        std::string value;
    };
    std::vector<Item> items;
    items.push_back({"账号", api_.loggedIn() ? "已登录（A 退出登录）" : "未登录（A 扫码登录）"});
    items.push_back({"音质", qualityLabel(player_.quality()) + "（三档都走 MP3/FLAC 直链）"});
    items.push_back({"重新加载 cookies.txt", "手填 qm_keyst 的兜底通道"});
    items.push_back({"刷新封面缓存", "清掉内存里的封面纹理"});
    items.push_back({"日志位置", "sdmc:/switch/qqmusic/logs/app.log"});
    items.push_back({"存储信息", "缓存与 SD 剩余空间"});
    items.push_back({"退出程序", "回到 hbmenu"});

    for (int i = 0; i < (int)items.size(); ++i) {
        int ry = y0 + i * 68;
        bool sel = !nav_focus_ && i == settings_cursor_;
        fillRoundRect(x0, ry, w, 60, 12, sel ? kPanelHi : kPanelSoft);
        if (sel) fillRoundRect(x0, ry + 16, 3, 28, 2, kAccent);
        text(x0 + 26, ry + 18, items[i].label, kText, font_s_);
        textClip(x0 + 300, ry + 20, w - 340, items[i].value, kSub, font_xs_);
    }

    text(x0, y0 + 7 * 68 + 8, "A 执行   ↑↓ 选择   B 返回首页   X 播放页", kDim, font_xs_);
}

// ---------------------------------------------------------------------------
// 播放页
// ---------------------------------------------------------------------------

void Ui::drawNowPlaying() {
    fillVGradient(0, 0, kScreenW, kScreenH, Color{18, 34, 28}, Color{9, 9, 11});
    fillRect(0, 0, kScreenW, 3, kAccent);
    text(kPadX, 34, "正在播放", kSub, font_xs_);
    text(kScreenW - kPadX - textW("X 返回", font_xs_), 34, "X 返回", kDim, font_xs_);

    Song s = player_.currentSong();

    // 封面
    int cover = 320;
    int cx = 80, cy = 96;
    if (!s.album_mid.empty())
        drawCover(cx, cy, cover, s.album_mid, QQMusicApi::coverUrl(s.album_mid));
    else
        drawCover(cx, cy, cover, "", "");
    // 封面下方一点投影
    fillRect(cx, cy + cover, cover, 1, kPanelHi);

    textClip(cx, cy + cover + 28, cover + 60, s.name.empty() ? "未在播放" : s.name, kText, font_l_);
    textClip(cx, cy + cover + 70, cover + 60, s.singer, kSub, font_s_);
    textClip(cx, cy + cover + 100, cover + 60, s.album, kDim, font_xs_);

    // 进度 + 控制
    int bar_x = cx, bar_w = cover;
    int bar_y = cy + cover + 146;
    double pos = player_.position(), dur = player_.duration();
    double ratio = dur > 0 ? pos / dur : 0.0;
    if (ratio < 0) ratio = 0;
    if (ratio > 1) ratio = 1;
    fillRoundRect(bar_x, bar_y, bar_w, 5, 3, kPanelHi);
    fillRoundRect(bar_x, bar_y, (int)(bar_w * ratio), 5, 3, kAccent);
    fillCircle(bar_x + (int)(bar_w * ratio), bar_y + 2, 6, kAccent);
    text(bar_x, bar_y + 14, formatMs((int64_t)(pos * 1000)), kDim, font_xs_);
    text(bar_x + bar_w - textW(formatMs((int64_t)(dur * 1000)), font_xs_), bar_y + 14,
         formatMs((int64_t)(dur * 1000)), kDim, font_xs_);

    drawPlayGlyph(cx + cover / 2, bar_y + 66, player_.state() == PlayState::Playing);
    text(cx + cover / 2 - 60, bar_y + 100, qualityLabel(player_.quality()),
         kAccent, font_xs_);
    if (player_.currentIsCached()) text(cx + cover / 2 + 20, bar_y + 100, "离线", kDim, font_xs_);

    // 歌词
    int lx = 520, lw = kScreenW - lx - 80;
    fillRoundRect(lx - 24, 60, lw + 48, kScreenH - 120, 18, Color{0, 0, 0, 70});
    if (lyric_.lines.empty()) {
        textCenter(lx + lw / 2, 320, busy_ ? "正在获取歌词…" : "暂无歌词", kDim, font_s_);
    } else {
        int cur = lyric_.timed ? lyric_.indexAt(pos) : -1;
        int cy0 = 300;
        int spacing = 46;
        for (int i = 0; i < (int)lyric_.lines.size(); ++i) {
            int off = i - (cur < 0 ? 0 : cur);
            if (off < -4 || off > 6) continue;
            int y = cy0 + off * spacing;
            Color c = off == 0 ? kAccent : (abs(off) == 1 ? kText : kDim);
            TTF_Font *f = off == 0 ? font_m_ : font_s_;
            std::string t = lyric_.lines[i].text;
            std::string tr = lyric_.lines[i].translation;
            if (off == 0) {
                textCenter(lx + lw / 2, y, t, c, f);
                if (!tr.empty()) textCenter(lx + lw / 2, y + 28, tr, kSub, font_xs_);
            } else {
                textCenter(lx + lw / 2, y, t, c, f);
            }
        }
        text(lx, kScreenH - 100, "L R 快退快进 10 秒   ZL ZR 音量   Plus 暂停", kDim, font_xs_);
    }
}

} // namespace qqm
