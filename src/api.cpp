#include "api.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "util.hpp"

namespace qqm {

namespace {

const char *kReferer = "https://y.qq.com/";
const char *kUaStyle = "ct=19&cv=1859";

// 从 "xxx=yyy" 形式的 url 中取参数
std::string queryParam(const std::string &url, const std::string &key) {
    size_t pos = 0;
    while (pos < url.size()) {
        size_t end = url.find('#', pos);
        if (end == std::string::npos) end = url.size();
        std::string seg = url.substr(pos, end - pos);
        size_t q = seg.find('?');
        if (q == std::string::npos) {
            pos = end + 1;
            continue;
        }
        for (auto &pair : split(seg.substr(q + 1), '&')) {
            size_t eq = pair.find('=');
            if (eq == std::string::npos) continue;
            if (pair.substr(0, eq) == key) return pair.substr(eq + 1);
        }
        pos = end + 1;
    }
    return "";
}

// QQ 音乐的分页接口偶尔把数字当字符串返回
int64_t numOrZero(const JsonView &j, const std::string &path) { return j.num(path, 0); }

std::string joinSinger(const JsonView &song_view) {
    std::vector<std::string> names;
    std::vector<std::string> singers;
    if (song_view.array("singer", singers)) {
        for (auto &s : singers) {
            JsonView sv = JsonView::sub(s);
            std::string n = sv.str("name");
            if (n.empty()) n = sv.str("title");
            if (!n.empty()) names.push_back(n);
        }
    }
    std::string out;
    for (size_t i = 0; i < names.size(); ++i) {
        if (i) out += " / ";
        out += names[i];
    }
    return out;
}

} // namespace

QQMusicApi::QQMusicApi(HttpClient &http) : http_(http) {}

// ---------------------------------------------------------------------------
// 登录：QQ 互联扫码（ptlogin2 经典流程）
// ---------------------------------------------------------------------------

bool QQMusicApi::qrCreate(std::vector<unsigned char> &png, std::string &qrsig,
                          std::string *err) {
    if (err) err->clear();
    png.clear();
    qrsig.clear();

    // appid=716027609 是 QQ 互联网页登录用的 appid，ptqrtoken 只需要它
    const std::string url =
        "https://ssl.ptlogin2.qq.com/ptqrshow"
        "?appid=716027609&e=2&l=M&s=3&d=72&v=4&t=0.123456&daid=383&pt_3rd_aid=100497308";

    HttpResult r = http_.get(url, kReferer);
    if (!r.success()) {
        logf("[api] ptqrshow failed status=%ld err=%s", r.status, r.error.c_str());
        if (err) {
            char buf[128];
            snprintf(buf, sizeof(buf), "获取二维码失败 http=%ld %s", r.status,
                     r.error.c_str());
            *err = buf;
        }
        return false;
    }
    // 图片就是整个 body
    png = std::vector<unsigned char>(r.body.begin(), r.body.end());
    qrsig = http_.cookie("qrsig");
    logf("[api] qr png %zu bytes, qrsig=%s", png.size(), qrsig.empty() ? "(none)" : "ok");
    if (png.empty()) {
        if (err) *err = "二维码图片为空（接口没返回图）";
        return false;
    }
    if (qrsig.empty()) {
        if (err) *err = "没拿到 qrsig cookie（Set-Cookie 被丢？）";
        return false;
    }
    return true;
}

// ptqrtoken = 用 qrsig 跑一遍 QQ 的 hash33
static uint32_t hash33(const std::string &s) {
    uint32_t e = 0;
    for (unsigned char c : s) {
        e += (e << 5) + (uint32_t)c;
    }
    return e & 0x7FFFFFFF;
}

// g_tk = 把 skey 类 cookie 再跑一遍 hash33（同一算法，offset 5381）
uint32_t calcGtk(const std::string &skey) {
    uint32_t hash = 5381;
    for (unsigned char c : skey) {
        hash += (hash << 5) + (uint32_t)c;
    }
    return hash & 0x7FFFFFFF;
}

// 把响应体压成一行可读片段，用于把"到底回了个啥"直接显示在界面
static std::string snippet(const std::string &in, size_t maxlen = 90) {
    std::string out;
    for (size_t i = 0; i < in.size() && out.size() < maxlen; ++i) {
        unsigned char c = (unsigned char)in[i];
        if (c < 0x20 || c == 0x7f) {
            out += ' ';
        } else {
            out += (char)c;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

// 伪 uuid，graph 授权接口只要个唯一串
static std::string uuidLike() {
    char buf[40];
    unsigned int a = (unsigned int)(nowSeconds() * 1000.0);
    snprintf(buf, sizeof(buf), "%08x-0000-4000-8000-%012x", a, (unsigned)(a * 2654435761u));
    return buf;
}

// 真·登录链路（照 QQ音乐官方登录台的走法）：
//   ptqrlogin -> check_sig(拿 p_skey) -> graph oauth2/authorize(拿 code) -> QQConnectLogin.LoginServer/QQLogin(拿 musickey)
int QQMusicApi::qrCheck(const std::string &qrsig, std::string *err) {
    if (err) err->clear();
    if (qrsig.empty()) return 0;
    // 保险：qrCreate 之后 cookie 罐万一被动过，这里按参数重新写一遍
    if (http_.cookie("qrsig").empty()) http_.setCookie("qrsig", qrsig);

    char token[32];
    snprintf(token, sizeof(token), "%u", hash33(qrsig));
    std::string ts = std::to_string((long long)(nowSeconds() * 1000.0));

    // 两套参数：完整版（官方登录台用的）与最小版。
    // 某些网络/TLS 指纹下完整版会被判风控，退回最小版往往就通了。
    const std::string base =
        "https://ssl.ptlogin2.qq.com/ptqrlogin"
        "?u1=https%3A%2F%2Fgraph.qq.com%2Foauth2.0%2Flogin_jump"
        "&ptqrtoken=" + std::string(token) +
        "&ptredirect=0&h=1&t=1&g=1&from_ui=1&ptlang=2052"
        "&aid=716027609&daid=383&pt_3rd_aid=100497308";
    const std::string url_full = base + "&action=0-0-" + ts +
                                 "&js_ver=20102616&js_type=1&pt_uistyle=40&has_onekey=1";
    const std::string url_min = base;

    std::vector<std::string> fields;
    std::string last_body;

    // 解析 ptuiCB('66',...) —— 单引号/双引号都吃
    auto parseFields = [](const std::string &body) {
        std::vector<std::string> out;
        std::string cur;
        bool in_quote = false;
        char delim = 0;
        for (size_t i = 0; i < body.size(); ++i) {
            char c = body[i];
            if (delim == 0 && (c == '\'' || c == '"')) delim = c;
            if (c != delim) continue;
            if (!in_quote) {
                in_quote = true;
                cur.clear();
            } else {
                in_quote = false;
                out.push_back(cur);
            }
        }
        return out;
    };
    auto knownCode = [](const std::string &c) {
        return c == "66" || c == "67" || c == "65" || c == "0";
    };

    for (int attempt = 0; attempt < 2; ++attempt) {
        const std::string &u = attempt == 0 ? url_full : url_min;
        logf("[api] ptqrlogin 第 %d 次（%s参数）", attempt + 1, attempt == 0 ? "完整" : "最小");
        HttpResult r = http_.get(u, "https://xui.ptlogin2.qq.com/");
        last_body = r.body;
        if (!r.success()) {
            logf("[api] ptqrlogin http=%ld err=%s body=%s", r.status, r.error.c_str(),
                 snippet(r.body, 200).c_str());
            if (err) {
                *err = "轮询失败 http=" + std::to_string(r.status) + " " + r.error;
                if (!r.body.empty()) *err += " 响应:" + snippet(r.body);
            }
            if (attempt == 0) continue;
            return 0;
        }
        fields = parseFields(r.body);
        logf("[api] ptqrlogin body=%.200s", r.body.c_str());
        if (!fields.empty() && knownCode(fields[0])) break;   // 拿到可用状态码
        if (attempt == 0) {
            logf("[api] 完整参数没拿到可用状态码，改用最小参数重试");
            continue;
        }
    }

    if (fields.empty()) {
        if (err) *err = "响应无法解析：" + snippet(last_body);
        return 0;
    }
    const std::string code = fields[0];
    logf("[api] ptqrlogin code=%s", code.c_str());
    if (code.empty()) {
        if (err) *err = "状态码为空：" + snippet(last_body);
        return 0;
    }
    if (code == "66") return 0;   // 没扫
    if (code == "67") return 1;   // 扫了，等手机点确认
    if (code == "65") return 3;   // 过期
    if (code != "0") {
        if (err) *err = "登录失败 code=" + code + " " + snippet(last_body);
        return 0;
    }

    std::string arg = fields.size() > 2 ? fields[2] : "";
    std::string uin = queryParam(arg, "uin");
    std::string sigx = queryParam(arg, "ptsigx");
    logf("[api] 已确认 uin=%s sigx=%s", uin.c_str(), sigx.empty() ? "-" : "ok");
    if (uin.empty() || sigx.empty()) {
        if (err) *err = "回调缺 uin/ptsigx";
        return 0;
    }

    // 1) check_sig 换 p_skey
    const std::string check_url =
        "https://ssl.ptlogin2.graph.qq.com/check_sig?uin=" + uin +
        "&pttype=1&service=ptqrlogin&nodirect=0&ptsigx=" + sigx +
        "&s_url=https%3A%2F%2Fgraph.qq.com%2Foauth2.0%2Flogin_jump&ptlang=2052"
        "&ptredirect=100&aid=716027609&daid=383&j_later=0&low_login_hour=0&regmaster=0"
        "&pt_login_type=3&pt_aid=0&pt_aaid=16&pt_light=0&pt_3rd_aid=100497308";
    HttpResult r2 = http_.getNoRedirect(check_url, "https://xui.ptlogin2.qq.com/");
    std::string p_skey = http_.cookie("p_skey");
    logf("[api] check_sig http=%ld p_skey=%s", r2.status, p_skey.empty() ? "-" : "ok");
    if (p_skey.empty()) {
        if (err) *err = "check_sig 没拿到 p_skey";
        return 0;
    }
    p_skey_ = p_skey;

    // 2) graph 授权换 code
    char gtk1[32];
    snprintf(gtk1, sizeof(gtk1), "%u", calcGtk(p_skey));
    const std::string redirect_uri =
        "https://y.qq.com/portal/wx_redirect.html?login_type=1&surl=https://y.qq.com/";
    std::string form = "response_type=code&client_id=100497308&redirect_uri=" +
                       urlEncode(redirect_uri) + "&scope=" +
                       urlEncode("get_user_info,get_app_friends") +
                       "&state=state&switch=&from_ptlogin=1&src=1&update_auth=1"
                       "&openapi=1010_1030&g_tk=" + std::string(gtk1) + "&auth_time=" + ts +
                       "&ui=" + uuidLike();
    HttpResult r3 = http_.postFormNoRedirect("https://graph.qq.com/oauth2.0/authorize", form,
                                             "https://xui.ptlogin2.qq.com/");
    std::string code2 = queryParam(r3.location, "code");
    logf("[api] authorize http=%ld loc=%.160s", r3.status, r3.location.c_str());
    if (code2.empty()) {
        if (err) *err = "授权没给 code（http=" + std::to_string(r3.status) + "）";
        return 0;
    }

    // 3) 换 musickey
    std::string body = "{\"comm\":{\"ct\":19,\"cv\":1859,\"tmeLoginType\":2},\"req\":{"
                       "\"module\":\"QQConnectLogin.LoginServer\",\"method\":\"QQLogin\","
                       "\"param\":{\"code\":" + jstr(code2) + "}}}";
    HttpResult r4 = http_.postJson(requestUrl(), body, "https://y.qq.com/");
    JsonView j(r4.body);
    long long ridx = (long long)j.num("req/code", -1);
    long long mid = (long long)j.num("req/data/musicid", 0);
    std::string mkey = j.str("req/data/musickey");
    logf("[api] QQLogin req.code=%lld musicid=%lld musickey=%s", ridx, mid,
         mkey.empty() ? "-" : "ok");
    if (mkey.empty() || mid <= 0) {
        if (err) *err = "QQLogin 没给 musickey（code=" + std::to_string(ridx) + "）";
        logf("[api] QQLogin body=%.300s", r4.body.c_str());
        return 0;
    }

    musickey_ = mkey;
    musicid_ = mid;
    uin_ = std::to_string(mid);
    nickname_ = j.str("req/data/nick");
    http_.setCookie("qm_keyst", mkey);
    http_.setCookie("musickey", mkey);
    http_.setCookie("musicid", std::to_string(mid));
    char gtk2[32];
    snprintf(gtk2, sizeof(gtk2), "%u", calcGtk(mkey));
    g_tk_ = gtk2;
    http_.setCookie("g_tk", g_tk_);
    logf("[api] 登录完成 musicid=%lld", mid);
    return 2;
}

bool QQMusicApi::loggedIn() const {
    if (musicid_ > 0 && !musickey_.empty()) return true;   // 拿到 musickey 才算真登录
    return !http_.cookie("qm_keyst").empty() || !http_.cookie("qqmusic_key").empty();
}

void QQMusicApi::logout() {
    musickey_.clear();
    p_skey_.clear();
    musicid_ = 0;
    g_tk_.clear();
    http_.dropCookie("musickey");
    http_.dropCookie("musicid");
    http_.dropCookie("g_tk");
    http_.dropCookie("qm_keyst");
    http_.dropCookie("qqmusic_key");
    http_.dropCookie("p_skey");
    http_.dropCookie("skey");
    uin_.clear();
    nickname_.clear();
}

std::string QQMusicApi::uinFromCookie() const {
    // uin 常在 o0123456789 这种形式里，或直接 1234567890
    std::string u = http_.cookie("uin");
    if (u.empty()) u = http_.cookie("p_uin");
    if (u.empty()) u = http_.cookie("wxuin");
    if (u.size() > 2 && (u[0] == 'o') && u[1] == '0') u = u.substr(2);
    if (u.empty()) u = uin_;
    return u;
}

void QQMusicApi::loadSession(const std::string &cookies_path) {
    http_.loadCookies(cookies_path);
    uin_ = uinFromCookie();
    g_tk_ = http_.cookie("g_tk");
    if (g_tk_.empty()) {
        std::string key = http_.cookie("qm_keyst");
        if (key.empty()) key = http_.cookie("p_skey");
        if (!key.empty()) {
            char buf[32];
            snprintf(buf, sizeof(buf), "%u", calcGtk(key));
            g_tk_ = buf;
        }
    }
    // 持久化过 musickey 就直接用
    std::string mk = http_.cookie("musickey");
    if (!mk.empty()) {
        musickey_ = mk;
        musicid_ = atoll(http_.cookie("musicid").c_str());
        if (musicid_ > 0) uin_ = std::to_string(musicid_);
    }
    logf("[api] session: uin=%s musicid=%lld musickey=%s loggedIn=%d", uin_.c_str(), musicid_,
         musickey_.empty() ? "-" : "ok", (int)loggedIn());
}

void QQMusicApi::saveSession(const std::string &cookies_path) {
    if (!musickey_.empty()) {
        http_.setCookie("musickey", musickey_);
        http_.setCookie("musicid", std::to_string(musicid_));
    }
    if (!g_tk_.empty()) http_.setCookie("g_tk", g_tk_);
    http_.saveCookies(cookies_path);
}

// ---------------------------------------------------------------------------
// 公共请求封装
// ---------------------------------------------------------------------------

std::string QQMusicApi::commObject(bool with_login) const {
    std::string uin = with_login ? uinFromCookie() : "0";
    if (uin.empty()) uin = "0";
    std::string out = "{";
    out += "\"uin\":" + jstr(uin);
    out += ",\"format\":\"json\",\"ct\":19,\"cv\":1859";
    out += ",\"platform\":\"wk_v17\"";
    std::string gtk = g_tk_;
    if (gtk.empty()) {
        std::string key = musickey_;
        if (key.empty()) key = http_.cookie("qm_keyst");
        if (key.empty()) key = p_skey_;
        if (key.empty()) key = http_.cookie("p_skey");
        if (!key.empty()) {
            char buf[32];
            snprintf(buf, sizeof(buf), "%u", calcGtk(key));
            gtk = buf;
        }
    }
    if (with_login && musicid_ > 0 && !musickey_.empty()) {
        out += ",\"qq\":" + jstr(std::to_string(musicid_));
        out += ",\"authst\":" + jstr(musickey_);
        out += ",\"tmeLoginType\":2";
    }
    if (!gtk.empty()) out += ",\"g_tk\":" + gtk;
    return out + "}";
}

// ---------------------------------------------------------------------------
// 搜索
// ---------------------------------------------------------------------------

Song QQMusicApi::parseSong(const std::string &frag) {
    Song s;
    JsonView j(frag);
    s.mid = j.str("mid");
    if (s.mid.empty()) s.mid = j.str("songmid");
    s.media_mid = j.str("media_mid");
    if (s.media_mid.empty()) s.media_mid = s.mid;
    s.name = j.str("name");
    if (s.name.empty()) s.name = j.str("title");
    s.singer = joinSinger(j);
    s.album = j.str("album/name");
    s.album_mid = j.str("album/mid");
    s.duration_ms = numOrZero(j, "interval") * 1000;
    if (s.duration_ms == 0) s.duration_ms = numOrZero(j, "duration") * 1000;
    s.file_size = numOrZero(j, "file/size_128mp3");

    // 无损判断：file.size_flac 或 size_hires 存在
    std::vector<std::string> files;
    if (j.array("file", files) && !files.empty()) {
        JsonView f(files[0]);
        s.has_lossless = f.num("size_flac", 0) > 0 || f.num("size_hires", 0) > 0;
        if (s.file_size == 0) s.file_size = f.num("size_128mp3", 0);
    }
    // pay: pay_play=1 通常表示需要付费
    s.pay_play = (int)j.num("pay/pay_play", 0);
    return s;
}

bool QQMusicApi::search(const std::string &keyword, int page, int page_size, std::vector<Song> &out,
                        std::string &error) {
    out.clear();
    error.clear();
    if (keyword.empty()) {
        error = "关键词为空";
        return false;
    }

    std::string body = "{\"comm\":" + commObject(true) +
                       ",\"req_1\":{\"module\":\"music.search.SearchCgiService\","
                       "\"method\":\"DoSearchForQQMusicDesktop\",\"param\":{"
                       "\"num_per_page\":" +
                       std::to_string(page_size) + ",\"page_num\":" + std::to_string(page) +
                       ",\"query\":" + jstr(keyword) + ",\"search_type\":0}}}";

    HttpResult r = http_.postJson(requestUrl(), body, kReferer);
    if (!r.success()) {
        error = "网络错误（" + std::to_string(r.status) + "）";
        logf("[api] search http fail %ld %s", r.status, r.error.c_str());
        return false;
    }

    JsonView root(r.body);
    int64_t code = root.num("req_1/code", -1);
    if (code != 0) {
        error = "搜索接口返回 code=" + std::to_string((long long)code);
        logf("[api] search code=%lld msg=%s", (long long)code,
             root.str("req_1/msg").c_str());
        return false;
    }

    std::vector<std::string> list;
    if (!root.array("req_1/data/body/song/list", list)) {
        error = "搜索无结果";
        return true;   // 空结果不是错误
    }
    for (auto &item : list) {
        Song s = parseSong(item);
        if (!s.mid.empty()) out.push_back(s);
    }
    logf("[api] search '%s' -> %zu songs", keyword.c_str(), out.size());
    return true;
}

// ---------------------------------------------------------------------------
// 我的歌单（需要登录）
// ---------------------------------------------------------------------------

bool QQMusicApi::myPlaylists(std::vector<Playlist> &out, std::string &error) {
    out.clear();
    error.clear();
    std::string uin = uinFromCookie();
    if (uin.empty()) {
        error = "未登录";
        return false;
    }

    // 我喜欢：dissid 固定为本人的 uin
    Playlist liked;
    liked.dissid = uin;
    liked.name = "我喜欢";
    liked.creator = "我";
    out.push_back(liked);

    std::string body = "{\"comm\":" + commObject(true) +
                       ",\"req_1\":{\"module\":\"music.musicasset.PlaylistBaseRead\","
                       "\"method\":\"GetPlaylistByUin\",\"param\":{\"uin\":" +
                       jstr(uin) + "}}}";

    HttpResult r = http_.postJson(requestUrl(), body, kReferer);
    if (!r.success()) {
        error = "网络错误";
        return false;
    }
    JsonView root(r.body);
    std::vector<std::string> v;
    if (root.array("req_1/data/v_playlist", v)) {
        for (auto &item : v) {
            JsonView p(item);
            Playlist pl;
            pl.dissid = std::to_string((long long)p.num("dissid", 0));
            if (pl.dissid == "0") pl.dissid = p.str("disstid");
            pl.name = p.str("dissname");
            pl.cover = p.str("logo");
            pl.creator = p.str("nick");
            pl.song_count = p.num("songnum", 0);
            if (!pl.dissid.empty() && !pl.name.empty()) out.push_back(pl);
        }
    }
    logf("[api] myPlaylists -> %zu", out.size());
    return true;
}

bool QQMusicApi::playlistSongs(const std::string &dissid, std::vector<Song> &out,
                               std::string &error) {
    out.clear();
    error.clear();

    std::string body = "{\"comm\":" + commObject(true) +
                       ",\"req_1\":{\"module\":\"music.srfDissInfo.DissInfo\","
                       "\"method\":\"CgiGetDiss\",\"param\":{"
                       "\"disstid\":" +
                       jstr(dissid) + ",\"dirid\":0,\"tag\":1,\"song_begin\":0,\"song_num\":100,"
                       "\"userinfo\":1}}}";

    HttpResult r = http_.postJson(requestUrl(), body, kReferer);
    if (!r.success()) {
        error = "网络错误";
        return false;
    }
    JsonView root(r.body);
    std::vector<std::string> list;
    if (!root.array("req_1/data/songlist", list)) {
        error = "歌单读取失败";
        return false;
    }
    for (auto &item : list) {
        Song s = parseSong(item);
        if (!s.mid.empty()) out.push_back(s);
    }
    logf("[api] playlist %s -> %zu songs", dissid.c_str(), out.size());
    return true;
}

// ---------------------------------------------------------------------------
// 每日推荐
// ---------------------------------------------------------------------------

bool QQMusicApi::dailyRecommend(std::vector<Song> &out, std::string &error) {
    out.clear();
    error.clear();

    std::string body = "{\"comm\":" + commObject(true) +
                       ",\"req_2\":{\"module\":\"music.recommend.RecommendFeed\","
                       "\"method\":\"GetRecommendFeed\",\"param\":{\"direction\":0,"
                       "\"page\":0,\"v_cache\":{}}}}";

    HttpResult r = http_.postJson(requestUrl(), body, kReferer);
    if (!r.success()) {
        error = "网络错误";
        return false;
    }
    JsonView root(r.body);
    // 推荐流层级：req_2/data/v_shelf[] -> v_niche[] -> v_card[]
    std::vector<std::string> shelf;
    if (!root.array("req_2/data/v_shelf", shelf)) {
        error = "推荐接口无数据（可能未登录）";
        return false;
    }
    std::vector<std::string> niches;
    std::vector<std::string> cards;
    for (auto &item : shelf) {
        JsonView sv = JsonView::sub(item);
        niches.clear();
        if (!sv.array("v_niche", niches)) continue;
        for (auto &niche : niches) {
            JsonView nv = JsonView::sub(niche);
            cards.clear();
            if (!nv.array("v_card", cards)) continue;
            for (auto &card : cards) {
                Song sg = parseSong(card);
                if (sg.mid.empty()) continue;
                // 推荐流里混有歌单卡片，时长/歌手都空的是卡片不是歌
                if (sg.duration_ms == 0 && sg.singer.empty()) continue;
                out.push_back(sg);
            }
        }
    }
    logf("[api] dailyRecommend -> %zu", out.size());
    return !out.empty();
}

// ---------------------------------------------------------------------------
// 取直链
// ---------------------------------------------------------------------------

static const char *qualityName(Quality q) {
    switch (q) {
        case Quality::Lossless: return "flac";
        case Quality::High: return "320mp3";
        default: return "128mp3";
    }
}

SongUrl QQMusicApi::songUrl(const Song &song, Quality quality) {
    SongUrl result;
    if (song.mid.empty()) {
        result.error = "songmid 为空";
        return result;
    }

    std::string uin = uinFromCookie();
    if (uin.empty()) uin = "0";

    const std::string md = song.media_mid.empty() ? song.mid : song.media_mid;

    // 依次尝试：请求档 → 降级
    std::vector<Quality> ladder;
    switch (quality) {
        case Quality::Lossless:
            ladder = {Quality::Lossless, Quality::High, Quality::Standard};
            break;
        case Quality::High:
            ladder = {Quality::High, Quality::Standard};
            break;
        default:
            ladder = {Quality::Standard};
    }

    for (Quality q : ladder) {
        std::string filename;
        switch (q) {
            case Quality::Lossless: filename = "F000" + md + ".flac"; break;
            case Quality::High: filename = "M500" + md + ".mp3"; break;
            default: filename = "M500" + md + ".mp3"; break;   // 128K 也走 MP3，避开 AAC 解码
        }

        std::string body =
            "{\"comm\":" + commObject(true) +
            ",\"req_1\":{\"module\":\"vkey.GetVkeyServer\",\"method\":\"CgiGetVkey\","
            "\"param\":{\"guid\":\"" +
            std::string("10000") + "\",\"songmid\":[" + jstr(song.mid) + "],\"songtype\":[0],"
            "\"uin\":" +
            jstr(uin) + ",\"loginflag\":1,\"platform\":\"20\",\"filename\":[" +
            jstr(filename) + "]}}";

        HttpResult r = http_.postJson(requestUrl(), body, kReferer);
        if (!r.success()) {
            result.error = "网络错误";
            continue;
        }

        JsonView root(r.body);
        int64_t code = root.num("req_1/code", -1);
        result.result_code = (int)code;
        std::string purl = root.str("req_1/data/midurlinfo/0/purl");
        std::string sip = root.str("req_1/data/sip/0");

        logf("[api] vkey %s @%s -> code=%lld purl=%s", song.mid.c_str(), qualityName(q),
             (long long)code, purl.empty() ? "(empty)" : "ok");

        if (!purl.empty() && !sip.empty()) {
            // purl 有时已带前缀域名
            if (purl.rfind("http", 0) == 0) {
                result.url = purl;
            } else {
                if (!sip.empty() && sip.back() != '/') sip += "/";
                result.url = sip + purl;
            }
            result.bitrate = q == Quality::Lossless ? 999000
                             : q == Quality::High ? 320000
                                                  : 128000;
            result.format = qualityName(q);
            result.size = song.file_size;
            logf("[api] url: %s", result.url.c_str());
            return result;
        }

        // code 表：104003 = 未登录/无权限；其它多为无版权
        if (code == 104003) {
            result.error = "需要登录（或登录已失效）";
        } else if (q == Quality::Lossless && !song.has_lossless) {
            result.error = "该曲目没有无损，已降到 MP3";
        } else {
            result.error = "无版权或 VIP 限制";
        }
    }

    return result;
}

// ---------------------------------------------------------------------------
// 歌词
// ---------------------------------------------------------------------------

LyricDoc parseLrc(const std::string &lrc, const std::string &translated) {
    LyricDoc doc;
    for (auto &raw_line : split(lrc, '\n')) {
        std::string line = raw_line;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;

        // 一行可能带多个时间标签
        std::vector<int64_t> times;
        size_t i = 0;
        while (i < line.size() && line[i] == '[') {
            size_t close = line.find(']', i);
            if (close == std::string::npos) break;
            std::string tag = line.substr(i + 1, close - i - 1);
            size_t colon = tag.find(':');
            if (colon != std::string::npos) {
                int64_t mm = atoll(tag.substr(0, colon).c_str());
                std::string rest = tag.substr(colon + 1);
                double ss = 0.0;
                // 兼容 "12.34" 与 "12:34"
                size_t c2 = rest.find(':');
                if (c2 != std::string::npos) {
                    mm = mm * 60 + atoll(rest.substr(0, c2).c_str());
                    rest = rest.substr(c2 + 1);
                }
                ss = atof(rest.c_str());
                times.push_back((int64_t)((double)mm * 60000.0 + ss * 1000.0));
            }
            i = close + 1;
        }
        if (times.empty()) continue;
        std::string text = trim(line.substr(i));
        if (text.empty()) continue;

        bool meta = false;
        for (const char *tag : {"作词", "作曲", "编曲", "制作", "混音", "母带", "监制", "发行", "出品",
                                "词：", "曲：", "原唱", "和声", "吉他", "贝斯", "录音", "OP", "SP"}) {
            if (text.find(tag) == 0) {
                meta = true;
                break;
            }
        }
        if (meta) continue;

        for (int64_t t : times) {
            LyricLine ll;
            ll.time_ms = t;
            ll.text = text;
            doc.lines.push_back(ll);
        }
    }

    std::sort(doc.lines.begin(), doc.lines.end(),
              [](const LyricLine &a, const LyricLine &b) { return a.time_ms < b.time_ms; });

    // 合并翻译
    if (!translated.empty()) {
        LyricDoc tr = parseLrc(translated, "");
        for (auto &line : doc.lines) {
            for (auto &tl : tr.lines) {
                if (tl.time_ms == line.time_ms) {
                    line.translation = tl.text;
                    break;
                }
            }
        }
    }

    doc.timed = !doc.lines.empty();
    return doc;
}

bool QQMusicApi::lyric(const std::string &songmid, LyricDoc &out) {
    out = LyricDoc();
    if (songmid.empty()) return false;

    std::string body = "{\"comm\":" + commObject(true) +
                       ",\"req_1\":{\"module\":\"music.musichallSong.PlayLyricInfo\","
                       "\"method\":\"GetPlayLyricInfo\",\"param\":{"
                       "\"songMID\":" +
                       jstr(songmid) + ",\"songID\":0}}}";

    HttpResult r = http_.postJson(requestUrl(), body, kReferer);
    if (!r.success()) return false;

    JsonView root(r.body);
    std::string lrc_raw = root.str("req_1/data/lyric");
    std::string tr_raw = root.str("req_1/data/trans");

    // 有些版本返回 base64
    bool looks_b64 = !lrc_raw.empty() && lrc_raw.find('[') == std::string::npos &&
                     lrc_raw.find('%') == std::string::npos && lrc_raw.size() > 8;
    if (looks_b64) {
        auto b64 = [](const std::string &in) {
            static const char *tbl =
                "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            std::string out;
            int val = 0, bits = -8;
            for (unsigned char c : in) {
                const char *p = strchr(tbl, c);
                if (!p || c == '=') continue;
                val = (val << 6) + (int)(p - tbl);
                bits += 6;
                if (bits >= 0) {
                    out.push_back((char)((val >> bits) & 0xFF));
                    bits -= 8;
                }
            }
            return out;
        };
        lrc_raw = b64(lrc_raw);
        tr_raw = b64(tr_raw);
    }

    if (lrc_raw.empty()) {
        logf("[api] lyric %s: empty", songmid.c_str());
        return false;
    }
    out = parseLrc(lrc_raw, tr_raw);
    logf("[api] lyric %s: %zu lines timed=%d", songmid.c_str(), out.lines.size(),
         (int)out.timed);
    return true;
}

std::string QQMusicApi::coverUrl(const std::string &album_mid) {
    if (album_mid.empty()) return "";
    return "https://y.gtimg.cn/music/photo_new/T002R300x300M000" + album_mid + ".jpg";
}

std::string QQMusicApi::normalizeCoverUrl(const std::string &raw, int size) {
    if (raw.empty()) return "";
    std::string u = raw;
    if (startsWith(u, "http://")) u = "https://" + u.substr(7);
    if (!startsWith(u, "https://")) return "";
    size_t q = u.find('?');
    if (q != std::string::npos) u = u.substr(0, q);
    // 有的地址已经带了 R300x300 之类的段，就不要再补
    if (u.find("T002R") != std::string::npos) return u;
    return u + "?param=" + std::to_string(size) + "y" + std::to_string(size);
}

int LyricDoc::indexAt(double seconds) const {
    if (lines.empty()) return -1;
    int64_t ms = (int64_t)(seconds * 1000.0);
    int lo = 0;
    int hi = (int)lines.size() - 1;
    int best = -1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (lines[mid].time_ms <= ms) {
            best = mid;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return best;
}

} // namespace qqm
