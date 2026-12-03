#ifndef EK_SERVE_H
#define EK_SERVE_H

// Uses <sp/sp.h> when -isystem ek/_vendors is set (tools, -Werror), else relative path (build.c with no flags).
#if defined(__has_include) && __has_include(<sp/sp.h>)
#include <sp/sp.h>
#else
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#endif
#include "../_vendors/sp/sp.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
#endif

// A small static file server for trying web builds locally: the build program
// (`./build run -web`) and tools/serve use it. It runs on sp's sockets and
// threads, so it is for tools and desktop dev builds only: ek_engine.c leaves
// it out, and nothing that ships includes it.
//
// - Listens on 127.0.0.1 only: a development tool, not a web server.
// - GET and HEAD, one request per connection, files only (no listings).
// - Sends the headers the web build needs: application/wasm (the browser's
//   instantiateStreaming refuses any other type); COOP + COEP, so the page is
//   cross-origin isolated (shared memory: the threaded build, lanes on
//   workers; finer timers); and no caching, so a rebuild shows on reload.
// - A pool of worker threads serves the connections ek_serve_run accepts.
//   Browsers (Firefox especially) open speculative connections that send
//   nothing; each holds one worker for at most EK_SERVE_TIMEOUT_MS, never the
//   whole server.
// - Paths are percent-decoded and must stay under root: no "..", no NUL, and
//   no '\' or ':' (Windows separators and drive letters). Symlinks under root
//   are followed.

typedef struct {
  sp_str_t root;     // the folder served; must outlive the server
  u32 port;          // 0: 8080
  u32 port_tries;    // ports after it to try when it is taken (0: only that one)
  bool no_isolation; // leave COOP/COEP/CORP out: pages get the single-threaded build
  bool quiet;        // log only requests that fail
} ek_serve_desc_t;

typedef struct ek_serve ek_serve_t;

typedef enum {
  EK_SERVE_OK = 0,
  EK_SERVE_ERR_ROOT,   // not a folder
  EK_SERVE_ERR_LISTEN, // no port to listen on
  EK_SERVE_ERR_MEMORY,
} ek_serve_err_t;

// Binds and starts the workers. The server lives as long as the process.
ek_serve_err_t ek_serve_open(const ek_serve_desc_t *desc, ek_serve_t **out);
u32            ek_serve_port(const ek_serve_t *s);
// Accepts connections; never returns.
void           ek_serve_run(ek_serve_t *s);

#endif
