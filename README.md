# QQ 音乐 for Nintendo Switch

在**大气层虚拟系统（emuMMC）**上运行的原生 homebrew 版 QQ 音乐。C++17 + libnx + SDL2，不依赖 Android/Linux 子系统。

- 扫码登录（手机 QQ 扫屏幕二维码）
- 搜索 / 每日推荐 / 我的歌单 / 歌单播放
- 后台播放，无损 FLAC 与 320K/128K MP3，按可用档自动降档
- 播放页滚动歌词（含翻译）
- 音频缓存到 SD 卡，二次播放不耗流量

不做 K 歌、评论、MV、社交。

---

## 一、编译（不需要本机装 devkitPro）

仓库自带 GitHub Actions 工作流，推上去就会构建。

1. 新建 GitHub 仓库，把本目录全部内容推上去
2. Actions 会自动跑 `Build NRO`
3. 跑完在 artifact 里下载 `qqmusic-nro`
4. 解压得到 `switch/qqmusic/switch-qqmusic.nro`

如果 Actions 挂了，日志里会有完整 `build.log`。

### 本地编译（可选）

```bash
# 需要 devkitPro + devkitA64
dkp-pacman -S switch-dev switch-sdl2 switch-sdl2_ttf switch-curl switch-mbedtls
make -j$(nproc)
```

产物：`switch-qqmusic.nro`（romfs 已内嵌 CA 证书）。

---

## 二、安装到 Switch

1. 关机拔卡，或用 FTP/DBI 传文件
2. 把 `switch/qqmusic/` 整个目录拷到 SD 卡根目录下的 `switch/` 里
   ```
   SD:/switch/qqmusic/switch-qqmusic.nro
   ```
3. 插卡回机器，进大气层 → 相册（hbmenu）→ 找到 **QQ音乐** → A 启动

程序首次运行会自己创建：

```
SD:/switch/qqmusic/logs/app.log
SD:/switch/qqmusic/cache/
```

### 关于 emuMMC

这个 .nro 是纯用户态 homebrew，跑在 hbmenu 里，不碰系统分区、不装 NSP、不需要签名补丁。虚拟系统和真实系统都能用，不会因为写在 SD 卡上影响真实系统。

---

## 三、登录

### 方式一：扫码（推荐）

主界面 → A 进"正在播放"或选"QQ 扫码登录" → 手机 QQ 扫屏幕二维码 → 手机确认。

二维码 2 分钟过期，按 Y 刷新。

### 方式二：手填 cookie（扫码失败时）

1. 电脑浏览器打开 `y.qq.com` 并登录
2. F12 → Application → Cookies → `https://y.qq.com`
3. 找到 `qm_keyst`，复制它的值
4. SD 卡上建 `SD:/switch/qqmusic/cookies.txt`，内容：
   ```
   qm_keyst=你复制到的值;
   ```
5. 回到程序 → X 设置 → 选"重新加载 cookies.txt" → A

---

## 四、按键

| 键 | 作用 |
|---|---|
| 方向键 | 选歌 / 上下移动 |
| A | 确认 / 播放 / 打开软键盘 |
| B | 返回 |
| + | 暂停 / 继续 |
| L / R | 快退 / 快进 10 秒 |
| ZL / ZR | 音量 −/+ |
| X | 设置 |
| Y | 搜索结果页改关键词；登录页刷新二维码 |

---

## 五、设置项

- **QQ 扫码登录** — 重新登录
- **切换音质** — 无损 / 320K / 128K，自动降档
- **退出登录** — 清掉 cookie
- **重新加载 cookies.txt** — 手填兜底
- **查看日志路径** — `SD:/switch/qqmusic/logs/app.log`
- **退出程序**

---

## 六、已知限制

1. **只支持 MP3 与 FLAC**。全部音质档都请求 MP3/FLAC 直链，不依赖 AAC 解码器（体积与稳定性考虑）。
2. **VIP / 无版权歌曲会失败**。提示"无版权或 VIP 限制"，这是服务端返回 `code=104003`，程序无法绕过。
3. **歌词为接口返回的 LRC**，逐字歌词（QRC）未解析，所以只有整行高亮。
4. **不支持后台待机继续播放**。程序在前台运行时才有声音；退出 hbmenu 回主界面会停。
5. **不支持下载到本地音乐库**，只有播放时的缓存（`cache/` 目录长期有效，可手动清理）。

---

## 七、排查

| 现象 | 看什么 |
|---|---|
| 启动闪退 | `SD:/switch/qqmusic/logs/app.log` 最后几行 |
| 二维码不显示 | 日志里搜 `ptqrshow`，网络不通会写 `failed status=` |
| 登录成功但搜不到歌 | 日志搜 `g_tk`，cookie 没带全 |
| 播放转圈不出声 | 日志搜 `vkey`，看 `code=`；`104003` 是登录失效 |
| 中文变方块 | 系统共享字体缺失，日志有 `共享字体不可用` |

日志在 `SD:/switch/qqmusic/logs/app.log`，覆盖写，重启会清空。

---

## 八、目录结构

```
src/
  main.cpp       入口：服务初始化、主循环
  ui.cpp/.hpp    immediate-mode UI、8 个页面、后台任务调度
  api.cpp/.hpp   QQ 音乐接口（搜索/歌单/推荐/歌词/直链/扫码）
  http.cpp/.hpp  libcurl 封装、cookie 罐、下载
  player.cpp/.hpp 播放线程：下载 → 解码 → 重采样 → audout
  decoder.cpp/.hpp  dr_mp3 / dr_flac 封装、格式嗅探、线性重采样
  audio_out.cpp/.hpp libnx audout 输出，48kHz/2ch/s16
  image.cpp/.hpp  stb_image 解码二维码 PNG
  util.cpp/.hpp   JSON 取值器、日志、URL 编码、时间格式
third_party/
  dr_mp3.h dr_flac.h  MP3 / FLAC 解码（public domain）
  stb_image.h         PNG 解码（public domain）
  qrcodegen.*         QR 生成（MIT，备用路径）
romfs/
  cacert.pem          TLS 根证书（Mozilla 打包）
```

---

## 九、许可

本项目代码 MIT。第三方组件各自遵循其原始许可：

- dr_mp3 / dr_flac / stb_image — public domain（Unlicense / MIT）
- qrcodegen — MIT
- libnx — ISC
- SDL2 / SDL2_ttf — zlib
- libcurl — curl license
- mbedTLS — Apache-2.0
