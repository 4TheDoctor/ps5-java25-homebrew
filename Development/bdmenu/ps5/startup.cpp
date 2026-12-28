/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Opens the disc in /app0/disc by itself, shows its Java menu, and writes what happened
 * to /download0/bdmenu. The controller works the menu; /app0/disc/keys.txt can too. */
#include "demo_renderer.hpp"
#include "pad.h"
#include "../bdmenu.h"
#include <jni.h>
#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <pthread.h>
#include <span>
#include <sys/stat.h>
#include <unistd.h>

using Initializer = void (*)();
extern "C" Initializer __jvm_init_array_start[], __jvm_init_array_end[];
extern "C" unsigned ps5DemoPresentationTargetHz() noexcept { return 60; }
/* The VM can report its thread stacks; this app has no use for them. */
extern "C" void ps5_lts_observe_worker_stack(const void *, size_t) {}

extern "C" void kodi_java_memory(const char *when, void (*log)(const char *));

namespace {
using ps5::demo::Canvas;

constexpr char kData[] = "/download0/bdmenu";
FILE *logfile;
pthread_mutex_t log_lock = PTHREAD_MUTEX_INITIALIZER;
std::uint32_t picture[BDMENU_WIDTH * BDMENU_HEIGHT];   /* what the screen shows */
std::uint32_t copy[BDMENU_WIDTH * BDMENU_HEIGHT];      /* what is being saved */
std::atomic<unsigned> queued_key{~0u};
std::atomic<int> state{0};                             /* 0 starting, 1 running, 2 ended, <0 failed */
unsigned shown;
int shown_state = -1000, pad = -1;
unsigned previous;

struct Timed { double at; unsigned key; };
Timed script[64];
unsigned script_size;

double seconds() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<double>(t.tv_sec) + t.tv_nsec / 1e9;
}

void write_log(const char *text) {
    if (!logfile) return;
    pthread_mutex_lock(&log_lock);
    std::fputs(text, logfile);
    const std::size_t n = std::strlen(text);
    if (!n || text[n - 1] != '\n') std::fputc('\n', logfile);
    std::fflush(logfile);
    pthread_mutex_unlock(&log_lock);
}

void note(const char *format, ...) {
    char line[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    write_log(line);
}

int print_vm(FILE *stream, const char *format, va_list args) {
    if (stream != stdout && stream != stderr) return std::vfprintf(stream, format, args);
    char line[2048];
    const int n = std::vsnprintf(line, sizeof(line), format, args);
    write_log(line);
    return n;
}
void exit_vm(int code) { note("== Java asked to exit with %d", code); }
void abort_vm() { write_log("== Java aborted"); }

void save_picture(int number, double at) {
    char path[128];
    const unsigned count = bdmenu_picture(copy);
    unsigned ms = 0;
    const int list = bdmenu_playlist(&ms);
    note("== picture %d at %.2f s: %u drawn, playlist %d at %u ms", number, at, count, list, ms);
    std::snprintf(path, sizeof(path), "%s/menu-%02d.rgba", kData, number);
    if (FILE *f = std::fopen(path, "wb")) {
        std::fwrite(copy, 1, sizeof(copy), f);
        std::fclose(f);
    }
}

void *play(void *) {
    double began = seconds();
    for (auto *p = __jvm_init_array_start; p != __jvm_init_array_end; ++p) if (*p) (*p)();
    note("== Java's own start-up code ran in %.3f s", seconds() - began);
    const bdmenu_config config{"/app0/disc", "/app0/disc/clips.txt", "/app0/assets/java17",
                               "/app0/assets/java17/extra/libbluray-j2se-1.5.2.jar", kData, write_log};
    began = seconds();
    const int opened = bdmenu_open(&config);
    note("== open: %d after %.2f s", opened, seconds() - began);
    kodi_java_memory("with the disc open", write_log);
    if (opened) { state = opened; return nullptr; }
    state = 1;
    began = seconds();
    unsigned seen = 0, next = 0;
    double changed = 0, key_at = 0;
    int saved = 0;
    while (!bdmenu_step()) {
        const double at = seconds() - began;
        const unsigned pictures = bdmenu_pictures();
        if (pictures != seen) {
            if (key_at > 0) { note("== first picture %.0f ms after the key", (at - key_at) * 1000); key_at = 0; }
            seen = pictures;
            changed = at;
        } else if (changed > 0 && at - changed > 0.7 && saved < 20) {
            save_picture(++saved, at);
            kodi_java_memory("with this picture", write_log);
            changed = 0;
        }
        unsigned key = queued_key.exchange(~0u);
        if (key == ~0u && next < script_size && at >= script[next].at) key = script[next++].key;
        if (key != ~0u) { key_at = at; bdmenu_key(key); }
    }
    write_log("== the disc stopped");
    bdmenu_close();
    state = 2;
    return nullptr;
}

void read_script() {
    FILE *f = std::fopen("/app0/disc/keys.txt", "r");
    if (!f) return;
    while (script_size < sizeof(script) / sizeof(script[0]) &&
           std::fscanf(f, "%lf %u", &script[script_size].at, &script[script_size].key) == 2)
        ++script_size;
    std::fclose(f);
}

bool update() noexcept {
    static const struct { unsigned button, key; } keys[] = {
        {0x10, 12}, {0x40, 13}, {0x80, 14}, {0x20, 15}, {0x4000, 16}, {0x1000, 11}, {0x8, 10}};
    if (pad >= 0) {
        PadSample samples[64]{};
        const int count = scePadRead(pad, samples, 64);
        for (int i = 0; i < count && count <= 64; ++i) {
            const unsigned buttons =
                samples[i].connected && !(samples[i].buttons & 0x80000000u) ? samples[i].buttons : 0;
            const unsigned pressed = buttons & ~previous;
            previous = buttons;
            for (const auto &k : keys) if (pressed & k.button) queued_key = k.key;
        }
    }
    const unsigned pictures = bdmenu_pictures();
    if (pictures == shown && state == shown_state) return false;
    shown = pictures;
    shown_state = state;
    return true;
}

void draw(Canvas &c) noexcept {
    if (state == 1 && shown) {
        bdmenu_picture(picture);
        c.blit_rgba(std::span<const std::uint32_t>(picture));
        return;
    }
    c.gradient(0xff2a1c10u, 0xff160d08u);
    c.label(100, 100, "Blu-ray Java menu - development test", 54, 0xfffaf3ebu);
    char text[160];
    if (state == 0) std::snprintf(text, sizeof(text), "Starting Java and opening the disc...");
    else if (state == 1) std::snprintf(text, sizeof(text), "Java is running. Waiting for the menu's first picture...");
    else if (state == 2) std::snprintf(text, sizeof(text), "The disc stopped.");
    else std::snprintf(text, sizeof(text), "The disc could not be opened. Code %d.", state.load());
    c.label(100, 220, text, 34, 0xffc1af9du);
    c.label(100, 290, "The report is in download0/bdmenu/report.log", 24, 0xffc1af9du);
}
} // namespace

