static const c8 *const ek_log_level_names[] = { "debug", "info", "warn", "error", "fatal" };

// shortcut: formats on the calling thread and writes straight to the platform
// sink; switch to per-lane rings flushed by lane 0 when lanes land.
void ek_log_write(ek_log_level_t level, const c8 *category, const c8 *fmt, ...) {
  c8 line[2048];
  sp_io_mem_writer_t w;
  // One byte stays free for the newline, so a long message is cut, never lost.
  sp_io_mem_writer_from_buffer(&w, line, sizeof(line) - 1);

  sp_fmt_io(&w.base, "[{}] {}: ", sp_fmt_cstr(ek_log_level_names[level]), sp_fmt_cstr(category));

  va_list args;
  va_start(args, fmt);
  sp_fmt_io_v(&w.base, sp_cstr_as_str(fmt), args);
  va_end(args);

  line[w.pos] = '\n';
  ek_platform_log_write(level, (sp_str_t){ .data = line, .len = (u32)(w.pos + 1) });
}

void ek_assert_failed(const c8 *file, u32 line, const c8 *expr) {
  ek_log_write(EK_LOG_FATAL, "assert", "{}:{}: {}", sp_fmt_cstr(file), sp_fmt_uint(line), sp_fmt_cstr(expr));
}
