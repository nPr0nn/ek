// ek.h's networking: connections carrying whole messages over TCP, a host that lets in only those who hold its code's
// secret, and joining by a code (every address in it tried at once, the first to answer wins). Sockets come from
// ek_platform; framing, addresses and codes from ek/net (pure). Lane 0. Nothing blocks: every call does the socket
// work it can now; ek_net_update, once a frame from ek_frame's start, does the rest (accepting, connecting, sending
// what was queued, reading what came).
//
// The handshake, before the game sees a connection: the joiner sends "ekn2", the secret (big-endian) and its protocol
// (ek_net_set_protocol) as its first message; the host answers "ekok", "ekno" when the protocol is another one, or
// closes the connection if the secret is wrong (or nothing comes in EK_NET_HELLO_SECONDS). Then both ends are open.

#define EK_NET_CONNECTIONS 16u
#define EK_NET_HELLO_SECONDS 5.0
#define EK_NET_CONNECT_SECONDS 10.0

typedef enum {
  EK_NET_SLOT_FREE,
  EK_NET_SLOT_CONNECTING, // joiner: trying the code's addresses
  EK_NET_SLOT_HELLO,      // joiner: connected, waiting for "ekok"; host: waiting for the secret
  EK_NET_SLOT_WAITING,    // host: let in, not yet taken by ek_net_accept
  EK_NET_SLOT_OPEN,
  EK_NET_SLOT_CLOSED,     // until the game closes the handle
} ek_net_slot_state_t;

typedef struct {
  ek_net_slot_state_t state;
  bool incoming;
  bool wrong_protocol;         // joiner: the host is another version
  bool claimed;                // incoming: ek_net_accept gave it to the game, so only the game frees it
  ek_platform_socket_t socket;
  ek_platform_socket_t tries[EK_NET_CODE_ADDRS]; // joiner, while connecting
  ek_net_addr_t try_addrs[EK_NET_CODE_ADDRS];
  ek_net_addr_t peer;
  u32 secret;
  u64 since_ns;                // when the state began
  ek_net_stream_t stream;
} ek_net_slot_t;

struct ek_net_api {
  ek_pool_t pool;
  ek_net_slot_t slots[EK_NET_CONNECTIONS];
  u32 handles[EK_NET_CONNECTIONS]; // each slot's handle (the pool's, with its generation)
  ek_platform_socket_t listener;
  u16 port;
  u32 secret;
  u64 protocol;
  u64 updated_frame;           // frame_index + 1 of the last update
};

static const u8 ek_net_hello_magic[4] = { 'e', 'k', 'n', '2' };
static const u8 ek_net_ok_magic[4] = { 'e', 'k', 'o', 'k' };
static const u8 ek_net_no_magic[4] = { 'e', 'k', 'n', 'o' };

static f64 ek_net_seconds_since(u64 ns) {
  return (f64)(ek_platform_time_ns() - ns) * 1e-9;
}

static ek_net_api_t *ek_net_api(ek_t *e) {
  if (!e->net) {
    e->net = EK_PUSH(e->arena, ek_net_api_t);
    ek_pool_init(&e->net->pool, e->arena, EK_NET_CONNECTIONS);
  }
  return e->net;
}

static ek_net_slot_t *ek_net_slot(ek_t *e, ek_connection_h c) {
  if (!e->net || !ek_pool_alive(&e->net->pool, c.v)) return NULL;
  return &e->net->slots[ek_handle_index(c.v)];
}

static void ek_net_drop(ek_t *e, ek_net_slot_t *s) { // closes the sockets; the slot stays until its handle is closed
  for (u32 k = 0; k < EK_NET_CODE_ADDRS; k++) {
    ek_platform_socket_close(e->platform, s->tries[k]);
    s->tries[k] = (ek_platform_socket_t){0};
  }
  ek_platform_socket_close(e->platform, s->socket);
  s->socket = (ek_platform_socket_t){0};
  s->state = EK_NET_SLOT_CLOSED;
}

