/* Blocking IPv4 TCP over nonblocking sockets (D-195, D-197). */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE /* Keep SO_NOSIGPIPE visible alongside POSIX interfaces. */
#endif
#endif
#include "pino_net.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

#if defined(PINO_TEST_HTTP) && defined(PINO_THREADS)
static int32_t net_clock_calls;
int32_t pino_net_test_clock_calls(void) { return pino_atomic_add_fetch(&net_clock_calls, 0); }
#define NET_CLOCK_TICK() ((void)pino_atomic_add_fetch(&net_clock_calls, 1))
#else
#define NET_CLOCK_TICK() ((void)0)
#endif

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef __TINYC__
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#endif
#include "pino_winsock_tcc.h"
#ifdef __TINYC__
/* The private Winsock subset omits the TCP option constants. */
#ifndef IPPROTO_TCP
#define IPPROTO_TCP 6
#endif
#ifndef TCP_NODELAY
#define TCP_NODELAY 1
#endif
#endif

typedef SOCKET NetSocket;
typedef int NetSockLen;
#define NET_INVALID INVALID_SOCKET
#define NET_ERROR(name) WSA##name
#define NET_SEND_FLAGS 0
static int last_error(void) { return WSAGetLastError(); }
static void net_os_close(NetSocket fd) { closesocket(fd); }

static void net_cleanup(void) { WSACleanup(); }

/* Tri-state one-time init (0=uninit, 1=initializing, 2=ready) under PINO_THREADS. */
static int net_start(void) {
#ifdef PINO_THREADS
  static volatile long state = 0;
  static int error;
  for (;;) {
    long cur = InterlockedCompareExchange(&state, 0, 0);
    if (cur == 2) return error;
    if (cur == 0 && InterlockedCompareExchange(&state, 1, 0) == 0) {
      WSADATA data;
      int err = WSAStartup(0x0202, &data);
      if (err == 0 && atexit(net_cleanup) != 0) {
        WSACleanup();
        err = WSAENOBUFS;
      }
      error = err;
      InterlockedExchange(&state, 2);
      return err;
    }
    Sleep(0);
  }
#else
  static bool started;
  static int error;
  if (!started) {
    WSADATA data;
    started = true;
    error = WSAStartup(0x0202, &data);
    if (error == 0 && atexit(net_cleanup) != 0) {
      WSACleanup();
      error = WSAENOBUFS;
    }
  }
  return error;
#endif
}

int64_t pino_net_now_ms(void) {
  NET_CLOCK_TICK();
#ifdef __TINYC__
  /* Reuse pino_io.c's atomic/thread-safe GetTickCount64 lookup. */
  return pino_monotonic_ms();
#else
  return (int64_t)GetTickCount64();
#endif
}

static int nonblocking(NetSocket fd) {
  unsigned long on = 1;
  return ioctlsocket(fd, FIONBIO, &on) == SOCKET_ERROR ? last_error() : 0;
}

#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

typedef int NetSocket;
typedef socklen_t NetSockLen;
#define NET_INVALID (-1)
#define NET_ERROR(name) name
#ifdef SO_NOSIGPIPE
#define NET_SEND_FLAGS 0
#else
#define NET_SEND_FLAGS MSG_NOSIGNAL
#endif
static int last_error(void) { return errno; }
static void net_os_close(NetSocket fd) { close(fd); }
static int net_start(void) { return 0; }

int64_t pino_net_now_ms(void) {
  NET_CLOCK_TICK();
  struct timespec now;
  if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
    pino_panic_cstr_at("The monotonic clock is unavailable.", PINO_HERE);
  }
  return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static int nonblocking(NetSocket fd) {
  int flags = fcntl(fd, F_GETFL);
  if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) return errno;
#ifdef SO_NOSIGPIPE
  int on = 1;
  if (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on) < 0) return errno;
#endif
  return 0;
}
#endif

