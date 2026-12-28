// Sample 30: networking through ek.h. One copy hosts a table, others join with its code; everyone's cursor shows on
// every screen (the host relays them), and each connection's round trip is measured with pings. Desktop only.
//
//   Host: shows the code (Copy code puts it on the clipboard) for others to paste in Join.
//   Esc: leave (or quit from the start screen).
//
// For tests, the same program from the command line:
//   30_network --self-test             hosts and joins itself: messages of every size both ways, a wrong secret
//                                      turned away; logs "network: self test passed" and quits
//   30_network --host --code-out FILE  hosts, writes its code to FILE, echoes what joiners send; quits when the
//                                      last joiner leaves (after one came)
//   30_network --code-in FILE --echo N joins with the code in FILE, sends N messages and checks their echoes
//   ... --protocol N                   speaks another version: the host turns it away
#include "ek.h"

#define NET_PEERS 8u
#define NET_PINGS_EVERY 0.5

typedef enum { MSG_CURSOR = 1, MSG_PING, MSG_PONG, MSG_TABLE, MSG_WELCOME, MSG_ECHO } msg_kind_t;

static const ek_color_t net_colors[NET_PEERS + 1] = { // by peer id
  EK_COLOR(240, 190, 90, 255), EK_COLOR(110, 200, 240, 255), EK_COLOR(160, 230, 120, 255),
  EK_COLOR(240, 120, 150, 255), EK_COLOR(190, 150, 250, 255), EK_COLOR(250, 150, 90, 255),
  EK_COLOR(120, 230, 200, 255), EK_COLOR(230, 230, 120, 255), EK_COLOR(200, 200, 210, 255),
};

typedef struct {
  bool here;
  ek_vec2_t pos;
} cursor_t;
EK_REFLECT(cursor_t, EK_FIELD(bool, here), EK_FIELD(ek_vec2_t, pos, .min = -4096, .max = 4096, .step = 0.25));

// What everyone sees. The host sends each joiner what changed in it since the last time: about 5 bytes for one cursor.
typedef struct {
  cursor_t cursors[NET_PEERS + 1]; // by peer id; 0 is the host
} table_t;
EK_REFLECT(table_t, EK_FIELD(cursor_t, cursors));

typedef enum { MODE_START, MODE_HOSTING, MODE_JOINING, MODE_JOINED, MODE_SELF_TEST, MODE_ECHO } net_mode_t;

typedef struct {
  net_mode_t mode;
  // Host: a connection per joiner (peer id = index + 1). Joiner: conns[0] is the host.
  ek_connection_h conns[NET_PEERS];
  f64 rtt_ms[NET_PEERS];
  f64 next_ping;
  table_t table;
  table_t sent[NET_PEERS];         // host: what each joiner has
  cursor_t my_sent;                // joiner: what the host has of ours
  u32 my_id;                       // 0 when hosting; the host tells joiners theirs
  c8 code_text[EK_NET_CODE_TEXT];
  c8 join_text[EK_NET_CODE_TEXT];
  c8 status[160];
  // Tests.
  bool quit_when_alone, had_joiner;
  u32 echoed;
  u32 echo_total, echo_sent, echo_back, echo_wrong;
  ek_connection_h test_join, test_bad, test_host_side;
  u32 test_step, test_sent, test_got, test_wrong;
  f64 test_started;
} net_t;

static void net_status(net_t *s, sp_str_t text) {
  u32 n = (u32)EK_MIN(text.len, (u64)sizeof s->status - 1u);
  EK_MEM_COPY(s->status, text.data, n);
  s->status[n] = 0;
  EK_LOG(EK_LOG_INFO, "network", "{}", sp_fmt_str(text));
}

// Test messages: byte i of message k is a function of both, so any mix-up shows.
static u32 net_test_len(u32 k) {
  return 1u + ek_hash_rand(30, k) % EK_NET_MESSAGE_MAX;
}
static u8 net_test_byte(u32 k, u32 i) {
  return (u8)(k * 31u + i * 7u + (i >> 8));
}
static void net_test_fill(u8 *out, u32 k, u32 len) {
  out[0] = MSG_ECHO;
  for (u32 i = 1; i < len; i++) out[i] = net_test_byte(k, i);
}
static bool net_test_same(const u8 *msg, u32 k, u32 len) {
  if (len != net_test_len(k) || msg[0] != MSG_ECHO) return false;
  for (u32 i = 1; i < len; i++) {
    if (msg[i] != net_test_byte(k, i)) return false;
  }
  return true;
}