// Sends what's queued, as much as the socket takes now.
static void ek_net_flush(ek_t *e, ek_net_slot_t *s) {
  while (s->socket.v) {
    const u8 *bytes;
    u32 len = ek_net_stream_outgoing(&s->stream, &bytes);
    if (!len) return;
    s64 sent = ek_platform_socket_send(e->platform, s->socket, bytes, len);
    if (sent < 0) {
      ek_net_drop(e, s);
      return;
    }
    if (sent == 0) return;
    ek_net_stream_sent(&s->stream, (u32)sent);
  }
}

// Reads what has come, as much as fits.
static void ek_net_fill(ek_t *e, ek_net_slot_t *s) {
  while (s->socket.v) {
    u8 *space;
    u32 room = ek_net_stream_room(&s->stream, &space);
    if (!room) return;
    s64 got = ek_platform_socket_recv(e->platform, s->socket, space, room);
    if (got < 0) {
      ek_net_drop(e, s); // what was already read can still be taken
      return;
    }
    if (got == 0) return;
    ek_net_stream_got(&s->stream, (u32)got);
  }
}

static void ek_net_hello_step(ek_t *e, ek_net_slot_t *s) {
  ek_net_fill(e, s);
  u8 msg[16];
  s32 len = ek_net_stream_take(&s->stream, msg, sizeof msg);
  if (len == 0) {
    if (ek_net_seconds_since(s->since_ns) > EK_NET_HELLO_SECONDS || s->state == EK_NET_SLOT_CLOSED) ek_net_drop(e, s);
    return;
  }
  if (s->incoming) {
    u32 secret = len == 16 ? (u32)msg[4] << 24 | (u32)msg[5] << 16 | (u32)msg[6] << 8 | msg[7] : 0;
    if (len != 16 || __builtin_memcmp(msg, ek_net_hello_magic, 4) != 0 || secret != e->net->secret) {
      c8 text[EK_NET_ADDR_TEXT];
      ek_net_addr_format(&s->peer, true, text);
      EK_LOG(EK_LOG_INFO, "net", "turned away {}: it doesn't hold this table's code", sp_fmt_cstr(text));
      ek_net_drop(e, s);
      return;
    }
    u64 protocol;
    EK_MEM_COPY(&protocol, msg + 8, 8);
    if (protocol != e->net->protocol) { // it holds the code, so it may know why
      EK_LOG(EK_LOG_WARN, "net", "turned away a joiner: another version of the game");
      ek_net_stream_put(&s->stream, ek_net_no_magic, 4);
      ek_net_flush(e, s);
      ek_net_drop(e, s);
      return;
    }
    ek_net_stream_put(&s->stream, ek_net_ok_magic, 4);
    ek_net_flush(e, s);
    s->state = EK_NET_SLOT_WAITING;
  } else {
    if (len != 4 || __builtin_memcmp(msg, ek_net_ok_magic, 4) != 0) {
      s->wrong_protocol = len == 4 && __builtin_memcmp(msg, ek_net_no_magic, 4) == 0;
      if (s->wrong_protocol) EK_LOG(EK_LOG_WARN, "net", "the host is another version of the game");
      ek_net_drop(e, s);
      return;
    }
    s->state = EK_NET_SLOT_OPEN;
  }
  s->since_ns = ek_platform_time_ns();
}

static void ek_net_connect_step(ek_t *e, ek_net_slot_t *s) {
  bool trying = false;
  for (u32 k = 0; k < EK_NET_CODE_ADDRS && s->state == EK_NET_SLOT_CONNECTING; k++) {
    if (!s->tries[k].v) continue;
    s32 status = ek_platform_tcp_status(e->platform, s->tries[k]);
    if (status < 0) {
      ek_platform_socket_close(e->platform, s->tries[k]);
      s->tries[k] = (ek_platform_socket_t){0};
    } else if (status == 0) {
      trying = true;
    } else { // the first to answer: keep it, drop the others
      s->socket = s->tries[k];
      s->peer = s->try_addrs[k];
      s->tries[k] = (ek_platform_socket_t){0};
      for (u32 j = 0; j < EK_NET_CODE_ADDRS; j++) {
        ek_platform_socket_close(e->platform, s->tries[j]);
        s->tries[j] = (ek_platform_socket_t){0};
      }
      u8 hello[16] = { 'e', 'k', 'n', '2', (u8)(s->secret >> 24), (u8)(s->secret >> 16), (u8)(s->secret >> 8), (u8)s->secret };
      EK_MEM_COPY(hello + 8, &e->net->protocol, 8);
      ek_net_stream_put(&s->stream, hello, sizeof hello);
      s->state = EK_NET_SLOT_HELLO;
      s->since_ns = ek_platform_time_ns();
      ek_net_flush(e, s);
      return;
    }
  }
  if (!trying || ek_net_seconds_since(s->since_ns) > EK_NET_CONNECT_SECONDS) ek_net_drop(e, s);
}

