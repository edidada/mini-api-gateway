/* platform.c - implementation of the portability layer. */

#include "gw_platform.h"

#include <time.h>

/* ---------------------------------------------------------------- threads */

int gw_thread_start(gw_thread *t, gw_thread_fn fn, void *arg)
{
    memset(t, 0, sizeof(*t));
#if defined(GW_OS_WINDOWS)
    t->handle = CreateThread(NULL, 0, fn, arg, 0, NULL);
    if (t->handle == NULL) {
        return -1;
    }
#else
    if (pthread_create(&t->handle, NULL, fn, arg) != 0) {
        return -1;
    }
#endif
    t->started = 1;
    return 0;
}

int gw_thread_join(gw_thread *t)
{
    if (!t->started) {
        return 0;
    }
#if defined(GW_OS_WINDOWS)
    WaitForSingleObject(t->handle, INFINITE);
    CloseHandle(t->handle);
    t->handle = NULL;
#else
    pthread_join(t->handle, NULL);
#endif
    t->started = 0;
    return 0;
}

void gw_thread_detach(gw_thread *t)
{
    if (!t->started) {
        return;
    }
#if defined(GW_OS_WINDOWS)
    CloseHandle(t->handle);
    t->handle = NULL;
#else
    pthread_detach(t->handle);
#endif
    t->started = 0;
}

void gw_mutex_init(gw_mutex *m)
{
#if defined(GW_OS_WINDOWS)
    InitializeCriticalSection(&m->cs);
#else
    pthread_mutex_init(&m->m, NULL);
#endif
}

void gw_mutex_lock(gw_mutex *m)
{
#if defined(GW_OS_WINDOWS)
    EnterCriticalSection(&m->cs);
#else
    pthread_mutex_lock(&m->m);
#endif
}

void gw_mutex_unlock(gw_mutex *m)
{
#if defined(GW_OS_WINDOWS)
    LeaveCriticalSection(&m->cs);
#else
    pthread_mutex_unlock(&m->m);
#endif
}

void gw_mutex_destroy(gw_mutex *m)
{
#if defined(GW_OS_WINDOWS)
    DeleteCriticalSection(&m->cs);
#else
    pthread_mutex_destroy(&m->m);
#endif
}

void gw_rwlock_init(gw_rwlock *l)
{
#if defined(GW_OS_WINDOWS)
    InitializeSRWLock(&l->lock);
#else
    pthread_rwlock_init(&l->lock, NULL);
#endif
}

void gw_rwlock_rdlock(gw_rwlock *l)
{
#if defined(GW_OS_WINDOWS)
    AcquireSRWLockShared(&l->lock);
#else
    pthread_rwlock_rdlock(&l->lock);
#endif
}

void gw_rwlock_wrlock(gw_rwlock *l)
{
#if defined(GW_OS_WINDOWS)
    AcquireSRWLockExclusive(&l->lock);
#else
    pthread_rwlock_wrlock(&l->lock);
#endif
}

void gw_rwlock_unlock(gw_rwlock *l)
{
#if defined(GW_OS_WINDOWS)
    /* SRW locks do not distinguish shared/exclusive on release. */
    ReleaseSRWLockExclusive(&l->lock);
#else
    pthread_rwlock_unlock(&l->lock);
#endif
}

void gw_rwlock_destroy(gw_rwlock *l)
{
#if defined(GW_OS_WINDOWS)
    (void)l;
#else
    pthread_rwlock_destroy(&l->lock);
#endif
}

void gw_cond_init(gw_cond *c)
{
#if defined(GW_OS_WINDOWS)
    InitializeConditionVariable(&c->cv);
#else
    pthread_cond_init(&c->cv, NULL);
#endif
}

void gw_cond_wait(gw_cond *c, gw_mutex *m)
{
#if defined(GW_OS_WINDOWS)
    SleepConditionVariableCS(&c->cv, &m->cs, INFINITE);
#else
    pthread_cond_wait(&c->cv, &m->m);
#endif
}

void gw_cond_signal(gw_cond *c)
{
#if defined(GW_OS_WINDOWS)
    WakeConditionVariable(&c->cv);
#else
    pthread_cond_signal(&c->cv);
#endif
}

void gw_cond_broadcast(gw_cond *c)
{
#if defined(GW_OS_WINDOWS)
    WakeAllConditionVariable(&c->cv);
#else
    pthread_cond_broadcast(&c->cv);
#endif
}

void gw_cond_destroy(gw_cond *c)
{
#if defined(GW_OS_WINDOWS)
    (void)c;
#else
    pthread_cond_destroy(&c->cv);
#endif
}

/* ------------------------------------------------------------------ time */

long long gw_now_ms(void)
{
#if defined(GW_OS_WINDOWS)
    return (long long)GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000L);
#endif
}