#if defined(PINO_TEST_HTTP) && defined(PINO_THREADS)
/* Count native ownership independently of stream RC and heap accounting. */
static int32_t net_accepts, net_sockets;
int32_t pino_net_test_accept_count(void) { return pino_atomic_add_fetch(&net_accepts, 0); }
int32_t pino_net_test_open_sockets(void) { return pino_atomic_add_fetch(&net_sockets, 0); }
static void net_opened(bool accepted) {
  if (accepted) pino_atomic_add_fetch(&net_accepts, 1);
  pino_atomic_add_fetch(&net_sockets, 1);
}
static void close_socket(NetSocket fd) {
  net_os_close(fd);
  pino_atomic_add_fetch(&net_sockets, -1);
}
#else
#define net_opened(accepted) ((void)0)
#define close_socket net_os_close
#endif

struct PinoTcpListener {
  PinoRcHeader hdr;
  NetSocket fd;
};

struct PinoTcpStream {
  PinoRcHeader hdr;
  NetSocket fd;
};

static void close_once(NetSocket* slot) {
  NetSocket fd = *slot;
  if (fd != NET_INVALID) {
    *slot = NET_INVALID;
    close_socket(fd); /* Never retry, even after EINTR. The number may have been reused. */
  }
}

void pino_tcp_listener_close(PinoTcpListener* listener) { close_once(&listener->fd); }
void pino_tcp_stream_close(PinoTcpStream* stream) { close_once(&stream->fd); }

PinoTcpListener* pino_tcp_listener_retain(PinoTcpListener* listener) {
  pino_rc_inc(&listener->hdr);
  return listener;
}

void pino_tcp_listener_release(PinoTcpListener* listener) {
  if (listener != NULL && pino_rc_dec(&listener->hdr)) {
    pino_tcp_listener_close(listener);
    pino_dealloc(pino_cur_alloc, listener, sizeof *listener);
  }
}

PinoTcpStream* pino_tcp_stream_retain(PinoTcpStream* stream) {
  pino_rc_inc(&stream->hdr);
  return stream;
}

void pino_tcp_stream_release(PinoTcpStream* stream) {
  if (stream != NULL && pino_rc_dec(&stream->hdr)) {
    pino_tcp_stream_close(stream);
    pino_dealloc(pino_cur_alloc, stream, sizeof *stream);
  }
}

#define INVALID_ADDRESS "Invalid network address."
#define CLOSED_SOCKET "This socket is closed."
#define WRITE_FAILED "Could not write to the connection."

/* All messages, including the operation-specific fallbacks, are static literals. */
static PinoNetResult failure(int error, const char* message) {
  int32_t kind = PINO_IOERR_GREMLIN;
  switch (error) {
#ifndef _WIN32
    case EPERM:
#endif
    case NET_ERROR(EACCES):
      kind = PINO_IOERR_PERMISSION_DENIED;
      message = "Network access was denied.";
      break;
    case NET_ERROR(ETIMEDOUT): message = "The connection timed out."; break;
    case NET_ERROR(ECONNREFUSED): message = "The connection was refused."; break;
    case NET_ERROR(ECONNRESET): message = "The connection was reset."; break;
    case NET_ERROR(EADDRINUSE): message = "This address is already in use."; break;
  }
  return (PinoNetResult){kind, PINO_STR_STATIC(message, (int64_t)strlen(message))};
}

static bool would_block(int error) {
#ifndef _WIN32
  if (error == EAGAIN) return true;
#endif
  return error == NET_ERROR(EWOULDBLOCK);
}

/* Wait for one descriptor. The caller retries the operation to distinguish
 * data, EOF and errors. Connect checks SO_ERROR even on writable sockets. */
