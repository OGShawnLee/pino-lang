/* Private Win64 Winsock subset for the bundled TCC 0.9.27. */
#ifndef PINO_WINSOCK_TCC_H
#define PINO_WINSOCK_TCC_H

#if defined(_WIN32) && defined(__TINYC__)
#include <stddef.h>
#include <stdint.h>
#include <windows.h> /* WINAPI and WSAE* error codes from winerror.h */

#define WSAAPI WINAPI
#define AF_INET 2
#define SOCK_STREAM 1
#define SOL_SOCKET 0xffff
#define SO_REUSEADDR 0x0004
#define SO_EXCLUSIVEADDRUSE (~SO_REUSEADDR)
#define SO_ERROR 0x1007
#define SOMAXCONN 0x7fffffff
#define FIONBIO ((long)0x8004667eUL)
#define INVALID_SOCKET ((SOCKET)-1)
#define SOCKET_ERROR (-1)

typedef uintptr_t SOCKET;
typedef struct WSAData {
  unsigned short wVersion, wHighVersion, iMaxSockets, iMaxUdpDg;
  char* lpVendorInfo;
  char szDescription[257];
  char szSystemStatus[129];
} WSADATA;

struct in_addr {
  unsigned long s_addr;
};
struct sockaddr {
  unsigned short sa_family;
  char sa_data[14];
};
struct sockaddr_in {
  short sin_family;
  unsigned short sin_port;
  struct in_addr sin_addr;
  char sin_zero[8];
};
struct addrinfo {
  int ai_flags, ai_family, ai_socktype, ai_protocol;
  size_t ai_addrlen;
  char* ai_canonname;
  struct sockaddr* ai_addr;
  struct addrinfo* ai_next;
};
typedef struct fd_set {
  unsigned int fd_count;
  SOCKET fd_array[64];
} fd_set;
#ifndef _TIMEVAL_DEFINED
#define _TIMEVAL_DEFINED
struct timeval {
  long tv_sec, tv_usec;
};
#endif

int WSAAPI WSAStartup(unsigned short version, WSADATA* data);
int WSAAPI WSACleanup(void);
int WSAAPI WSAGetLastError(void);
int WSAAPI getaddrinfo(const char* host, const char* service, const struct addrinfo* hints, struct addrinfo** out);
void WSAAPI freeaddrinfo(struct addrinfo* addresses);
unsigned short WSAAPI htons(unsigned short value);
unsigned short WSAAPI ntohs(unsigned short value);
unsigned long WSAAPI htonl(unsigned long value);
unsigned long WSAAPI ntohl(unsigned long value);
SOCKET WSAAPI socket(int family, int type, int protocol);
int WSAAPI bind(SOCKET s, const struct sockaddr* addr, int len);
int WSAAPI listen(SOCKET s, int backlog);
int WSAAPI getsockname(SOCKET s, struct sockaddr* addr, int* len);
SOCKET WSAAPI accept(SOCKET s, struct sockaddr* addr, int* len);
int WSAAPI connect(SOCKET s, const struct sockaddr* addr, int len);
int WSAAPI ioctlsocket(SOCKET s, long cmd, unsigned long* arg);
int WSAAPI select(int nfds, fd_set* reads, fd_set* writes, fd_set* errors, const struct timeval* timeout);
int WSAAPI getsockopt(SOCKET s, int level, int option, char* value, int* len);
int WSAAPI setsockopt(SOCKET s, int level, int option, const char* value, int len);
int WSAAPI recv(SOCKET s, char* data, int len, int flags);
int WSAAPI send(SOCKET s, const char* data, int len, int flags);
int WSAAPI closesocket(SOCKET s);
#endif

/* Compile the same ABI probe against the shim and the real Win64 SDK. */
#if defined(_WIN64)
typedef char pino_check_socket[sizeof(SOCKET) == 8 ? 1 : -1];
typedef char pino_check_wsadata[sizeof(WSADATA) == 408 && offsetof(WSADATA, lpVendorInfo) == 8 &&
    offsetof(WSADATA, szDescription) == 16 && offsetof(WSADATA, szSystemStatus) == 273 ? 1 : -1];
typedef char pino_check_sockaddr[sizeof(struct sockaddr) == 16 && offsetof(struct sockaddr, sa_data) == 2 ? 1 : -1];
typedef char pino_check_ipv4[sizeof(struct in_addr) == 4 && sizeof(struct sockaddr_in) == 16 &&
    offsetof(struct sockaddr_in, sin_port) == 2 && offsetof(struct sockaddr_in, sin_addr) == 4 ? 1 : -1];
typedef char pino_check_addrinfo[sizeof(struct addrinfo) == 48 && offsetof(struct addrinfo, ai_addrlen) == 16 &&
    offsetof(struct addrinfo, ai_canonname) == 24 && offsetof(struct addrinfo, ai_addr) == 32 &&
    offsetof(struct addrinfo, ai_next) == 40 ? 1 : -1];
typedef char pino_check_fd_set[sizeof(fd_set) == 520 && offsetof(fd_set, fd_array) == 8 ? 1 : -1];
typedef char pino_check_timeval[sizeof(struct timeval) == 8 && offsetof(struct timeval, tv_usec) == 4 ? 1 : -1];
#endif
#endif /* PINO_WINSOCK_TCC_H */
