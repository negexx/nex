// A C program that calls the checked addition of emit_add.cpp: add_host <a> <b> prints the sum.
// It has its own nex_rt_trap, which prints the trap and exits with 40. The declarations repeat
// runtime/nex_rt.hpp by hand, so that a change of the contract is seen here.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

struct site {
    const char* path;
    uint64_t path_length;
    uint32_t begin_line;
    uint32_t begin_column;
    uint32_t end_line;
    uint32_t end_column;
};

int32_t nex$demo$add(int32_t a, int32_t b);

_Noreturn void nex_rt_trap(uint8_t kind, const struct site* site) {
    static const char* const kinds[] = {"overflow", "zero_divisor", "index",
                                        "range",    "assertion",    "no_capacity"};
    printf("%s at %.*s:%u:%u-%u:%u\n", kind < 6 ? kinds[kind] : "unknown", (int)site->path_length,
           site->path, site->begin_line, site->begin_column, site->end_line, site->end_column);
    exit(40);
}

int main(int argc, char** argv) {
    if (argc != 3) {
        return 2;
    }
    printf("%d\n",
           nex$demo$add((int32_t)strtol(argv[1], NULL, 10), (int32_t)strtol(argv[2], NULL, 10)));
    return 0;
}
