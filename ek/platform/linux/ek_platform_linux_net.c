// Linux: network sockets (ek_platform.h, "Network sockets"). BSD sockets, non-blocking; a socket's handle is its file
// descriptor plus one (0 stays "none"). Only POSIX calls (sp.h asks for _POSIX_C_SOURCE): accept then fcntl rather
// than accept4, and the interface flags' values spelled out where glibc hides their names.

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>

#define EK_LINUX_IFF_UP 0x1u
#define EK_LINUX_IFF_LOOPBACK 0x8u

static int ek_linux_fd(ek_platform_socket_t s) {
  return s.v ? (int)(s.v - 1u) : -1;
}

static ek_platform_socket_t ek_linux_socket(int fd) {
  return (ek_platform_socket_t){ fd >= 0 ? (u64)fd + 1u : 0u };
}

static socklen_t ek_linux_sockaddr(const ek_net_addr_t *a, struct sockaddr_storage *ss) {
  EK_MEM_ZERO(ss, sizeof *ss);
  if (a->family == 6) {
    struct sockaddr_in6 *s6 = (struct sockaddr_in6 *)ss;
    s6->sin6_family = AF_INET6;
    s6->sin6_port = htons(a->port);
    s6->sin6_scope_id = a->scope;
    EK_MEM_COPY(&s6->sin6_addr, a->ip, 16);
    return sizeof *s6;
  }
  struct sockaddr_in *s4 = (struct sockaddr_in *)ss;
  s4->sin_family = AF_INET;
  s4->sin_port = htons(a->port);
  EK_MEM_COPY(&s4->sin_addr, a->ip, 4);
  return sizeof *s4;
}

// An address from the system's; an IPv4 address seen through an IPv6 socket (::ffff:a.b.c.d) becomes IPv4 again.
static ek_net_addr_t ek_linux_addr(const struct sockaddr *sa) {
  ek_net_addr_t a = {0};
  if (sa->sa_family == AF_INET) {
    const struct sockaddr_in *s4 = (const struct sockaddr_in *)sa;
    a.family = 4;
    a.port = ntohs(s4->sin_port);
    EK_MEM_COPY(a.ip, &s4->sin_addr, 4);
  } else if (sa->sa_family == AF_INET6) {
    const struct sockaddr_in6 *s6 = (const struct sockaddr_in6 *)sa;
    const u8 *b = (const u8 *)&s6->sin6_addr;
    static const u8 mapped[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF };
    a.port = ntohs(s6->sin6_port);
    if (__builtin_memcmp(b, mapped, 12) == 0) {
      a.family = 4;
      EK_MEM_COPY(a.ip, b + 12, 4);
    } else {
      a.family = 6;
      a.scope = s6->sin6_scope_id;
      EK_MEM_COPY(a.ip, b, 16);
    }
  }
  return a;
}

static bool ek_linux_nonblocking(int fd) {
  int flags = fcntl(fd, F_GETFL, 0);
  return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0 && fcntl(fd, F_SETFD, FD_CLOEXEC) == 0;
}

static void ek_linux_nodelay(int fd) { // small messages go out at once
  int one = 1;
  setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
}

bool ek_platform_net_supported(ek_platform_t *p) {
  (void)p;
  return true;
}

ek_platform_socket_t ek_platform_tcp_listen(ek_platform_t *p, u16 port, u16 *bound) {
  (void)p;
  int fd = socket(AF_INET6, SOCK_STREAM, 0);
  if (fd >= 0) { // IPv6 and IPv4 on one socket
    int zero = 0, one = 1;
    setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &zero, sizeof zero);
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in6 any = { .sin6_family = AF_INET6, .sin6_port = htons(port), .sin6_addr = IN6ADDR_ANY_INIT };
    if (bind(fd, (struct sockaddr *)&any, sizeof any) != 0) {
      close(fd);
      fd = -1;
    }
  }
  if (fd < 0) { // no IPv6 here
    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return (ek_platform_socket_t){0};
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in any = { .sin_family = AF_INET, .sin_port = htons(port), .sin_addr = { htonl(INADDR_ANY) } };
    if (bind(fd, (struct sockaddr *)&any, sizeof any) != 0) {
      close(fd);
      return (ek_platform_socket_t){0};
    }
  }
  if (listen(fd, 16) != 0 || !ek_linux_nonblocking(fd)) {
    close(fd);
    return (ek_platform_socket_t){0};
  }
  struct sockaddr_storage ss;
  socklen_t len = sizeof ss;
  if (bound) *bound = getsockname(fd, (struct sockaddr *)&ss, &len) == 0 ? ek_linux_addr((struct sockaddr *)&ss).port : port;
  return ek_linux_socket(fd);
}