static int wait_socket(NetSocket fd, bool writing, int64_t deadline) {
  for (;;) {
    int ms = -1; /* accept has no deadline */
    if (deadline != INT64_MAX) {
      int64_t now = pino_net_now_ms();
      if (now >= deadline) return NET_ERROR(ETIMEDOUT);
      ms = deadline - now > INT_MAX ? INT_MAX : (int)(deadline - now);
    }
#ifdef _WIN32
    fd_set ready, errors;
    ready.fd_count = errors.fd_count = 1;
    ready.fd_array[0] = errors.fd_array[0] = fd;
    struct timeval timeout = {ms / 1000, (ms % 1000) * 1000};
    int n = select(0, writing ? NULL : &ready, writing ? &ready : NULL,
                   writing ? &errors : NULL, ms < 0 ? NULL : &timeout);
#else
    struct pollfd poll_fd = {fd, writing ? POLLOUT : POLLIN, 0};
    int n = poll(&poll_fd, 1, ms);
#endif
    if (n > 0) return 0;
    if (n < 0) {
      int error = last_error();
      if (error != NET_ERROR(EINTR) && !would_block(error)) return error;
    }
  }
}

/* Consume the OS error immediately after a failed accept, recv or send.
 * A zero result means retry the operation against the original deadline. */
static int retry_io(NetSocket fd, bool writing, int64_t deadline, int error) {
  if (error == NET_ERROR(EINTR)) return 0;
  if (would_block(error)) return wait_socket(fd, writing, deadline);
  return error;
}

/* Split a borrowed span before constructing a C string for DNS. */
static bool split_address(const char* text, int64_t len, int64_t* host_len, uint16_t* port) {
  int64_t i = 0;
  while (i < len && text[i] != ':') {
    if ((unsigned char)text[i] <= ' ' || text[i] == 127) return false;
    i++;
  }
  if (i == 0 || i >= len - 1) return false;
  *host_len = i;
  unsigned value = 0;
  for (i++; i < len; i++) {
    if (text[i] < '0' || text[i] > '9') return false;
    value = value * 10 + (unsigned)(text[i] - '0');
    if (value > 65535) return false;
  }
  *port = (uint16_t)value;
  return true;
}

/* Require four decimal octets. In particular, do not let a resolver turn
 * shorthand such as "0" into a wildcard bind. */
static bool parse_ipv4(const char* host, int64_t len, uint32_t* ip) {
  int64_t i = 0;
  uint32_t value = 0;
  for (int part = 0; part < 4; part++) {
    if (part && (i == len || host[i++] != '.')) return false;
    int64_t start = i;
    unsigned octet = 0;
    while (i < len && host[i] >= '0' && host[i] <= '9') {
      octet = 10 * octet + (unsigned)(host[i++] - '0');
      if (octet > 255) return false;
    }
    if (i == start || (i - start > 1 && host[start] == '0')) return false;
    value = (value << 8) | octet;
  }
  *ip = value;
  return i == len;
}

static PinoTcpListenerResult listen_failure(int error, const char* message) {
  PinoNetResult e = failure(error, message);
  return (PinoTcpListenerResult){e.err_kind, e.err_msg, NULL};
}

PinoTcpListenerResult pino_net_listen(PinoString addr) {
  const char* text = pino_str_data(&addr);
  int64_t host_len;
  uint16_t port;
  uint32_t ip;
  if (!split_address(text, pino_str_len(&addr), &host_len, &port) || !parse_ipv4(text, host_len, &ip)) {
    return listen_failure(0, INVALID_ADDRESS);
  }
  int error = net_start();
  if (error) return listen_failure(error, "Could not start networking.");
  struct sockaddr_in local = {0};
  local.sin_family = AF_INET;
  local.sin_port = htons(port);
  local.sin_addr.s_addr = htonl(ip);
  NetSocket fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd == NET_INVALID) return listen_failure(last_error(), "Could not create a socket.");
  net_opened(false);

  error = nonblocking(fd);
  int on = 1;
#ifdef _WIN32
  /* Windows SO_REUSEADDR would let another listener take over a live port. */
  int option = SO_EXCLUSIVEADDRUSE;
#else
  int option = SO_REUSEADDR;
