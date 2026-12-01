/* Minimal portable socket ABI bridge for Iyal std/net.iyal across Windows, Linux, and macOS. */
#include <stdint.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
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
