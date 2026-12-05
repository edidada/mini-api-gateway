/*
 * gw_platform.h - thin portability layer (POSIX / Windows).
 *
 * Supported targets: Linux, macOS, *BSD, Windows (MSVC / MinGW).
 * Everything OS specific used by the gateway is wrapped here so the rest of
 * the code stays plain C11.
 */
#ifndef GW_PLATFORM_H
#define GW_PLATFORM_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN 1
#endif
#ifndef NOMINMAX
#define NOMINMAX 1
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>
#include <windows.h>
#include <process.h>
#include <direct.h>
#include <io.h>

#define GW_OS_WINDOWS 1
#define GW_PATH_SEP '\\'
#define GW_PATH_SEP_STR "\\"

typedef SOCKET gw_socket_t;
typedef int gw_socklen_t;
typedef intptr_t gw_ssize_t;

#define GW_INVALID_SOCKET INVALID_SOCKET
#define gw_socket_close closesocket
#define gw_socket_errno() WSAGetLastError()
#define GW_EWOULDBLOCK WSAEWOULDBLOCK
#define GW_EINTR WSAEINTR
#define GW_EINPROGRESS WSAEWOULDBLOCK
#define GW_ECONNRESET WSAECONNRESET
#define GW_ETIMEDOUT WSAETIMEDOUT

#ifndef GW_EXPORT
#define GW_EXPORT __declspec(dllexport)
#endif
#define GW_THREAD_RET DWORD
#define GW_THREAD_CALL WINAPI
#define GW_THREAD_ARG LPVOID

#else /* POSIX */

#include <unistd.h>
#include <pthread.h>
#include <dlfcn.h>
#include <errno.h>
#include <signal.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/uio.h>
#if defined(__linux__)
#include <sys/sendfile.h>
#endif
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>

#define GW_PATH_SEP '/'
#define GW_PATH_SEP_STR "/"

typedef int gw_socket_t;
typedef socklen_t gw_socklen_t;
typedef ssize_t gw_ssize_t;

#define GW_INVALID_SOCKET (-1)
#define gw_socket_close close
#define gw_socket_errno() errno
#define GW_EWOULDBLOCK EWOULDBLOCK
#define GW_EINTR EINTR
#define GW_EINPROGRESS EINPROGRESS
#define GW_ECONNRESET ECONNRESET
#define GW_ETIMEDOUT ETIMEDOUT

#ifndef GW_EXPORT
#define GW_EXPORT __attribute__((visibility("default")))
#endif
#define GW_THREAD_RET void *
#define GW_THREAD_CALL
#define GW_THREAD_ARG void *

#endif

/* ---------------------------------------------------------------- threads */

typedef GW_THREAD_RET(GW_THREAD_CALL *gw_thread_fn)(GW_THREAD_ARG);

typedef struct gw_thread {
#if defined(GW_OS_WINDOWS)
    HANDLE handle;
#else
    pthread_t handle;
#endif
    int started;
} gw_thread;

int gw_thread_start(gw_thread *t, gw_thread_fn fn, void *arg);
int gw_thread_join(gw_thread *t);
void gw_thread_detach(gw_thread *t);

typedef struct gw_mutex {
#if defined(GW_OS_WINDOWS)
    CRITICAL_SECTION cs;
#else
    pthread_mutex_t m;
#endif
} gw_mutex;

void gw_mutex_init(gw_mutex *m);
void gw_mutex_lock(gw_mutex *m);
void gw_mutex_unlock(gw_mutex *m);
void gw_mutex_destroy(gw_mutex *m);

typedef struct gw_rwlock {
#if defined(GW_OS_WINDOWS)
    SRWLOCK lock;
#else
    pthread_rwlock_t lock;
#endif
} gw_rwlock;

void gw_rwlock_init(gw_rwlock *l);
void gw_rwlock_rdlock(gw_rwlock *l);
void gw_rwlock_wrlock(gw_rwlock *l);
void gw_rwlock_unlock(gw_rwlock *l);
void gw_rwlock_destroy(gw_rwlock *l);

typedef struct gw_cond {
#if defined(GW_OS_WINDOWS)
    CONDITION_VARIABLE cv;
#else
    pthread_cond_t cv;
#endif
} gw_cond;

void gw_cond_init(gw_cond *c);
void gw_cond_wait(gw_cond *c, gw_mutex *m);
void gw_cond_signal(gw_cond *c);
void gw_cond_broadcast(gw_cond *c);
void gw_cond_destroy(gw_cond *c);

/* ------------------------------------------------------------------ time */

/* Monotonic milliseconds, used for all timeout / latency accounting. */
long long gw_now_ms(void);
/* Wall clock milliseconds since the Unix epoch, used for JWT and logs. */
long long gw_wall_ms(void);
void gw_sleep_ms(int ms);

/* -------------------------------------------------------- dynamic library */

typedef void *gw_lib;

gw_lib gw_lib_open(const char *path, char *err, size_t errlen);
void *gw_lib_sym(gw_lib lib, const char *name);
void gw_lib_close(gw_lib lib);
const char *gw_lib_ext(void);

/* -------------------------------------------------------------- filesystem */

int gw_mkdir_p(const char *path);
int gw_file_read_all(const char *path, char **out, size_t *out_len);
int gw_path_is_absolute(const char *path);
int gw_getpid(void);

/* ------------------------------------------------------------ networking */

int gw_net_init(void);
void gw_net_cleanup(void);

#endif /* GW_PLATFORM_H */
