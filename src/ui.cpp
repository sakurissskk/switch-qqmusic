#include "ui.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <tuple>

#include "image.hpp"
#include "util.hpp"

namespace qqm {

namespace {

const Color kBg{16, 16, 18};
const Color kPanel{26, 26, 30};
const Color kPanelHi{40, 40, 46};
const Color kAccent{31, 196, 126};
const Color kText{236, 236, 242};
const Color kSub{140, 142, 152};
const Color kWarn{230, 90, 90};
const Color kGold{226, 180, 78};

constexpr int kFooterH = 96;
constexpr int kRowH = 46;
constexpr int kListTop = 100;
constexpr int kPad = 32;

int measureFont(TTF_Font *font, const std::string &s) {
    int w = 0, h = 0;
    if (font && !s.empty() && TTF_SizeUTF8(font, s.c_str(), &w, &h) == 0) return w;
    return 0;
}

// 把 URL/文本按像素宽度裁到 max_w，超出补省略号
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
    if (TTF_Init() != 0) {
        logf("[ui] TTF_Init failed: %s", TTF_GetError());
    }

    window_ = SDL_CreateWindow("QQMusic", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, kScreenW,
                              kScreenH, SDL_WINDOW_SHOWN);
    if (!window_) {
        logf("[ui] CreateWindow failed: %s", SDL_GetError());
        return false;
    }
    renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer_) renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
    if (!renderer_) {
        logf("[ui] CreateRenderer failed: %s", SDL_GetError());
        return false;
    }
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);

    // 系统自带中文字体，省下 romfs 里 8 MB 字体文件
    if (R_SUCCEEDED(plGetSharedFontByType(&pl_font_, PlSharedFontType_ChineseSimplified))) {
        auto open = [&](int pt) -> TTF_Font * {
            SDL_RWops *rw = SDL_RWFromConstMem(pl_font_.address, (int)pl_font_.size);
            if (!rw) return nullptr;
            return TTF_OpenFontRW(rw, 1, pt);
        };
        font_s_ = open(18);
        font_m_ = open(24);
        font_l_ = open(30);
        font_xl_ = open(46);
        logf("[ui] shared font: %s", font_s_ ? "ok" : "fail");
    }
    if (!font_s_) {
        logf("[ui] 共享字体不可用，文字会缺字");
        font_s_ = font_m_ = font_l_ = font_xl_ = nullptr;
    }

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad_);
    hidInitializeTouchScreen();

    player_.init(&http_);
    api_.loadSession("sdmc:/switch/qqmusic/cookies.txt");

    // 音质设置
    FILE *f = fopen("sdmc:/switch/qqmusic/quality.txt", "rb");
    if (f) {
        char buf[16] = {0};
        if (fgets(buf, sizeof(buf), f)) {
            int q = atoi(buf);
            if (q >= 0 && q <= 2) player_.setQuality((Quality)q);
        }
        fclose(f);
    }

    logf("[ui] init ok, loggedIn=%d", (int)api_.loggedIn());
    return true;
}

void Ui::shutdown() {
    player_.shutdown();
    if (thread_open_) {
        threadWaitForExit(&async_thread_);
        threadClose(&async_thread_);
        thread_open_ = false;
    }
    if (font_s_) TTF_CloseFont(font_s_);
    if (font_m_) TTF_CloseFont(font_m_);
    if (font_l_) TTF_CloseFont(font_l_);
    if (font_xl_) TTF_CloseFont(font_xl_);
    font_s_ = font_m_ = font_l_ = font_xl_ = nullptr;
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
    SDL_Rect r{x, y, w, h};
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    SDL_RenderFillRect(renderer_, &r);
}

