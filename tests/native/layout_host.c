// What a C compiler makes of the types of layout_test.cpp, which names them alike. An enum
// is a union with one struct for each case, as docs/decisions/0028-native-code.md says.
#include <stdalign.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct View {
    const void* data;
    uint64_t length;
};

struct Vec {
    void* data;
    uint64_t length;
    uint64_t capacity;
    const void* provider;
};

struct String {
    void* data;
    uint64_t length;
    uint64_t capacity;
};

struct Mixed {
    uint8_t f0;
    uint32_t f1;
    uint8_t f2;
    uint16_t f3;
    uint64_t f4;
    uint8_t f5;
};

struct Tail {
    uint32_t f0;
    uint8_t f1;
};

struct Nested {
    uint8_t f0;
    struct Tail f1;
    uint8_t f2;
};

struct Grid {
    uint8_t f0;
    struct Tail f1[5][3];
    uint8_t f2;
};

struct Words {
    bool f0;
    struct View f1;
    int8_t f2;
    struct View f3;
    int16_t f4;
    struct View f5;
};

struct Handles {
    int32_t f0;
    const void* f1;
    bool f2;
    struct Vec f3;
    bool f4;
    struct String f5;
};

struct Last {
    bool f0;
    void* f1;
    int64_t f2;
};

union Bare {
    struct {
        uint8_t tag;
    } c0, c1;
};

union Option {
    struct {
        uint8_t tag;

        struct {
            uint32_t p0;
        } payload;
    } c0;

    struct {
        uint8_t tag;
    } c1;
};

union Several {
    struct {
        uint8_t tag;

        struct {
            uint8_t p0;
            uint64_t p1;
        } payload;
    } c0;

    struct {
        uint8_t tag;

        struct {
            uint16_t p0;
            uint8_t p1;
            uint16_t p2;
        } payload;
    } c1;

    struct {
        uint8_t tag;
    } c2;
};

union Longest {
    struct {
        uint8_t tag;

        struct {
            uint64_t p0;
        } payload;
    } c0;

    struct {
        uint8_t tag;

        struct {
            uint8_t p0[17];
        } payload;
    } c1;
};

union Outer {
    struct {
        uint8_t tag;

        struct {
            union Option p0;
        } payload;
    } c0;

    struct {
        uint8_t tag;

        struct {
            uint8_t p0;
            struct View p1;
        } payload;
    } c1;
};

// Of 257 cases, all but the last without payloads.
union Many {
    struct {
        uint16_t tag;
    } c0;

    struct {
        uint16_t tag;

        struct {
            uint8_t p0;
        } payload;
    } c256;
};

union ManyWide {
    struct {
        uint16_t tag;
    } c0;

    struct {
        uint16_t tag;

        struct {
            uint8_t p0;
            uint32_t p1;
        } payload;
    } c256;
};

struct Holder {
    uint8_t f0;
    union Several f1;
    union Bare f2;
    union Many f3;
    uint8_t f4;
};

struct LayoutFact {
    const char* name;
    uint64_t value;
};

