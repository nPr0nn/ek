#ifndef EK_LOG_H
#define EK_LOG_H

#include "base/ek_base.h"

typedef enum {
  EK_LOG_DEBUG,
  EK_LOG_INFO,
  EK_LOG_WARN,
  EK_LOG_ERROR,
  EK_LOG_FATAL,
} ek_log_level_t;

#if defined(EK_DEV)
  #define EK_LOG_MIN_LEVEL EK_LOG_DEBUG
#else
  #define EK_LOG_MIN_LEVEL EK_LOG_WARN
#endif

// EK_LOG(level, category, fmt, ...): fmt is an sp_fmt string and every argument
// is wrapped (sp_fmt_int, sp_fmt_cstr, ...), so formatting is type-checked.
// Levels below EK_LOG_MIN_LEVEL compile out.
#define EK_LOG(level, category, ...) \
  do { if ((level) >= EK_LOG_MIN_LEVEL) ek_log_write((level), (category), __VA_ARGS__); } while (0)

// Logs at fatal level, then stops the process.
#define EK_FATAL(category, ...) \
  do { ek_log_write(EK_LOG_FATAL, (category), __VA_ARGS__); __builtin_trap(); } while (0)

void ek_log_write(ek_log_level_t level, const c8 *category, const c8 *fmt, ...);

#endif
