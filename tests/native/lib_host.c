// A C program that uses the library that nex build makes of tests/conformance/pass/
// payload_decoder.nex. It decodes the bytes that its arguments name as numbers and prints the body
// or the error. The types and the declaration repeat docs/decisions/0028-native-code.md by hand,
// so that a change of the layout or of the calls is seen here.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

struct View {
    const uint8_t* data;
    uint64_t length;
};

// Result<View<u8>, DecodeError>.
union Decoded {
    struct {
        uint8_t tag;
        struct View body;
    } ok;

    struct {
        uint8_t tag;
        uint8_t error;
    } err;
};

void nex$payload_decoder$payload(union Decoded* result, const uint8_t* data, uint64_t length);

int main(int argc, char** argv) {
    static const char* const errors[] = {"missing_length", "truncated"};
    uint8_t input[16];
    const int count = argc - 1;
    if (count > (int)sizeof input) {
        return 2;
    }
    for (int at = 0; at < count; ++at) {
        input[at] = (uint8_t)strtoul(argv[at + 1], NULL, 10);
    }
    union Decoded decoded;
    nex$payload_decoder$payload(&decoded, input, (uint64_t)count);
    if (decoded.ok.tag != 0) {
        puts(decoded.err.error < 2 ? errors[decoded.err.error] : "unknown");
        return 1;
    }
    printf("%llu at %d:", decoded.ok.body.length, (int)(decoded.ok.body.data - input));
    for (uint64_t at = 0; at < decoded.ok.body.length; ++at) {
        printf(" %d", decoded.ok.body.data[at]);
    }
    puts("");
    return 0;
}