static void net_leave(ek_t *e, net_t *s) {
  for (u32 i = 0; i < NET_PEERS; i++) {
    ek_net_close(e, s->conns[i]);
    s->conns[i] = (ek_connection_h){0};
  }
  ek_net_host_stop(e);
  s->table = (table_t){0};
  EK_MEM_ZERO(s->sent, sizeof s->sent);
  s->my_sent = (cursor_t){0};
  s->my_id = 0;
  s->mode = MODE_START;
}

static void net_host(ek_t *e, net_t *s) {
  u16 port = ek_net_host(e, 0);
  if (!port) {
    net_status(s, sp_str_lit("couldn't host: no network?"));
    return;
  }
  ek_net_code_t code = ek_net_host_code(e);
  ek_net_code_write(&code, s->code_text);
  s->mode = MODE_HOSTING;
  s->my_id = 0;
  c8 addr[EK_NET_ADDR_TEXT];
  ek_net_addr_format(&code.addrs[0], true, addr);
  c8 line[160];
  sp_str_r r = sp_fmt_buf(line, sizeof line, "hosting at {} ({} address(es) in the code)", sp_fmt_cstr(addr), sp_fmt_uint(code.count));
  if (!r.err) net_status(s, r.value);
}

static void net_join(ek_t *e, net_t *s, sp_str_t text) {
  ek_net_code_t code;
  ek_net_code_err_t err = ek_net_code_read(text, &code);
  if (err != EK_NET_CODE_OK) {
    const c8 *why[] = { "", "paste a code first", "that isn't a code", "that code has a typo", "that code is from a newer version" };
    net_status(s, sp_cstr_as_str(why[err]));
    return;
  }
  s->conns[0] = ek_net_join(e, &code);
  s->mode = MODE_JOINING;
  net_status(s, sp_str_lit("joining..."));
}

// Host: takes joiners, relays cursors, answers pings and echoes.
static void net_host_update(ek_t *e, net_t *s) {
  for (ek_connection_h c = ek_net_accept(e); c.v; c = ek_net_accept(e)) {
    u32 slot = NET_PEERS;
    for (u32 i = 0; i < NET_PEERS && slot == NET_PEERS; i++) slot = s->conns[i].v ? slot : i;
    if (slot == NET_PEERS) { // full
      ek_net_close(e, c);
      continue;
    }
    s->conns[slot] = c;
    s->had_joiner = true;
    u8 welcome[2] = { MSG_WELCOME, (u8)(slot + 1u) }; // "this is your id"
    ek_net_send(e, c, welcome, sizeof welcome);
    s->sent[slot] = (table_t){0};
    c8 addr[EK_NET_ADDR_TEXT], line[160];
    ek_net_addr_t peer = ek_net_peer(e, c);
    ek_net_addr_format(&peer, true, addr);
    sp_str_r r = sp_fmt_buf(line, sizeof line, "player {} joined from {}", sp_fmt_uint(slot + 1u), sp_fmt_cstr(addr));
    if (!r.err) net_status(s, r.value);
  }
  u8 msg[EK_NET_MESSAGE_MAX];
  for (u32 i = 0; i < NET_PEERS; i++) {
    ek_connection_h c = s->conns[i];
    if (!c.v) continue;
    for (u32 len = ek_net_receive(e, c, msg, sizeof msg); len; len = ek_net_receive(e, c, msg, sizeof msg)) {
      if (msg[0] == MSG_CURSOR) {
        ek_net_read_value(msg, len, EK_TYPE(cursor_t), &s->table.cursors[i + 1u]);
      } else if (msg[0] == MSG_PING) {
        msg[0] = MSG_PONG;
        ek_net_send(e, c, msg, len);
      } else if (msg[0] == MSG_PONG && len == 9) {
        f64 sent;
        EK_MEM_COPY(&sent, msg + 1, 8);
        s->rtt_ms[i] = (ek_time(e) - sent) * 1000.0;
      } else if (msg[0] == MSG_ECHO) {
        ek_net_send(e, c, msg, len);
        s->echoed++;
      }
    }
    if (ek_net_state(e, c) == EK_CONNECTION_CLOSED) {
      ek_net_close(e, c);
      s->conns[i] = (ek_connection_h){0};
      s->table.cursors[i + 1u] = (cursor_t){0};
      c8 line[160];
      sp_str_r r = sp_fmt_buf(line, sizeof line, "player {} left; {} messages echoed so far", sp_fmt_uint(i + 1u), sp_fmt_uint(s->echoed));
      if (!r.err) net_status(s, r.value);
    }
  }
  for (u32 i = 0; i < NET_PEERS; i++) {
    if (s->conns[i].v) ek_net_send_value(e, s->conns[i], MSG_TABLE, EK_TYPE(table_t), &s->table, &s->sent[i]);
  }
  bool anyone = false;
  for (u32 i = 0; i < NET_PEERS; i++) anyone = anyone || s->conns[i].v;
  if (s->quit_when_alone && s->had_joiner && !anyone) ek_quit(e);
}