void Ui::borderRect(int x, int y, int w, int h, Color c) {
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    SDL_Rect r{x, y, w, h};
    SDL_RenderDrawRect(renderer_, &r);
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

void Ui::setStatus(const std::string &s, double seconds) {
    status_ = s;
    status_until_ = nowSeconds() + seconds;
    logf("[ui] %s", s.c_str());
}

// ---------------------------------------------------------------------------
// 后台任务
// ---------------------------------------------------------------------------

void Ui::launch(TaskKind kind, const std::string &param, const Song *song) {
    if (busy_) {
        setStatus("上一个操作还没完成");
        return;
    }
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
    // cpuid 必须给 -2（不绑定核心），原值 3 是系统保留核，
    // 应用创建线程会被内核拒绝，于是 threadCreate/threadStart 直接失败。
    Result rc = threadCreate(&async_thread_, &Ui::taskEntry, ctx, nullptr,
                             512 * 1024, 0x2C, -2);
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
        case kTaskSearch:
            a.ok = self->api_.search(param, 1, 40, a.songs, a.error);
            break;
        case kTaskPlaylists:
            a.ok = self->api_.myPlaylists(a.playlists, a.error);
            break;
        case kTaskPlaylistSongs:
            a.ok = self->api_.playlistSongs(param, a.songs, a.error);
            break;
        case kTaskRecommend:
            a.ok = self->api_.dailyRecommend(a.songs, a.error);
            break;
        case kTaskQrCreate: {
            // ptqrshow 直接返回 PNG，这里要的是"二维码内容"用于自绘。
            // 但 ptlogin2 不给内容，只能把 PNG 原样解码 —— 我们在 romfs 里放了 stb_image，
            // 解码后转成 RGBA 交给绘制层。
            std::vector<unsigned char> png;
            a.ok = self->api_.qrCreate(png, a.qr_sig, &a.error);
            if (a.ok) {
                a.ok = decodePngToRgba(png, a.qr_rgba, a.qr_dim);
                if (!a.ok)
                    a.error = "二维码图片解码失败（不是 PNG？" +
                              std::to_string(png.size()) + " 字节）";
            }
            break;
        }
        case kTaskQrCheck:
            a.qr_state = self->api_.qrCheck(param);
            a.ok = true;
            break;
        case kTaskLyric:
            a.ok = self->api_.lyric(param, a.lyric);
            break;
        case kTaskSongUrl:
            a.url = self->api_.songUrl(a.url_song, self->player_.quality());
            a.ok = a.url.ok();
            if (!a.url.ok()) a.error = a.url.error;
            break;
        default:
            break;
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
                setStatus(pl_title_ + "：" + std::to_string(pl_songs_.size()) + " 首");
            } else {
                setStatus(async_.error.empty() ? "歌单读取失败" : async_.error);
            }
            break;

        case kTaskRecommend:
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
            if (qr_state_ == 2) {
                api_.saveSession("sdmc:/switch/qqmusic/cookies.txt");
                setStatus("登录成功");
                screen_ = Screen::Home;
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

        default:
            break;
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
        screen_ = Screen::Settings;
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

    // 先看缓存
    const char *exts[] = {".flac", ".mp3"};
    for (const char *ext : exts) {
        std::string path = std::string("sdmc:/switch/qqmusic/cache/") + song.mid + ext;
        FILE *f = fopen(path.c_str(), "rb");
        if (f) {
            fclose(f);
            lyric_mid_.clear();
            lyric_ = LyricDoc();
            player_.playFile(path, song);
            screen_ = Screen::NowPlaying;
            doLoadLyric(song.mid);
            setStatus("本地缓存播放");
            return;
        }
    }

    launch(kTaskSongUrl, "", &song);
}

void Ui::doOpenLogin() {
    screen_ = Screen::Login;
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
    // 歌词不是关键路径：用主线程同步取，失败就静默
    // （避免再占一个后台线程槽；歌词接口很快，通常 < 300 ms）
    LyricDoc doc;
    if (api_.lyric(mid, doc)) {
        lyric_ = doc;
    }
}

void Ui::doRecommend() {
    launch(kTaskRecommend);
}

// ---------------------------------------------------------------------------
// 输入
// ---------------------------------------------------------------------------

void Ui::handleInput() {
    padUpdate(&pad_);
    u64 down = padGetButtonsDown(&pad_);
    u64 held = padGetButtons(&pad_);

    // 手柄重复：按住上下时每 8 帧滚一格
    const uint64_t now = svcGetSystemTick();
    const uint64_t freq = armGetSystemTickFreq();
    bool repeat = (now - last_repeat_tick_) > freq / 8;

    int *cursor = nullptr;
    int *scroll = nullptr;
    size_t count = 0;
    switch (screen_) {
        case Screen::Home:
            cursor = &home_cursor_;
            count = 5;
            break;
        case Screen::Results:
            cursor = &result_cursor_;
            scroll = &result_scroll_;
            count = results_.size();
            break;
        case Screen::Playlists:
            cursor = &pl_cursor_;
            count = playlists_.size();
            break;
        case Screen::PlaylistSongs:
            cursor = &pl_song_cursor_;
            scroll = &pl_song_scroll_;
            count = pl_songs_.size();
            break;
        case Screen::Settings:
            cursor = &settings_cursor_;
            count = 6;
            break;
        case Screen::NowPlaying:
            cursor = &rec_cursor_;   // 播放页没有列表，但保留重复逻辑
            break;
        default:
            break;
    }

    if (cursor && ((down & HidNpadButton_Down) || ((held & HidNpadButton_Down) && repeat))) {
        if (!(held & HidNpadButton_Down) || repeat) {
            if (count == 0 || *cursor + 1 < (int)count) ++*cursor;
            last_repeat_tick_ = now;
        }
    }
    if (cursor && ((down & HidNpadButton_Up) || ((held & HidNpadButton_Up) && repeat))) {
        if (*cursor > 0) --*cursor;
        last_repeat_tick_ = now;
    }

    // 可视区域滚动
    if (scroll) {
        int visible = (kScreenH - kListTop - kFooterH) / kRowH;
        if (*cursor < *scroll) *scroll = *cursor;
        if (*cursor >= *scroll + visible) *scroll = *cursor - visible + 1;
        if (*scroll < 0) *scroll = 0;
    }

    // 播放控制（全局）
    if (down & HidNpadButton_Plus) {
        player_.togglePause();
    }
    if ((down & HidNpadButton_L) && player_.duration() > 0) {
        player_.seek(player_.position() - 10.0);
    }
    if ((down & HidNpadButton_R) && player_.duration() > 0) {
        player_.seek(player_.position() + 10.0);
    }
    if (down & HidNpadButton_ZL) player_.adjustVolume(-0.1f);
    if (down & HidNpadButton_ZR) player_.adjustVolume(+0.1f);

    // 退出
    if (screen_ == Screen::Home && (down & HidNpadButton_Plus) && home_cursor_ == 4) {
        // 由 A 处理，这里不重复
    }

    // 确认
    if (down & HidNpadButton_A) {
        switch (screen_) {
            case Screen::Home:
                if (home_cursor_ == 0) {
                    if (player_.state() != PlayState::Idle) {
                        screen_ = Screen::NowPlaying;
                    } else {
                        setStatus("还没在播放");
                    }
                } else if (home_cursor_ == 1) {
                    doOpenLogin();
                } else if (home_cursor_ == 2) {
                    doRecommend();
                } else if (home_cursor_ == 3) {
                    doLoadPlaylists();
                } else if (home_cursor_ == 4) {
                    quit_ = true;
                }
                break;

            case Screen::Search:
                if (home_cursor_ == 0) {
                    // 触发系统软键盘
                    SwkbdConfig kbd;
                    if (R_SUCCEEDED(swkbdCreate(&kbd, 0))) {
                        swkbdConfigMakePresetDefault(&kbd);
                        swkbdConfigSetGuideText(&kbd, "搜索歌曲 / 歌手 / 专辑");
                        char buf[256] = {0};
                        if (keyword_.size() < sizeof(buf)) {
                            strncpy(buf, keyword_.c_str(), sizeof(buf) - 1);
                        }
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

            case Screen::Results:
                if (!results_.empty() && result_cursor_ < (int)results_.size()) {
                    doPlaySong(results_[result_cursor_]);
                }
                break;

            case Screen::Playlists:
                if (!playlists_.empty() && pl_cursor_ < (int)playlists_.size()) {
                    doLoadPlaylistSongs(playlists_[pl_cursor_]);
                }
                break;

            case Screen::PlaylistSongs:
                if (!pl_songs_.empty() && pl_song_cursor_ < (int)pl_songs_.size()) {
                    doPlaySong(pl_songs_[pl_song_cursor_]);
                }
                break;

            case Screen::Login:
                break;

            case Screen::Settings:
                if (settings_cursor_ == 0) {
                    doOpenLogin();
                } else if (settings_cursor_ == 1) {
                    // 音质切档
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
                } else if (settings_cursor_ == 2) {
                    if (api_.loggedIn()) {
                        api_.logout();
                        api_.saveSession("sdmc:/switch/qqmusic/cookies.txt");
                        setStatus("已退出登录");
                    } else {
                        setStatus("当前未登录");
                    }
                } else if (settings_cursor_ == 3) {
                    // 重新加载 cookies.txt（手填 qm_keyst 的兜底）
                    api_.loadSession("sdmc:/switch/qqmusic/cookies.txt");
                    setStatus(api_.loggedIn() ? "cookies.txt 已重新加载" : "cookies.txt 里没有有效 cookie");
                } else if (settings_cursor_ == 4) {
                    setStatus("日志：sdmc:/switch/qqmusic/logs/app.log");
                } else if (settings_cursor_ == 5) {
                    quit_ = true;
                }
                break;

            default:
                break;
        }
    }

    // 返回
    if (down & HidNpadButton_B) {
        switch (screen_) {
            case Screen::Home:
                break;
            case Screen::NowPlaying:
            case Screen::Settings:
            case Screen::Playlists:
            case Screen::Search:
                screen_ = Screen::Home;
                break;
            case Screen::Results:
                screen_ = Screen::Search;
                break;
            case Screen::PlaylistSongs:
                screen_ = Screen::Playlists;
                break;
            case Screen::Login:
                screen_ = Screen::Settings;
                break;
            default:
                break;
        }
    }

    // Y：搜索结果页重新拉起键盘；登录页刷新二维码
    if (down & HidNpadButton_Y) {
        if (screen_ == Screen::Results) {
            screen_ = Screen::Search;
        } else if (screen_ == Screen::Login) {
            doOpenLogin();
        }
    }

    // X：进设置
    if (down & HidNpadButton_X) {
        screen_ = Screen::Settings;
        settings_cursor_ = 0;
    }
}

// ---------------------------------------------------------------------------
// 主循环
// ---------------------------------------------------------------------------

void Ui::frame() {
    handleInput();
    pollAsync();
    player_.tick();

    // 登录轮询
    if (screen_ == Screen::Login && qr_state_ != 2 && !busy_ && nowSeconds() >= qr_next_poll_) {
        doPollLogin();
    }

    clear(kBg);

    switch (screen_) {
        case Screen::Home: drawHome(); break;
        case Screen::Search: drawSearch(); break;
        case Screen::Results: drawResults(); break;
        case Screen::Playlists: drawPlaylists(); break;
        case Screen::PlaylistSongs: drawPlaylistSongs(); break;
        case Screen::NowPlaying: drawNowPlaying(); break;
        case Screen::Login: drawLogin(); break;
        case Screen::Settings: drawSettings(); break;
    }

    if (screen_ != Screen::Login) drawFooter();
    drawStatus();

    SDL_RenderPresent(renderer_);
}

// ---------------------------------------------------------------------------
// 各屏绘制
// ---------------------------------------------------------------------------

void Ui::drawChrome(const std::string &title, const std::string &hint) {
    fillRect(0, 0, kScreenW, 64, kPanel);
    fillRect(0, 63, kScreenW, 1, kPanelHi);
    text(kPad, 16, title, kText, font_l_);
    if (!hint.empty()) {
        int w = textW(hint, font_s_);
        text(kScreenW - kPad - w, 24, hint, kSub, font_s_);
    }
}

void Ui::drawHome() {
    drawChrome("QQ 音乐", "A 进入  X 设置  + 暂停/继续");

    const char *items[] = {"正在播放", "QQ 扫码登录", "每日推荐", "我的歌单", "退出"};
    int y = 130;
    for (int i = 0; i < 5; ++i) {
        bool sel = (i == home_cursor_);
        if (sel) {
            fillRect(kPad - 8, y - 8, kScreenW - kPad * 2 + 16, 60, kPanelHi);
            fillRect(kPad - 8, y - 8, 4, 60, kAccent);
        }
        text(kPad + 12, y, items[i], sel ? kText : kSub, font_l_);
        y += 72;
    }

    // 右侧信息区
    int bx = 760;
    int by = 130;
    fillRect(bx, by, 460, 260, kPanel);
    text(bx + 24, by + 20, "账户", kSub, font_s_);
    text(bx + 24, by + 52, api_.loggedIn() ? ("已登录 " + api_.uin()) : "未登录",
         api_.loggedIn() ? kAccent : kWarn, font_m_);
    text(bx + 24, by + 100, "音质", kSub, font_s_);
    text(bx + 24, by + 132, qualityLabel(player_.quality()), kText, font_m_);
    text(bx + 24, by + 180, "缓存目录", kSub, font_s_);
    text(bx + 24, by + 208, "sdmc:/switch/qqmusic/cache", kSub, font_s_);
}

void Ui::drawSearch() {
    drawChrome("搜索", "A 打开键盘  B 返回");

    fillRect(kPad, 140, kScreenW - kPad * 2, 72, kPanel);
    text(kPad + 20, 162, keyword_.empty() ? "（未输入关键词，按 A 打开键盘）" : keyword_.c_str(),
         keyword_.empty() ? kSub : kText, font_l_);

    if (!keyword_.empty()) {
        text(kPad, 236, "按 A 重新编辑，或按 Y 直接搜索", kSub, font_s_);
    }
}

void Ui::drawResults() {
    drawChrome("搜索结果：" + keyword_, "A 播放  Y 改关键词  B 返回");

    if (results_.empty()) {
        text(kPad, 140, "没有结果", kSub, font_m_);
        return;
    }

    int visible = (kScreenH - kListTop - kFooterH) / kRowH;
    int end = std::min<int>((int)results_.size(), result_scroll_ + visible);

    for (int i = result_scroll_; i < end; ++i) {
        const Song &s = results_[i];
        int y = kListTop + (i - result_scroll_) * kRowH;
        bool sel = (i == result_cursor_);
        if (sel) {
            fillRect(kPad - 8, y - 4, kScreenW - kPad * 2 + 16, kRowH - 4, kPanelHi);
            fillRect(kPad - 8, y - 4, 3, kRowH - 4, kAccent);
        }
        std::string name = s.name;
        clipText(font_m_, name, 640);
        text(kPad + 12, y, name, sel ? kText : Color{210, 210, 216}, font_m_);

        std::string sub = s.singer;
        if (!s.album.empty()) sub += " · " + s.album;
        clipText(font_s_, sub, 480);
        text(kPad + 680, y + 4, sub, kSub, font_s_);

        std::string dur = formatMs(s.duration_ms);
        text(kScreenW - kPad - 220, y + 4, dur, kSub, font_s_);

        if (s.has_lossless) text(kScreenW - kPad - 90, y + 4, "SQ", kGold, font_s_);
        if (s.pay_play) text(kScreenW - kPad - 60, y + 4, "VIP", kWarn, font_s_);
    }
}

void Ui::drawPlaylists() {
    drawChrome("我的歌单", "A 进入  B 返回");

    if (playlists_.empty()) {
        text(kPad, 140, "暂无歌单（未登录或没有自建歌单）", kSub, font_m_);
        return;
    }
    for (size_t i = 0; i < playlists_.size() && i < 12; ++i) {
        int y = kListTop + (int)i * kRowH;
        bool sel = ((int)i == pl_cursor_);
        if (sel) {
            fillRect(kPad - 8, y - 4, kScreenW - kPad * 2 + 16, kRowH - 4, kPanelHi);
            fillRect(kPad - 8, y - 4, 3, kRowH - 4, kAccent);
        }
        text(kPad + 12, y, playlists_[i].name, sel ? kText : Color{210, 210, 216}, font_m_);
        std::string meta = std::to_string((long long)playlists_[i].song_count) + " 首";
        text(kScreenW - kPad - 120, y + 2, meta, kSub, font_s_);
    }
}

void Ui::drawPlaylistSongs() {
    drawChrome(pl_title_.empty() ? "歌单" : pl_title_, "A 播放  B 返回");

    if (pl_songs_.empty()) {
        text(kPad, 140, "空歌单", kSub, font_m_);
        return;
    }
    int visible = (kScreenH - kListTop - kFooterH) / kRowH;
    int end = std::min<int>((int)pl_songs_.size(), pl_song_scroll_ + visible);
    for (int i = pl_song_scroll_; i < end; ++i) {
        const Song &s = pl_songs_[i];
        int y = kListTop + (i - pl_song_scroll_) * kRowH;
        bool sel = (i == pl_song_cursor_);
        if (sel) {
            fillRect(kPad - 8, y - 4, kScreenW - kPad * 2 + 16, kRowH - 4, kPanelHi);
            fillRect(kPad - 8, y - 4, 3, kRowH - 4, kAccent);
        }
        std::string name = s.name;
        clipText(font_m_, name, 640);
        text(kPad + 12, y, name, sel ? kText : Color{210, 210, 216}, font_m_);
        std::string sub = s.singer;
        clipText(font_s_, sub, 460);
        text(kPad + 680, y + 4, sub, kSub, font_s_);
        text(kScreenW - kPad - 220, y + 4, formatMs(s.duration_ms), kSub, font_s_);
    }
}

void Ui::drawNowPlaying() {
    Song s = player_.currentSong();

    fillRect(0, 0, kScreenW, kScreenH, kBg);

    // 顶部歌曲信息
    text(kPad, 40, s.name.empty() ? "未知曲目" : s.name, kText, font_xl_);
    text(kPad, 100, s.singer, kSub, font_m_);

    // 进度条
    int bar_x = kPad;
    int bar_y = 180;
    int bar_w = 560;
    fillRect(bar_x, bar_y, bar_w, 4, kPanelHi);
    double dur = player_.duration();
    double pos = player_.position();
    double ratio = dur > 0 ? pos / dur : 0.0;
    if (ratio > 1.0) ratio = 1.0;
    fillRect(bar_x, bar_y, (int)(bar_w * ratio), 4, kAccent);
    fillRect(bar_x + (int)(bar_w * ratio) - 6, bar_y - 6, 12, 16, kText);

    text(bar_x, bar_y + 16, formatMs((int64_t)(pos * 1000)), kSub, font_s_);
    std::string dstr = formatMs((int64_t)(dur * 1000));
    text(bar_x + bar_w - textW(dstr, font_s_), bar_y + 16, dstr, kSub, font_s_);

    // 状态
    const char *state_str = "停止";
    switch (player_.state()) {
        case PlayState::Loading: state_str = "缓冲中…"; break;
        case PlayState::Playing: state_str = "播放中"; break;
        case PlayState::Paused: state_str = "已暂停"; break;
        case PlayState::Finished: state_str = "已结束"; break;
        case PlayState::Error: state_str = "出错"; break;
        default: break;
    }
    text(bar_x, bar_y + 60, state_str, player_.hasError() ? kWarn : kSub, font_s_);
    if (player_.hasError()) {
        std::string err = player_.error();
        clipText(font_s_, err, 540);
        text(bar_x + 100, bar_y + 60, err, kWarn, font_s_);
    }

    std::string vol = "音量 " + std::to_string((int)(player_.volume() * 100)) + "%  ZL/ZR";
    text(bar_x, bar_y + 96, vol, kSub, font_s_);

    // 右侧歌词
    int lx = 660;
    int ly = 60;
    fillRect(lx - 24, ly - 24, kScreenW - lx, kScreenH - 160, kPanel);

    if (lyric_.lines.empty()) {
        text(lx, ly + 20, lyric_mid_.empty() ? "（未取歌词）" : "（无歌词 / 加载中）", kSub, font_m_);
    } else {
        int cur = lyric_.indexAt(pos);
        for (int i = cur - 2; i <= cur + 6; ++i) {
            if (i < 0 || i >= (int)lyric_.lines.size()) continue;
            const LyricLine &line = lyric_.lines[i];
            int y = ly + 30 + (i - (cur - 2)) * 44;
            if (y < ly - 10 || y > kScreenH - 150) continue;
            bool hi = (i == cur);
            textClip(lx, y, kScreenW - lx - 48, line.text, hi ? kText : kSub,
                     hi ? font_l_ : font_m_);
            if (!line.translation.empty() && hi && y + 34 < kScreenH - 150) {
                textClip(lx, y + 34, kScreenW - lx - 48, line.translation, kSub, font_s_);
            }
        }
    }

    // 底部提示
    text(kPad, kScreenH - 44, "B 返回  + 暂停/继续  L/R 快退快进 10 秒", kSub, font_s_);
}

void Ui::drawLogin() {
    drawChrome("QQ 扫码登录", "Y 刷新二维码  B 返回");

    int x = 120, y = 110;
    fillRect(x, y, 520, 520, Color{255, 255, 255});

    if (qr_rgba_.empty() || qr_dim_ <= 0) {
        text(x + 40, y + 240, "正在获取二维码…", kBg, font_m_);
    } else {
        // 直接按像素画：逐行绘制（二维码最多 200 多像素宽，6 倍放大后 ~1400）
        // 这里按 1 像素 = 1 SDL 点画，缩放用 SDL_RenderCopy
        static SDL_Texture *tex = nullptr;
        static int tex_dim = 0;
        if (!tex || tex_dim != qr_dim_) {
            if (tex) SDL_DestroyTexture(tex);
            tex = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC,
                                    qr_dim_, qr_dim_);
            tex_dim = qr_dim_;
        }
        if (tex) {
            SDL_UpdateTexture(tex, nullptr, qr_rgba_.data(), qr_dim_ * 4);
            SDL_Rect dst{x + 20, y + 20, qr_dim_, qr_dim_};
            SDL_RenderCopy(renderer_, tex, nullptr, &dst);
        }
    }

    const char *tip = "请用手机 QQ 扫描左侧二维码";
    if (qr_state_ == 1) tip = "已扫码，请在手机上确认登录";
    if (qr_state_ == 2) tip = "登录成功";
    if (qr_state_ == 3) tip = "二维码已过期，按 Y 刷新";
    text(700, 160, tip, qr_state_ == 3 ? kWarn : kText, font_l_);

    text(700, 220, "登录后可同步歌单与会员音质；", kSub, font_m_);
    text(700, 254, "不登录也能用搜索与部分免费歌曲。", kSub, font_m_);

    text(700, 330, "备用登录方式（扫码失败时）", kText, font_m_);
    text(700, 366, "1. 电脑浏览器登录 y.qq.com", kSub, font_s_);
    text(700, 394, "2. 开发者工具 → Application → Cookies", kSub, font_s_);
    text(700, 422, "3. 复制 qm_keyst 的值", kSub, font_s_);
    text(700, 450, "4. 写入 sdmc:/switch/qqmusic/cookies.txt：", kSub, font_s_);
    text(720, 478, "qm_keyst=你的值;", Color{200, 220, 255}, font_s_);
    text(700, 514, "5. 回设置页按 A 重新加载", kSub, font_s_);
}

void Ui::drawSettings() {
    drawChrome("设置", "A 确认  B 返回");

    const char *items[] = {"QQ 扫码登录", "切换音质", "退出登录", "重新加载 cookies.txt",
                           "查看日志路径", "退出程序"};
    int y = 130;
    for (int i = 0; i < 6; ++i) {
        bool sel = (i == settings_cursor_);
        if (sel) {
            fillRect(kPad - 8, y - 8, kScreenW - kPad * 2 + 16, 56, kPanelHi);
            fillRect(kPad - 8, y - 8, 4, 56, kAccent);
        }
        std::string label = items[i];
        if (i == 1) label += "（当前 " + qualityLabel(player_.quality()) + "）";
        if (i == 0) label += api_.loggedIn() ? "（已登录）" : "（未登录）";
        text(kPad + 12, y, label, sel ? kText : kSub, font_m_);
        y += 66;
    }

    text(kPad, 560, "无版权/VIP 歌曲会按 无损 → 320K → 128K 自动降档。", kSub, font_s_);
    text(kPad, 590, "全部音质档都走 MP3/FLAC 直链，不依赖 AAC 解码。", kSub, font_s_);
}

void Ui::drawFooter() {
    int y = kScreenH - kFooterH;
    fillRect(0, y, kScreenW, kFooterH, kPanel);
    fillRect(0, y, kScreenW, 1, kPanelHi);

    Song s = player_.currentSong();
    std::string title = s.name.empty() ? "未在播放" : s.name + " - " + s.singer;
    textClip(kPad, y + 14, 620, title, kText, font_m_);

    // 进度
    int bar_x = kPad;
    int bar_y = y + 56;
    int bar_w = 620;
    fillRect(bar_x, bar_y, bar_w, 3, kPanelHi);
    double dur = player_.duration();
    double pos = player_.position();
    double ratio = dur > 0 ? pos / dur : 0.0;
    if (ratio > 1.0) ratio = 1.0;
    if (ratio < 0.0) ratio = 0.0;
    fillRect(bar_x, bar_y, (int)(bar_w * ratio), 3, kAccent);

    text(bar_x, y + 64, formatMs((int64_t)(pos * 1000)) + " / " + formatMs((int64_t)(dur * 1000)),
         kSub, font_s_);

    const char *st = "●";
    switch (player_.state()) {
        case PlayState::Playing: st = "▶ 播放中"; break;
        case PlayState::Paused: st = "⏸ 已暂停"; break;
        case PlayState::Loading: st = "◌ 缓冲中"; break;
        case PlayState::Error: st = "✕ 出错"; break;
        case PlayState::Finished: st = "■ 已结束"; break;
        default: st = "■ 未播放"; break;
    }
    text(700, y + 20, st, player_.state() == PlayState::Error ? kWarn : kAccent, font_m_);

    std::string vol = "音量 " + std::to_string((int)(player_.volume() * 100)) + "%";
    text(700, y + 58, vol, kSub, font_s_);
}

void Ui::drawStatus() {
    if (status_.empty() || nowSeconds() > status_until_) return;
    int w = textW(status_, font_s_) + 40;
    int x = kScreenW - w - kPad;
    int y = 74;
    fillRect(x, y, w, 40, Color{48, 48, 56, 235});
    text(x + 20, y + 9, status_, kText, font_s_);
}

} // namespace qqm
