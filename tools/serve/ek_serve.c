// ek_serve: serves a folder of web builds on this machine (ek/net/ek_serve.h).
//
//   out/tools/ek_serve [--no-isolation] [root] [port]      (defaults: out/web 8080)
//
// --no-isolation leaves COOP/COEP/CORP out, to test the single-threaded
// fallback pages get from hosts that don't send them. `./build run -web NAME`
// builds, serves and opens a sample with the same server.
#define SP_IMPLEMENTATION
#include "net/ek_serve.c"

static int serve_usage(void) {
  sp_log("usage: ek_serve [--no-isolation] [root] [port]   (port 1-65535)");
  return 1;
}

int main(int argc, char **argv) {
  // Options first, then up to two positionals: root and port.
  ek_serve_desc_t desc = { .port = 8080 };
  const c8 *positional[2] = { "out/web", SP_NULLPTR };
  u32 positionals = 0;
  for (int i = 1; i < argc; i++) {
    if (sp_cstr_equal(argv[i], "--no-isolation")) desc.no_isolation = true;
    else if (argv[i][0] == '-' || positionals == 2) return serve_usage();
    else positional[positionals++] = argv[i];
  }
  desc.root = sp_cstr_as_str(positional[0]);
  if (positional[1] && (!sp_parse_u32_ex(sp_cstr_as_str(positional[1]), &desc.port) || desc.port == 0 || desc.port > 65535)) {
    return serve_usage();
  }
  ek_serve_t *s = SP_NULLPTR;
  switch (ek_serve_open(&desc, &s)) {
    case EK_SERVE_OK: break;
    case EK_SERVE_ERR_ROOT:
      sp_log("ek_serve: {} is not a directory (build the web target first: ./build -web)", sp_fmt_str(desc.root));
      return 1;
    case EK_SERVE_ERR_LISTEN:
      sp_log("ek_serve: can't listen on 127.0.0.1:{} (in use?)", sp_fmt_uint(desc.port));
      return 1;
    case EK_SERVE_ERR_MEMORY: sp_log("ek_serve: out of memory"); return 1;
  }
  sp_log("serving {} at http://localhost:{}/{}", sp_fmt_str(desc.root), sp_fmt_uint(ek_serve_port(s)),
         sp_fmt_cstr(desc.no_isolation ? " (no COOP/COEP: pages get the single-threaded build)" : ""));
  ek_serve_run(s);
}
