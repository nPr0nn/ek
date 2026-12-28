// Windows: network sockets (ek_platform.h, "Network sockets"). Winsock (ws2_32.dll), non-blocking; a socket's handle
// is its SOCKET plus one (0 stays "none"). Interfaces and the gateway come from iphlpapi.dll. Both DLLs are linked
// (the builder's Windows list), so nothing is kept between calls: WSAStartup is counted, and each call that makes a
// socket makes sure it has run (it is cheap after the first time).

#include <ws2tcpip.h>
#include <iphlpapi.h>

static SOCKET ek_win32_sock(ek_platform_socket_t s) {
  return s.v ? (SOCKET)(s.v - 1u) : INVALID_SOCKET;
}

static ek_platform_socket_t ek_win32_socket(SOCKET s) {
  return (ek_platform_socket_t){ s != INVALID_SOCKET ? (u64)s + 1u : 0u };
}

static bool ek_win32_wsa(void) {
  WSADATA data;
  return WSAStartup(MAKEWORD(2, 2), &data) == 0;
}

static int ek_win32_sockaddr(const ek_net_addr_t *a, struct sockaddr_storage *ss) {
  EK_MEM_ZERO(ss, sizeof *ss);
  if (a->family == 6) {
    struct sockaddr_in6 *s6 = (struct sockaddr_in6 *)ss;
    s6->sin6_family = AF_INET6;
    s6->sin6_port = htons(a->port);
    s6->sin6_scope_id = a->scope;
    EK_MEM_COPY(&s6->sin6_addr, a->ip, 16);
    return (int)sizeof *s6;
  }
  struct sockaddr_in *s4 = (struct sockaddr_in *)ss;
  s4->sin_family = AF_INET;
  s4->sin_port = htons(a->port);
  EK_MEM_COPY(&s4->sin_addr, a->ip, 4);
  return (int)sizeof *s4;
}

static ek_net_addr_t ek_win32_addr(const struct sockaddr *sa) {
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

static bool ek_win32_nonblocking(SOCKET s) {
  u_long one = 1;
  return ioctlsocket(s, (long)FIONBIO, &one) == 0;
}

static void ek_win32_nodelay(SOCKET s) {
  BOOL one = TRUE;
  setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
}

static bool ek_win32_would_block(void) {
  int e = WSAGetLastError();
  return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS || e == WSAEINTR;
}

bool ek_platform_net_supported(ek_platform_t *p) {
  (void)p;
  return ek_win32_wsa();
}

ek_platform_socket_t ek_platform_tcp_listen(ek_platform_t *p, u16 port, u16 *bound) {
  (void)p;
  if (!ek_win32_wsa()) return (ek_platform_socket_t){0};
  SOCKET s = socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP);
  if (s != INVALID_SOCKET) { // IPv6 and IPv4 on one socket
    DWORD zero = 0;
    setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&zero, sizeof zero);
    ek_net_addr_t any = { .family = 6, .port = port };
    struct sockaddr_storage ss;
    int len = ek_win32_sockaddr(&any, &ss);
    if (bind(s, (struct sockaddr *)&ss, len) != 0) {
      closesocket(s);
      s = INVALID_SOCKET;
    }
  }
  if (s == INVALID_SOCKET) {
    s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return (ek_platform_socket_t){0};
    ek_net_addr_t any = { .family = 4, .port = port };
    struct sockaddr_storage ss;
    int len = ek_win32_sockaddr(&any, &ss);
    if (bind(s, (struct sockaddr *)&ss, len) != 0) {
      closesocket(s);
      return (ek_platform_socket_t){0};
    }
  }
  if (listen(s, 16) != 0 || !ek_win32_nonblocking(s)) {
    closesocket(s);
    return (ek_platform_socket_t){0};
  }
  struct sockaddr_storage ss;
  int len = sizeof ss;
  if (bound) *bound = getsockname(s, (struct sockaddr *)&ss, &len) == 0 ? ek_win32_addr((struct sockaddr *)&ss).port : port;
  return ek_win32_socket(s);
}

ek_platform_socket_t ek_platform_tcp_accept(ek_platform_t *p, ek_platform_socket_t listener, ek_net_addr_t *peer) {
  (void)p;
  struct sockaddr_storage ss;
  int len = sizeof ss;
  SOCKET s = accept(ek_win32_sock(listener), (struct sockaddr *)&ss, &len);
  if (s == INVALID_SOCKET) return (ek_platform_socket_t){0};
  if (!ek_win32_nonblocking(s)) {
    closesocket(s);
    return (ek_platform_socket_t){0};
  }
  ek_win32_nodelay(s);
  if (peer) *peer = ek_win32_addr((struct sockaddr *)&ss);
  return ek_win32_socket(s);
}

ek_platform_socket_t ek_platform_tcp_connect(ek_platform_t *p, const ek_net_addr_t *to) {
  (void)p;
  if ((to->family != 4 && to->family != 6) || !ek_win32_wsa()) return (ek_platform_socket_t){0};
  SOCKET s = socket(to->family == 6 ? AF_INET6 : AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s == INVALID_SOCKET) return (ek_platform_socket_t){0};
  if (!ek_win32_nonblocking(s)) {
    closesocket(s);
    return (ek_platform_socket_t){0};
  }
  ek_win32_nodelay(s);
  struct sockaddr_storage ss;
  int len = ek_win32_sockaddr(to, &ss);
  if (connect(s, (struct sockaddr *)&ss, len) != 0 && !ek_win32_would_block()) {
    closesocket(s);
    return (ek_platform_socket_t){0};
  }
  return ek_win32_socket(s);
}

