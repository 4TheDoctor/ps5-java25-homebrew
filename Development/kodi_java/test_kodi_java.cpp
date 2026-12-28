/* c++ -std=c++20 -I$JAVA_HOME/include -I$JAVA_HOME/include/darwin -o /tmp/t test_kodi_java.cpp && /tmp/t */
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <string>
#include <vector>
#include <jni.h>

static std::vector<std::string> given, said;
static jint answer = JNI_OK;
static int java_function;

/* Like the generated table of Java's functions: only these handles mean "any of Java's libraries". */
extern "C" void *__dlsym(void *handle, const char *name) {
    if (handle != RTLD_DEFAULT && handle != RTLD_SELF) return nullptr;
    return std::strcmp(name, "JVM_DefineModule") ? nullptr : &java_function;
}
extern "C" jint JNICALL JNI_CreateJavaVM(JavaVM **, void **, void *raw) {
    const auto *args = static_cast<JavaVMInitArgs *>(raw);
    given.clear();
    for (int i = 0; i < args->nOptions; ++i) given.push_back(args->options[i].optionString);
    /* Java complains through the function it was given, if it has reached it. */
    if (answer != JNI_OK && given[0] == "vfprintf") {
        va_list none{};
        reinterpret_cast<int (*)(FILE *, const char *, va_list)>(args->options[0].extraInfo)(stderr, "bad option\n", none);
    }
    return answer;
}
extern "C" jint JNICALL JNI_GetCreatedJavaVMs(JavaVM **, jsize, jsize *) { return JNI_OK; }
extern "C" void kodi_java_set_app_folder(const char *) {}
extern "C" const char *kodi_java_path(const char *, char *, size_t) { return KODI_OPTIONS; }
extern "C" void kodi_java_memory(const char *, void (*)(const char *)) {}
extern "C" int kodi_java_check_console(void (*)(const char *)) { return 0; }
extern "C" int kodi_java_option(const char *, char *, size_t) { return 0; }
static void nothing() {}
extern "C" { void (*__jvm_init_array_start[1])() = {nothing}; }
#define __jvm_init_array_end (__jvm_init_array_start + 1)
#include "kodi_java.cpp"

int main() {
    kodi_java_configure("/title", [](const char *text) { said.push_back(text); });
    /* libbluray asks for this one to know that Java is newer than version 8. */
    assert(kodi_java_symbol("JVM_DefineModule") == &java_function);
    assert(!kodi_java_symbol("JVM_Nothing"));
    auto start = reinterpret_cast<jint (*)(JavaVM **, void **, void *)>(kodi_java_symbol("JNI_CreateJavaVM"));
    JavaVMOption options[] = {{const_cast<char *>("-Xms256M"), nullptr}, {const_cast<char *>("-Xrs"), nullptr}};
    JavaVMInitArgs args{JNI_VERSION_1_4, 2, options, JNI_FALSE};
    assert(start(nullptr, nullptr, &args) == JNI_OK);
    assert(given[0] == "vfprintf" && given[3] == "-Xms256M" && given[4] == "-Xrs");
    assert(given[5] == "-Xint" && given.size() > 15); /* the file's own come last and win */
    said.clear();
    answer = JNI_EINVAL;
    assert(start(nullptr, nullptr, &args) == JNI_EINVAL);
    assert(said.size() == 2 && said[0] == "bad option" && said[1].find("code -6") != std::string::npos);
    std::puts("module ok");
}
