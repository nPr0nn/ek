#include <stdio.h>
#include "greet.h"
#include "version.h"

int main(int argc, char **argv) {
  printf("%s v%s", greet(), VERSION);
#ifdef LOUD
  printf("!");
#endif
  for (int i = 1; i < argc; i++) printf(" %s", argv[i]);
  printf("\n");
  return argc > 3 ? 3 : 0;
}
