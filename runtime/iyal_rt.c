/* Minimal portable socket & threading ABI bridge for Iyal across Windows, Linux, and macOS. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
int32_t iyal_net_init(void) {
    WSADATA wsa;
    return (int32_t)WSAStartup(0x0202, &wsa);
}
int32_t iyal_net_close(int64_t sock) {
    return (int32_t)closesocket((SOCKET)sock);
}
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/socket.h>
#include <unistd.h>
int32_t iyal_net_init(void) { return 0; }
int32_t iyal_net_close(int64_t sock) { return (int32_t)close((int)sock); }
#endif

int32_t iyal_net_bind_ipv4(int64_t sock, uint32_t ip_net_order, uint16_t port_net_order) {
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = port_net_order;
    addr.sin_addr.s_addr = ip_net_order;
#ifdef _WIN32
    return (int32_t)bind((SOCKET)sock, (const struct sockaddr*)&addr, (int)sizeof(addr));
#else
    return (int32_t)bind((int)sock, (const struct sockaddr*)&addr, (socklen_t)sizeof(addr));
#endif
}

int32_t iyal_net_connect_ipv4(int64_t sock, uint32_t ip_net_order, uint16_t port_net_order) {
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = port_net_order;
    addr.sin_addr.s_addr = ip_net_order;
#ifdef _WIN32
    return (int32_t)connect((SOCKET)sock, (const struct sockaddr*)&addr, (int)sizeof(addr));
#else
    return (int32_t)connect((int)sock, (const struct sockaddr*)&addr, (socklen_t)sizeof(addr));
#endif
}

int64_t iyal_net_accept(int64_t sock) {
#ifdef _WIN32
    SOCKET c = accept((SOCKET)sock, NULL, NULL);
    return (c == INVALID_SOCKET) ? -1 : (int64_t)c;
#else
    return (int64_t)accept((int)sock, NULL, NULL);
#endif
}

/* ---------- Portable Concurrency Runtime Bridge (std/nool.iyal) ---------- */

typedef struct {
    void (*fn)(void*);
    void* env;
} IyalThreadStart;

#ifdef _WIN32
static DWORD WINAPI iyal_win_thread_trampoline(LPVOID arg) {
    IyalThreadStart* st = (IyalThreadStart*)arg;
    void (*fn)(void*) = st->fn;
    void* env = st->env;
    free(st);
    fn(env);
    return 0;
}

int64_t iyal_thread_spawn_raw(void* fn_ptr, void* env_ptr) {
    IyalThreadStart* st = (IyalThreadStart*)malloc(sizeof(IyalThreadStart));
    if (!st) return 0;
    memcpy(&st->fn, &fn_ptr, sizeof(st->fn));
    st->env = env_ptr;
    HANDLE h = CreateThread(NULL, 0, iyal_win_thread_trampoline, st, 0, NULL);
    if (!h) {
        free(st);
        return 0;
    }
    return (int64_t)(uintptr_t)h;
}

int32_t iyal_thread_join(int64_t handle) {
    if (!handle) return -1;
    HANDLE h = (HANDLE)(uintptr_t)handle;
    WaitForSingleObject(h, INFINITE);
    CloseHandle(h);
    return 0;
}

void iyal_sleep_ms(int64_t ms) {
    if (ms > 0) Sleep((DWORD)ms);
}

void* iyal_mutex_new(void) {
    CRITICAL_SECTION* cs = (CRITICAL_SECTION*)malloc(sizeof(CRITICAL_SECTION));
    if (cs) InitializeCriticalSection(cs);
    return cs;
}
void iyal_mutex_lock(void* m) {
    if (m) EnterCriticalSection((CRITICAL_SECTION*)m);
}
void iyal_mutex_unlock(void* m) {
    if (m) LeaveCriticalSection((CRITICAL_SECTION*)m);
}
void iyal_mutex_free(void* m) {
    if (m) {
        DeleteCriticalSection((CRITICAL_SECTION*)m);
        free(m);
    }
}

void* iyal_cond_new(void) {
    CONDITION_VARIABLE* cv = (CONDITION_VARIABLE*)malloc(sizeof(CONDITION_VARIABLE));
    if (cv) InitializeConditionVariable(cv);
    return cv;
}
void iyal_cond_wait(void* c, void* m) {
    if (c && m) SleepConditionVariableCS((CONDITION_VARIABLE*)c, (CRITICAL_SECTION*)m, INFINITE);
}
void iyal_cond_signal(void* c) {
    if (c) WakeConditionVariable((CONDITION_VARIABLE*)c);
}
void iyal_cond_broadcast(void* c) {
    if (c) WakeAllConditionVariable((CONDITION_VARIABLE*)c);
}
void iyal_cond_free(void* c) {
    free(c);
}
#else
static void* iyal_posix_thread_trampoline(void* arg) {
    IyalThreadStart* st = (IyalThreadStart*)arg;
    void (*fn)(void*) = st->fn;
    void* env = st->env;
    free(st);
    fn(env);
    return NULL;
}

int64_t iyal_thread_spawn_raw(void* fn_ptr, void* env_ptr) {
    IyalThreadStart* st = (IyalThreadStart*)malloc(sizeof(IyalThreadStart));
    pthread_t* th = (pthread_t*)malloc(sizeof(pthread_t));
    if (!st || !th) {
        free(st);
        free(th);
        return 0;
    }
    memcpy(&st->fn, &fn_ptr, sizeof(st->fn));
    st->env = env_ptr;
    if (pthread_create(th, NULL, iyal_posix_thread_trampoline, st) != 0) {
        free(st);
        free(th);
        return 0;
    }
    return (int64_t)(uintptr_t)th;
}

int32_t iyal_thread_join(int64_t handle) {
    if (!handle) return -1;
    pthread_t* th = (pthread_t*)(uintptr_t)handle;
    int rc = pthread_join(*th, NULL);
    free(th);
    return (int32_t)rc;
}

void iyal_sleep_ms(int64_t ms) {
    if (ms > 0) usleep((useconds_t)(ms * 1000));
}

void* iyal_mutex_new(void) {
    pthread_mutex_t* m = (pthread_mutex_t*)malloc(sizeof(pthread_mutex_t));
    if (m) pthread_mutex_init(m, NULL);
    return m;
}
void iyal_mutex_lock(void* m) {
    if (m) pthread_mutex_lock((pthread_mutex_t*)m);
}
void iyal_mutex_unlock(void* m) {
    if (m) pthread_mutex_unlock((pthread_mutex_t*)m);
}
void iyal_mutex_free(void* m) {
    if (m) {
        pthread_mutex_destroy((pthread_mutex_t*)m);
        free(m);
    }
}

void* iyal_cond_new(void) {
    pthread_cond_t* cv = (pthread_cond_t*)malloc(sizeof(pthread_cond_t));
    if (cv) pthread_cond_init(cv, NULL);
    return cv;
}
void iyal_cond_wait(void* c, void* m) {
    if (c && m) pthread_cond_wait((pthread_cond_t*)c, (pthread_mutex_t*)m);
}
void iyal_cond_signal(void* c) {
    if (c) pthread_cond_signal((pthread_cond_t*)c);
}
void iyal_cond_broadcast(void* c) {
    if (c) pthread_cond_broadcast((pthread_cond_t*)c);
}
void iyal_cond_free(void* c) {
    if (c) {
        pthread_cond_destroy((pthread_cond_t*)c);
        free(c);
    }
}
#endif