// Joiner: hears the host.
static void net_joined_update(ek_t *e, net_t *s) {
  ek_connection_h c = s->conns[0];
  ek_connection_state_t state = ek_net_state(e, c);
  if (s->mode == MODE_JOINING || s->mode == MODE_ECHO) {
    if (state == EK_CONNECTION_OPEN && s->mode == MODE_JOINING) {
      s->mode = MODE_JOINED;
      net_status(s, sp_str_lit("joined"));
    }
  }
  if (state == EK_CONNECTION_CLOSED || state == EK_CONNECTION_NONE) {
    net_status(s, sp_str_lit(s->mode == MODE_JOINING ? "couldn't reach the host (or it turned us away)" : "the host left"));
    if (ek_net_wrong_protocol(e, c)) net_status(s, sp_str_lit("the host runs another version of this program"));
    if (s->mode == MODE_ECHO) ek_quit(e);
    net_leave(e, s);
    return;
  }
  u8 msg[EK_NET_MESSAGE_MAX];
  for (u32 len = ek_net_receive(e, c, msg, sizeof msg); len; len = ek_net_receive(e, c, msg, sizeof msg)) {
    if (msg[0] == MSG_WELCOME && len == 2 && msg[1] <= NET_PEERS) {
      s->my_id = msg[1];
    } else if (msg[0] == MSG_TABLE) {
      ek_net_read_value(msg, len, EK_TYPE(table_t), &s->table);
    } else if (msg[0] == MSG_PING) {
      msg[0] = MSG_PONG;
      ek_net_send(e, c, msg, len);
    } else if (msg[0] == MSG_PONG && len == 9) {
      f64 sent;
      EK_MEM_COPY(&sent, msg + 1, 8);
      s->rtt_ms[0] = (ek_time(e) - sent) * 1000.0;
    } else if (msg[0] == MSG_ECHO) {
      s->echo_wrong += !net_test_same(msg, s->echo_back, len);
      s->echo_back++;
    }
  }
  if (s->mode == MODE_ECHO && state == EK_CONNECTION_OPEN) { // keep about 8 in flight
    u8 *out = msg;
    while (s->echo_sent < s->echo_total && s->echo_sent < s->echo_back + 8u) {
      u32 len = net_test_len(s->echo_sent);
      net_test_fill(out, s->echo_sent, len);
      if (!ek_net_send(e, c, out, len)) break;
      s->echo_sent++;
    }
    if (s->echo_back == s->echo_total) {
      c8 line[160];
      sp_str_r r = sp_fmt_buf(line, sizeof line, "echo test {}: {} messages back, {} wrong", sp_fmt_cstr(s->echo_wrong ? "FAILED" : "passed"),
                              sp_fmt_uint(s->echo_back), sp_fmt_uint(s->echo_wrong));
      if (!r.err) net_status(s, r.value);
      ek_quit(e);
    }
  }
}