// Frees the slot of whoever has waited longest without showing the secret, so connections that say nothing can't keep
// players out. False when there is none.
static bool ek_net_drop_stranger(ek_t *e) {
  ek_net_api_t *n = e->net;
  u32 oldest = EK_NET_CONNECTIONS;
  for (u32 i = 0; i < EK_NET_CONNECTIONS; i++) {
    const ek_net_slot_t *s = &n->slots[i];
    if (!ek_pool_alive(&n->pool, n->handles[i]) || !s->incoming || s->state != EK_NET_SLOT_HELLO) continue;
    if (oldest == EK_NET_CONNECTIONS || s->since_ns < n->slots[oldest].since_ns) oldest = i;
  }
  if (oldest == EK_NET_CONNECTIONS) return false;
  ek_net_drop(e, &n->slots[oldest]);
  ek_pool_free(&n->pool, n->handles[oldest]);
  n->handles[oldest] = 0;
  return true;
}

// Once a frame (or from any call, the first time in a frame): accept, connect, handshake, send, read.
static void ek_net_update(ek_t *e) {
  ek_net_api_t *n = e->net;
  if (!n || n->updated_frame == e->frame_index + 1u) return;
  n->updated_frame = e->frame_index + 1u;
  while (n->listener.v) {
    ek_net_addr_t peer;
    ek_platform_socket_t s = ek_platform_tcp_accept(e->platform, n->listener, &peer);
    if (!s.v) break;
    u32 handle = ek_pool_alloc(&n->pool);
    if (!handle && ek_net_drop_stranger(e)) handle = ek_pool_alloc(&n->pool);
    if (!handle) { // every slot is busy
      ek_platform_socket_close(e->platform, s);
      continue;
    }
    ek_net_slot_t *slot = &n->slots[ek_handle_index(handle)];
    EK_MEM_ZERO(slot, sizeof *slot);
    *slot = (ek_net_slot_t){ .state = EK_NET_SLOT_HELLO, .incoming = true, .socket = s, .peer = peer,
                             .since_ns = ek_platform_time_ns() };
    n->handles[ek_handle_index(handle)] = handle;
  }
  for (u32 i = 0; i < EK_NET_CONNECTIONS; i++) {
    ek_net_slot_t *s = &n->slots[i];
    if (!ek_pool_alive(&n->pool, n->handles[i])) continue;
    switch (s->state) {
      case EK_NET_SLOT_CONNECTING: ek_net_connect_step(e, s); break;
      case EK_NET_SLOT_HELLO: ek_net_hello_step(e, s); break;
      case EK_NET_SLOT_WAITING:
      case EK_NET_SLOT_OPEN:
        ek_net_flush(e, s);
        ek_net_fill(e, s);
        break;
      default: break;
    }
    // An incoming connection that failed its handshake was never the game's: its slot goes back now.
    if (s->incoming && s->state == EK_NET_SLOT_CLOSED && !s->claimed) {
      ek_pool_free(&n->pool, n->handles[i]);
      n->handles[i] = 0;
    }
  }
}

static void ek_net_api_shutdown(ek_t *e) {
  if (!e->net) return;
  for (u32 i = 0; i < EK_NET_CONNECTIONS; i++) {
    if (ek_pool_alive(&e->net->pool, e->net->handles[i])) ek_net_drop(e, &e->net->slots[i]);
  }
  ek_platform_socket_close(e->platform, e->net->listener);
  e->net->listener = (ek_platform_socket_t){0};
}

bool ek_net_supported(ek_t *e) {
  return ek_platform_net_supported(e->platform);
}