s32 ek_platform_tcp_status(ek_platform_t *p, ek_platform_socket_t s) {
  (void)p;
  WSAPOLLFD pfd = { .fd = ek_win32_sock(s), .events = POLLWRNORM };
  if (pfd.fd == INVALID_SOCKET) return -1;
  int n = WSAPoll(&pfd, 1, 0);
  if (n < 0) return -1;
  if (n == 0) return 0;
  if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) return -1;
  int err = 0, len = sizeof err;
  if (getsockopt(pfd.fd, SOL_SOCKET, SO_ERROR, (char *)&err, &len) != 0 || err != 0) return -1;
  return 1;
}

s64 ek_platform_socket_send(ek_platform_t *p, ek_platform_socket_t s, const void *data, u64 len) {
  (void)p;
  int n = send(ek_win32_sock(s), (const char *)data, (int)EK_MIN(len, (u64)0x7FFFFFFF), 0);
  if (n >= 0) return n;
  return ek_win32_would_block() ? 0 : -1;
}

s64 ek_platform_socket_recv(ek_platform_t *p, ek_platform_socket_t s, void *data, u64 cap) {
  (void)p;
  int n = recv(ek_win32_sock(s), (char *)data, (int)EK_MIN(cap, (u64)0x7FFFFFFF), 0);
  if (n > 0) return n;
  if (n == 0) return -1;
  return ek_win32_would_block() ? 0 : -1;
}

ek_platform_socket_t ek_platform_udp_open(ek_platform_t *p, u32 family, u16 port) {
  (void)p;
  if (!ek_win32_wsa()) return (ek_platform_socket_t){0};
  SOCKET s = socket(family == 6 ? AF_INET6 : AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s == INVALID_SOCKET) return (ek_platform_socket_t){0};
  ek_net_addr_t any = { .family = (u8)(family == 6 ? 6 : 4), .port = port };
  struct sockaddr_storage ss;
  int len = ek_win32_sockaddr(&any, &ss);
  if (bind(s, (struct sockaddr *)&ss, len) != 0 || !ek_win32_nonblocking(s)) {
    closesocket(s);
    return (ek_platform_socket_t){0};
  }
  return ek_win32_socket(s);
}

bool ek_platform_udp_send(ek_platform_t *p, ek_platform_socket_t s, const ek_net_addr_t *to, const void *data, u64 len) {
  (void)p;
  struct sockaddr_storage ss;
  int sl = ek_win32_sockaddr(to, &ss);
  return sendto(ek_win32_sock(s), (const char *)data, (int)len, 0, (struct sockaddr *)&ss, sl) == (int)len;
}

s64 ek_platform_udp_recv(ek_platform_t *p, ek_platform_socket_t s, ek_net_addr_t *from, void *data, u64 cap) {
  (void)p;
  struct sockaddr_storage ss;
  int sl = sizeof ss;
  int n = recvfrom(ek_win32_sock(s), (char *)data, (int)EK_MIN(cap, (u64)0x7FFFFFFF), 0, (struct sockaddr *)&ss, &sl);
  if (n < 0) return ek_win32_would_block() || WSAGetLastError() == WSAECONNRESET ? 0 : -1; // a port unreachable answer
  if (from) *from = ek_win32_addr((struct sockaddr *)&ss);
  return n;
}

void ek_platform_socket_close(ek_platform_t *p, ek_platform_socket_t s) {
  (void)p;
  if (s.v) closesocket(ek_win32_sock(s));
}

u32 ek_platform_net_addresses(ek_platform_t *p, ek_net_addr_t *out, u32 max) {
  (void)p;
  ULONG size = 64u * 1024u;
  IP_ADAPTER_ADDRESSES *list = VirtualAlloc(NULL, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
  if (!list) return 0;
  u32 n = 0;
  ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
  if (GetAdaptersAddresses(AF_UNSPEC, flags, NULL, list, &size) == NO_ERROR) {
    for (IP_ADAPTER_ADDRESSES *a = list; a && n < max; a = a->Next) {
      if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
      for (IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u && n < max; u = u->Next) {
        ek_net_addr_t addr = ek_win32_addr(u->Address.lpSockaddr);
        if (addr.family) out[n++] = addr;
      }
    }
  }
  VirtualFree(list, 0, MEM_RELEASE);
  return n;
}

bool ek_platform_net_gateway(ek_platform_t *p, ek_net_addr_t *out) {
  (void)p;
  MIB_IPFORWARDROW row;
  DWORD somewhere = 0x08080808u; // the route to any public address is the default one
  if (GetBestRoute(somewhere, 0, &row) != NO_ERROR || row.dwForwardNextHop == 0) return false;
  *out = (ek_net_addr_t){ .family = 4 };
  EK_MEM_COPY(out->ip, &row.dwForwardNextHop, 4); // network order already
  return true;
}

// ProcessPrng (bcryptprimitives.dll, Windows 10+): what BCryptGenRandom calls, without a provider handle.
typedef BOOL(WINAPI ek_win32_process_prng_fn)(PBYTE data, SIZE_T len);

bool ek_platform_random_bytes(void *out, u64 len) {
  HMODULE lib = LoadLibraryExW(L"bcryptprimitives.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
  ek_win32_process_prng_fn *prng = lib ? (ek_win32_process_prng_fn *)(uintptr_t)GetProcAddress(lib, "ProcessPrng") : NULL;
  return prng && prng((PBYTE)out, (SIZE_T)len); // the library stays loaded: bcrypt keeps it anyway
}
