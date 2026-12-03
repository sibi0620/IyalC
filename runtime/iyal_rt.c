/* Minimal portable socket, threading, timing, process & filesystem ABI bridge for Iyal across Windows, Linux, and macOS. */
#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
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
#include <dirent.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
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
    if (ms > 0) {
        struct timespec req;
        req.tv_sec = (time_t)(ms / 1000);
        req.tv_nsec = (long)((ms % 1000) * 1000000LL);
        nanosleep(&req, NULL);
    }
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

/* ---------- Portable Filesystem Runtime Bridge (std/fs.iyal) ---------- */

int32_t iyal_fs_exists(const char* path) {
    if (!path) return 0;
#ifdef _WIN32
    DWORD attr = GetFileAttributesA(path);
    return (attr != INVALID_FILE_ATTRIBUTES) ? 1 : 0;
#else
    struct stat st;
    return (stat(path, &st) == 0) ? 1 : 0;
#endif
}

int32_t iyal_fs_is_dir(const char* path) {
    if (!path) return 0;
#ifdef _WIN32
    DWORD attr = GetFileAttributesA(path);
    return (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) ? 1 : 0;
#else
    struct stat st;
    return (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) ? 1 : 0;
#endif
}

int32_t iyal_fs_mkdir(const char* path) {
    if (!path) return -1;
#ifdef _WIN32
    return (int32_t)_mkdir(path);
#else
    return (int32_t)mkdir(path, 0755);
#endif
}

int32_t iyal_fs_remove(const char* path) {
    if (!path) return -1;
    return (int32_t)remove(path);
}

char* iyal_fs_read_file(const char* path, int64_t* out_len) {
    if (out_len) *out_len = 0;
    if (!path) return NULL;
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long sz = ftell(f);
    if (sz < 0) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    char* buf = (char*)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t got = (sz > 0) ? fread(buf, 1, (size_t)sz, f) : 0;
    fclose(f);
    buf[got] = '\0';
    if (out_len) *out_len = (int64_t)got;
    return buf;
}

int32_t iyal_fs_write_file(const char* path, const char* data, int64_t len, int32_t append) {
    if (!path) return -1;
    FILE* f = fopen(path, append ? "ab" : "wb");
    if (!f) return -1;
    if (data && len > 0) {
        size_t written = fwrite(data, 1, (size_t)len, f);
        if (written != (size_t)len) {
            fclose(f);
            return -1;
        }
    }
    fclose(f);
    return 0;
}

char* iyal_fs_list_dir(const char* path) {
    if (!path) return NULL;
    size_t cap = 256;
    size_t used = 0;
    char* out = (char*)malloc(cap);
    if (!out) return NULL;
    out[0] = '\0';
#ifdef _WIN32
    size_t plen = strlen(path);
    char* pattern = (char*)malloc(plen + 4);
    if (!pattern) { free(out); return NULL; }
    memcpy(pattern, path, plen);
    if (plen > 0 && path[plen - 1] != '\\' && path[plen - 1] != '/') {
        pattern[plen++] = '\\';
    }
    pattern[plen++] = '*';
    pattern[plen] = '\0';
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    free(pattern);
    if (h == INVALID_HANDLE_VALUE) { free(out); return NULL; }
    do {
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) continue;
        size_t nlen = strlen(fd.cFileName);
        if (used + nlen + 2 > cap) {
            while (used + nlen + 2 > cap) cap *= 2;
            char* nb = (char*)realloc(out, cap);
            if (!nb) { FindClose(h); free(out); return NULL; }
            out = nb;
        }
        memcpy(out + used, fd.cFileName, nlen);
        used += nlen;
        out[used++] = '\n';
        out[used] = '\0';
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR* d = opendir(path);
    if (!d) { free(out); return NULL; }
    struct dirent* ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        size_t nlen = strlen(ent->d_name);
        if (used + nlen + 2 > cap) {
            while (used + nlen + 2 > cap) cap *= 2;
            char* nb = (char*)realloc(out, cap);
            if (!nb) { closedir(d); free(out); return NULL; }
            out = nb;
        }
        memcpy(out + used, ent->d_name, nlen);
        used += nlen;
        out[used++] = '\n';
        out[used] = '\0';
    }
    closedir(d);
