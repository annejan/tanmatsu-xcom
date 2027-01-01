// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// Starts OpenXcom on its own task and gives it a way out, and tells it where
// its files are. After tanmatsu-devilutionx's port/dvx_tanmatsu.cpp, itself
// after tanmatsu-supaplex's port/sp_tanmatsu.c.

#include "oxc_tanmatsu.h"

#include <SDL.h>

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#include <unistd.h>

#include "audio_out.h"
#include "badge_script.h"
#include "bsp/device.h"
#include "bsp/input.h"
#include "crashlog.h"
#include "display.h"
#include "profiler.h"
#include "sdcache.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "sdl12_tanmatsu.h"
#include "sdlog.h"
#include "usb_mouse.h"

static const char TAG[] = "openxcom";

// Upstream's main(), renamed by the build (-Dmain=openxcom_main).
// A C++ function once renamed: -Dmain= takes away main's C linkage.
int openxcom_main(int argc, char** argv);

// The game's stack lives in PSRAM. Upstream runs on desktop stacks of
// megabytes; the heartbeat logs what is left.
#define GAME_STACK_SIZE (256 * 1024)

// How long the game gets to stop after the power button.
#define LEAVE_TIMEOUT_MS 5000

// How long a second oxc_tanmatsu_quit() waits for the first to restart.
#define QUIT_TIMEOUT_MS 10000

static TaskHandle_t game_handle = nullptr;

static void (*show_error)(const char* message);

// True from the moment the game is on its way out: it called exit(), or its
// main function returned.
static std::atomic<bool> exiting;

extern "C" __attribute__((noreturn)) void __wrap_exit(int status);

// The settings and the saved games. A run by a script (badge_script.h) has a
// folder of its own, next to the player's.
static const char* user_dir = OXC_USER_DIR;

static void game_task(void* arg)
{
    (void)arg;
    ESP_LOGI(TAG, "Starting OpenXcom, data in %s", OXC_DATA_DIR);
    sdlog_flush();
    // CrossPlatform::getHome() asks $HOME, also when -user is given.
    mkdir(user_dir, 0777);
    setenv("HOME", user_dir, 1);
    // The display is the game's base resolution: OpenXcom draws 320x200 in
    // 8 bits, and the PPA scales it (port/sdl12_video.c). No zoom on the CPU.
    static char a0[] = "openxcom";
    static char a1[] = "-data";
    static char a2[] = OXC_DATA_DIR "/";
    static char a3[] = "-user";
    static char a4[64];
    snprintf(a4, sizeof(a4), "%s/", user_dir);
    static char a5[] = "-cfg";
    char* const a6 = a4;
    static char a7[] = "-displayWidth";
    static char a8[] = "320";
    static char a9[] = "-displayHeight";
    static char a10[] = "200";
    static char a11[] = "-geoscapeScale";
    static char a12[] = "0";
    static char a13[] = "-battlescapeScale";
    static char a14[] = "0";
    static char a15[] = "-FPS";
    static char a16[] = "30";
    // Memory: 28 MB of PSRAM is free, and stock OpenXcom wants more
    // (NOTES.md, scout 3). The globe's surface cache is 7.4 MB on the
    // Geoscape. The autosave at the start of a battle builds a YAML tree of
    // the whole game, 3.6 to 6.7 MB on top of the battle. The intro decodes
    // FLC films while the game loads.
    static char a17[] = "-globeSurfaceCache";
    static char a18[] = "false";
    static char a19[] = "-autosave";
    static char a20[] = "false";
    static char a21[] = "-playIntro";
    static char a22[] = "false";
    char* argv[] = {a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16,
                    a17, a18, a19, a20, a21, a22, nullptr};
    const int argc   = sizeof(argv) / sizeof(argv[0]) - 1;
    const int result = openxcom_main(argc, argv);
    ESP_LOGI(TAG, "The game returned %d", result);
    __wrap_exit(result);
}

#ifndef OXC_RELEASE
// A failed allocation is noted here and logged by the heartbeat: what was
// asked for, and what was left. The hook runs on the stack of whichever
// task asked, which may be a small one (esp_timer, the input task, USB),
// so it does no logging itself. The release build logs nothing.
static portMUX_TYPE alloc_lock = portMUX_INITIALIZER_UNLOCKED;
static struct {
    unsigned    count;  // failures since the heartbeat last looked
    size_t      size;   // the last one
    uint32_t    caps;
    const char* function;
    size_t      internal_largest, psram_largest;  // at that moment
} alloc_failure;

