#include <cstdio>
#include <cstring>

#include <sys/stat.h>

#include <SDL2/SDL.h>
#include <switch.h>

#include "api.hpp"
#include "http.hpp"
#include "player.hpp"
#include "ui.hpp"
#include "util.hpp"

using namespace qqm;

namespace {

int waitForNetwork(int attempts, int interval_ms) {
    if (R_FAILED(nifmInitialize(NifmServiceType_User))) return -1;
    int result = 0;
    for (int i = 0; i < attempts; ++i) {
        NifmInternetConnectionType type;
        u32 strength = 0;
        NifmInternetConnectionStatus status;
        if (R_SUCCEEDED(nifmGetInternetConnectionStatus(&type, &strength, &status)) &&
            status == NifmInternetConnectionStatus_Connected) {
            result = 1;
            break;
        }
        svcSleepThread((u64)interval_ms * 1000000ULL);
    }
    nifmExit();
    return result;
}

} // namespace

int main(int argc, char **argv) {
    // 目录先建好，日志才有地方写
    mkdir("sdmc:/switch", 0777);
    mkdir("sdmc:/switch/qqmusic", 0777);
    mkdir("sdmc:/switch/qqmusic/logs", 0777);
    mkdir("sdmc:/switch/qqmusic/cache", 0777);
    mkdir("sdmc:/switch/qqmusic/cache/audio", 0777);
    mkdir("sdmc:/switch/qqmusic/cache/cover", 0777);

    romfsInit();
    logInit();
    logf("===== QQ 音乐 for Switch 启动 =====");

    plInitialize(PlServiceType_User);
    socketInitializeDefault();

    if (!waitForNetwork(20, 500)) {
        logf("[main] 网络未就绪，继续尝试");
    }

    Ui ui;
    if (!ui.init()) {
        logf("[main] UI 初始化失败，退出");
        plExit();
        socketExit();
        romfsExit();
        return 1;
    }

    while (!ui.wantQuit() && appletMainLoop()) {
        ui.frame();
        SDL_Delay(15);
    }

    logf("[main] 退出");
    ui.shutdown();
    plExit();
    socketExit();
    romfsExit();
    return 0;
}