// One process, both ends: every message size both ways, and a stranger with the wrong secret.
static void net_self_test(ek_t *e, net_t *s) {
  u8 msg[EK_NET_MESSAGE_MAX];
  if (s->test_step == 0) {
    if (!ek_net_host(e, 0)) {
      net_status(s, sp_str_lit("self test FAILED: can't host"));
      ek_quit(e);
      return;
    }
    ek_net_code_t code = ek_net_host_code(e);
    s->test_join = ek_net_join(e, &code);
    code.secret ^= 1u;
    s->test_bad = ek_net_join(e, &code);
    s->test_started = ek_time(e);
    s->test_step = 1;
  }
  ek_connection_h accepted = ek_net_accept(e);
  if (accepted.v) {
    if (s->test_host_side.v) s->test_wrong++; // the stranger got in
    s->test_host_side = accepted;
  }
  if (s->test_step == 1 && s->test_host_side.v && ek_net_state(e, s->test_join) == EK_CONNECTION_OPEN) {
    s->test_step = 2;
  }
  if (s->test_step == 2) {
    // Joiner to host and back: the host echoes each, the joiner checks.
    while (s->test_sent < 400u && s->test_sent < s->test_got + 16u) {
      u32 len = s->test_sent < 2u ? (s->test_sent ? EK_NET_MESSAGE_MAX : 1u) : net_test_len(s->test_sent);
      net_test_fill(msg, s->test_sent, len);
      if (!ek_net_send(e, s->test_join, msg, len)) break;
      s->test_sent++;
    }
    for (u32 len = ek_net_receive(e, s->test_host_side, msg, sizeof msg); len; len = ek_net_receive(e, s->test_host_side, msg, sizeof msg)) {
      ek_net_send(e, s->test_host_side, msg, len);
    }
    for (u32 len = ek_net_receive(e, s->test_join, msg, sizeof msg); len; len = ek_net_receive(e, s->test_join, msg, sizeof msg)) {
      u32 k = s->test_got++;
      u32 want = k < 2u ? (k ? EK_NET_MESSAGE_MAX : 1u) : net_test_len(k);
      bool ok = len == want && msg[0] == MSG_ECHO;
      for (u32 i = 1; ok && i < len; i++) ok = msg[i] == net_test_byte(k, i);
      s->test_wrong += !ok;
    }
    if (s->test_got == 400u) s->test_step = 3;
  }
  if (s->test_step == 3) { // the host closes: the joiner sees it
    ek_net_close(e, s->test_host_side);
    s->test_step = 4;
  }
  ek_connection_state_t bad = ek_net_state(e, s->test_bad);
  ek_connection_state_t join = ek_net_state(e, s->test_join);
  bool done = s->test_step == 4 && join == EK_CONNECTION_CLOSED && bad == EK_CONNECTION_CLOSED;
  bool late = ek_time(e) - s->test_started > 20.0;
  if (done || late) {
    bool passed = done && s->test_wrong == 0;
    c8 line[200];
    sp_str_r r = sp_fmt_buf(line, sizeof line, "self test {}: {} messages echoed, {} wrong, the wrong secret {}",
                            sp_fmt_cstr(passed ? "passed" : "FAILED"), sp_fmt_uint(s->test_got), sp_fmt_uint(s->test_wrong),
                            sp_fmt_cstr(bad == EK_CONNECTION_CLOSED ? "turned away" : "LET IN"));
    if (!r.err) net_status(s, r.value);
    ek_quit(e);
  }
}

static bool net_arg(ek_t *e, const char *name, sp_str_t *value) {
  for (u32 i = 0; i < ek_arg_count(e); i++) {
    if (sp_str_equal(ek_arg(e, i), sp_cstr_as_str(name))) {
      if (value) *value = i + 1u < ek_arg_count(e) ? ek_arg(e, i + 1u) : (sp_str_t){0};
      return true;
    }
  }
  return false;
}

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){ .title = "ek 30 network", .width = 1280, .height = 720, .resizable=true })) return NULL;
  net_t *s = EK_PUSH(ek_arena(e), net_t);
  if (!ek_net_supported(e)) {
    net_status(s, sp_str_lit("no networking here (the web can't open sockets yet)"));
    return s;
  }
  net_status(s, sp_str_lit("host a table, or paste a code and join"));
  sp_str_t value;
  u32 other = 0;
  if (net_arg(e, "--protocol", &value)) sp_parse_u32_ex(value, &other);
  ek_net_set_protocol(e, ek_type_hash(EK_TYPE(table_t)) + other); // another table_t: another program
  if (net_arg(e, "--self-test", NULL)) {
    s->mode = MODE_SELF_TEST;
  } else if (net_arg(e, "--host", NULL)) {
    net_host(e, s);
    s->quit_when_alone = true;
    if (net_arg(e, "--code-out", &value) && value.len) {
      c8 path[512] = {0};
      sp_str_r r = sp_fmt_buf(path, sizeof path - 1u, "{}", sp_fmt_str(value));
      if (!r.err) ek_fs_write(e, path, s->code_text, sp_cstr_len(s->code_text));
    }
  } else if (net_arg(e, "--code-in", &value) && value.len) {
    c8 path[512] = {0};
    sp_str_r r = sp_fmt_buf(path, sizeof path - 1u, "{}", sp_fmt_str(value));
    sp_mem_slice_t code = {0};
    if (r.err || ek_fs_read(e, ek_arena(e), path, &code) != EK_OK) {
      net_status(s, sp_str_lit("couldn't read the code file"));
      ek_quit(e);
      return s;
    }
    net_join(e, s, (sp_str_t){ .data = (const c8 *)code.data, .len = (u32)EK_MIN(code.len, (u64)EK_NET_CODE_TEXT) });
    if (net_arg(e, "--echo", &value)) {
      sp_parse_u32_ex(value, &s->echo_total);
      s->mode = MODE_ECHO;
    }
  }
  return s;
}

