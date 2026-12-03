// The static file server (ek_serve.h). Portable through sp.h (sockets, threads,
// files) and sp_http.h (request parsing, response heads): no OS headers here.
// A unity fragment for tools: define SP_IMPLEMENTATION before including it.
#include "ek_serve.h"
#if defined(__has_include) && __has_include(<sp/sp_http.h>)
#include <sp/sp_http.h>
#else
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#endif
#include "../_vendors/sp/sp_http.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
#endif

#define EK_SERVE_WORKERS 16
#define EK_SERVE_QUEUE 64
#define EK_SERVE_MAX_HEAD 8192
#define EK_SERVE_MAX_PATH 4096
#define EK_SERVE_TIMEOUT_MS 5000
#define EK_SERVE_CHUNK 65536

typedef struct {
  ek_serve_t *serve;
  sp_thread_t thread;
  u8 head[EK_SERVE_MAX_HEAD];
  u8 chunk[EK_SERVE_CHUNK];
} ek_serve_worker_t;

struct ek_serve {
  sp_str_t root; // no trailing slash, so root + "/path" joins cleanly
  bool isolated; // send COOP/COEP/CORP (the default)
  bool quiet;
  u32 port;
  sp_sys_socket_t listener;
  sp_mutex_t log_lock;
  // Accepted sockets waiting for a worker.
  sp_mutex_t queue_lock;
  sp_cv_t queue_filled;
  sp_cv_t queue_drained;
  sp_sys_socket_t queue[EK_SERVE_QUEUE];
  u32 queue_head;
  u32 queue_count;
  ek_serve_worker_t workers[EK_SERVE_WORKERS];
};

// One line to stdout; workers log concurrently, so lines are whole.
static void ek_serve_say(ek_serve_t *s, const c8 *fmt, ...) {
  va_list args;
  va_start(args, fmt);
  sp_mutex_lock(&s->log_lock);
  sp_tty_t *out = sp_tty_std_out();
  sp_tty_fmt_v(out, sp_cstr_as_str(fmt), args);
  sp_io_write_cstr(out->io, "\n", SP_NULLPTR);
  sp_mutex_unlock(&s->log_lock);
  va_end(args);
}

static sp_str_t ek_serve_mime_type(sp_str_t path) {
  static const struct { const c8 *ext; const c8 *type; } types[] = {
    { ".html", "text/html; charset=utf-8" }, { ".js", "text/javascript; charset=utf-8" },
    { ".mjs", "text/javascript; charset=utf-8" }, { ".wasm", "application/wasm" },
    { ".css", "text/css; charset=utf-8" }, { ".json", "application/json" },
    { ".txt", "text/plain; charset=utf-8" }, { ".wgsl", "text/plain; charset=utf-8" },
    { ".png", "image/png" }, { ".jpg", "image/jpeg" }, { ".svg", "image/svg+xml" },
    { ".ico", "image/x-icon" },
  };
  for (u32 i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
    if (sp_str_ends_with(path, sp_cstr_as_str(types[i].ext))) return sp_cstr_as_str(types[i].type);
  }
  return sp_str_lit("application/octet-stream");
}

// Every response: the type and length, then the headers the web build needs.
static bool ek_serve_send_head(sp_io_writer_t *w, bool isolated, s32 status, sp_str_t type, u64 length, sp_str_t location) {
  c8 length_buf[32];
  sp_str_r len = sp_fmt_buf(length_buf, sizeof(length_buf), "{}", sp_fmt_uint(length));
  sp_http_header_t headers[9];
  u32 count = 0;
  headers[count++] = (sp_http_header_t){ sp_str_lit("Content-Type"), type };
  headers[count++] = (sp_http_header_t){ sp_str_lit("Content-Length"), len.value };
  headers[count++] = (sp_http_header_t){ sp_str_lit("Cache-Control"), sp_str_lit("no-store") };
  if (isolated) {
    headers[count++] = (sp_http_header_t){ sp_str_lit("Cross-Origin-Opener-Policy"), sp_str_lit("same-origin") };
    headers[count++] = (sp_http_header_t){ sp_str_lit("Cross-Origin-Embedder-Policy"), sp_str_lit("require-corp") };
    headers[count++] = (sp_http_header_t){ sp_str_lit("Cross-Origin-Resource-Policy"), sp_str_lit("same-origin") };
  }
  headers[count++] = (sp_http_header_t){ sp_str_lit("X-Content-Type-Options"), sp_str_lit("nosniff") };
  headers[count++] = (sp_http_header_t){ sp_str_lit("Connection"), sp_str_lit("close") };
  if (location.len) headers[count++] = (sp_http_header_t){ sp_str_lit("Location"), location };
  return !len.err && sp_http_response_head_write(w, status, headers, count) == SP_HTTP_OK;
}