long long gw_wall_ms(void)
{
#if defined(GW_OS_WINDOWS)
    FILETIME ft;
    ULARGE_INTEGER ui;
    GetSystemTimeAsFileTime(&ft);
    ui.LowPart = ft.dwLowDateTime;
    ui.HighPart = ft.dwHighDateTime;
    /* 100ns intervals since 1601-01-01 */
    return (long long)((ui.QuadPart - 116444736000000000ULL) / 10000ULL);
#else
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000L);
#endif
}

void gw_sleep_ms(int ms)
{
    if (ms <= 0) {
        return;
    }
#if defined(GW_OS_WINDOWS)
    Sleep((DWORD)ms);
#else
    struct timespec req;
    req.tv_sec = ms / 1000;
    req.tv_nsec = (long)(ms % 1000) * 1000000L;
    while (nanosleep(&req, &req) == -1 && errno == EINTR) {
        /* keep sleeping */
    }
#endif
}

/* -------------------------------------------------------- dynamic library */

const char *gw_lib_ext(void)
{
#if defined(GW_OS_WINDOWS)
    return ".dll";
#elif defined(__APPLE__)
    return ".dylib";
#else
    return ".so";
#endif
}

gw_lib gw_lib_open(const char *path, char *err, size_t errlen)
{
#if defined(GW_OS_WINDOWS)
    HMODULE h = LoadLibraryA(path);
    if (h == NULL) {
        if (err != NULL && errlen > 0) {
            snprintf(err, errlen, "LoadLibrary(%s) failed: %lu", path,
                     (unsigned long)GetLastError());
        }
        return NULL;
    }
    return (gw_lib)h;
#else
    void *h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (h == NULL) {
        const char *e = dlerror();
        if (err != NULL && errlen > 0) {
            snprintf(err, errlen, "dlopen(%s) failed: %s", path, e != NULL ? e : "unknown");
        }
        return NULL;
    }
    return (gw_lib)h;
#endif
}

void *gw_lib_sym(gw_lib lib, const char *name)
{
#if defined(GW_OS_WINDOWS)
    return (void *)GetProcAddress((HMODULE)lib, name);
#else
    return dlsym(lib, name);
#endif
}

void gw_lib_close(gw_lib lib)
{
    if (lib == NULL) {
        return;
    }
#if defined(GW_OS_WINDOWS)
    FreeLibrary((HMODULE)lib);
#else
    dlclose(lib);
#endif
}

/* -------------------------------------------------------------- filesystem */

int gw_path_is_absolute(const char *path)
{
    if (path == NULL || path[0] == '\0') {
        return 0;
    }
#if defined(GW_OS_WINDOWS)
    if (path[0] == '\\' || path[0] == '/') {
        return 1;
    }
    if (((path[0] >= 'a' && path[0] <= 'z') || (path[0] >= 'A' && path[0] <= 'Z')) &&
        path[1] == ':') {
        return 1;
    }
    return 0;
#else
    return path[0] == '/';
#endif
}

int gw_mkdir_p(const char *path)
{
    char tmp[512];
    size_t len;
    size_t i;

    if (path == NULL || path[0] == '\0') {
        return 0;
    }
    len = strlen(path);
    if (len >= sizeof(tmp)) {
        return -1;
    }
    memcpy(tmp, path, len + 1);

    for (i = 1; i <= len; i++) {
        int at_end = (i == len);
        char saved = tmp[i];
        if (!at_end && tmp[i] != '/' && tmp[i] != '\\') {
            continue;
        }
        if (!at_end) {
            tmp[i] = '\0';
        }
        if (tmp[0] == '\0') {
            tmp[i] = saved;
            continue;
        }
        /* Skip drive letters like "C:". */
        if (i == 2 && tmp[1] == ':') {
            tmp[i] = saved;
            continue;
        }
#if defined(GW_OS_WINDOWS)
        _mkdir(tmp);
#else
        mkdir(tmp, 0755);
#endif
        if (!at_end) {
            tmp[i] = saved;
        }
    }
    return 0;
}

int gw_file_read_all(const char *path, char **out, size_t *out_len)
{
    FILE *fp;
    long size;
    char *data;
    size_t rd;

    *out = NULL;
    *out_len = 0;

    fp = fopen(path, "rb");
    if (fp == NULL) {
        return -1;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return -1;
    }
    size = ftell(fp);
    if (size < 0) {
        fclose(fp);
        return -1;
    }
    if (fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return -1;
    }
    data = (char *)malloc((size_t)size + 1);
    if (data == NULL) {
        fclose(fp);
        return -1;
    }
    rd = fread(data, 1, (size_t)size, fp);
    fclose(fp);
    data[rd] = '\0';
    *out = data;
    *out_len = rd;
    return 0;
}

int gw_getpid(void)
{
#if defined(GW_OS_WINDOWS)
    return (int)GetCurrentProcessId();
#else
    return (int)getpid();
#endif
}

/* ------------------------------------------------------------ networking */

int gw_net_init(void)
{
#if defined(GW_OS_WINDOWS)
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        return -1;
    }
#endif
    return 0;
}

void gw_net_cleanup(void)
{
#if defined(GW_OS_WINDOWS)
    WSACleanup();
#endif
}