u16 ek_net_host(ek_t *e, u16 port) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_net_api_t *n = ek_net_api(e);
  ek_net_host_stop(e);
  u32 secret = 0;
  while (secret == 0) { // a new one each time: an old code stops working
    if (!ek_platform_random_bytes(&secret, sizeof secret)) {
      EK_LOG(EK_LOG_WARN, "net", "no secure random numbers here: can't host");
      return 0;
    }
  }
  u16 bound = 0;
  n->listener = ek_platform_tcp_listen(e->platform, port, &bound);
  if (!n->listener.v) {
    EK_LOG(EK_LOG_WARN, "net", "couldn't listen on port {} (in use, or no network)", sp_fmt_uint(port));
    return 0;
  }
  n->port = bound;
  n->secret = secret;
  EK_LOG(EK_LOG_INFO, "net", "hosting on port {}", sp_fmt_uint(bound));
  return bound;
}

void ek_net_host_stop(ek_t *e) {
  if (!e->net || !e->net->listener.v) return;
  ek_platform_socket_close(e->platform, e->net->listener);
  e->net->listener = (ek_platform_socket_t){0};
  e->net->port = 0;
}

ek_net_code_t ek_net_host_code(ek_t *e) {
  ek_net_code_t code = {0};
  if (!e->net || !e->net->port) return code;
  code.secret = e->net->secret;
  // This machine's addresses, the best first: a home network's (friends in the house, or a router that forwards
  // to it), then global IPv6. The router's public address comes with port mapping.
  ek_net_addr_t addrs[16];
  u32 count = ek_platform_net_addresses(e->platform, addrs, 16);
  const ek_net_addr_kind_t order[] = { EK_NET_ADDR_PRIVATE, EK_NET_ADDR_GLOBAL, EK_NET_ADDR_SHARED };
  for (u32 o = 0; o < sizeof order / sizeof order[0]; o++) {
    for (u32 i = 0; i < count && code.count < EK_NET_CODE_ADDRS; i++) {
      if (ek_net_addr_kind(&addrs[i]) != order[o]) continue;
      bool v6_already = false; // one IPv6 is enough (a machine has several: temporary, stable)
      for (u32 k = 0; k < code.count; k++) v6_already = v6_already || (addrs[i].family == 6 && code.addrs[k].family == 6);
      if (v6_already) continue;
      code.addrs[code.count] = addrs[i];
      code.addrs[code.count].port = e->net->port;
      code.addrs[code.count].scope = 0;
      code.count++;
    }
  }
  if (code.count == 0) { // no network: this machine only (two copies of a game, tests)
    code.addrs[0] = (ek_net_addr_t){ .family = 4, .ip = { 127, 0, 0, 1 }, .port = e->net->port };
    code.count = 1;
  }
  return code;
}

ek_connection_h ek_net_accept(ek_t *e) {
  EK_ASSERT(ek_lane_idx() == 0);
  if (!e->net) return (ek_connection_h){0};
  ek_net_update(e);
  for (u32 i = 0; i < EK_NET_CONNECTIONS; i++) {
    ek_net_slot_t *s = &e->net->slots[i];
    if (!ek_pool_alive(&e->net->pool, e->net->handles[i]) || s->state != EK_NET_SLOT_WAITING) continue;
    s->state = EK_NET_SLOT_OPEN;
    s->claimed = true;
    return (ek_connection_h){ e->net->handles[i] };
  }
  return (ek_connection_h){0};
}

ek_connection_h ek_net_join(ek_t *e, const ek_net_code_t *code) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_net_api_t *n = ek_net_api(e);
  u32 handle = ek_pool_alloc(&n->pool);
  if (!handle) {
    EK_LOG(EK_LOG_ERROR, "net", "too many connections ({} at once)", sp_fmt_uint(EK_NET_CONNECTIONS));
    return (ek_connection_h){0};
  }
  ek_net_slot_t *s = &n->slots[ek_handle_index(handle)];
  EK_MEM_ZERO(s, sizeof *s);
  s->state = EK_NET_SLOT_CONNECTING;
  s->secret = code->secret;
  s->since_ns = ek_platform_time_ns();
  n->handles[ek_handle_index(handle)] = handle;
  bool any = false;
  for (u32 k = 0; k < EK_MIN(code->count, EK_NET_CODE_ADDRS); k++) {
    s->tries[k] = ek_platform_tcp_connect(e->platform, &code->addrs[k]);
    s->try_addrs[k] = code->addrs[k];
    any = any || s->tries[k].v;
  }
  if (!any) ek_net_drop(e, s);
  return (ek_connection_h){ handle };
}