#endif
  if (!error && (setsockopt(fd, SOL_SOCKET, option, (const char*)&on, sizeof on) != 0 ||
                 bind(fd, (const struct sockaddr*)&local, sizeof local) != 0 || listen(fd, SOMAXCONN) != 0)) {
    error = last_error();
  }
  if (error) {
    close_socket(fd);
    return listen_failure(error, "Could not listen on this address.");
  }
  PinoTcpListener* listener = PINO_RC_ALLOC(pino_cur_alloc, sizeof *listener, 0, 0, "TCP listener");
  listener->fd = fd;
  return (PinoTcpListenerResult){0, PINO_STR_EMPTY, listener};
}

PinoNetAddrResult pino_tcp_listener_local_addr(PinoTcpListener* listener) {
  struct sockaddr_in local;
  NetSockLen len = sizeof local;
  if (listener->fd == NET_INVALID || getsockname(listener->fd, (struct sockaddr*)&local, &len) != 0) {
    PinoNetResult e = listener->fd == NET_INVALID ? failure(0, CLOSED_SOCKET)
                                                 : failure(last_error(), "Could not get the local address.");
    return (PinoNetAddrResult){e.err_kind, e.err_msg, PINO_STR_EMPTY};
  }
  unsigned ip = ntohl(local.sin_addr.s_addr);
  char buf[sizeof "255.255.255.255:65535"];
  int n = snprintf(buf, sizeof buf, "%u.%u.%u.%u:%u", ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255,
                   ip & 255, (unsigned)ntohs(local.sin_port));
  return (PinoNetAddrResult){0, PINO_STR_EMPTY, pino_str_from_bytes(buf, n)};
}

static PinoTcpStreamResult stream_failure(int error, const char* message) {
  PinoNetResult e = failure(error, message);
  return (PinoTcpStreamResult){e.err_kind, e.err_msg, NULL};
}

#ifdef PINO_TEST_NET
int pino_net_test_nodelay(PinoTcpStream* stream) {
  int value = 0;
  NetSockLen size = sizeof value;
  return getsockopt(stream->fd, IPPROTO_TCP, TCP_NODELAY, (char*)&value, &size) == 0 ? value : -1;
}
#endif

static PinoTcpStreamResult new_stream(NetSocket fd) {
  /* Connected, accepted and worker-adopted streams all pass here once. */
  int on = 1;
  (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const char*)&on, sizeof on);
  PinoTcpStream* stream = PINO_RC_ALLOC(pino_cur_alloc, sizeof *stream, 0, 0, "TCP stream");
  stream->fd = fd;
  return (PinoTcpStreamResult){0, PINO_STR_EMPTY, stream};
}

static PinoNetResult accept_socket(PinoTcpListener* listener, int64_t deadline, NetSocket* out) {
  if (listener->fd == NET_INVALID) return failure(0, CLOSED_SOCKET);
  for (;;) {
    NetSocket fd = accept(listener->fd, NULL, NULL);
    if (fd != NET_INVALID) {
      net_opened(true);
      int error = nonblocking(fd); /* Socket mode inheritance differs across hosts. */
      if (!error) {
        *out = fd;
        return (PinoNetResult){0, PINO_STR_EMPTY};
      }
      close_socket(fd);
      return failure(error, "Could not configure the connection.");
    }
    int error = retry_io(listener->fd, false, deadline, last_error());
#ifdef PINO_THREADS
    if (error == NET_ERROR(ETIMEDOUT) && deadline != INT64_MAX) return (PinoNetResult){0, PINO_STR_EMPTY};
#endif
    if (error) return failure(error, "Could not accept a connection.");
  }
}

PinoTcpStreamResult pino_tcp_listener_accept(PinoTcpListener* listener) {
  NetSocket fd = NET_INVALID;
  PinoNetResult r = accept_socket(listener, INT64_MAX, &fd);
  if (r.err_kind) return (PinoTcpStreamResult){r.err_kind, r.err_msg, NULL};
  return new_stream(fd);
}

#ifdef PINO_THREADS
PinoNetResult pino_net_accept_raw(PinoTcpListener* listener, int64_t deadline_ms, PinoNetRaw* out) {
  NetSocket fd = NET_INVALID;
  PinoNetResult r = accept_socket(listener, deadline_ms, &fd);
  out->handle = (uintptr_t)fd;
  out->accepted_ms = fd == NET_INVALID ? 0 : pino_net_now_ms();
  return r;
}