/* Called by libbluray while it prepares Java's options. The strings are freed by the caller. */
extern "C" int kodi_java_check_console(void (*log)(const char *));

extern "C" int bdj_host_options(JavaVMOption *option, int max) {
    int n = 0;
    option[n].optionString = strdup("vfprintf");
    option[n++].extraInfo = reinterpret_cast<void *>(&print_vm);
    option[n].optionString = strdup("exit");
    option[n++].extraInfo = reinterpret_cast<void *>(&exit_vm);
    option[n].optionString = strdup("abort");
    option[n++].extraInfo = reinterpret_cast<void *>(&abort_vm);
    FILE *f = std::fopen("/app0/disc/java-options.txt", "r");
    char line[256];
    while (f && n < max && std::fgets(line, sizeof(line), f)) {
        line[std::strcspn(line, "\r\n")] = 0;
        if (line[0] != '-') continue;
        note("== Java option %s", line);
        option[n++].optionString = strdup(line);
    }
    if (f) std::fclose(f);
    return n;
}

int main() {
    mkdir(kData, 0777);
    char path[128];
    std::snprintf(path, sizeof(path), "%s/report.log", kData);
    logfile = std::fopen(path, "w");
    if (logfile) { dup2(fileno(logfile), 1); dup2(fileno(logfile), 2); } /* System.out and System.err */
    std::snprintf(path, sizeof(path), "%s/hs_err.log", kData);
    unlink(path);
    write_log("== Blu-ray Java menu test 01.000.007");
    note("== functions Java asks for that this console lacks: %d", kodi_java_check_console(write_log));
    kodi_java_memory("at the start", write_log);
    for (const char *folder : {"saved", "cache"}) {
        std::snprintf(path, sizeof(path), "%s/%s", kData, folder);
        mkdir(path, 0777);
    }
    read_script();
    sceUserServiceInitialize(nullptr);
    int user = -1;
    if (sceUserServiceGetInitialUser(&user) >= 0 && scePadInit() >= 0) pad = scePadOpen(user, 0, 0, nullptr);
    /* Kodi plays a disc on a thread of its own, so this does the same. */
    pthread_attr_t attributes;
    pthread_t thread;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, 4 * 1024 * 1024);
    const int rc = pthread_create(&thread, &attributes, play, nullptr);
    if (rc) { note("== no thread for the disc: %d", rc); state = -100 - rc; }
    ps5::demo::run_ui(draw, update, "Blu-ray Java menu test ready");
}
