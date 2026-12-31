// A C program that calls the exports of tests/conformance/pass/payload_export.nex and of
// export_shapes.nex through the headers that nex build writes: the statuses, what is written to
// `out`, the types and the arguments (ADR 0035). Only the internal function at the end is declared
// by hand.
#include "export_check.h"
#include "export_shapes.h"
#include "payload_export.h"

#include <stdalign.h>
#include <stddef.h>
#include <stdint.h>

_Static_assert(sizeof(int32_t) == 4 && alignof(int32_t) == 4, "the status");
_Static_assert(sizeof(size_t) == 8 && alignof(size_t) == 8, "a length, and usize");
_Static_assert(sizeof(const uint8_t*) == 8 && alignof(const uint8_t*) == 8, "a view");
_Static_assert(sizeof(int64_t) == 8 && alignof(int64_t) == 8, "i64");
_Static_assert(sizeof(int16_t) == 2 && alignof(int16_t) == 2, "i16");
_Static_assert(sizeof(int8_t) == 1 && alignof(int8_t) == 1, "i8");

// The types by hand. With /WX no other type of function can be assigned.
typedef int32_t (*PayloadSize)(const uint8_t*, size_t, size_t*);
typedef int32_t (*Mixed)(uint8_t, int8_t, uint16_t, int32_t, const uint8_t*, size_t, int8_t,
                         uint64_t, int16_t, int64_t*);

static const PayloadSize payload_size = nex_payload_size;
static const Mixed mixed = nex_mixed;

enum { SUCCESS, MISSING_LENGTH, TRUNCATED, INVALID_ARGUMENT };

static const size_t untouched = (size_t)0xA5A5A5A5A5A5A5A5;

static void check_statuses(void) {
    const uint8_t input[] = {3, 78, 101, 120, 255};
    const uint8_t empty_body[] = {0};
    // The cells beside `out` show a write that is too wide.
    size_t cells[3] = {untouched, untouched, untouched};
    size_t* const out = &cells[1];

    CHECK(payload_size(input, 5, out) == SUCCESS);
    CHECK(*out == 3);
    CHECK(payload_size(input, 4, out) == SUCCESS);
    CHECK(*out == 3);
    CHECK(payload_size(empty_body, 1, out) == SUCCESS);
    CHECK(*out == 0);

    *out = untouched;
    CHECK(payload_size(NULL, 0, out) == MISSING_LENGTH);
    CHECK(*out == untouched);
    CHECK(payload_size(input, 0, out) == MISSING_LENGTH);
    CHECK(*out == untouched);
    CHECK(payload_size(input, 3, out) == TRUNCATED);
    CHECK(*out == untouched);
    CHECK(payload_size(input, 1, out) == TRUNCATED);
    CHECK(*out == untouched);
    CHECK(payload_size(NULL, 1, out) == INVALID_ARGUMENT);
    CHECK(*out == untouched);
    CHECK(payload_size(NULL, 5, out) == INVALID_ARGUMENT);
    CHECK(*out == untouched);
    CHECK(payload_size(input, (size_t)PTRDIFF_MAX + 1, out) == INVALID_ARGUMENT);
    CHECK(*out == untouched);
    CHECK(payload_size(input, SIZE_MAX, out) == INVALID_ARGUMENT);
    CHECK(*out == untouched);
    CHECK(payload_size(input, 5, NULL) == INVALID_ARGUMENT);
    CHECK(payload_size(NULL, 0, NULL) == INVALID_ARGUMENT);

    // The longest view that is allowed. The decoder reads its first byte alone.
    CHECK(payload_size(input, PTRDIFF_MAX, out) == SUCCESS);
    CHECK(*out == 3);
    CHECK(cells[0] == untouched && cells[2] == untouched);
}