PinoTcpStream* pino_net_adopt_raw(PinoNetRaw* raw) {
  if (raw->handle == UINTPTR_MAX) return NULL;
  NetSocket fd = (NetSocket)raw->handle;
  raw->handle = UINTPTR_MAX;
  return new_stream(fd).value;
}

void pino_net_close_raw(PinoNetRaw* raw) {
  if (raw->handle != UINTPTR_MAX) {
    close_socket((NetSocket)raw->handle);
    raw->handle = UINTPTR_MAX;
  }
}
#endif

static int connect_to(NetSocket fd, const struct sockaddr* addr, NetSockLen len, int64_t deadline) {
  int error = nonblocking(fd);
  if (error) return error;
  if (connect(fd, addr, len) == 0) return 0;
  error = last_error();
  if (!would_block(error) && error != NET_ERROR(EINPROGRESS) && error != NET_ERROR(EINTR)) return error;

  for (;;) {
    error = wait_socket(fd, true, deadline);
    if (error) return error;
    int pending = 0;
    NetSockLen size = sizeof pending;
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, (char*)&pending, &size) == 0) return pending;
    error = last_error();
    if (error != NET_ERROR(EINTR) && !would_block(error)) return error;
  }
}

PinoTcpStreamResult pino_net_connect(PinoString addr) {
  const char* text = pino_str_data(&addr);
  int64_t host_len;
  uint16_t port;
  if (!split_address(text, pino_str_len(&addr), &host_len, &port) || port == 0) {
    return stream_failure(0, INVALID_ADDRESS);
  }
  int error = net_start();
  if (error) return stream_failure(error, "Could not start networking.");

  PinoString host = pino_str_from_bytes(text, host_len);
  char service[sizeof "65535"];
  snprintf(service, sizeof service, "%u", (unsigned)port);
  struct addrinfo hints = {0};
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  struct addrinfo* addresses = NULL;
  error = getaddrinfo(pino_str_data(&host), service, &hints, &addresses);
#ifndef _WIN32
#ifdef EAI_SYSTEM
  error = error == EAI_SYSTEM ? errno : (error != 0 ? -1 : 0);
#else
  error = error != 0 ? -1 : 0;
#endif
#endif
  pino_str_release(host);
  if (error) return stream_failure(error, "Could not resolve the host name.");

  /* System DNS may block. All candidates share one deadline after resolution. */
  int64_t deadline = pino_net_now_ms() + PINO_NET_TIMEOUT_MS;
  NetSocket fd = NET_INVALID;
  for (struct addrinfo* ai = addresses; ai != NULL; ai = ai->ai_next) {
    if (pino_net_now_ms() >= deadline) {
      error = NET_ERROR(ETIMEDOUT);
      break;
    }
    fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    if (fd == NET_INVALID) {
      error = last_error();
      continue;
    }
    net_opened(false);
    error = connect_to(fd, ai->ai_addr, (NetSockLen)ai->ai_addrlen, deadline);
    if (!error) break;
    close_once(&fd);
  }
  freeaddrinfo(addresses);
  if (fd == NET_INVALID) return stream_failure(error, "Could not connect to the host.");
  return new_stream(fd);
}

static PinoNetReadResult read_failure(int error, const char* message) {
  PinoNetResult e = failure(error, message);
  return (PinoNetReadResult){e.err_kind, e.err_msg, NULL, 0};
}

