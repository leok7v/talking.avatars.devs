// shim.h: threading + timing primitives for macOS / POSIX.
// One header-style TU; static inline so it can be #include'd into multiple
// translation units without symbol conflicts.
//
// Provides:
//   now_ns()                            monotonic nanoseconds
//   sleep_ms(ms), sleep_us(us)          blocking sleep
//   shim_mutex_t  + mutex_init / destroy / lock / unlock
//   shim_cond_t   + cond_init  / destroy / wait / signal / broadcast
//   shim_thread_t + thread_spawn (detached fire-and-forget),
//                   shim_thread_create (joinable, optional stack size),
//                   thread_join

#ifndef SHIM_H
#define SHIM_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif

// Local OOM check so the shim is self-contained — every other TU that
// includes shim.h gets its own static copy, with no dependency on the
// engine's utils.c::oom.
static inline void * shim_oom(void * p) {
    if (!p) { fprintf(stderr, "OOM in shim\n"); abort(); }
    return p;
}

#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

typedef pthread_mutex_t shim_mutex_t;
typedef pthread_cond_t  shim_cond_t;
typedef pthread_t       shim_thread_t;

static inline uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static inline void sleep_us(unsigned us) { usleep((useconds_t)us); }
static inline void sleep_ms(unsigned ms) { usleep((useconds_t)ms * 1000u); }

static inline void mutex_init(shim_mutex_t * m)    { pthread_mutex_init(m, NULL); }
static inline void mutex_destroy(shim_mutex_t * m) { pthread_mutex_destroy(m); }
static inline void mutex_lock(shim_mutex_t * m)    { pthread_mutex_lock(m); }
static inline void mutex_unlock(shim_mutex_t * m)  { pthread_mutex_unlock(m); }

static inline void cond_init(shim_cond_t * c)      { pthread_cond_init(c, NULL); }
static inline void cond_destroy(shim_cond_t * c)   { pthread_cond_destroy(c); }
static inline void cond_wait(shim_cond_t * c, shim_mutex_t * m) {
    pthread_cond_wait(c, m);
}
static inline void cond_signal(shim_cond_t * c)    { pthread_cond_signal(c); }
static inline void cond_broadcast(shim_cond_t * c) { pthread_cond_broadcast(c); }

struct shim_thread_arg_ {
    void (*fn)(void *);
    void * arg;
};

static void * shim_thread_trampoline_(void * raw) {
    struct shim_thread_arg_ * ta = raw;
    ta->fn(ta->arg);
    free(ta);
    return NULL;
}

static inline int thread_spawn(void (*fn)(void *), void * arg) {
    int r = 0;
    struct shim_thread_arg_ * ta = shim_oom(malloc(sizeof(*ta)));
    ta->fn = fn;
    ta->arg = arg;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t t;
    if (pthread_create(&t, &attr, shim_thread_trampoline_, ta) != 0) {
        free(ta);
        r = -1;
    }
    pthread_attr_destroy(&attr);
    return r;
}

static inline int shim_thread_create(void (*fn)(void *), void * arg,
                                size_t stack_bytes,
                                shim_thread_t * out) {
    int r = 0;
    struct shim_thread_arg_ * ta = shim_oom(malloc(sizeof(*ta)));
    ta->fn = fn;
    ta->arg = arg;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    if (stack_bytes > 0) {
        pthread_attr_setstacksize(&attr, stack_bytes);
    }
    if (pthread_create(out, &attr, shim_thread_trampoline_, ta) != 0) {
        free(ta);
        r = -1;
    }
    pthread_attr_destroy(&attr);
    return r;
}

static inline int thread_join(shim_thread_t t) {
    pthread_join(t, NULL);
    return 0;
}

static inline int shim_num_cpus(void) {
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return (n > 0) ? (int)n : 1;
}

// Narrow Mach surface for task_info(BASIC_INFO); avoid mach.h.
#include <mach/mach_init.h>
#include <mach/task.h>
#include <mach/task_info.h>
static inline size_t shim_rss_bytes(void) {
    struct mach_task_basic_info info;
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
                  (task_info_t)&info, &count) == KERN_SUCCESS) {
        return (size_t)info.resident_size;
    }
    return 0;
}

static inline int shim_mmap_ro(const char * path,
                               void ** out_data, size_t * out_bytes) {
    int r = -1;
    *out_data  = NULL;
    *out_bytes = 0;
    int fd = open(path, O_RDONLY);
    if (fd >= 0) {
        struct stat st;
        if (fstat(fd, &st) == 0 && st.st_size > 0) {
            void * p = mmap(NULL, (size_t)st.st_size, PROT_READ,
                            MAP_PRIVATE, fd, 0);
            if (p != MAP_FAILED) {
                *out_data  = p;
                *out_bytes = (size_t)st.st_size;
                r = 0;
            }
        }
        close(fd);
    }
    return r;
}

static inline void shim_munmap(void * data, size_t bytes) {
    if (data != NULL && bytes > 0) { munmap(data, bytes); }
}

#include <limits.h>
#include <strings.h>
static inline int shim_access_r(const char * path) {
    return access(path, R_OK) == 0 ? 0 : -1;
}

static inline int shim_strcasecmp(const char * a, const char * b) {
    return strcasecmp(a, b);
}

static inline const char * shim_strcasestr(const char * hay, const char * needle) {
    return strcasestr(hay, needle);
}

static inline int shim_realpath(const char * in, char * out, size_t cap) {
    char tmp[PATH_MAX];
    int r = -1;
    if (realpath(in, tmp) != NULL) {
        size_t n = strlen(tmp);
        if (n < cap) { memcpy(out, tmp, n + 1); r = 0; }
    }
    return r;
}

#include <mach-o/dyld.h>
static inline int shim_exe_path(char * out, size_t cap) {
    uint32_t n = (uint32_t)cap;
    return (_NSGetExecutablePath(out, &n) == 0) ? 0 : -1;
}

static inline long shim_getline(char ** lineptr, size_t * n, FILE * stream) {
    ssize_t r = getline(lineptr, n, stream);
    return (long)r;
}

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#endif // SHIM_H