ek_connection_state_t ek_net_state(ek_t *e, ek_connection_h c) {
  ek_net_update(e);
  ek_net_slot_t *s = ek_net_slot(e, c);
  if (!s) return EK_CONNECTION_NONE;
  switch (s->state) {
    case EK_NET_SLOT_CONNECTING:
    case EK_NET_SLOT_HELLO: return EK_CONNECTION_CONNECTING;
    case EK_NET_SLOT_WAITING:
    case EK_NET_SLOT_OPEN: return EK_CONNECTION_OPEN;
    default: return EK_CONNECTION_CLOSED;
  }
}

bool ek_net_send(ek_t *e, ek_connection_h c, const void *msg, u32 len) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_net_slot_t *s = ek_net_slot(e, c);
  if (!s || s->state != EK_NET_SLOT_OPEN) return false;
  if (!ek_net_stream_put(&s->stream, msg, len)) {
    ek_net_flush(e, s); // room may come from sending
    if (!ek_net_stream_put(&s->stream, msg, len)) return false;
  }
  ek_net_flush(e, s);
  return true;
}

u32 ek_net_receive(ek_t *e, ek_connection_h c, void *out, u32 cap) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_net_update(e);
  ek_net_slot_t *s = ek_net_slot(e, c);
  if (!s || (s->state != EK_NET_SLOT_OPEN && s->state != EK_NET_SLOT_CLOSED)) return 0;
  s32 len = ek_net_stream_take(&s->stream, out, cap);
  if (len == 0 && s->socket.v) {
    ek_net_fill(e, s);
    len = ek_net_stream_take(&s->stream, out, cap);
  }
  if (len < 0) {
    EK_LOG(EK_LOG_WARN, "net", "a connection sent something that isn't a message (or one over {} bytes): closed", sp_fmt_uint(cap));
    ek_net_drop(e, s);
    return 0;
  }
  return (u32)len;
}

void ek_net_set_protocol(ek_t *e, u64 protocol) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_net_api(e)->protocol = protocol;
}

bool ek_net_wrong_protocol(ek_t *e, ek_connection_h c) {
  ek_net_slot_t *s = ek_net_slot(e, c);
  return s && s->wrong_protocol;
}

bool ek_net_send_value(ek_t *e, ek_connection_h c, u8 kind, const ek_type_t *type, const void *value, void *sent) {
  ek_temp_t t = ek_scratch_begin(NULL);
  u8 *msg = ek_arena_push_no_zero(t.arena, EK_NET_MESSAGE_MAX, 1);
  msg[0] = kind;
  s32 len = ek_reflect_pack(type, value, sent, msg + 1, EK_NET_MESSAGE_MAX - 1u);
  bool ok = len >= 0 && ((sent && !len) || ek_net_send(e, c, msg, (u32)len + 1u));
  if (ok && sent) EK_MEM_COPY(sent, value, type->size);
  if (len < 0) EK_LOG(EK_LOG_WARN, "net", "a {} doesn't fit in a message", sp_fmt_cstr(type->name));
  ek_temp_end(t);
  return ok;
}

bool ek_net_read_value(const void *msg, u32 len, const ek_type_t *type, void *value) {
  if (len == 1) return true; // all zero, sent whole
  return len > 1 && ek_reflect_unpack(type, value, (const u8 *)msg + 1, len - 1u);
}

ek_net_addr_t ek_net_peer(ek_t *e, ek_connection_h c) {
  ek_net_slot_t *s = ek_net_slot(e, c);
  return s ? s->peer : (ek_net_addr_t){0};
}

void ek_net_close(ek_t *e, ek_connection_h c) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_net_slot_t *s = ek_net_slot(e, c);
  if (!s) return;
  if (s->socket.v && s->state == EK_NET_SLOT_OPEN) ek_net_flush(e, s); // what's queued goes if it can, now
  ek_net_drop(e, s);
  e->net->handles[ek_handle_index(c.v)] = 0;
  ek_pool_free(&e->net->pool, c.v);
}
