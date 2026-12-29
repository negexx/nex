// What the C hosts of the exports check with. A host prints each check that fails, and "done" at
// its end, so that one that stops early does not pass.
#pragma once

#include <stdio.h>

static int failed_checks = 0;

#define CHECK(condition)                                                                           \
    ((condition) ? (void)0                                                                         \
                 : (void)(++failed_checks, printf("%s:%d: %s\n", __FILE__, __LINE__, #condition)))

static int finish(void) {
    puts("done");
    return failed_checks == 0 ? 0 : 1;
}
