#ifndef EK_NET_H
#define EK_NET_H

// ek/net (L2, pure: no OS calls, so tests drive it): what networking needs between the sockets (ek_platform, L0)
// and the game (ek_net_* in ek.h, L4). Addresses (parse, format, what kind), whole messages over a byte stream, and
// join codes: the host's addresses, port and secret in a few characters a friend pastes.
// ek_serve.c beside it is the tools' web server, not part of the runtime.

#include "base/ek_base.h"
#include "platform/ek_platform.h"

// ---------------------------------------------------------------------------
// Addresses

typedef enum {
  EK_NET_ADDR_NONE,
  EK_NET_ADDR_LOOPBACK,   // 127.0.0.0/8, ::1
  EK_NET_ADDR_PRIVATE,    // 10/8, 172.16/12, 192.168/16, fc00::/7: a home or office network
  EK_NET_ADDR_SHARED,     // 100.64.0.0/10: the provider's NAT (CGNAT); nobody outside can reach it
  EK_NET_ADDR_LINK_LOCAL, // 169.254/16, fe80::/10
  EK_NET_ADDR_GLOBAL,     // reachable from the internet, if nothing blocks it
  EK_NET_ADDR_OTHER,      // unspecified, multicast, documentation, reserved
} ek_net_addr_kind_t;

// "1.2.3.4", "1.2.3.4:5000", "::1", "[2001:db8::1]:5000". The port stays 0 when the text has none.
bool ek_net_addr_parse(sp_str_t text, ek_net_addr_t *out);
// The address as text ("[v6]:port" with a port), into out; returns its length (0: no address).
#define EK_NET_ADDR_TEXT 64u
u32  ek_net_addr_format(const ek_net_addr_t *a, bool with_port, c8 out[EK_NET_ADDR_TEXT]);
ek_net_addr_kind_t ek_net_addr_kind(const ek_net_addr_t *a);
bool ek_net_addr_equal(const ek_net_addr_t *a, const ek_net_addr_t *b); // family, address and port

// ---------------------------------------------------------------------------
// Messages over a byte stream (TCP): each is a 2-byte length (little-endian) and its bytes. A length of 0 or over
// EK_NET_MESSAGE_MAX means the other end doesn't speak this: the stream is broken. Fixed buffers, no allocation.

#define EK_NET_MESSAGE_MAX 16384u
#define EK_NET_STREAM_IN (EK_NET_MESSAGE_MAX + 2u)
#define EK_NET_STREAM_OUT (64u * 1024u)

typedef struct {
  u8 in[EK_NET_STREAM_IN];
  u32 in_len;              // received, not yet taken
  u8 out[EK_NET_STREAM_OUT];
  u32 out_head, out_len;   // [out_head, out_len): queued, not yet sent
  bool broken;             // a bad length arrived
} ek_net_stream_t;

// Queues a message; false when it is too long or the queue has no room for it (then nothing is queued).
bool ek_net_stream_put(ek_net_stream_t *s, const void *msg, u32 len);
// The bytes to send now, and how many went out.
u32  ek_net_stream_outgoing(const ek_net_stream_t *s, const u8 **bytes);
void ek_net_stream_sent(ek_net_stream_t *s, u32 count);
// Where received bytes go (at most the returned count), and how many came.
u32  ek_net_stream_room(ek_net_stream_t *s, u8 **space);
void ek_net_stream_got(ek_net_stream_t *s, u32 count);
// The next whole message into out: its length, 0 when none is whole yet, -1 when the stream is broken (or the
// message is longer than cap).
s32  ek_net_stream_take(ek_net_stream_t *s, void *out, u32 cap);

// ---------------------------------------------------------------------------
// Join codes: up to EK_NET_CODE_ADDRS addresses (tried together: a LAN address, the public one, IPv6), each with its
// port, and a secret the host checks before letting anyone in. Crockford base32 (0-9 and letters without I, L, O,
// U; reading takes i/l as 1 and o as 0, any case, and skips spaces and dashes), in groups of four, ending with a
// check character: a typo is "that code is wrong", not a timeout. IPv4 alone is about 20 characters.

#define EK_NET_CODE_ADDRS 3u
#define EK_NET_CODE_TEXT 128u

typedef struct {
  ek_net_addr_t addrs[EK_NET_CODE_ADDRS];
  u32 count;
  u32 secret;
} ek_net_code_t;

typedef enum {
  EK_NET_CODE_OK,
  EK_NET_CODE_EMPTY,   // nothing that looks like a code
  EK_NET_CODE_BAD,     // a character that isn't in a code, or the wrong length
  EK_NET_CODE_TYPO,    // the check character doesn't match
  EK_NET_CODE_NEWER,   // made by a newer version of the game
} ek_net_code_err_t;

// The code as text; returns its length (0: no address in it).
u32 ek_net_code_write(const ek_net_code_t *code, c8 out[EK_NET_CODE_TEXT]);
ek_net_code_err_t ek_net_code_read(sp_str_t text, ek_net_code_t *out);

#endif
