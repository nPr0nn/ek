// What a Microsoft C runtime would link in, for builds without one (the cross
// build from Linux: build.c defines EK_WIN32_NOCRT). Like the web's
// ek_libc_shim.c, this is toolchain glue, not platform code; a build against
// the MSVC CRT (build_windows.bat, later) leaves it out.
//
// The section attributes here are the one use of a compiler extension outside
// ek_base.h: the TLS directory can only be expressed as section placement.

// Any program that uses floating point references this symbol.
int _fltused = 0;

// Thread-local storage. The compiler reaches _Thread_local variables through
// _tls_index, which the loader fills in for the module, and the linker turns
// _tls_used into the PE's TLS directory. The variables' initial values are
// everything the linker puts between the two markers, and the loader
// copies that block for each new thread. (The same as the CRT's tlssup.c.)
//
// The compiler emits _Thread_local variables into ".tls$", and the linker
// orders a section's parts by the name after '$', the bare name first: so
// the start marker goes in plain ".tls" and the end marker in ".tls$ZZZ".
ULONG _tls_index = 0;

__attribute__((section(".tls"))) char _tls_start = 0;
__attribute__((section(".tls$ZZZ"))) char _tls_end = 0;

// No TLS callbacks: an empty, null-terminated list.
__attribute__((section(".CRT$XLA"))) PIMAGE_TLS_CALLBACK __xl_a = 0;
__attribute__((section(".CRT$XLZ"))) PIMAGE_TLS_CALLBACK __xl_z = 0;

extern const IMAGE_TLS_DIRECTORY64 _tls_used;
__attribute__((section(".rdata$T"))) const IMAGE_TLS_DIRECTORY64 _tls_used = {
  .StartAddressOfRawData = (ULONGLONG)(uintptr_t)&_tls_start,
  .EndAddressOfRawData = (ULONGLONG)(uintptr_t)&_tls_end,
  .AddressOfIndex = (ULONGLONG)(uintptr_t)&_tls_index,
  .AddressOfCallBacks = (ULONGLONG)(uintptr_t)(&__xl_a + 1),
  .SizeOfZeroFill = 0,
};