#endif
    return out;
}

/* ---------------- Monotonic & Wall Timing ---------------- */

int64_t iyal_time_now_ns(void) {
#ifdef _WIN32
    LARGE_INTEGER freq, counter;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&counter);
    if (freq.QuadPart == 0) return 0;
    int64_t sec = counter.QuadPart / freq.QuadPart;
    int64_t rem = counter.QuadPart % freq.QuadPart;
    return sec * 1000000000LL + (rem * 1000000000LL) / freq.QuadPart;
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
#endif
}

int64_t iyal_time_unix_ms(void) {
#ifdef _WIN32
    FILETIME ft;
    ULARGE_INTEGER uli;
    GetSystemTimeAsFileTime(&ft);
    uli.LowPart = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    return (int64_t)((uli.QuadPart - 116444736000000000ULL) / 10000ULL);
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000LL);
#endif
}

/* ---------------- Extended Networking (DNS, UDP, Non-blocking, Poll) ---------------- */

int32_t iyal_net_resolve_ipv4(const char* host, uint32_t* out_ip_be) {
    if (!host || !out_ip_be) return -1;
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    struct addrinfo* res = NULL;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res) {
        return -1;
    }
    const struct sockaddr_in* sin = (const struct sockaddr_in*)res->ai_addr;
    *out_ip_be = sin->sin_addr.s_addr;
    freeaddrinfo(res);
    return 0;
}

int32_t iyal_net_set_nonblocking(int64_t sock, int32_t enabled) {
#ifdef _WIN32
    u_long mode = enabled ? 1UL : 0UL;
    return (int32_t)ioctlsocket((SOCKET)sock, FIONBIO, &mode);
#else
    int flags = fcntl((int)sock, F_GETFL, 0);
    if (flags < 0) return -1;
    if (enabled) flags |= O_NONBLOCK;
    else flags &= ~O_NONBLOCK;
    return (int32_t)fcntl((int)sock, F_SETFL, flags);
#endif
}

int32_t iyal_net_set_nodelay(int64_t sock, int32_t enabled) {
    int flag = enabled ? 1 : 0;
#ifdef _WIN32
    return (int32_t)setsockopt((SOCKET)sock, IPPROTO_TCP, TCP_NODELAY, (const char*)&flag, (int)sizeof(flag));
#else
    return (int32_t)setsockopt((int)sock, IPPROTO_TCP, TCP_NODELAY, &flag, (socklen_t)sizeof(flag));
#endif
}

int32_t iyal_net_set_reuseaddr(int64_t sock, int32_t enabled) {
    int flag = enabled ? 1 : 0;
#ifdef _WIN32
    return (int32_t)setsockopt((SOCKET)sock, SOL_SOCKET, SO_REUSEADDR, (const char*)&flag, (int)sizeof(flag));
#else
    return (int32_t)setsockopt((int)sock, SOL_SOCKET, SO_REUSEADDR, &flag, (socklen_t)sizeof(flag));
#endif
}

int32_t iyal_net_set_timeout_ms(int64_t sock, int32_t rx_ms, int32_t tx_ms) {
#ifdef _WIN32
    if (rx_ms >= 0) {
        DWORD tv = (DWORD)rx_ms;
        if (setsockopt((SOCKET)sock, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, (int)sizeof(tv)) != 0) return -1;
    }
    if (tx_ms >= 0) {
        DWORD tv = (DWORD)tx_ms;
        if (setsockopt((SOCKET)sock, SOL_SOCKET, SO_SNDTIMEO, (const char*)&tv, (int)sizeof(tv)) != 0) return -1;
    }
    return 0;
#else
    if (rx_ms >= 0) {
        struct timeval tv;
        tv.tv_sec = rx_ms / 1000;
        tv.tv_usec = (suseconds_t)((rx_ms % 1000) * 1000);
        if (setsockopt((int)sock, SOL_SOCKET, SO_RCVTIMEO, &tv, (socklen_t)sizeof(tv)) != 0) return -1;
    }
    if (tx_ms >= 0) {
        struct timeval tv;
        tv.tv_sec = tx_ms / 1000;
        tv.tv_usec = (suseconds_t)((tx_ms % 1000) * 1000);
        if (setsockopt((int)sock, SOL_SOCKET, SO_SNDTIMEO, &tv, (socklen_t)sizeof(tv)) != 0) return -1;
    }
    return 0;
#endif
}

