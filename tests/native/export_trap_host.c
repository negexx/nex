// A C program that calls an export with its argument, which overflows for 255. Everything that
// follows the call says so on standard output.
#include "export_shapes.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static void at_exit(void) { puts("at exit"); }

int main(int argc, char** argv) {
    if (argc != 2 || atexit(at_exit) != 0) {
        return 2;
    }
    const uint8_t given = (uint8_t)strtoul(argv[1], NULL, 10);
    printf("returned %d\n", nex_increment(given));
    return 0;
}