static const struct LayoutFact kFacts[] = {
    {"bool size", sizeof(bool)},
    {"bool align", alignof(bool)},
    {"i16 size", sizeof(int16_t)},
    {"i16 align", alignof(int16_t)},
    {"i32 size", sizeof(int32_t)},
    {"i32 align", alignof(int32_t)},
    {"i64 size", sizeof(int64_t)},
    {"i64 align", alignof(int64_t)},
    {"usize size", sizeof(size_t)},
    {"usize align", alignof(size_t)},
    {"reference size", sizeof(const void*)},
    {"reference align", alignof(const void*)},
    {"view size", sizeof(struct View)},
    {"view align", alignof(struct View)},
    {"vec size", sizeof(struct Vec)},
    {"vec align", alignof(struct Vec)},
    {"string size", sizeof(struct String)},
    {"string align", alignof(struct String)},
    {"allocator size", sizeof(const void*)},
    {"allocator align", alignof(const void*)},
    {"array size", sizeof(struct Tail[5][3])},
    {"array align", alignof(struct Tail[5][3])},

    {"mixed size", sizeof(struct Mixed)},
    {"mixed align", alignof(struct Mixed)},
    {"mixed.0", offsetof(struct Mixed, f0)},
    {"mixed.1", offsetof(struct Mixed, f1)},
    {"mixed.2", offsetof(struct Mixed, f2)},
    {"mixed.3", offsetof(struct Mixed, f3)},
    {"mixed.4", offsetof(struct Mixed, f4)},
    {"mixed.5", offsetof(struct Mixed, f5)},
    {"tail size", sizeof(struct Tail)},
    {"tail align", alignof(struct Tail)},
    {"tail.0", offsetof(struct Tail, f0)},
    {"tail.1", offsetof(struct Tail, f1)},
    {"nested size", sizeof(struct Nested)},
    {"nested align", alignof(struct Nested)},
    {"nested.0", offsetof(struct Nested, f0)},
    {"nested.1", offsetof(struct Nested, f1)},
    {"nested.2", offsetof(struct Nested, f2)},
    {"grid size", sizeof(struct Grid)},
    {"grid align", alignof(struct Grid)},
    {"grid.0", offsetof(struct Grid, f0)},
    {"grid.1", offsetof(struct Grid, f1)},
    {"grid.2", offsetof(struct Grid, f2)},
    {"words size", sizeof(struct Words)},
    {"words align", alignof(struct Words)},
    {"words.0", offsetof(struct Words, f0)},
    {"words.1", offsetof(struct Words, f1)},
    {"words.2", offsetof(struct Words, f2)},
    {"words.3", offsetof(struct Words, f3)},
    {"words.4", offsetof(struct Words, f4)},
    {"words.5", offsetof(struct Words, f5)},
    {"handles size", sizeof(struct Handles)},
    {"handles align", alignof(struct Handles)},
    {"handles.0", offsetof(struct Handles, f0)},
    {"handles.1", offsetof(struct Handles, f1)},
    {"handles.2", offsetof(struct Handles, f2)},
    {"handles.3", offsetof(struct Handles, f3)},
    {"handles.4", offsetof(struct Handles, f4)},
    {"handles.5", offsetof(struct Handles, f5)},
    {"last size", sizeof(struct Last)},
    {"last align", alignof(struct Last)},
    {"last.0", offsetof(struct Last, f0)},
    {"last.1", offsetof(struct Last, f1)},
    {"last.2", offsetof(struct Last, f2)},
    {"holder size", sizeof(struct Holder)},
    {"holder align", alignof(struct Holder)},
    {"holder.0", offsetof(struct Holder, f0)},
    {"holder.1", offsetof(struct Holder, f1)},
    {"holder.2", offsetof(struct Holder, f2)},
    {"holder.3", offsetof(struct Holder, f3)},
    {"holder.4", offsetof(struct Holder, f4)},

    {"bare size", sizeof(union Bare)},
    {"bare align", alignof(union Bare)},
    {"bare tag", sizeof(((union Bare*)0)->c0.tag)},
    {"option size", sizeof(union Option)},
    {"option align", alignof(union Option)},
    {"option tag", sizeof(((union Option*)0)->c0.tag)},
    {"option.0.0", offsetof(union Option, c0.payload.p0)},
    {"several size", sizeof(union Several)},
    {"several align", alignof(union Several)},
    {"several tag", sizeof(((union Several*)0)->c0.tag)},
    {"several.0.0", offsetof(union Several, c0.payload.p0)},
    {"several.0.1", offsetof(union Several, c0.payload.p1)},
    {"several.1.0", offsetof(union Several, c1.payload.p0)},
    {"several.1.1", offsetof(union Several, c1.payload.p1)},
    {"several.1.2", offsetof(union Several, c1.payload.p2)},
    {"longest size", sizeof(union Longest)},
    {"longest align", alignof(union Longest)},
    {"longest tag", sizeof(((union Longest*)0)->c0.tag)},
    {"longest.0.0", offsetof(union Longest, c0.payload.p0)},
    {"longest.1.0", offsetof(union Longest, c1.payload.p0)},
    {"outer size", sizeof(union Outer)},
    {"outer align", alignof(union Outer)},
    {"outer tag", sizeof(((union Outer*)0)->c0.tag)},
    {"outer.0.0", offsetof(union Outer, c0.payload.p0)},
    {"outer.1.0", offsetof(union Outer, c1.payload.p0)},
    {"outer.1.1", offsetof(union Outer, c1.payload.p1)},
    {"many size", sizeof(union Many)},
    {"many align", alignof(union Many)},
    {"many tag", sizeof(((union Many*)0)->c0.tag)},
    {"many.256.0", offsetof(union Many, c256.payload.p0)},
    {"many_wide size", sizeof(union ManyWide)},
    {"many_wide align", alignof(union ManyWide)},
    {"many_wide tag", sizeof(((union ManyWide*)0)->c0.tag)},
    {"many_wide.256.0", offsetof(union ManyWide, c256.payload.p0)},
    {"many_wide.256.1", offsetof(union ManyWide, c256.payload.p1)},
};

// The name and the value of the fact of the number. The name is null past the last one.
// layout_test.cpp declares both too.
extern const char* layout_fact_name(size_t number) {
    return number < sizeof kFacts / sizeof kFacts[0] ? kFacts[number].name : NULL;
}

extern uint64_t layout_fact_value(size_t number) { return kFacts[number].value; }