static PinoNetResult net_receive(PinoTcpStream* stream, uint8_t* data, size_t cap,
                                 int64_t deadline_ms, int64_t timeout_ms, size_t* count) {
  *count = 0;
  if (stream->fd == NET_INVALID) return failure(0, CLOSED_SOCKET);
  if (!data || !cap || cap > 1048576) return failure(0, "Invalid read buffer.");
  bool has_deadline = timeout_ms <= 0;
  if (has_deadline && deadline_ms != INT64_MAX && pino_net_now_ms() >= deadline_ms) {
    return failure(NET_ERROR(ETIMEDOUT), "Could not read from the connection.");
  }
  for (;;) {
    int n = (int)recv(stream->fd, (char*)data, (int)cap, 0);
    if (n >= 0) {
      *count = (size_t)n;
      return (PinoNetResult){0, PINO_STR_EMPTY};
    }
    if (!has_deadline) {
      int64_t now = pino_net_now_ms();
      deadline_ms = (now > 0 && timeout_ms > INT64_MAX - now) ? INT64_MAX : now + timeout_ms;
      has_deadline = true;
    }
    int error = retry_io(stream->fd, false, deadline_ms, last_error());
    if (error) return failure(error, "Could not read from the connection.");
    if (deadline_ms != INT64_MAX && pino_net_now_ms() >= deadline_ms) {
      return failure(NET_ERROR(ETIMEDOUT), "Could not read from the connection.");
    }
  }
}

static PinoNetReadResult net_read(PinoTcpStream* stream, int64_t max_bytes,
                                  int64_t deadline_ms, int64_t timeout_ms) {
  if (stream->fd == NET_INVALID) return read_failure(0, CLOSED_SOCKET);
  if (max_bytes < 1 || max_bytes > 1048576) {
    return read_failure(0, "The read size must be between 1 and 1048576 bytes.");
  }
  size_t cap = (size_t)max_bytes;
  uint8_t* data = PINO_ALLOC(pino_cur_alloc, cap, "TCP read buffer");
  size_t count;
  PinoNetResult r = net_receive(stream, data, cap, deadline_ms, timeout_ms, &count);
  if (!count) {
    pino_dealloc(pino_cur_alloc, data, cap);
    return (PinoNetReadResult){r.err_kind, r.err_msg, NULL, 0};
  }
  if (count < cap) data = PINO_REALLOC(pino_cur_alloc, data, cap, count, "TCP read buffer");
  return (PinoNetReadResult){0, PINO_STR_EMPTY, data, (int64_t)count};
}

PinoNetReadResult pino_tcp_stream_read_deadline(PinoTcpStream* stream, int64_t max_bytes, int64_t deadline_ms) {
  return net_read(stream, max_bytes, deadline_ms, 0);
}

PinoNetResult pino_tcp_stream_receive(PinoTcpStream* stream, uint8_t* data, size_t cap,
                                      int64_t deadline_ms, size_t* count) {
  return net_receive(stream, data, cap, deadline_ms, 0, count);
}

PinoNetResult pino_tcp_stream_receive_timeout(PinoTcpStream* stream, uint8_t* dst, int64_t cap,
                                              int64_t timeout_ms, int64_t* count) {
  if (!count) return failure(0, "Invalid read buffer.");
  *count = 0;
  if (stream == NULL || stream->fd == NET_INVALID) return failure(0, CLOSED_SOCKET);
  if (!dst || cap < 1 || cap > 1048576) return failure(0, "Invalid read buffer.");
  if (timeout_ms <= 0) return failure(NET_ERROR(ETIMEDOUT), "Could not read from the connection.");
  size_t n = 0;
  PinoNetResult r = net_receive(stream, dst, (size_t)cap, 0, timeout_ms, &n);
  *count = (int64_t)n;
  return r;
}

PinoNetReadResult pino_tcp_stream_read(PinoTcpStream* stream, int64_t max_bytes) {
  return net_read(stream, max_bytes, 0, PINO_NET_TIMEOUT_MS);
}

PinoReadIntoResult pino_tcp_stream_read_into(PinoTcpStream* stream, uint8_t* dst, int64_t cap) {
  if (stream == NULL || stream->fd == NET_INVALID) {
    PinoNetResult e = failure(0, CLOSED_SOCKET);
    return (PinoReadIntoResult){false, 0, e.err_kind, e.err_msg};
  }
  if (cap < 1 || cap > 1048576) {
    PinoNetResult e = failure(0, "The read size must be between 1 and 1048576 bytes.");
    return (PinoReadIntoResult){false, 0, e.err_kind, e.err_msg};
  }
  size_t count = 0;
  PinoNetResult r = net_receive(stream, dst, (size_t)cap, 0, PINO_NET_TIMEOUT_MS, &count);
  if (r.err_kind != 0) {
    return (PinoReadIntoResult){false, 0, r.err_kind, r.err_msg};
  }
  return (PinoReadIntoResult){true, (int64_t)count, 0, PINO_STR_EMPTY};
}