void ek_game_frame(ek_t *e, void *state) {
  net_t *s = state;
  f32 h = (f32)ek_canvas_height(e);
  if (ek_key_pressed(e, EK_KEY_ESCAPE)) {
    if (s->mode == MODE_START) ek_quit(e);
    else net_leave(e, s);
  }

  // My cursor, sent when it moves.
  cursor_t mine = { .here = true, .pos = ek_mouse_pos(e) };
  if (s->mode == MODE_HOSTING) s->table.cursors[0] = mine;
  if (s->mode == MODE_JOINED && s->my_id) ek_net_send_value(e, s->conns[0], MSG_CURSOR, EK_TYPE(cursor_t), &mine, &s->my_sent);
  if ((s->mode == MODE_HOSTING || s->mode == MODE_JOINED) && ek_time(e) >= s->next_ping) {
    s->next_ping = ek_time(e) + NET_PINGS_EVERY;
    u8 ping[9] = { MSG_PING };
    f64 t = ek_time(e);
    EK_MEM_COPY(ping + 1, &t, 8);
    for (u32 i = 0; i < NET_PEERS; i++) {
      if (s->conns[i].v) ek_net_send(e, s->conns[i], ping, sizeof ping);
    }
  }
  switch (s->mode) {
    case MODE_HOSTING: net_host_update(e, s); break;
    case MODE_JOINING:
    case MODE_JOINED:
    case MODE_ECHO: net_joined_update(e, s); break;
    case MODE_SELF_TEST: net_self_test(e, s); break;
    default: break;
  }

  ek_draw_begin(e);
  ek_clear(e, EK_COLOR(18, 22, 30, 255));
  for (u32 id = 0; id <= NET_PEERS; id++) {
    if (!s->table.cursors[id].here) continue;
    ek_vec2_t p = id == s->my_id ? mine.pos : s->table.cursors[id].pos; // ours without the trip there and back
    ek_draw_circle(e, p, id == s->my_id ? 10.0f : 14.0f, net_colors[id]);
    c8 name[16] = {0};
    sp_str_r r = sp_fmt_buf(name, sizeof name - 1u, "{}", sp_fmt_cstr(id == 0 ? "host" : id == s->my_id ? "you" : "player"));
    if (!r.err) ek_draw_text(e, name, (ek_vec2_t){ p.x + 16.0f, p.y - 8.0f }, 14, net_colors[id]);
  }

  ek_ui_t *ui = ek_ui(e);
  EK_UI_WINDOW(ui, "Network", .pos = { 12, 12 }, .width = 420) {
    ek_ui_text_weak(ui, sp_cstr_as_str(s->status));
    ek_ui_separator(ui);
    if (s->mode == MODE_START && ek_net_supported(e)) {
      if (ek_ui_button_accent(ui, sp_str_lit("Host a table")).clicked) net_host(e, s);
      ek_ui_separator(ui);
      ek_ui_text_field(ui, sp_str_lit("Code"), s->join_text, sizeof s->join_text);
      if (ek_ui_button(ui, sp_str_lit("Join")).clicked) net_join(e, s, sp_cstr_as_str(s->join_text));
    } else if (s->mode == MODE_HOSTING) {
      ek_ui_label(ui, sp_str_lit("Others join with this code:"));
      ek_ui_text_field(ui, sp_str_lit("##code"), s->code_text, sizeof s->code_text);
      if (ek_ui_button_accent(ui, sp_str_lit("Copy code")).clicked) {
        ek_clipboard_set(e, sp_cstr_as_str(s->code_text));
        net_status(s, sp_str_lit("code copied: paste it to whoever joins"));
      }
      for (u32 i = 0; i < NET_PEERS; i++) {
        if (s->conns[i].v) ek_ui_labelf(ui, "player {}: {:.1} ms round trip", sp_fmt_uint(i + 1u), sp_fmt_float(s->rtt_ms[i]));
      }
      if (ek_ui_button(ui, sp_str_lit("Stop hosting (Esc)")).clicked) net_leave(e, s);
    } else if (s->mode == MODE_JOINED) {
      ek_ui_labelf(ui, "you are player {}; the host is {:.1} ms away (round trip)", sp_fmt_uint(s->my_id), sp_fmt_float(s->rtt_ms[0]));
      if (ek_ui_button(ui, sp_str_lit("Leave (Esc)")).clicked) net_leave(e, s);
    }
  }
  ek_draw_text(e, "Move the mouse: everyone at the table sees it.   Esc: leave / quit", (ek_vec2_t){ 22, h - 30.0f }, 14,
               EK_COLOR(150, 155, 168, 255));
  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  net_t *s = state;
  if (s) net_leave(e, s);
}