int32_t iyal_net_getsock_port(int64_t sock) {
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
#ifdef _WIN32
    int len = (int)sizeof(addr);
    if (getsockname((SOCKET)sock, (struct sockaddr*)&addr, &len) != 0) return -1;
#else
    socklen_t len = (socklen_t)sizeof(addr);
    if (getsockname((int)sock, (struct sockaddr*)&addr, &len) != 0) return -1;
#endif
    return (int32_t)ntohs(addr.sin_port);
}

int32_t iyal_net_sendto_ipv4(int64_t sock, const char* buf, int32_t len, uint32_t ip_be, uint16_t port_be) {
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = ip_be;
    addr.sin_port = port_be;
#ifdef _WIN32
    return (int32_t)sendto((SOCKET)sock, buf, len, 0, (const struct sockaddr*)&addr, (int)sizeof(addr));
#else
    return (int32_t)sendto((int)sock, buf, (size_t)len, 0, (const struct sockaddr*)&addr, (socklen_t)sizeof(addr));
#endif
}

int32_t iyal_net_recvfrom_ipv4(int64_t sock, char* buf, int32_t len, uint32_t* out_ip_be, uint16_t* out_port_be) {
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
#ifdef _WIN32
    int alen = (int)sizeof(addr);
    int32_t n = (int32_t)recvfrom((SOCKET)sock, buf, len, 0, (struct sockaddr*)&addr, &alen);
#else
    socklen_t alen = (socklen_t)sizeof(addr);
    int32_t n = (int32_t)recvfrom((int)sock, buf, (size_t)len, 0, (struct sockaddr*)&addr, &alen);
#endif
    if (n >= 0) {
        if (out_ip_be) *out_ip_be = addr.sin_addr.s_addr;
        if (out_port_be) *out_port_be = addr.sin_port;
    }
    return n;
}

int32_t iyal_net_poll_read(int64_t sock, int32_t timeout_ms) {
#ifdef _WIN32
    WSAPOLLFD pfd;
    pfd.fd = (SOCKET)sock;
    pfd.events = POLLRDNORM;
    pfd.revents = 0;
    int r = WSAPoll(&pfd, 1, timeout_ms);
    if (r <= 0) return r;
    return (pfd.revents & (POLLRDNORM | POLLHUP | POLLERR)) ? 1 : 0;
#else
    struct pollfd pfd;
    pfd.fd = (int)sock;
    pfd.events = POLLIN;
    pfd.revents = 0;
    int r = poll(&pfd, 1, timeout_ms);
    if (r <= 0) return r;
    return (pfd.revents & (POLLIN | POLLHUP | POLLERR)) ? 1 : 0;
#endif
}

/* ---------------- Process, Environment, & Virtual Memory ---------------- */

int32_t iyal_env_set(const char* key, const char* val) {
    if (!key) return -1;
#ifdef _WIN32
    return (int32_t)_putenv_s(key, val ? val : "");
#else
    if (!val) return (int32_t)unsetenv(key);
    return (int32_t)setenv(key, val, 1);
#endif
}

char* iyal_os_cwd(void) {
    char buf[4096];
#ifdef _WIN32
    if (!_getcwd(buf, (int)sizeof(buf))) return NULL;
#else
    if (!getcwd(buf, sizeof(buf))) return NULL;
#endif
    size_t len = strlen(buf);
    char* out = (char*)malloc(len + 1);
    if (!out) return NULL;
    memcpy(out, buf, len + 1);
    return out;
}