static void alloc_failed(size_t size, uint32_t caps, const char* function)
{
    const size_t internal_largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    const size_t psram_largest    = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
    portENTER_CRITICAL_SAFE(&alloc_lock);
    alloc_failure.count++;
    alloc_failure.size             = size;
    alloc_failure.caps             = caps;
    alloc_failure.function         = function;
    alloc_failure.internal_largest = internal_largest;
    alloc_failure.psram_largest    = psram_largest;
    portEXIT_CRITICAL_SAFE(&alloc_lock);
}

// From the heartbeat: the last failed allocation, if there was one.
static void log_alloc_failure()
{
    portENTER_CRITICAL(&alloc_lock);
    const auto failure  = alloc_failure;
    alloc_failure.count = 0;
    portEXIT_CRITICAL(&alloc_lock);
    if (failure.count == 0) {
        return;
    }
    ESP_LOGW(TAG, "%u allocations failed; the last: %u bytes (caps 0x%x) in %s, largest free internal %u, PSRAM %u",
             failure.count, (unsigned)failure.size, (unsigned)failure.caps,
             failure.function ? failure.function : "?", (unsigned)failure.internal_largest,
             (unsigned)failure.psram_largest);
}
#endif

#ifndef OXC_RELEASE
// The game's messages go to a file on the card in the debug build
// (main/main.c). FAT only records the size of a file when it is closed or
// synced: without this the file is empty after a crash.
static void game_messages_sync()
{
    fflush(stdout);
    fsync(fileno(stdout));
}

// Every two seconds: is the game task alive, and how much memory is left.
static void heartbeat_task(void* arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        log_alloc_failure();
        sdcache_report();
        // Free sizes only: heap_caps_get_largest_free_block() walks every
        // block under the heap lock with interrupts off, 15-27 ms with many
        // small blocks, and the panel refresh comes late: light-blue
        // blinks in tanmatsu-fallout (its NOTES.md, build 15).
        ESP_LOGI(TAG, "alive: internal %u free, PSRAM %u free, game stack %u bytes left, frame %u",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 game_handle ? (unsigned)uxTaskGetStackHighWaterMark(game_handle) : 0u,
                 sdl12_video_frame_number());
        sdlog_sync();
        game_messages_sync();
    }
}
#endif

void oxc_tanmatsu_start(void (*show_error_function)(const char* message))
{
    show_error = show_error_function;
#if CONFIG_PM_ENABLE
    // The sdkconfig turns on dynamic frequency scaling. A game wants the CPU
    // at full speed all the time, not scaled down whenever a core idles.
    static esp_pm_lock_handle_t pm_lock;
    if (esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "openxcom", &pm_lock) == ESP_OK) {
        esp_pm_lock_acquire(pm_lock);
    }
#endif
#ifndef OXC_RELEASE
    heap_caps_register_failed_alloc_callback(alloc_failed);
#endif

    // The build stamp: ties a log to a binary.
    char sha[17] = {0};
    esp_app_get_elf_sha256(sha, sizeof(sha));
    ESP_LOGI(TAG, "Build %s, ELF %s", esp_app_get_description()->version, sha);

    sdcache_init();

#ifndef OXC_RELEASE
    badge_script_t script = {OXC_DATA_DIR, nullptr, sdl12_video_dump, sdl12_events_script_move};
    if (bsp_input_get_queue(&script.events) == ESP_OK && badge_script_start(&script)) {
        user_dir = OXC_USER_DIR "-keys";
    }
#endif

    BaseType_t res = xTaskCreatePinnedToCoreWithCaps(game_task, "oxc-game", GAME_STACK_SIZE, nullptr, 5, &game_handle,
                                                     0, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (res != pdPASS) {
        ESP_LOGE(TAG, "Could not start the game task");
        if (show_error != nullptr) {
            show_error("Not enough memory to start the game.");
        }
        oxc_tanmatsu_quit();
    }
    usb_mouse_start();
#ifndef OXC_RELEASE
    // Where the time goes: the game task here, the loader in sdl12_thread.c.
    // Only when /sd/openxcom/profile.on exists: the samples take 2.9 MB of
    // PSRAM, which Terror from the Deep needs.
    struct stat st;
    if (stat(OXC_DATA_DIR "/profile.on", &st) == 0) {
        profiler_start();
        profiler_add(0, game_handle);
    }
    // 8 KB in internal RAM: it logs through sdlog and syncs files on the card.
    xTaskCreatePinnedToCore(heartbeat_task, "oxc-heartbeat", 8192, nullptr, 2, nullptr, 1);
    crashlog_watch();
#endif
}