static void ek_serve_send_status(sp_io_writer_t *w, bool isolated, s32 status, bool head_only) {
  sp_str_t reason = sp_http_status_reason(status);
  if (!ek_serve_send_head(w, isolated, status, sp_str_lit("text/plain; charset=utf-8"), reason.len + 1, sp_str_lit(""))) return;
  if (head_only) return;
  sp_io_write_str(w, reason, SP_NULLPTR);
  sp_io_write_str(w, sp_str_lit("\n"), SP_NULLPTR);
}

static s32 ek_serve_hex_digit(c8 c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// Percent-decodes the URL path into out. False for bad escapes, NUL bytes, or
// a path that doesn't fit.
static bool ek_serve_decode_path(sp_str_t target, c8 *out, u32 cap, u32 *out_len) {
  u32 len = 0;
  for (u32 i = 0; i < target.len; i++) {
    c8 c = target.data[i];
    if (c == '%') {
      if (i + 2 >= target.len) return false;
      s32 hi = ek_serve_hex_digit(target.data[i + 1]), lo = ek_serve_hex_digit(target.data[i + 2]);
      if (hi < 0 || lo < 0) return false;
      c = (c8)(hi * 16 + lo);
      i += 2;
    }
    if (c == '\0' || len + 1 >= cap) return false;
    out[len++] = c;
  }
  out[len] = '\0';
  *out_len = len;
  return true;
}

// No ".." segment anywhere, so the path can't climb out of root; no '\' or
// ':', which Windows reads as separators and drive letters.
static bool ek_serve_path_is_safe(const c8 *path, u32 len) {
  if (len == 0 || path[0] != '/') return false;
  u32 start = 1;
  for (u32 i = 1; i <= len; i++) {
    if (i < len && (path[i] == '\\' || path[i] == ':')) return false;
    if (i == len || path[i] == '/') {
      if (i - start == 2 && path[start] == '.' && path[start + 1] == '.') return false;
      start = i + 1;
    }
  }
  return true;
}

static void ek_serve_handle(ek_serve_worker_t *worker, sp_sys_socket_t socket) {
  ek_serve_t *s = worker->serve;
  sp_io_socket_reader_t sock_reader;
  sp_io_socket_writer_t sock_writer;
  sp_io_socket_reader_init(&sock_reader, socket, EK_SERVE_TIMEOUT_MS);
  sp_io_socket_writer_init(&sock_writer, socket, EK_SERVE_TIMEOUT_MS);
  sp_io_reader_set_buffer(&sock_reader.base, worker->head, sizeof(worker->head));
  sp_io_writer_t *w = &sock_writer.base;

  sp_str_t head = {0};
  sp_http_error_t herr = sp_http_head_read(&sock_reader.base, &head);
  if (herr == SP_HTTP_ERR_TIMEOUT || herr == SP_HTTP_ERR_OS) return; // a speculative connection, or gone
  sp_http_request_head_t request = {0};
  if (herr != SP_HTTP_OK || sp_http_request_head_parse(head, &request) != SP_HTTP_OK) {
    return ek_serve_send_status(w, s->isolated, 400, false);
  }

  sp_str_t method = request.method;
  sp_str_t target = request.target;
  s32 query = sp_str_find_c8(target, '?');
  if (query >= 0) target = sp_str_sub(target, 0, query);
  s32 fragment = sp_str_find_c8(target, '#');
  if (fragment >= 0) target = sp_str_sub(target, 0, fragment);

  bool head_only = sp_str_equal_cstr(method, "HEAD");
  if (!head_only && !sp_str_equal_cstr(method, "GET")) {
    ek_serve_say(s, "{} {} 405", sp_fmt_str(method), sp_fmt_str(target));
    return ek_serve_send_status(w, s->isolated, 405, false);
  }

  c8 path[EK_SERVE_MAX_PATH];
  u32 path_len = 0;
  if (!ek_serve_decode_path(target, path, sizeof(path) - 16, &path_len) || !ek_serve_path_is_safe(path, path_len)) {
    ek_serve_say(s, "{} {} 400", sp_fmt_str(method), sp_fmt_str(target));
    return ek_serve_send_status(w, s->isolated, 400, head_only);
  }

  c8 full[EK_SERVE_MAX_PATH * 2];
  c8 full_index[EK_SERVE_MAX_PATH * 2];
  sp_str_r joined = sp_fmt_buf(full, sizeof(full) - 16, "{}{}", sp_fmt_str(s->root), sp_fmt_cstr(path));
  if (joined.err) return ek_serve_send_status(w, s->isolated, 414, head_only);
  sp_str_t served = joined.value;

  sp_sys_file_meta_t meta = {0};
  if (sp_fs_get_path_metadata(served, &meta) == SP_OK && meta.kind == SP_FS_KIND_DIR) {
    if (path[path_len - 1] != '/') {
      // Relative URLs in the page need the trailing slash.
      c8 location[EK_SERVE_MAX_PATH + 2];
      sp_str_r loc = sp_fmt_buf(location, sizeof(location), "{}/", sp_fmt_str(target));
      if (!s->quiet) ek_serve_say(s, "{} {} 301", sp_fmt_str(method), sp_fmt_str(target));
      ek_serve_send_head(w, s->isolated, 301, sp_str_lit("text/plain; charset=utf-8"), 0, loc.err ? sp_str_lit("/") : loc.value);
      return;
    }
    sp_str_r index = sp_fmt_buf(full_index, sizeof(full_index), "{}{}index.html", sp_fmt_str(s->root), sp_fmt_cstr(path));
    if (index.err) return ek_serve_send_status(w, s->isolated, 414, head_only);
    served = index.value;
  }

  sp_io_file_reader_t file;
  meta = (sp_sys_file_meta_t){0};
  if (sp_fs_get_path_metadata(served, &meta) != SP_OK || meta.kind != SP_FS_KIND_FILE ||
      sp_io_file_reader_from_path(&file, served) != SP_OK) {
    ek_serve_say(s, "{} {} 404", sp_fmt_str(method), sp_fmt_str(target));
    return ek_serve_send_status(w, s->isolated, 404, head_only);
  }

  u64 size = 0;
  sp_err_t err = sp_io_file_reader_size(&file, &size);
  if (err == SP_OK && ek_serve_send_head(w, s->isolated, 200, ek_serve_mime_type(served), size, sp_str_lit("")) && !head_only) {
    err = sp_io_copy_b(w, &file.base, worker->chunk, sizeof(worker->chunk), SP_NULLPTR);
  }
  sp_io_file_reader_close(&file);
  if (err != SP_OK) {
    ek_serve_say(s, "{} {} failed ({})", sp_fmt_str(method), sp_fmt_str(target), sp_fmt_str(sp_err_str(err)));
    return;
  }
  if (s->quiet) return;
  ek_serve_say(s, "{} {} 200 ({} bytes)", sp_fmt_str(method), sp_fmt_str(target), sp_fmt_uint(size));
}

static s32 ek_serve_worker_main(void *userdata) {
  ek_serve_worker_t *worker = userdata;
  ek_serve_t *s = worker->serve;
  for (;;) {
    sp_mutex_lock(&s->queue_lock);
    while (s->queue_count == 0) sp_cv_wait(&s->queue_filled, &s->queue_lock);
    sp_sys_socket_t client = s->queue[s->queue_head];
    s->queue_head = (s->queue_head + 1) % EK_SERVE_QUEUE;
    s->queue_count--;
    sp_cv_notify_one(&s->queue_drained);
    sp_mutex_unlock(&s->queue_lock);

    ek_serve_handle(worker, client);
    sp_sys_socket_close(client);
  }
  return 0;
}

static void ek_serve_enqueue(ek_serve_t *s, sp_sys_socket_t client) {
  sp_mutex_lock(&s->queue_lock);
  while (s->queue_count == EK_SERVE_QUEUE) sp_cv_wait(&s->queue_drained, &s->queue_lock);
  s->queue[(s->queue_head + s->queue_count) % EK_SERVE_QUEUE] = client;
  s->queue_count++;
  sp_cv_notify_one(&s->queue_filled);
  sp_mutex_unlock(&s->queue_lock);
}

ek_serve_err_t ek_serve_open(const ek_serve_desc_t *desc, ek_serve_t **out) {
  *out = SP_NULLPTR;
  sp_str_t root = desc->root;
  sp_sys_file_meta_t meta = {0};
  if (sp_fs_get_path_metadata(root, &meta) != SP_OK || meta.kind != SP_FS_KIND_DIR) return EK_SERVE_ERR_ROOT;
  while (root.len > 1 && (root.data[root.len - 1] == '/' || root.data[root.len - 1] == '\\')) root.len--;

  // Big buffers per worker: off the stack.
  ek_serve_t *s = sp_mem_os_alloc(sizeof(ek_serve_t));
  if (!s) return EK_SERVE_ERR_MEMORY;
  *s = (ek_serve_t){ .root = root, .isolated = !desc->no_isolation, .quiet = desc->quiet, .listener = SP_SYS_INVALID_SOCKET };

  sp_sys_handle_desc_t handle = { .mode = SP_SYS_BLOCKING, .inherited = SP_SYS_NOT_INHERITED };
  u32 first = desc->port ? desc->port : 8080u;
  for (u32 port = first; port <= first + desc->port_tries && port <= 65535u; port++) {
    sp_sys_socket_t socket = SP_SYS_INVALID_SOCKET;
    sp_sys_ipv4_t addr = { .octets = { 127, 0, 0, 1 }, .port = (u16)port };
    if (sp_sys_socket_open(&socket, handle) != SP_OK) break;
    if (sp_sys_socket_reuse_addr(socket) == SP_OK && sp_sys_socket_bind(socket, addr) == SP_OK &&
        sp_sys_socket_listen(socket, EK_SERVE_QUEUE) == SP_OK) {
      s->listener = socket;
      s->port = port;
      break;
    }
    sp_sys_socket_close(socket);
  }
  if (!s->port) {
    sp_mem_os_free(s, sizeof(ek_serve_t));
    return EK_SERVE_ERR_LISTEN;
  }
  for (u32 i = 0; i < EK_SERVE_WORKERS; i++) {
    s->workers[i].serve = s;
    sp_thread_init(&s->workers[i].thread, ek_serve_worker_main, &s->workers[i]);
  }
  *out = s;
  return EK_SERVE_OK;
}

u32 ek_serve_port(const ek_serve_t *s) {
  return s->port;
}

void ek_serve_run(ek_serve_t *s) {
  sp_sys_handle_desc_t handle = { .mode = SP_SYS_BLOCKING, .inherited = SP_SYS_NOT_INHERITED };
  for (;;) {
    sp_sys_socket_t client = SP_SYS_INVALID_SOCKET;
    if (sp_sys_socket_accept(s->listener, handle, &client) != SP_OK) continue;
    ek_serve_enqueue(s, client);
  }
}