static PinoNetResult net_write(PinoTcpStream* stream, const uint8_t** remaining, int64_t* left,
                               int64_t deadline_ms, int64_t timeout_ms, int64_t* started_ms) {
  const uint8_t* data = *remaining;
  int64_t len = *left;
  if (!stream || stream->fd == NET_INVALID) return failure(0, CLOSED_SOCKET);
  if (len < 0 || (len > 0 && data == NULL)) return failure(0, "Invalid write buffer.");
  if (len == 0) return (PinoNetResult){0, PINO_STR_EMPTY};
  bool has_deadline = timeout_ms <= 0;
  if (has_deadline && deadline_ms != INT64_MAX && pino_net_now_ms() >= deadline_ms) {
    return failure(NET_ERROR(ETIMEDOUT), WRITE_FAILED);
  }
  while (len > 0) {
    int chunk = len > INT_MAX ? INT_MAX : (int)len;
    int n = (int)send(stream->fd, (const char*)data, chunk, NET_SEND_FLAGS);
    if (n > 0) {
      data += n;
      len -= n;
      *remaining = data;
      *left = len;
      if (len == 0) break;
    } else if (n == 0) {
      return failure(0, WRITE_FAILED);
    }
    int error = n < 0 ? last_error() : 0;
    if (!has_deadline) {
      int64_t now = pino_net_now_ms();
      if (started_ms) *started_ms = now;
      deadline_ms = (now > 0 && timeout_ms > INT64_MAX - now) ? INT64_MAX : now + timeout_ms;
      has_deadline = true;
    }
    if (error) error = retry_io(stream->fd, true, deadline_ms, error);
    if (error) return failure(error, WRITE_FAILED);
    if (deadline_ms != INT64_MAX && pino_net_now_ms() >= deadline_ms) {
      return failure(NET_ERROR(ETIMEDOUT), WRITE_FAILED);
    }
  }
  return (PinoNetResult){0, PINO_STR_EMPTY};
}

#ifdef PINO_THREADS
PinoNetResult pino_net_write_progress(PinoTcpStream* stream, const uint8_t** remaining, int64_t* left,
                                      int64_t deadline_ms) {
  return net_write(stream, remaining, left, deadline_ms, 0, NULL);
}

PinoNetResult pino_net_write_progress_timeout(PinoTcpStream* stream, const uint8_t** data, size_t* left,
                                              int64_t timeout_ms) {
  return pino_net_write_progress_poll(stream, data, left, timeout_ms, NULL);
}

PinoNetResult pino_net_write_progress_poll(PinoTcpStream* stream, const uint8_t** data, size_t* left,
                                           int64_t timeout_ms, int64_t* started_ms) {
  if (!data || !left || *left > (size_t)INT64_MAX) return failure(0, "Invalid write buffer.");
  if (timeout_ms <= 0) return failure(NET_ERROR(ETIMEDOUT), WRITE_FAILED);
  int64_t len = (int64_t)*left;
  PinoNetResult r = net_write(stream, data, &len, 0, timeout_ms, started_ms);
  *left = (size_t)len;
  return r;
}
#endif

PinoNetResult pino_tcp_stream_write_deadline(PinoTcpStream* stream, const uint8_t* data, int64_t len,
                                             int64_t deadline_ms) {
  return net_write(stream, &data, &len, deadline_ms, 0, NULL);
}

PinoNetResult pino_tcp_stream_write(PinoTcpStream* stream, const uint8_t* data, int64_t len) {
  return net_write(stream, &data, &len, 0, PINO_NET_TIMEOUT_MS, NULL);
}

#undef close_socket
#undef net_opened