static void check_mixed_arguments(void) {
    const uint8_t input[] = {8, 9};
    const uint64_t f = 9223372036854775809U;
    int64_t out = 77;
    CHECK(mixed(200, -3, 60000, -70000, input, 2, -4, f, -300, &out) == SUCCESS);
    CHECK(out == -70300);

    // Each wrong argument has a status of its own, so one in the place of another is seen.
    out = 77;
    CHECK(mixed(201, -3, 60000, -70000, input, 2, -4, f, -300, &out) == 1);
    CHECK(mixed(200, -2, 60000, -70000, input, 2, -4, f, -300, &out) == 2);
    CHECK(mixed(200, -3, 60001, -70000, input, 2, -4, f, -300, &out) == 3);
    CHECK(mixed(200, -3, 60000, -70001, input, 2, -4, f, -300, &out) == 4);
    CHECK(mixed(200, -3, 60000, -70000, input, 1, -4, f, -300, &out) == 5);
    CHECK(mixed(200, -3, 60000, -70000, input, 2, -5, f, -300, &out) == 6);
    CHECK(mixed(200, -3, 60000, -70000, input, 2, -4, f - 1, -300, &out) == 7);
    CHECK(mixed(200, -3, 60000, -70000, input, 2, -4, f, -301, &out) == 8);
    CHECK(mixed(200, -3, 60000, -70000, NULL, 2, -4, f, -300, &out) == 9);
    CHECK(out == 77);
    CHECK(mixed(200, -3, 60000, -70000, input, 2, -4, f, -300, NULL) == 9);
}

// A register and a place on the stack have 64 bits, and a C compiler may leave anything above a
// small integer. This type gives all of them.
typedef int64_t (*SumOfPlaces)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);

static void check_dirty_upper_bits(void) {
    const SumOfPlaces sum = (SumOfPlaces)(void (*)(void))nex_sum;
    const uint64_t above[] = {0, 0x5A5A5A5A5A5A5A5A, UINT64_MAX};
    for (size_t at = 0; at < sizeof above / sizeof above[0]; ++at) {
        const uint64_t bits = above[at];
        // 0xC8 is 200, 0xFD is -3, 0xEA60 is 60000, 0xFED4 is -300, 0xC9 is 201 and 0xFC is -4.
        CHECK(sum(bits << 8 | 0xC8, bits << 8 | 0xFD, bits << 16 | 0xEA60, bits << 16 | 0xFED4,
                  bits << 8 | 0xC9, bits << 8 | 0xFC) == 60094);
    }
    CHECK(nex_sum(200, -3, 60000, -300, 201, -4) == 60094);
}

// The internal function, with the layout of docs/decisions/0028-native-code.md by hand, as in
// lib_host.c: it alone shows where the view points.
union Decoded {
    struct {
        uint8_t tag;

        struct {
            const uint8_t* data;
            uint64_t length;
        } body;
    } ok;

    struct {
        uint8_t tag;
        uint8_t error;
    } err;
};

void nex$payload_export$payload(union Decoded* result, const uint8_t* data, uint64_t length);

// A result of one byte is stored through out, and its neighbors are not written.
static void check_narrow_result(void) {
    static const uint8_t input[] = {1, 200};
    uint8_t cells[] = {11, 22, 33};
    CHECK(nex_second_byte(input, 2, &cells[1]) == 0);
    CHECK(cells[0] == 11 && cells[1] == 200 && cells[2] == 33);
    CHECK(nex_second_byte(input, 1, &cells[1]) == 1);
    CHECK(cells[1] == 200);
}

static void check_view_identity(void) {
    const uint8_t input[] = {3, 78, 101, 120, 255};
    const uint8_t empty_body[] = {0};
    union Decoded decoded;
    nex$payload_export$payload(&decoded, input, 5);
    CHECK(decoded.ok.tag == 0);
    CHECK(decoded.ok.body.data == input + 1);
    CHECK(decoded.ok.body.length == 3);
    nex$payload_export$payload(&decoded, empty_body, 1);
    CHECK(decoded.ok.tag == 0);
    CHECK(decoded.ok.body.data == empty_body + 1);
    CHECK(decoded.ok.body.length == 0);
    nex$payload_export$payload(&decoded, input, 3);
    CHECK(decoded.err.tag == 1);
    CHECK(decoded.err.error == 1);
}

int main(void) {
    check_statuses();
    check_mixed_arguments();
    check_dirty_upper_bits();
    check_view_identity();
    check_narrow_result();
    return finish();
}
