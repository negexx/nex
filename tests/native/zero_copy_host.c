// A C program that gives the exported decoder an input whose first byte, the length, is the last
// one of a page that can be read, and whose body is on a page that cannot. A decoder that copied
// or looked at the body would end in an access violation.
#include "export_check.h"
#include "export_shapes.h"
#include "payload_export.h"

#include <stddef.h>
#include <stdint.h>
#include <windows.h>

// Whether the exception is a read at the address.
static int is_read_at(const EXCEPTION_POINTERS* raised, const uint8_t* address) {
    const EXCEPTION_RECORD* const record = raised->ExceptionRecord;
    return record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record->NumberParameters >= 2 &&
           record->ExceptionInformation[0] == 0 &&
           record->ExceptionInformation[1] == (ULONG_PTR)address;
}

// Not inlined, as clang does not see that a load inside of __try can raise.
static __declspec(noinline) uint8_t read_byte(const volatile uint8_t* address) { return *address; }

static int host_read_faults(const uint8_t* body) {
    __try {
        (void)read_byte(body);
    } __except (is_read_at(GetExceptionInformation(), body) ? EXCEPTION_EXECUTE_HANDLER
                                                            : EXCEPTION_CONTINUE_SEARCH) {
        return 1;
    }
    return 0;
}

// The same for an export that does read the body, so a read in Nex code is seen as well.
static int nex_read_faults(const uint8_t* input) {
    uint8_t out = 0;
    __try {
        (void)nex_second_byte(input, 2, &out);
    } __except (is_read_at(GetExceptionInformation(), input + 1) ? EXCEPTION_EXECUTE_HANDLER
                                                                 : EXCEPTION_CONTINUE_SEARCH) {
        return 1;
    }
    return 0;
}

int main(void) {
    SYSTEM_INFO system;
    GetSystemInfo(&system);
    const size_t page = system.dwPageSize;
    uint8_t* const pages = VirtualAlloc(NULL, 2 * page, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (pages == NULL) {
        return 2;
    }
    uint8_t* const input = pages + page - 1;
    *input = 5;
    DWORD before = 0;
    if (!VirtualProtect(pages + page, page, PAGE_NOACCESS, &before)) {
        return 2;
    }

    CHECK(host_read_faults(input + 1));
    CHECK(nex_read_faults(input));

    // The body has as many bytes as the length says, and more.
    size_t out = 77;
    CHECK(nex_payload_size(input, 6, &out) == 0);
    CHECK(out == 5);
    out = 77;
    CHECK(nex_payload_size(input, 100, &out) == 0);
    CHECK(out == 5);
    // One byte less, and none.
    out = 77;
    CHECK(nex_payload_size(input, 5, &out) == 2);
    CHECK(nex_payload_size(input, 1, &out) == 2);
    CHECK(out == 77);

    // Bodies of other lengths, so that a copy of a short or of a long one is seen too.
    static const uint8_t lengths[] = {1, 255};
    for (size_t at = 0; at < sizeof lengths; ++at) {
        *input = lengths[at];
        out = 77;
        CHECK(nex_payload_size(input, (size_t)lengths[at] + 1, &out) == 0);
        CHECK(out == lengths[at]);
        out = 77;
        CHECK(nex_payload_size(input, lengths[at], &out) == 2);
        CHECK(out == 77);
    }
    return finish();
}