void oxc_tanmatsu_quit(void)
{
    // Two tasks can get here at the same moment: the game that stops, and
    // the power button's timer. Only the first one does the work.
    static std::atomic_flag quitting = ATOMIC_FLAG_INIT;
    if (quitting.test_and_set()) {
        // The first one restarts the badge within a few seconds. Should it
        // hang (a lock held by a task that will never let go), restart
        // from here.
        vTaskDelay(pdMS_TO_TICKS(QUIT_TIMEOUT_MS));
        bsp_device_restart_to_launcher();
        for (;;) {
            vTaskDelay(portMAX_DELAY);
        }
    }
    ESP_LOGI(TAG, "Quitting to the launcher");
    // A restart while the PPA writes a picture or I2S plays a block can
    // leave the badge on a light-blue screen instead of the launcher
    // (tanmatsu-scummvm). Stop the sound and let the last picture finish
    // first, but do not wait for ever: a game that hangs must still go.
    // The game task may still render: from here on its pictures are
    // dropped, so the one waited for is the last.
    audio_out_stop();
    if (!display_stop_ms(500)) {
        ESP_LOGW(TAG, "The last picture did not finish in 500 ms");
    }
#ifndef OXC_RELEASE
    // About 3 MB, a second or two: well inside the 10 s a second caller
    // of this function waits before it restarts the badge itself.
    profiler_stop(OXC_DATA_DIR "/profile.bin");
#endif
    fflush(stdout);
    fflush(stderr);
    fsync(fileno(stdout));
    sdlog_stop();
    bsp_device_restart_to_launcher();
    for (;;) {
        vTaskDelay(portMAX_DELAY);
    }
}

// The power button

// The game takes SDL_QUIT in its menus and in play, and leaves as it does
// when its window is closed. This task waits for that, and then stops
// waiting.
static void leave_task(void* arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(LEAVE_TIMEOUT_MS));
    if (!exiting.load()) {
        ESP_LOGW(TAG, "The game did not stop in %d ms", LEAVE_TIMEOUT_MS);
        oxc_tanmatsu_quit();
    }
    vTaskDelete(nullptr);
}

void oxc_tanmatsu_leave(void)
{
    static std::atomic_flag asked = ATOMIC_FLAG_INIT;
    if (asked.test_and_set()) {
        oxc_tanmatsu_quit();
    }
    ESP_LOGI(TAG, "Power button: asking the game to stop");
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_QUIT;
    SDL_PushEvent(&ev);
    // Without the task a second press still works.
    // 8 KB in internal RAM: it may run oxc_tanmatsu_quit() (logging, I2C,
    // FAT on the card, the restart).
    xTaskCreatePinnedToCore(leave_task, "oxc-leave", 8192, nullptr, 7, nullptr, 1);
}

// On the badge exit() means going back to the launcher (linked with
// -Wl,--wrap=exit). The game shows its own error dialog before it calls
// exit() with an error, when it can.
extern "C" __attribute__((noreturn)) void __wrap_exit(int status)
{
    static TaskHandle_t exit_task;

    ESP_LOGI(TAG, "exit(%d)", status);
    if (exiting.exchange(true)) {
        // A second exit(). From the task that shows the message: enough,
        // go. From another task: the first one finishes the work.
        if (xTaskGetCurrentTaskHandle() == exit_task) {
            oxc_tanmatsu_quit();
        }
        for (;;) {
            vTaskDelay(portMAX_DELAY);
        }
    }
    exit_task = xTaskGetCurrentTaskHandle();

    if (status != 0 && show_error != nullptr) {
        // No sound under the message.
        audio_out_stop();
        fflush(stdout);
        fflush(stderr);
        sdlog_flush();
        // Let the picture that is on its way to the panel get there first.
        display_present_wait_ms(500);
        // show_error waits for a key itself.
        sdl12_events_stop();
        show_error("The game stopped with an error.\n\nThe debug build keeps stdout.txt and\nopenxcom.log in /openxcom/user on the SD card.");
    }
    oxc_tanmatsu_quit();
    for (;;) {
    }
}

bool oxc_tanmatsu_have(const char* name)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", OXC_DATA_DIR, name);
    struct stat st;
    return stat(path, &st) == 0;
}