char* iyal_exec_capture(const char* cmd, int32_t* out_exit_code) {
    if (!cmd) return NULL;
#ifdef _WIN32
    FILE* pipe = _popen(cmd, "r");
#else
    FILE* pipe = popen(cmd, "r");
#endif
    if (!pipe) {
        if (out_exit_code) *out_exit_code = -1;
        return NULL;
    }
    size_t cap = 256;
    size_t used = 0;
    char* out = (char*)malloc(cap);
    if (!out) {
#ifdef _WIN32
        _pclose(pipe);
#else
        pclose(pipe);
#endif
        return NULL;
    }
    out[0] = '\0';
    char chunk[256];
    size_t n = 0;
    while ((n = fread(chunk, 1, sizeof(chunk), pipe)) > 0) {
        if (used + n + 1 > cap) {
            while (used + n + 1 > cap) cap *= 2;
            char* nb = (char*)realloc(out, cap);
            if (!nb) {
                free(out);
#ifdef _WIN32
                _pclose(pipe);
#else
                pclose(pipe);
#endif
                return NULL;
            }
            out = nb;
        }
        memcpy(out + used, chunk, n);
        used += n;
        out[used] = '\0';
    }
#ifdef _WIN32
    int status = _pclose(pipe);
    if (out_exit_code) *out_exit_code = (int32_t)status;
#else
    int status = pclose(pipe);
    if (out_exit_code) {
        *out_exit_code = WIFEXITED(status) ? (int32_t)WEXITSTATUS(status) : (int32_t)status;
    }
#endif
    return out;
}

void* iyal_mmap_anon(int64_t bytes) {
    if (bytes <= 0) return NULL;
#ifdef _WIN32
    return VirtualAlloc(NULL, (SIZE_T)bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
#else
    void* p = mmap(NULL, (size_t)bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return (p == MAP_FAILED) ? NULL : p;
#endif
}

int32_t iyal_munmap_anon(void* ptr, int64_t bytes) {
    if (!ptr) return 0;
#ifdef _WIN32
    (void)bytes;
    return VirtualFree(ptr, 0, MEM_RELEASE) ? 0 : -1;
#else
    return (int32_t)munmap(ptr, (size_t)bytes);
#endif
}

int32_t iyal_net_poll_multi(const int64_t* fds, const int32_t* req_events,
                            int32_t* out_events, int32_t count, int32_t timeout_ms) {
    if (!fds || !req_events || !out_events || count <= 0) return 0;
    const int32_t maxStack = 64;
#ifdef _WIN32
    WSAPOLLFD stackBuf[64];
    WSAPOLLFD* pfd = (count <= maxStack) ? stackBuf : (WSAPOLLFD*)malloc((size_t)count * sizeof(WSAPOLLFD));
    if (!pfd) return -1;
    for (int32_t i = 0; i < count; ++i) {
        pfd[i].fd = (SOCKET)fds[i];
        short ev = 0;
        if (req_events[i] & 1) ev |= POLLRDNORM;
        if (req_events[i] & 2) ev |= POLLWRNORM;
        pfd[i].events = ev;
        pfd[i].revents = 0;
        out_events[i] = 0;
    }
    int r = WSAPoll(pfd, (ULONG)count, timeout_ms);
    if (r > 0) {
        for (int32_t i = 0; i < count; ++i) {
            int32_t out = 0;
            if (pfd[i].revents & (POLLRDNORM | POLLRDBAND | POLLHUP)) out |= 1;
            if (pfd[i].revents & POLLWRNORM) out |= 2;
            if (pfd[i].revents & (POLLERR | POLLNVAL)) out |= 4;
            out_events[i] = out;
        }
    }
    if (pfd != stackBuf) free(pfd);
    return r;
#else
    struct pollfd stackBuf[64];
    struct pollfd* pfd = (count <= maxStack) ? stackBuf : (struct pollfd*)malloc((size_t)count * sizeof(struct pollfd));
    if (!pfd) return -1;
    for (int32_t i = 0; i < count; ++i) {
        pfd[i].fd = (int)fds[i];
        short ev = 0;
        if (req_events[i] & 1) ev |= POLLIN;
        if (req_events[i] & 2) ev |= POLLOUT;
        pfd[i].events = ev;
        pfd[i].revents = 0;
        out_events[i] = 0;
    }
    int r = poll(pfd, (nfds_t)count, timeout_ms);
    if (r > 0) {
        for (int32_t i = 0; i < count; ++i) {
            int32_t out = 0;
            if (pfd[i].revents & (POLLIN | POLLHUP)) out |= 1;
            if (pfd[i].revents & POLLOUT) out |= 2;
            if (pfd[i].revents & (POLLERR | POLLNVAL)) out |= 4;
            out_events[i] = out;
        }
    }
    if (pfd != stackBuf) free(pfd);
    return r;
#endif
}
