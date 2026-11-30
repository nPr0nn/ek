// sp.h's declarations came in through ek_base.h; this pulls in its implementation.
#define SP_IMPLEMENTATION
#include "sp/sp.h"

const c8 *ek_err_name(ek_err_t err) {
  switch (err) {
    case EK_OK:                return "ok";
    case EK_ERR_NOT_FOUND:     return "not found";
    case EK_ERR_IO:            return "io error";
    case EK_ERR_INVALID_DATA:  return "invalid data";
    case EK_ERR_UNSUPPORTED:   return "unsupported";
    case EK_ERR_OUT_OF_MEMORY: return "out of memory";
    case EK_ERR_INVALID_ARGUMENT: return "invalid argument";
    case EK_ERR_DENIED:        return "denied";
    case EK_ERR_BUSY:          return "busy";
  }
  return "unknown error";
}
