/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Java as a module for Kodi. Kodi loads it when a disc asks for Java, tells it where the app's folder
 * is, and then uses it the way libbluray uses libjvm.so. */
#include <jni.h>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <pthread.h>

extern "C" void kodi_java_set_app_folder(const char *folder);
extern "C" const char *kodi_java_path(const char *path, char *out, size_t size);
extern "C" void kodi_java_memory(const char *when, void (*log)(const char *));
extern "C" int kodi_java_check_console(void (*log)(const char *));
extern "C" int kodi_java_option(const char *text, char *out, size_t size);
extern "C" void *__dlsym(void *handle, const char *name);

using Initializer = void (*)();
#ifndef __jvm_init_array_end /* a host test has its own */
extern "C" Initializer __jvm_init_array_start[], __jvm_init_array_end[];
#endif

namespace {
constexpr int kMostOptions = 128;
constexpr char kOptions[] = "/app0/assets/java17/kodi-options.txt";
void (*report)(const char *);
pthread_once_t constructors = PTHREAD_ONCE_INIT;

void run_constructors() {
    for (auto *p = __jvm_init_array_start; p != __jvm_init_array_end; ++p) if (*p) (*p)();
}

void say(const char *text) { if (report) report(text); }

/* Java prints in pieces; Kodi's log wants whole lines. */
int print(FILE *stream, const char *format, va_list args) {
    if (stream != stdout && stream != stderr) return std::vfprintf(stream, format, args);
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    static char line[2048];
    static size_t used;
    char text[2048];
    const int n = std::vsnprintf(text, sizeof(text), format, args);
    pthread_mutex_lock(&lock);
    for (const char *p = text; *p; ++p) {
        if (*p != '\n') line[used++] = *p;
        if (used && (*p == '\n' || used == sizeof(line) - 1)) {
            line[used] = 0;
            used = 0;
            say(line);
        }
    }
    pthread_mutex_unlock(&lock);
    return n;
}

void ended(int code) {
    char text[64];
    std::snprintf(text, sizeof(text), "Java asked to exit with code %d", code);
    say(text);
}

void aborted() { say("Java stopped because of an internal error"); }

jint create(JavaVM **vm, void **env, void *raw) {
    const auto *given = static_cast<const JavaVMInitArgs *>(raw);
    static JavaVMOption options[kMostOptions];
    static char lines[kMostOptions][1024];
    int n = 0;
    /* First, so that Java can say what is wrong with any of the others. */
    options[n++] = {const_cast<char *>("vfprintf"), reinterpret_cast<void *>(&print)};
    options[n++] = {const_cast<char *>("exit"), reinterpret_cast<void *>(&ended)};
    options[n++] = {const_cast<char *>("abort"), reinterpret_cast<void *>(&aborted)};
    for (int i = 0; i < given->nOptions && n < kMostOptions; ++i, ++n) {
        options[n] = given->options[i];
        if (kodi_java_option(options[n].optionString, lines[n], sizeof(lines[n]))) options[n].optionString = lines[n];
    }
    /* The last value given for an option is the one Java uses, so the file wins. */
    char path[1024];
    if (FILE *f = std::fopen(kodi_java_path(kOptions, path, sizeof(path)), "r")) {
        while (n < kMostOptions && std::fgets(lines[n], sizeof(lines[n]), f)) {
            lines[n][std::strcspn(lines[n], "\r\n")] = 0;
            if (lines[n][0] != '-') continue;
            options[n] = {lines[n], nullptr};
            ++n;
        }
        std::fclose(f);
    } else {
        say("kodi-options.txt is missing");
    }
    JavaVMInitArgs args = *given;
    args.options = options;
    args.nOptions = n;
    kodi_java_check_console(say);
    pthread_once(&constructors, run_constructors);
    kodi_java_memory("before Java", say);
    const jint result = JNI_CreateJavaVM(vm, env, &args);
    kodi_java_memory("with Java", say);
    if (result != JNI_OK) {
        std::snprintf(path, sizeof(path), "Java did not start: code %d, %d options", static_cast<int>(result), n);
        say(path);
    }
    return result;
}
} // namespace

/* The VM can report its thread stacks; Kodi has no use for them. */
extern "C" void ps5_lts_observe_worker_stack(const void *, size_t) {}

extern "C" __attribute__((visibility("default")))
void kodi_java_configure(const char *app_folder, void (*log)(const char *)) {
    report = log;
    kodi_java_set_app_folder(app_folder);
}

extern "C" __attribute__((visibility("default")))
void *kodi_java_symbol(const char *name) {
    if (!std::strcmp(name, "JNI_CreateJavaVM")) return reinterpret_cast<void *>(&create);
    if (!std::strcmp(name, "JNI_GetCreatedJavaVMs")) return reinterpret_cast<void *>(&JNI_GetCreatedJavaVMs);
    return __dlsym(RTLD_DEFAULT, name);
}
