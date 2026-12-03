// Minimal CRT-less helper linked into Windows -hot game DLLs so floating-point
// references to _fltused resolve inside the DLL without __declspec(dllimport).
extern int _fltused;
int _fltused = 0;
