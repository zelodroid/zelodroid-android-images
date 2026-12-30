// Native /proc filter for the scoped apps.
//
// The Java IoBridge hook in the buildhook module only covers readers that go
// through libcore. This module loads inside the target process before its code
// runs and inline-hooks the libc file openers, so a native SDK reading
// /proc/self/mountinfo or /proc/self/maps gets the same filtered view.

#include <android/log.h>
#include <ctype.h>
#include <fcntl.h>
#include <jni.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <unistd.h>

#include "shadowhook.h"
#include "zygisk.hpp"

#define LOG_TAG "ZeloProcFilter"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

namespace {

constexpr const char *kTargetsFile =
        "/data/adb/modules/zelodroid_procfilter/targets.txt";

const char *kMountNeedles[] = {
        "overlay", "/var/lib/docker", "/dev/root", "docker", nullptr};
const char *kMapsNeedles[] = {
        "lspd", "zygisk", "/data/adb", "magisk", "lsposed", nullptr};

using OpenAtFn = int (*)(int, const char *, int, ...);
using OpenFn = int (*)(const char *, int, ...);
using Open2Fn = int (*)(const char *, int);
using OpenAt2Fn = int (*)(int, const char *, int);
using SyscallFn = long (*)(long, ...);
using UnameFn = int (*)(struct utsname *);
using FopenFn = FILE *(*)(const char *, const char *);

OpenAtFn orig_openat = nullptr;
OpenFn orig_open = nullptr;
Open2Fn orig_open_2 = nullptr;
OpenAt2Fn orig_openat_2 = nullptr;
SyscallFn orig_syscall = nullptr;
UnameFn orig_uname = nullptr;
FopenFn orig_fopen = nullptr;
FopenFn orig_fopen64 = nullptr;
bool hooks_done = false;

bool contains_ci(const char *haystack, const char *needle) {
    size_t needle_len = strlen(needle);
    if (needle_len == 0) {
        return false;
    }
    for (const char *cursor = haystack; *cursor != '\0'; ++cursor) {
        size_t i = 0;
        while (i < needle_len && cursor[i] != '\0' &&
               tolower(static_cast<unsigned char>(cursor[i])) == needle[i]) {
            ++i;
        }
        if (i == needle_len) {
            return true;
        }
    }
    return false;
}

bool is_target_path(const char *path, const char *leaf) {
    if (path == nullptr) {
        return false;
    }
    char expected[128];
    snprintf(expected, sizeof(expected), "/proc/self/%s", leaf);
    if (strcmp(path, expected) == 0) {
        return true;
    }
    snprintf(expected, sizeof(expected), "/proc/thread-self/%s", leaf);
    if (strcmp(path, expected) == 0) {
        return true;
    }
    snprintf(expected, sizeof(expected), "/proc/%d/%s", getpid(), leaf);
    return strcmp(path, expected) == 0;
}

int real_openat_call(int dirfd, const char *path, int flags, mode_t mode) {
    if (orig_openat != nullptr) {
        return orig_openat(dirfd, path, flags, mode);
    }
    return static_cast<int>(syscall(SYS_openat, dirfd, path, flags, mode));
}

bool line_is_hidden(const char *line, bool maps) {
    const char **needles = maps ? kMapsNeedles : kMountNeedles;
    for (int i = 0; needles[i] != nullptr; ++i) {
        if (contains_ci(line, needles[i])) {
            return true;
        }
    }
    return false;
}

// Reads the real file once, drops the container/injection lines, and returns a
// memfd positioned at offset 0. Returns -1 when anything fails, in which case
// the caller passes the original open through untouched.
int filtered_fd(const char *path, bool maps) {
    int source = real_openat_call(AT_FDCWD, path, O_RDONLY | O_CLOEXEC, 0);
    if (source < 0) {
        return -1;
    }
    size_t capacity = 1u << 16;
    size_t length = 0;
    char *raw = static_cast<char *>(malloc(capacity));
    if (raw == nullptr) {
        close(source);
        return -1;
    }
    for (;;) {
        if (length + 4096 > capacity) {
            size_t next = capacity * 2;
            char *grown = static_cast<char *>(realloc(raw, next));
            if (grown == nullptr) {
                free(raw);
                close(source);
                return -1;
            }
            raw = grown;
            capacity = next;
        }
        ssize_t read_bytes = read(source, raw + length, capacity - length);
        if (read_bytes < 0) {
            free(raw);
            close(source);
            return -1;
        }
        if (read_bytes == 0) {
            break;
        }
        length += static_cast<size_t>(read_bytes);
    }
    close(source);

    char *kept = static_cast<char *>(malloc(length + 1));
    if (kept == nullptr) {
        free(raw);
        return -1;
    }
    size_t kept_len = 0;
    char *line = raw;
    char *end_of_file = raw + length;
    while (line < end_of_file) {
        char *newline = static_cast<char *>(memchr(line, '\n', end_of_file - line));
        size_t line_len = newline != nullptr
                ? static_cast<size_t>(newline - line)
                : static_cast<size_t>(end_of_file - line);
        char saved = '\0';
        if (newline != nullptr) {
            saved = *newline;
            *newline = '\0';
        }
        if (!line_is_hidden(line, maps)) {
            memcpy(kept + kept_len, line, line_len);
            kept_len += line_len;
            kept[kept_len++] = '\n';
        }
        if (newline != nullptr) {
            *newline = saved;
            line = newline + 1;
        } else {
            break;
        }
    }
    free(raw);

    int out = static_cast<int>(syscall(SYS_memfd_create, "zelodroid-proc", 0));
    if (out < 0) {
        free(kept);
        return -1;
    }
    size_t offset = 0;
    while (offset < kept_len) {
        ssize_t written = write(out, kept + offset, kept_len - offset);
        if (written <= 0) {
            close(out);
            free(kept);
            return -1;
        }
        offset += static_cast<size_t>(written);
    }
    free(kept);
    lseek(out, 0, SEEK_SET);
    return out;
}

bool readable(int flags) {
    return (flags & O_ACCMODE) == O_RDONLY;
}

mode_t vararg_mode(int flags, va_list args) {
    if ((flags & O_CREAT) != 0) {
        return static_cast<mode_t>(va_arg(args, int));
    }
    return 0;
}

int hook_openat(int dirfd, const char *path, int flags, ...) {
    va_list args;
    va_start(args, flags);
    mode_t mode = vararg_mode(flags, args);
    va_end(args);
    if (path != nullptr && readable(flags)) {
        if (is_target_path(path, "mountinfo")) {
            int fd = filtered_fd(path, false);
            if (fd >= 0) {
                return fd;
            }
        } else if (is_target_path(path, "maps")) {
            int fd = filtered_fd(path, true);
            if (fd >= 0) {
                return fd;
            }
        }
    }
    return real_openat_call(dirfd, path, flags, mode);
}

int hook_open(const char *path, int flags, ...) {
    va_list args;
    va_start(args, flags);
    mode_t mode = vararg_mode(flags, args);
    va_end(args);
    if (path != nullptr && readable(flags)) {
        if (is_target_path(path, "mountinfo")) {
            int fd = filtered_fd(path, false);
            if (fd >= 0) {
                return fd;
            }
        } else if (is_target_path(path, "maps")) {
            int fd = filtered_fd(path, true);
            if (fd >= 0) {
                return fd;
            }
        }
    }
    if (orig_open != nullptr) {
        return orig_open(path, flags, mode);
    }
    return real_openat_call(AT_FDCWD, path, flags, mode);
}

bool try_filtered(const char *path, int flags, int *out) {
    if (path == nullptr || !readable(flags)) {
        return false;
    }
    if (is_target_path(path, "mountinfo")) {
        int fd = filtered_fd(path, false);
        if (fd >= 0) {
            *out = fd;
            return true;
        }
    } else if (is_target_path(path, "maps")) {
        int fd = filtered_fd(path, true);
        if (fd >= 0) {
            *out = fd;
            return true;
        }
    }
    return false;
}

// Fortified callers (NDK _FORTIFY_SOURCE) never reach open()/openat(): the
// header renames them to __open_2/__openat_2, which issue the syscall
// directly. Without these hooks a native SDK reading /proc/self/maps through
// open() sees the unfiltered file (the ZeloDroid Check JNI imports __open_2).
int hook_open_2(const char *path, int flags) {
    int fd = -1;
    if (try_filtered(path, flags, &fd)) {
        return fd;
    }
    if (orig_open_2 != nullptr) {
        return orig_open_2(path, flags);
    }
    return real_openat_call(AT_FDCWD, path, flags | O_CLOEXEC, 0);
}

int hook_openat_2(int dirfd, const char *path, int flags) {
    int fd = -1;
    if (try_filtered(path, flags, &fd)) {
        return fd;
    }
    if (orig_openat_2 != nullptr) {
        return orig_openat_2(dirfd, path, flags);
    }
    return real_openat_call(dirfd, path, flags | O_CLOEXEC, 0);
}

// Raw syscall() callers (e.g. the Check JNI readSyscall) bypass every libc
// hook. libc's syscall() is a plain variadic function, so intercept it and
// filter openat() of the two /proc files, forwarding everything else as is.
long hook_syscall(long number, ...) {
    va_list args;
    va_start(args, number);
    long a1 = va_arg(args, long);
    long a2 = va_arg(args, long);
    long a3 = va_arg(args, long);
    long a4 = va_arg(args, long);
    long a5 = va_arg(args, long);
    long a6 = va_arg(args, long);
    va_end(args);
    if (number == __NR_openat) {
        int fd = -1;
        if (try_filtered(reinterpret_cast<const char *>(a2), static_cast<int>(a3), &fd)) {
            return fd;
        }
    }
    if (orig_syscall != nullptr) {
        return orig_syscall(number, a1, a2, a3, a4, a5, a6);
    }
    return -1;
}

// uname(2) reports the host hypervisor kernel (7.0.0-1020-azure on the cloud
// runner). The stage binds a phone release over /proc/sys/kernel/osrelease, so
// overlay the release field from that file; the rest of the utsname stays.
int hook_uname(struct utsname *buf) {
    if (orig_uname == nullptr) return -1;
    int rc = orig_uname(buf);
    if (rc == 0 && buf != nullptr) {
        int fd = real_openat_call(AT_FDCWD, "/proc/sys/kernel/osrelease", O_RDONLY | O_CLOEXEC, 0);
        if (fd >= 0) {
            char tmp[128];
            ssize_t n = read(fd, tmp, sizeof(tmp) - 1);
            close(fd);
            while (n > 0 && (tmp[n - 1] == '\n' || tmp[n - 1] == '\r' || tmp[n - 1] == ' ')) --n;
            if (n > 0 && n < static_cast<ssize_t>(sizeof(buf->release))) {
                memcpy(buf->release, tmp, static_cast<size_t>(n));
                buf->release[n] = '\0';
            }
        }
    }
    return rc;
}

FILE *hook_fopen(const char *path, const char *mode) {
    if (path != nullptr && mode != nullptr && mode[0] == 'r') {
        bool maps = is_target_path(path, "maps");
        if (maps || is_target_path(path, "mountinfo")) {
            int fd = filtered_fd(path, maps);
            if (fd >= 0) {
                FILE *file = fdopen(fd, mode);
                if (file != nullptr) {
                    return file;
                }
                close(fd);
            }
        }
    }
    if (orig_fopen != nullptr) {
        return orig_fopen(path, mode);
    }
    int fd = real_openat_call(AT_FDCWD, path, O_RDONLY, 0);
    return fd >= 0 ? fdopen(fd, mode) : nullptr;
}

FILE *hook_fopen64(const char *path, const char *mode) {
    if (path != nullptr && mode != nullptr && mode[0] == 'r') {
        bool maps = is_target_path(path, "maps");
        if (maps || is_target_path(path, "mountinfo")) {
            int fd = filtered_fd(path, maps);
            if (fd >= 0) {
                FILE *file = fdopen(fd, mode);
                if (file != nullptr) {
                    return file;
                }
                close(fd);
            }
        }
    }
    if (orig_fopen64 != nullptr) {
        return orig_fopen64(path, mode);
    }
    return hook_fopen(path, mode);
}

void hook_symbol(const char *symbol, void *replacement, void **original) {
    void *stub = shadowhook_hook_sym_name("libc.so", symbol, replacement, original);
    if (stub == nullptr) {
        int error = shadowhook_get_errno();
        LOGE("hook failed %s errno=%d %s", symbol, error,
             shadowhook_to_errmsg(error));
        return;
    }
    LOGI("hook %s stub=%p orig=%p", symbol, stub, *original);
}

void install_hooks() {
    if (hooks_done) {
        return;
    }
    hooks_done = true;
    int init = shadowhook_init(SHADOWHOOK_MODE_UNIQUE, false);
    LOGI("shadowhook init=%d errno=%d", init, shadowhook_get_errno());
    hook_symbol("openat", reinterpret_cast<void *>(hook_openat),
                reinterpret_cast<void **>(&orig_openat));
    hook_symbol("open", reinterpret_cast<void *>(hook_open),
                reinterpret_cast<void **>(&orig_open));
    hook_symbol("fopen", reinterpret_cast<void *>(hook_fopen),
                reinterpret_cast<void **>(&orig_fopen));
    hook_symbol("fopen64", reinterpret_cast<void *>(hook_fopen64),
                reinterpret_cast<void **>(&orig_fopen64));
    hook_symbol("__open_2", reinterpret_cast<void *>(hook_open_2),
                reinterpret_cast<void **>(&orig_open_2));
    hook_symbol("__openat_2", reinterpret_cast<void *>(hook_openat_2),
                reinterpret_cast<void **>(&orig_openat_2));
    hook_symbol("syscall", reinterpret_cast<void *>(hook_syscall),
                reinterpret_cast<void **>(&orig_syscall));
    hook_symbol("uname", reinterpret_cast<void *>(hook_uname),
                reinterpret_cast<void **>(&orig_uname));
    LOGI("hooks installed openat=%p open=%p fopen=%p fopen64=%p open_2=%p openat_2=%p syscall=%p uname=%p",
         orig_openat, orig_open, orig_fopen, orig_fopen64, orig_open_2, orig_openat_2,
         orig_syscall, orig_uname);
}

bool name_matches(const char *name, const char *target) {
    size_t len = strlen(target);
    if (strncmp(name, target, len) != 0) {
        return false;
    }
    return name[len] == '\0' || name[len] == ':';
}

bool is_target_process(const char *name) {
    if (name == nullptr || name[0] == '\0') {
        return false;
    }
    // Always cover the in-house test apps even if the targets file was
    // installed before a newly added package was appended to it.
    if (name_matches(name, "com.zelodroid.detect") ||
        name_matches(name, "com.zelodroid.sensorprobe") ||
        name_matches(name, "com.zelodroid.strongdetect") ||
        name_matches(name, "com.zelodroid.adsprobe") ||
        name_matches(name, "com.zelodroid.check")) {
        return true;
    }
    int fd = open(kTargetsFile, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        // Zygisk Assistant may unmount /data/adb before this runs for a
        // denylisted process, so keep every scoped package in the fallback.
        LOGI("targets file unreadable, using built-in targets");
        return name_matches(name, "com.zelodroid.detect") ||
               name_matches(name, "com.zelodroid.sensorprobe") ||
               name_matches(name, "com.zelodroid.strongdetect") ||
               name_matches(name, "com.zelodroid.adsprobe") ||
               name_matches(name, "com.zelodroid.check");
    }
    char buffer[2048];
    ssize_t count = read(fd, buffer, sizeof(buffer) - 1);
    close(fd);
    if (count <= 0) {
        return false;
    }
    buffer[count] = '\0';
    char *line = buffer;
    while (line != nullptr && *line != '\0') {
        char *newline = strchr(line, '\n');
        if (newline != nullptr) {
            *newline = '\0';
        }
        char *value = line;
        while (*value == ' ' || *value == '\t' || *value == '\r') {
            ++value;
        }
        size_t len = strlen(value);
        while (len > 0 && (value[len - 1] == ' ' || value[len - 1] == '\t' ||
                           value[len - 1] == '\r')) {
            value[--len] = '\0';
        }
        if (len > 0 && value[0] != '#' && name_matches(name, value)) {
            return true;
        }
        line = newline != nullptr ? newline + 1 : nullptr;
    }
    return false;
}

JNIEnv *g_env = nullptr;

class ProcFilterModule : public zygisk::ModuleBase {
public:
    void onLoad(zygisk::Api *api, JNIEnv *env) override {
        (void) api;
        g_env = env;
    }

    void preAppSpecialize(zygisk::AppSpecializeArgs *args) override {
        if (g_env == nullptr || args == nullptr) {
            return;
        }
        const char *name = g_env->GetStringUTFChars(args->nice_name, nullptr);
        if (name == nullptr) {
            return;
        }
        if (is_target_process(name)) {
            LOGI("target process %s", name);
            install_hooks();
        }
        g_env->ReleaseStringUTFChars(args->nice_name, name);
    }
};

}  // namespace

REGISTER_ZYGISK_MODULE(ProcFilterModule)