ek_platform_socket_t ek_platform_tcp_accept(ek_platform_t *p, ek_platform_socket_t listener, ek_net_addr_t *peer) {
  (void)p;
  struct sockaddr_storage ss;
  socklen_t len = sizeof ss;
  int fd = accept(ek_linux_fd(listener), (struct sockaddr *)&ss, &len);
  if (fd < 0) return (ek_platform_socket_t){0}; // EAGAIN: nobody waiting
  if (!ek_linux_nonblocking(fd)) {
    close(fd);
    return (ek_platform_socket_t){0};
  }
  ek_linux_nodelay(fd);
  if (peer) *peer = ek_linux_addr((struct sockaddr *)&ss);
  return ek_linux_socket(fd);
}

ek_platform_socket_t ek_platform_tcp_connect(ek_platform_t *p, const ek_net_addr_t *to) {
  (void)p;
  if (to->family != 4 && to->family != 6) return (ek_platform_socket_t){0};
  int fd = socket(to->family == 6 ? AF_INET6 : AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return (ek_platform_socket_t){0};
  if (!ek_linux_nonblocking(fd)) {
    close(fd);
    return (ek_platform_socket_t){0};
  }
  ek_linux_nodelay(fd);
  struct sockaddr_storage ss;
  socklen_t len = ek_linux_sockaddr(to, &ss);
  if (connect(fd, (struct sockaddr *)&ss, len) != 0 && errno != EINPROGRESS) {
    close(fd);
    return (ek_platform_socket_t){0};
  }
  return ek_linux_socket(fd);
}

s32 ek_platform_tcp_status(ek_platform_t *p, ek_platform_socket_t s) {
  (void)p;
  struct pollfd pfd = { .fd = ek_linux_fd(s), .events = POLLOUT };
  if (pfd.fd < 0) return -1;
  if (poll(&pfd, 1, 0) <= 0) return 0;
  int err = 0;
  socklen_t len = sizeof err;
  if (getsockopt(pfd.fd, SOL_SOCKET, SO_ERROR, &err, &len) != 0 || err != 0) return -1;
  return (pfd.revents & (POLLERR | POLLHUP)) ? -1 : 1;
}

s64 ek_platform_socket_send(ek_platform_t *p, ek_platform_socket_t s, const void *data, u64 len) {
  (void)p;
  ssize_t n = send(ek_linux_fd(s), data, (size_t)len, MSG_NOSIGNAL);
  if (n >= 0) return (s64)n;
  return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? 0 : -1;
}

s64 ek_platform_socket_recv(ek_platform_t *p, ek_platform_socket_t s, void *data, u64 cap) {
  (void)p;
  ssize_t n = recv(ek_linux_fd(s), data, (size_t)cap, 0);
  if (n > 0) return (s64)n;
  if (n == 0) return -1; // the other end closed
  return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? 0 : -1;
}

ek_platform_socket_t ek_platform_udp_open(ek_platform_t *p, u32 family, u16 port) {
  (void)p;
  int fd = socket(family == 6 ? AF_INET6 : AF_INET, SOCK_DGRAM, 0);
  if (fd < 0) return (ek_platform_socket_t){0};
  ek_net_addr_t any = { .family = (u8)(family == 6 ? 6 : 4), .port = port };
  struct sockaddr_storage ss;
  socklen_t len = ek_linux_sockaddr(&any, &ss);
  if (bind(fd, (struct sockaddr *)&ss, len) != 0 || !ek_linux_nonblocking(fd)) {
    close(fd);
    return (ek_platform_socket_t){0};
  }
  return ek_linux_socket(fd);
}

bool ek_platform_udp_send(ek_platform_t *p, ek_platform_socket_t s, const ek_net_addr_t *to, const void *data, u64 len) {
  (void)p;
  struct sockaddr_storage ss;
  socklen_t sl = ek_linux_sockaddr(to, &ss);
  return sendto(ek_linux_fd(s), data, (size_t)len, MSG_NOSIGNAL, (struct sockaddr *)&ss, sl) == (ssize_t)len;
}

s64 ek_platform_udp_recv(ek_platform_t *p, ek_platform_socket_t s, ek_net_addr_t *from, void *data, u64 cap) {
  (void)p;
  struct sockaddr_storage ss;
  socklen_t sl = sizeof ss;
  ssize_t n = recvfrom(ek_linux_fd(s), data, (size_t)cap, 0, (struct sockaddr *)&ss, &sl);
  if (n < 0) return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? 0 : -1;
  if (from) *from = ek_linux_addr((struct sockaddr *)&ss);
  return (s64)n;
}

void ek_platform_socket_close(ek_platform_t *p, ek_platform_socket_t s) {
  (void)p;
  if (s.v) close(ek_linux_fd(s));
}

u32 ek_platform_net_addresses(ek_platform_t *p, ek_net_addr_t *out, u32 max) {
  (void)p;
  struct ifaddrs *list = NULL;
  if (getifaddrs(&list) != 0) return 0;
  u32 n = 0;
  for (struct ifaddrs *i = list; i && n < max; i = i->ifa_next) {
    if (!i->ifa_addr || !(i->ifa_flags & EK_LINUX_IFF_UP) || (i->ifa_flags & EK_LINUX_IFF_LOOPBACK)) continue;
    if (i->ifa_addr->sa_family != AF_INET && i->ifa_addr->sa_family != AF_INET6) continue;
    out[n++] = ek_linux_addr(i->ifa_addr);
  }
  freeifaddrs(list);
  return n;
}

// /proc/net/route: the line whose destination is 00000000 with the gateway flag; addresses in hex, as stored
// (little-endian on every Linux we run on: the bytes come out in network order read from the end).
bool ek_platform_net_gateway(ek_platform_t *p, ek_net_addr_t *out) {
  (void)p;
  int fd = open("/proc/net/route", O_RDONLY | O_CLOEXEC);
  if (fd < 0) return false;
  c8 text[4096];
  ssize_t len = read(fd, text, sizeof text - 1);
  close(fd);
  if (len <= 0) return false;
  text[len] = 0;
  for (c8 *line = text; *line;) {
    c8 *end = line;
    while (*end && *end != '\n') end++;
    // Iface \t Destination \t Gateway \t Flags ...
    c8 *f = line;
    u32 field = 0;
    u32 values[3] = {0};
    while (f < end && field < 4) {
      while (f < end && *f != '\t') f++; // past this field
      if (f < end) f++;
      field++;
      if (field > 3) break;
      u32 v = 0;
      for (c8 *h = f; h < end && *h != '\t'; h++) {
        u32 d = *h >= '0' && *h <= '9' ? (u32)(*h - '0') : *h >= 'A' && *h <= 'F' ? (u32)(*h - 'A' + 10) : 16u;
        if (d == 16u) break;
        v = v << 4 | d;
      }
      values[field - 1] = v;
    }
    if (field >= 3 && values[0] == 0 && values[1] != 0 && (values[2] & 0x2u)) { // RTF_GATEWAY
      *out = (ek_net_addr_t){ .family = 4 };
      for (u32 b = 0; b < 4; b++) out->ip[b] = (u8)(values[1] >> (8 * b));
      return true;
    }
    line = *end ? end + 1 : end;
  }
  return false;
}

bool ek_platform_random_bytes(void *out, u64 len) {
  u8 *at = out;
  while (len) {
    long n = syscall(SYS_getrandom, at, (size_t)EK_MIN(len, (u64)256), 0u);
    if (n < 0) {
      if (errno == EINTR) continue;
      return false;
    }
    at += n;
    len -= (u64)n;
  }
  return true;
}
