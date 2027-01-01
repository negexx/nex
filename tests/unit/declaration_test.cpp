// Structs, enums, interfaces, impls and attributes (slice 3, step 8b). Each accepted program parses
// with no diagnostic and has the given number of items. Each rejected one has exactly one
// diagnostic: its code and message, at the offset of a needle of the program, on that offset's
// line, with the given number of items. Every program is checked in the four forms of the text: LF
// or CR LF, with or without a byte order mark. Two golden dumps pin what each field holds: one
// program with every construct, and one with the contextual words as names.
//
// A program with a syntax error has an error declaration for the item that holds the error, and the
// items after it parse (the recovery of step 10b).
#include "frontend/syntax.hpp"
#include "parse_fixture.hpp"
#include "program_rows.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"
#include "syntax_dump.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <variant>

namespace {

using nex_test::Accepted;
using nex_test::expect_accepted;
using nex_test::expect_malformed_token_alone;
using nex_test::expect_rejected;
using nex_test::kForms;
using nex_test::kNx0102;
using nex_test::Rejected;

// ----- Accepted programs -----

// The examples of the reference, in one file: the struct, the enum, the interface, the struct that
// names its interface and the impl of the interface.
TEST(DeclarationAccepted, TheReferenceExamples) {
    expect_accepted(Accepted{.program = "struct UserId { value: u64 }\n"
                                        "\n"
                                        "struct Config {\n"
                                        "    port: u16,\n"
                                        "    retries: u8 = max_retries,\n"
                                        "}\n"
                                        "\n"
                                        "struct Counter {\n"
                                        "    count: usize,\n"
                                        "\n"
                                        "    fn is_empty() -> bool {\n"
                                        "        return count == 0\n"
                                        "    }\n"
                                        "\n"
                                        "    edit fn reset() {\n"
                                        "        count = 0\n"
                                        "    }\n"
                                        "}\n"
                                        "\n"
                                        "enum Lookup {\n"
                                        "    found(UserId),\n"
                                        "    missing,\n"
                                        "    unavailable,\n"
                                        "}\n"
                                        "\n"
                                        "interface Closable {\n"
                                        "    take fn close() throws(IoError)\n"
                                        "}\n"
                                        "\n"
                                        "struct File: Closable {\n"
                                        "    handle: Handle,\n"
                                        "    pub take fn close() throws(IoError) {\n"
                                        "        handle.close()?\n"
                                        "    }\n"
                                        "}\n"
                                        "\n"
                                        "impl Closable for File { }\n",
                             .items = 7});
    expect_accepted(Accepted{.program = "@repr(C)\n"
                                        "struct Header { length: u8 }\n"
                                        "\n"
                                        "@export(C) pub fn size(input: View<u8>) -> usize {\n"
                                        "    return input.len\n"
                                        "}\n",
                             .items = 2});
}

TEST(DeclarationAccepted, StructsEnumsInterfacesAndImpls) {
    const std::array rows{
        Accepted{.program = "struct S { }\n", .items = 1},
        Accepted{.program = "pub struct S { pub a: u8 }\n", .items = 1},
        Accepted{.program = "enum E { }\n", .items = 1},
        Accepted{.program = "pub enum E { a }\n", .items = 1},
        Accepted{.program = "interface I { }\n", .items = 1},
        Accepted{.program = "pub interface I { }\n", .items = 1},
        Accepted{.program = "impl I for S { }\n", .items = 1},
        Accepted{.program = "impl a.I for a.S<u8> { }\n", .items = 1},
        // A conformance is one path, and a struct and an enum may have generics.
        Accepted{.program = "struct S: A.B { }\n", .items = 1},
        Accepted{.program = "struct S<T>: I { x: T }\n", .items = 1},
        Accepted{.program = "struct S<T: Ord + Copy, U,> { x: T, y: [u8; 4], z: View<U> }\n",
                 .items = 1},
        Accepted{.program = "enum E<T>: Tag { some(T), none, pair(T, T,) }\n", .items = 1},
        // Several conformances, and methods after the cases (ADR 0039).
        Accepted{.program = "struct S: A + b.C { }\n", .items = 1},
        Accepted{.program = "enum E: A + B { a }\n", .items = 1},
        Accepted{.program = "enum E { a, fn f() { } }\n", .items = 1},
        Accepted{
            .program =
                "enum E {\n    a\n    fn f() { }\n    pub static fn g() -> u8 { return 1 }\n}\n",
            .items = 1},
        Accepted{.program = "enum E { a, take fn f() { }, edit fn g() { }, read fn h() => 1, }\n",
                 .items = 1},
        Accepted{.program =
                     "enum E { take, read, @m\n    take fn f() { }, @m @n pub fn g() { } }\n",
                 .items = 1},
        // A field with a default, a payload with a trailing comma.
        Accepted{.program = "struct S { x: u8 = 1 + 2, y: u8 = f(1, 2) }\n", .items = 1},
        Accepted{.program = "enum E { a(u8,) , b }\n", .items = 1},
        // A case that `?` wraps an error into (ADR 0044).
        Accepted{.program = "enum E { a(from F), b(from a.G<u8>,) , c(u8) }\n", .items = 1},
        // Several items in one file.
        Accepted{.program = "struct A { }\nenum B { }\ninterface C { }\nimpl C for A { }\n",
                 .items = 4},
    };
    for (const Accepted& row : rows) {
        expect_accepted(row);
    }
}

// The comma and the line break are interchangeable separators and one trailing separator is
// allowed, in the four bodies. Several members on one line need commas.
TEST(DeclarationAccepted, SeparatorsAndTrailingSeparators) {
    const std::array rows{
        Accepted{.program = "struct S { a: u8, b: u8 }\n", .items = 1},
        Accepted{.program = "struct S { a: u8, b: u8, }\n", .items = 1},
        Accepted{.program = "struct S {\n    a: u8\n    b: u8\n}\n", .items = 1},
        Accepted{.program = "struct S {\n    a: u8,\n    b: u8,\n}\n", .items = 1},
        Accepted{.program = "struct S {\n    a: u8\n\n\n    b: u8\n}\n", .items = 1},
        Accepted{.program = "struct S { a: u8 = 1, fn f() { }, b: u8 }\n", .items = 1},
        Accepted{.program = "struct S {\n    fn f() { }\n    fn g() { }\n}\n", .items = 1},
        Accepted{.program = "enum E { a, b }\n", .items = 1},
        Accepted{.program = "enum E { a, b, }\n", .items = 1},
        Accepted{.program = "enum E {\n    a\n    b(u8)\n}\n", .items = 1},
        Accepted{.program = "interface I { fn f(), fn g() }\n", .items = 1},
        Accepted{.program = "interface I { fn f(), }\n", .items = 1},
        Accepted{.program = "interface I {\n    fn f()\n    fn g()\n}\n", .items = 1},
        Accepted{.program = "impl I for S { fn f() { }, fn g() { } }\n", .items = 1},
        Accepted{.program = "impl I for S { fn f() { }, }\n", .items = 1},
        Accepted{.program = "impl I for S {\n    fn f() { }\n    fn g() => 1\n}\n", .items = 1},
        // A signature goes on the next line before -> and throws, as a function does.
        Accepted{.program = "interface I {\n    fn f()\n        -> u8\n        throws(E)\n}\n",
                 .items = 1},
    };
    for (const Accepted& row : rows) {
        expect_accepted(row);
    }
}

// The receiver words, with pub before them, in a struct, an interface and an impl.
TEST(DeclarationAccepted, ReceiversInEveryBody) {
    const std::array rows{
        Accepted{.program = "struct S {\n"
                            "    fn a() { }\n"
                            "    edit fn b() { }\n"
                            "    take fn c() { }\n"
                            "    read fn d() { }\n"
                            "    static fn e() { }\n"
                            "    pub fn f() { }\n"
                            "    pub edit fn g() { }\n"
                            "    pub static fn h() { }\n"
                            "}\n",
                 .items = 1},
        Accepted{.program = "interface I {\n"
                            "    fn a()\n"
                            "    edit fn b() throws(E)\n"
                            "    take fn c()\n"
                            "    read fn d()\n"
                            "    static fn e() -> Self\n"
                            "    fn f<T>(x: T, edit y: u8) -> T\n"
                            "}\n",
                 .items = 1},
        Accepted{.program = "impl I for S {\n"
                            "    fn a() { }\n"
                            "    edit fn b() { }\n"
                            "    take fn c() { }\n"
                            "    read fn d() { }\n"
                            "    static fn e() { }\n"
                            "    pub take fn f() => 1\n"
                            "}\n",
                 .items = 1},
    };
    for (const Accepted& row : rows) {
        expect_accepted(row);
    }
}

// read, edit and take are receiver words only before fn. Anywhere else they are names: a field
// of a struct, a method, a parameter and the method take of an option.
TEST(DeclarationAccepted, ContextualWordsAreNamesOutsideAReceiverPosition) {
    const std::array rows{
        Accepted{.program = "struct S {\n    edit: u8\n    read: u8,\n    take: u8\n}\n",
                 .items = 1},
        Accepted{.program = "struct S { pub take: u8, pub edit: u8, pub read: u8 }\n", .items = 1},
        Accepted{.program = "struct S { take: u8 = 1, edit: u8 = take }\n", .items = 1},
        Accepted{.program = "struct S { fn take() { }, fn edit() { }, fn read() { } }\n",
                 .items = 1},
        Accepted{.program = "struct S { take fn take() { }, edit fn edit() { } }\n", .items = 1},
        Accepted{.program = "interface I { fn take(), edit fn edit(), take fn read() }\n",
                 .items = 1},
        Accepted{.program = "impl I for S { fn take() { }, take fn take() { } }\n", .items = 1},
        Accepted{.program =
                     "struct S { take: View<u8> }\nfn f(take: S) {\n    let x = take.take\n}\n",
                 .items = 2},
        Accepted{.program = nex_test::in_body("option.take()"), .items = 1},
        Accepted{.program = nex_test::in_body("let x = option.take()"), .items = 1},
        Accepted{.program = "fn f(read x: u8, edit y: u8, take z: u8) { }\n", .items = 1},
    };
    for (const Accepted& row : rows) {
        expect_accepted(row);
    }
}

TEST(DeclarationAccepted, AttributesOnItemsAndMembers) {
    const std::array rows{
        Accepted{.program = "@repr(C)\nstruct S { }\n", .items = 1},
        Accepted{.program = "@repr(C) struct S { }\n", .items = 1},
        Accepted{.program = "@a @b\nstruct S { }\n", .items = 1},
        Accepted{.program = "@a\n@b\nstruct S { }\n", .items = 1},
        Accepted{.program = "@a\n\n\nstruct S { }\n", .items = 1},
        Accepted{.program = "@a\npub struct S { }\n", .items = 1},
        Accepted{.program = "@a\nenum E { }\n", .items = 1},
        Accepted{.program = "@a\ninterface I { }\n", .items = 1},
        Accepted{.program = "@a\nimpl I for S { }\n", .items = 1},
        Accepted{.program = "@a\nfn f() { }\n", .items = 1},
        Accepted{.program = "@a\nconst c = 1\n", .items = 1},
        Accepted{.program = "@a\ntype T = u8\n", .items = 1},
        Accepted{.program = "@a\nimport m\n", .items = 1},
        Accepted{.program = "@a\ntest \"t\" { }\n", .items = 1},
        Accepted{.program = "@a\ncomptime assert(true)\n", .items = 1},
        // Arguments: a path, an integer, a string, any number of them, a trailing comma, none.
        Accepted{.program = "@a()\nstruct S { }\n", .items = 1},
        Accepted{.program = "@a(x)\nstruct S { }\n", .items = 1},
        Accepted{.program = "@a(x.y.z)\nstruct S { }\n", .items = 1},
        Accepted{.program = "@a(1)\nstruct S { }\n", .items = 1},
        Accepted{.program = "@a(\"s\")\nstruct S { }\n", .items = 1},
        Accepted{.program = "@a(x, 1, \"s\",)\nstruct S { }\n", .items = 1},
        Accepted{.program = "@a(\n    x,\n    1,\n)\nstruct S { }\n", .items = 1},
        // Two items, each with its own attributes.
        Accepted{.program = "@a\nstruct S { }\n@b\nenum E { }\n", .items = 2},
        // A struct member takes attributes, on its line or on lines of their own.
        Accepted{.program = "struct S {\n"
                            "    @a x: u8,\n"
                            "    @b\n"
                            "    pub y: u8\n"
                            "    @c(1) @d\n"
                            "    fn f() { }\n"
                            "    @e pub edit fn g() { }\n"
                            "}\n",
                 .items = 1},
    };
    for (const Accepted& row : rows) {
        expect_accepted(row);
    }
}

// Any attribute name parses: name resolution rejects an unknown one later (NX0301, not a syntax
// error).
TEST(DeclarationAccepted, AnyAttributeNameParses) {
    expect_accepted(Accepted{.program = "@frobnicate\nstruct Header { length: u8 }\n", .items = 1});
    expect_accepted(
        Accepted{.program = "@no_such_attribute\nstruct Header { length: u8 }\n", .items = 1});
}

// ----- Rejected programs -----

// `drop` opens a block only as the first token of a member and before a brace on its line.
TEST(DeclarationAccepted, DropIsABlockOnlyAtTheStartOfAMemberAndBeforeABrace) {
    const std::array rows{
        Accepted{.program = "struct S { drop { } }\n", .items = 1},
        Accepted{.program = "struct S {\n    a: u8,\n    drop {\n        a = 0\n        return\n"
                            "    }\n    fn f() { }\n}\n",
                 .items = 1},
        Accepted{.program = "struct S<T> { drop { }, a: T }\n", .items = 1},
        Accepted{.program = "struct S { drop: bool, pub drop: u8 = drop }\n", .items = 1},
        Accepted{.program = "struct S { fn drop() { }, take fn drop() { } }\n", .items = 1},
        Accepted{.program = "enum E { drop, drop(u8) }\n", .items = 1},
        Accepted{.program = "fn drop(drop: u8) {\n    if drop == 1 { drop(drop) }\n}\n",
                 .items = 1},
    };
    for (const Accepted& row : rows) {
        expect_accepted(row);
    }
}

// The wrong programs of the reference under structs, enums, interfaces and impls, and the
// module-level receiver modifiers.
TEST(DeclarationRejected, TheLinesOfTheReference) {
    const std::array rows{
        Rejected{.program = "struct S { a: u8 b: u8 }\n",
                 .needle = "b",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `,`, a line break or `}`, found a name"},
        Rejected{.program = "struct S\n{ a: u8 }\n",
                 .needle = "\n",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `{`, found a line break"},
        Rejected{.program = "enum E { a = 1 }\n",
                 .needle = "=",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `,`, a line break or `}`, found `=`"},
        Rejected{.program = "enum E { a b }\n",
                 .needle = "b",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `,`, a line break or `}`, found a name"},
        Rejected{.program = "edit fn reset() { }\n",
                 .needle = "edit",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected an item, found a name"},
        Rejected{.program = "static fn f() { }\n",
                 .needle = "static",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected an item, found `static`"},
        Rejected{.program = "interface I { fn f() { } }\n",
                 .needle = "{",
                 .occurrence = 1,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `,`, a line break or `}`, found `{`"},
    };
    for (const Rejected& row : rows) {
        expect_rejected(row);
    }
}

TEST(DeclarationRejected, StructHeadsAndMembers) {
    const std::array rows{
        Rejected{.program = "struct { a: u8 }\n",
                 .needle = "{",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a name, found `{`"},
        Rejected{.program = "struct S: A + { }\n",
                 .needle = "{",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a name, found `{`"},
        Rejected{.program = "enum E { fn f() { } }\n",
                 .needle = "fn",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a name, found `fn`"},
        Rejected{.program = "enum E { a fn f() { } }\n",
                 .needle = "fn",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `,`, a line break or `}`, found `fn`"},
        Rejected{.program = "enum E { a, fn f() { }, b }\n",
                 .needle = "b",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a method, found a name"},
        Rejected{.program = "struct S { a: u8,, b: u8 }\n",
                 .needle = ",",
                 .occurrence = 1,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a field or a method, found `,`"},
        Rejected{.program = "struct S { a }\n",
                 .needle = "}",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `:`, found `}`"},
        Rejected{.program = "struct S { a: }\n",
                 .needle = "}",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a type, found `}`"},
        Rejected{.program = "struct S { a: u8 = }\n",
                 .needle = "}",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected an expression, found `}`"},
        Rejected{.program = "struct S { x: u8 = 1 y: u8 }\n",
                 .needle = "y",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `,`, a line break or `}`, found a name"},
        // A receiver word that is not before fn is the name of a field, and needs its type.
        Rejected{.program = "struct S { edit x: u8 }\n",
                 .needle = "x",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `:`, found a name"},
        Rejected{.program = "struct S { edit pub fn f() { } }\n",
                 .needle = "pub",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `:`, found `pub`"},
        Rejected{.program = "struct S { static }\n",
                 .needle = "static",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a field or a method, found `static`"},
        Rejected{.program = "struct S { @a }\n",
                 .needle = "}",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a field or a method, found `}`"},
        Rejected{.program = "struct S { x: u8 @a }\n",
                 .needle = "@",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `,`, a line break or `}`, found `@`"},
        Rejected{.program = "pub impl I for S { }\n",
                 .needle = "impl",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected an item, found `impl`"},
    };
    for (const Rejected& row : rows) {
        expect_rejected(row);
    }
}

// ADR 0057, rows 2 and 3. A brace on the next line starts no block either.
TEST(DeclarationRejected, DropBlocksOutOfPlace) {
    const auto rejected = [](std::string_view program, std::string_view needle,
                             std::size_t occurrence, std::string_view message) {
        return Rejected{.program = std::string{program},
                        .needle = needle,
                        .occurrence = occurrence,
                        .items = 1,
                        .code = kNx0102,
                        .message = message};
    };
    const std::array rows{
        rejected("struct S { pub drop { } }\n", "{", 1, "expected `:`, found `{`"),
        rejected("struct S { @a drop { } }\n", "{", 1, "expected `:`, found `{`"),
        rejected("struct S { edit drop { } }\n", "drop", 0, "expected `:`, found a name"),
        rejected("enum E { drop { } }\n", "{", 1, "expected `,`, a line break or `}`, found `{`"),
        rejected("enum E { a, drop { } }\n", "{", 1,
                 "expected `,`, a line break or `}`, found `{`"),
        rejected("interface I { drop { } }\n", "drop", 0,
                 "expected a method signature, found a name"),
        rejected("impl I for S { drop { } }\n", "drop", 0, "expected a method, found a name"),
        rejected("struct S {\n    drop\n    { }\n}\n", "\n", 1, "expected `:`, found a line break"),
        rejected("struct S { drop => 1 }\n", "=>", 0, "expected `:`, found `=>`"),
    };
    for (const Rejected& row : rows) {
        expect_rejected(row);
    }
}

TEST(DeclarationRejected, EnumCases) {
    const std::array rows{
        Rejected{.program = "enum E { a() }\n",
                 .needle = ")",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a type, found `)`"},
        Rejected{.program = "enum E { a(u8 u8) }\n",
                 .needle = "u8",
                 .occurrence = 1,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `,` or `)`, found a name"},
        Rejected{.program = "enum E { @x a }\n",
                 .needle = "@",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a name, found `@`"},
        Rejected{.program = "enum E { 1 }\n",
                 .needle = "1",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a name, found a literal"},
        // `from` takes one type, and no second payload (ADR 0044).
        Rejected{.program = "enum E { a(from) }\n",
                 .needle = ")",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a type, found `)`"},
        Rejected{.program = "enum E { a(from u8, u16) }\n",
                 .needle = "u16",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `)`, found a name"},
        Rejected{.program = "enum E { a(u8, from u16) }\n",
                 .needle = "from",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a type, found `from`"},
    };
    for (const Rejected& row : rows) {
        expect_rejected(row);
    }
}

TEST(DeclarationRejected, InterfaceMembers) {
    const std::array rows{
        Rejected{.program = "interface I { fn f() fn g() }\n",
                 .needle = "fn",
                 .occurrence = 1,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `,`, a line break or `}`, found `fn`"},
        Rejected{.program = "interface I { pub fn f() }\n",
                 .needle = "pub",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a method signature, found `pub`"},
        Rejected{.program = "interface I { @x fn f() }\n",
                 .needle = "@",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a method signature, found `@`"},
        Rejected{.program = "interface I { x: u8 }\n",
                 .needle = "x",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a method signature, found a name"},
        // A line cannot start with from: it is not a continuation of a signature.
        Rejected{.program = "interface I {\n    fn f() -> View<u8>\n        from self\n}\n",
                 .needle = "from",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a method signature, found `from`"},
    };
    for (const Rejected& row : rows) {
        expect_rejected(row);
    }
}

TEST(DeclarationRejected, Impls) {
    const std::array rows{
        Rejected{.program = "impl I S { }\n",
                 .needle = "S",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `for`, found a name"},
        Rejected{.program = "impl for S { }\n",
                 .needle = "for",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a name, found `for`"},
        Rejected{.program = "impl I for { }\n",
                 .needle = "{",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a type, found `{`"},
        Rejected{.program = "impl pub I for S { }\n",
                 .needle = "pub",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a name, found `pub`"},
        Rejected{.program = "impl I for S { x: u8 }\n",
                 .needle = "x",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a method, found a name"},
        Rejected{.program = "impl I for S { @x fn f() { } }\n",
                 .needle = "@",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a method, found `@`"},
        // A method of an impl needs its body, as a function does.
        Rejected{.program = "impl I for S { fn f() }\n",
                 .needle = "}",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `->`, `throws`, `{` or `=>`, found `}`"},
    };
    for (const Rejected& row : rows) {
        expect_rejected(row);
    }
}

// The four bodies need a separator between two members, and allow no more than one: a second comma
// is the start of a member that is not there, and a line break before a comma is the separator
// already.
TEST(DeclarationRejected, MissingAndDoubledSeparators) {
    const std::array rows{
        Rejected{.program = "struct S { fn f() { } fn g() { } }\n",
                 .needle = "fn",
                 .occurrence = 1,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `,`, a line break or `}`, found `fn`"},
        Rejected{.program = "enum E { a(u8) b }\n",
                 .needle = "b",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `,`, a line break or `}`, found a name"},
        Rejected{.program = "interface I { fn f() fn g() }\n",
                 .needle = "fn",
                 .occurrence = 1,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `,`, a line break or `}`, found `fn`"},
        Rejected{.program = "impl I for S { fn f() { } fn g() { } }\n",
                 .needle = "fn",
                 .occurrence = 1,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `,`, a line break or `}`, found `fn`"},
        Rejected{.program = "enum E { a,, }\n",
                 .needle = ",",
                 .occurrence = 1,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a name, found `,`"},
        Rejected{.program = "interface I { fn f(),, }\n",
                 .needle = ",",
                 .occurrence = 1,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a method signature, found `,`"},
        Rejected{.program = "impl I for S { fn f() { },, }\n",
                 .needle = ",",
                 .occurrence = 1,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a method, found `,`"},
        Rejected{.program = "struct S { a: u8\n, b: u8 }\n",
                 .needle = ",",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a field or a method, found `,`"},
    };
    for (const Rejected& row : rows) {
        expect_rejected(row);
    }
}

// What the grammar does not give a declaration: generics or a conformance on an interface, generics
// on an impl, a method in an enum, a receiver word after an attribute at module level, an attribute
// after pub, and an attribute with no name before a method of an impl.
TEST(DeclarationRejected, WhatTheGrammarLeavesOut) {
    const std::array rows{
        Rejected{.program = "interface I<T> { }\n",
                 .needle = "<",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `{`, found `<`"},
        Rejected{.program = "interface I: J { }\n",
                 .needle = ":",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `{`, found `:`"},
        Rejected{.program = "impl<T> I for S { }\n",
                 .needle = "<",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a name, found `<`"},
        Rejected{.program = "enum E { fn f() { } }\n",
                 .needle = "fn",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a name, found `fn`"},
        Rejected{.program = "@a edit fn f() { }\n",
                 .needle = "edit",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected an item, found a name"},
        Rejected{.program = "struct S { pub @a x: u8 }\n",
                 .needle = "@",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a field or a method, found `@`"},
        Rejected{.program = "impl I for S { @ fn f() { } }\n",
                 .needle = "@",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a method, found `@`"},
    };
    for (const Rejected& row : rows) {
        expect_rejected(row);
    }
}

// An item before the declaration that fails stays in the tree: the rollback takes out what the
// failing declaration added (its members, functions, cases, payload types and signatures) and
// nothing of the first item, in each of the four kinds of declaration. The items are two, the
// first a struct and the second an error declaration, and parse_checked validates the tree.
TEST(DeclarationRejected, AGoodItemBeforeTheFailingDeclarationSurvives) {
    const std::array rows{
        Rejected{.program = "struct A { }\nenum E { a b }\n",
                 .needle = "b",
                 .occurrence = 0,
                 .items = 2,
                 .code = kNx0102,
                 .message = "expected `,`, a line break or `}`, found a name"},
        Rejected{.program = "struct A { }\nstruct S { a: u8, fn f() { }, b }\n",
                 .needle = "}",
                 .occurrence = 2,
                 .items = 2,
                 .code = kNx0102,
                 .message = "expected `:`, found `}`"},
        Rejected{.program = "struct A { }\nenum E { a(u8), b(u8 u8) }\n",
                 .needle = "u8",
                 .occurrence = 2,
                 .items = 2,
                 .code = kNx0102,
                 .message = "expected `,` or `)`, found a name"},
        Rejected{.program = "struct A { }\ninterface I { fn f(a: u8), fn g( }\n",
                 .needle = "}",
                 .occurrence = 1,
                 .items = 2,
                 .code = kNx0102,
                 .message = "expected a name, found `}`"},
        Rejected{.program = "struct A { }\nimpl I for S { fn f() { }, fn g() }\n",
                 .needle = "}",
                 .occurrence = 2,
                 .items = 2,
                 .code = kNx0102,
                 .message = "expected `->`, `throws`, `{` or `=>`, found `}`"},
    };
    for (const Rejected& row : rows) {
        expect_rejected(row);
    }
}

// The four wrong attribute lines of the reference, and the other ways to break an attribute.
TEST(DeclarationRejected, Attributes) {
    const std::array rows{
        // The lexer's recovery rule R (ADR 0005, step 10a) pops the unclosed ( and keeps the line
        // break before `struct`, so the error is at the end of line 1, not at `struct`. The
        // struct after it is an item of its own (step 10b): two items, the error declaration first.
        Rejected{.program = "@repr(C\nstruct S { a: u8 }\n",
                 .needle = "\n",
                 .occurrence = 0,
                 .items = 2,
                 .code = kNx0102,
                 .message = "expected `,` or `)`, found a line break"},
        Rejected{.program = "repr(C)\nstruct S { a: u8 }\n",
                 .needle = "repr",
                 .occurrence = 0,
                 .items = 2,
                 .code = kNx0102,
                 .message = "expected an item, found a name"},
        Rejected{.program = "@[repr(C)]\nstruct S { a: u8 }\n",
                 .needle = "[",
                 .occurrence = 0,
                 .items = 2,
                 .code = kNx0102,
                 .message = "expected a name, found `[`"},
        Rejected{.program = "@repr(C) let x = 1\n",
                 .needle = "let",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected an item, found `let`"},
        Rejected{.program = "@a(1 2)\nstruct S { }\n",
                 .needle = "2",
                 .occurrence = 0,
                 .items = 2,
                 .code = kNx0102,
                 .message = "expected `,` or `)`, found a literal"},
        Rejected{.program = "@a(,)\nstruct S { }\n",
                 .needle = ",",
                 .occurrence = 0,
                 .items = 2,
                 .code = kNx0102,
                 .message = "expected a name, an integer or a string, found `,`"},
        Rejected{.program = "@a(1+2)\nstruct S { }\n",
                 .needle = "+",
                 .occurrence = 0,
                 .items = 2,
                 .code = kNx0102,
                 .message = "expected `,` or `)`, found `+`"},
        Rejected{.program = "@\nstruct S { }\n",
                 .needle = "\n",
                 .occurrence = 0,
                 .items = 2,
                 .code = kNx0102,
                 .message = "expected a name, found a line break"},
        Rejected{.program = "@1\nstruct S { }\n",
                 .needle = "1",
                 .occurrence = 0,
                 .items = 2,
                 .code = kNx0102,
                 .message = "expected a name, found a literal"},
    };
    for (const Rejected& row : rows) {
        expect_rejected(row);
    }
}

// A diagnostic at the end of the file: its offset is the size of the text of its form.
struct EndRow {
    std::string_view program;
    std::string_view message;
};

// The one diagnostic of a parse is NX0102 with the message, at the end of the text.
void expect_diagnostic_at_the_end(const nex::Diagnostic& diagnostic, std::string_view message,
                                  std::size_t text_size) {
    EXPECT_EQ(diagnostic.code, kNx0102);
    EXPECT_EQ(diagnostic.message, message);
    EXPECT_EQ(std::get<nex::Span>(diagnostic.primary).begin, text_size);
}

void expect_rejected_at_the_end(const EndRow& row) {
    for (const nex_test::Form form : kForms) {
        SCOPED_TRACE(std::string{row.program});
        const std::string text = nex_test::in_form(row.program, form);
        const nex_test::Parsed parsed = nex_test::parse_checked(text);
        ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
        expect_diagnostic_at_the_end(parsed.result.diagnostics.front(), row.message, text.size());
        EXPECT_EQ(parsed.result.tree.items().size(), 1U);
    }
}

TEST(DeclarationRejected, AtTheEndOfTheFile) {
    const std::array rows{
        EndRow{.program = "fn f()\n",
               .message = "expected `->`, `throws`, `{` or `=>`, found the end of the file"},
        EndRow{.program = "struct S\n", .message = "expected `{`, found the end of the file"},
        EndRow{.program = "@a\n", .message = "expected an item, found the end of the file"},
        EndRow{.program = "@a\n@b\n", .message = "expected an item, found the end of the file"},
        EndRow{.program = "@a(\n",
               .message = "expected a name, an integer or a string, found the end of the file"},
    };
    for (const EndRow& row : rows) {
        expect_rejected_at_the_end(row);
    }
}

// ----- The tree -----

// One program with every construct: attributes with each kind of argument, a struct with generics,
// a conformance, every receiver, a field with a default and a field with attributes, enums with
// payloads, an interface with every receiver and a signature with each part, and impls.
constexpr std::string_view kEveryConstruct =
    "@repr(C)\n"
    "@a(x.y, 7, \"s\",)\n"
    "pub struct Config<T: Ord + Copy>: Base.Marker {\n"
    "    pub port: u16,\n"
    "    retries: u8 = 3\n"
    "    @doc(\"x\") @hot\n"
    "    take: T\n"
    "    fn len() -> usize { return 0 }\n"
    "    edit fn reset() { }\n"
    "    pub take fn close() throws(IoError) { }\n"
    "    read fn peek() => 1\n"
    "    static fn make() -> Config { return 0 }\n"
    "}\n"
    "\n"
    "pub enum Lookup { found(UserId, u8,), missing, unavailable }\n"
    "enum Plain: Tag { a, b(u8) }\n"
    "pub interface Closable {\n"
    "    take fn close() throws(IoError)\n"
    "    fn len() -> usize\n"
    "    edit fn push<T>(x: T) -> usize\n"
    "    read fn show()\n"
    "    static fn make() -> Self\n"
    "}\n"
    "impl Closable for File { }\n"
    "impl a.Closable for List<u8> {\n"
    "    pub take fn close() throws(IoError) { }\n"
    "    fn len() => 0\n"
    "}\n";

TEST(DeclarationTree, TheTreeOfEveryConstructIsItsGoldenDump) {
    const nex_test::Parsed parsed = nex_test::parse_checked(std::string{kEveryConstruct});
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    EXPECT_EQ(
        nex_test::dump(parsed.result.tree, parsed.fixture.map.text(parsed.fixture.id).value()),
        R"golden(tree file=0:1 items=6 decls=7 stmts=7 exprs=5 types=18 patterns=0
decl #1 AttributedDecl 0..316 attributes=[repr@1..5{0..8}(path [C@6..7]),a@10..11{9..25}(path [x@12..13,y@14..15],int 7@17..18,string "s"@20..23)]
  decl #0 StructDecl 26..316 pub=true name=Config@37..43 generics=[T@44..45:[Ord@47..50]:[Copy@53..57]] conformance=[Base@60..64,Marker@65..71] members=8
    member #0 Field 78..91 pub=true name=port@82..86
      type #0 NamedType 88..91 path=[u16@88..91] args=0
    member #1 Field 97..112 pub=false name=retries@97..104
      type #1 NamedType 106..108 path=[u8@106..108] args=0
      expr #0 Literal 111..112 kind=integer spelling="3"
    member #2 Field 117..143 pub=false name=take@136..140 attributes=[doc@118..121{117..126}(string "x"@122..125),hot@128..131{127..131}]
      type #2 NamedType 142..143 path=[T@142..143] args=0
    member #3 MethodDecl 148..178 receiver=none pub=false name=len@151..154 generics=[] params=[] body=block
      type #3 NamedType 160..165 path=[usize@160..165] args=0
      stmt #1 BlockStmt 166..178 statements=1
        stmt #0 Return 168..176
          expr #1 Literal 175..176 kind=integer spelling="0"
    member #4 MethodDecl 183..202 receiver=edit pub=false name=reset@191..196 generics=[] params=[] body=block
      stmt #2 BlockStmt 199..202 statements=0
    member #5 MethodDecl 207..246 receiver=take pub=true name=close@219..224 generics=[] params=[] body=block
      type #4 NamedType 234..241 path=[IoError@234..241] args=0
      stmt #3 BlockStmt 243..246 statements=0
    member #6 MethodDecl 251..270 receiver=read pub=false name=peek@259..263 generics=[] params=[] body=expression
      expr #2 Literal 269..270 kind=integer spelling="1"
    member #7 MethodDecl 275..314 receiver=static pub=false name=make@285..289 generics=[] params=[] body=block
      type #5 NamedType 295..301 path=[Config@295..301] args=0
      stmt #5 BlockStmt 302..314 statements=1
        stmt #4 Return 304..312
          expr #3 Literal 311..312 kind=integer spelling="0"
decl #2 EnumDecl 318..378 pub=true name=Lookup@327..333 generics=[] conformance=none cases=[found@336..341(2),missing@356..363,unavailable@365..376]
  type #6 NamedType 342..348 path=[UserId@342..348] args=0
  type #7 NamedType 350..352 path=[u8@350..352] args=0
decl #3 EnumDecl 379..407 pub=false name=Plain@384..389 generics=[] conformance=[Tag@391..394] cases=[a@397..398,b@400..401(1)]
  type #8 NamedType 402..404 path=[u8@402..404] args=0
decl #4 InterfaceDecl 408..575 pub=true name=Closable@422..430 sigs=5
  sig #0 MethodSig 437..468 receiver=take name=close@445..450 generics=[] params=[]
    type #9 NamedType 460..467 path=[IoError@460..467] args=0
  sig #1 MethodSig 473..490 receiver=none name=len@476..479 generics=[] params=[]
    type #10 NamedType 485..490 path=[usize@485..490] args=0
  sig #2 MethodSig 495..525 receiver=edit name=push@503..507 generics=[T@508..509] params=[implicit x@511..512]
    type #11 NamedType 514..515 path=[T@514..515] args=0
    type #12 NamedType 520..525 path=[usize@520..525] args=0
  sig #3 MethodSig 530..544 receiver=read name=show@538..542 generics=[] params=[]
  sig #4 MethodSig 549..573 receiver=static name=make@559..563 generics=[] params=[]
    type #13 NamedType 569..573 path=[Self@569..573] args=0
decl #5 ImplDecl 576..602 path=[Closable@581..589] methods=0
  type #14 NamedType 594..598 path=[File@594..598] args=0
decl #6 ImplDecl 603..697 path=[a@608..609,Closable@610..618] methods=2
  type #16 NamedType 623..631 path=[List@623..627] args=1
    type #15 NamedType 628..630 path=[u8@628..630] args=0
  member #8 MethodDecl 638..677 receiver=take pub=true name=close@650..655 generics=[] params=[] body=block
    type #17 NamedType 665..672 path=[IoError@665..672] args=0
    stmt #6 BlockStmt 674..677 statements=0
  member #9 MethodDecl 682..695 receiver=none pub=false name=len@685..688 generics=[] params=[] body=expression
    expr #4 Literal 694..695 kind=integer spelling="0"
)golden");
}

// A struct literal is allowed as the default of a field: the head restriction is of if, for and
// match only, and a field default is none of those.
TEST(DeclarationTree, ACaseThatIsMarkedFromSaysSo) {
    const nex_test::Parsed parsed = nex_test::parse_checked("enum E { io(from u8,), b(u8) }\n");
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    EXPECT_EQ(
        nex_test::dump(parsed.result.tree, parsed.fixture.map.text(parsed.fixture.id).value()),
        R"golden(tree file=0:1 items=1 decls=1 stmts=0 exprs=0 types=2 patterns=0
decl #0 EnumDecl 0..30 pub=false name=E@5..6 generics=[] conformance=none cases=[io@9..11(from 1),b@23..24(1)]
  type #0 NamedType 17..19 path=[u8@17..19] args=0
  type #1 NamedType 25..27 path=[u8@25..27] args=0
)golden");
}

TEST(DeclarationTree, AStructLiteralIsAFieldDefault) {
    const nex_test::Parsed parsed = nex_test::parse_checked("struct S { p: P = P { x: 1 } }\n");
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    EXPECT_EQ(nex_test::dump(parsed.result.tree, parsed.fixture.map.text(parsed.fixture.id).value(),
                             nex_test::DumpOptions{.offsets = false, .header = false, .omit = {}}),
              R"golden(decl StructDecl pub=false name=S generics=[] conformance=none members=1
  member Field pub=false name=p
    type NamedType path=[P] args=0
    expr StructLiteral path=[P] fields=[x]
      expr Literal kind=integer spelling="1"
)golden");
}

TEST(DeclarationTree, EveryArenaOfTheDeclarationsHoldsItsNodes) {
    const nex_test::Parsed parsed = nex_test::parse_checked(std::string{kEveryConstruct});
    const nex::SyntaxTree& tree = parsed.result.tree;
    EXPECT_EQ(tree.struct_count(), 1U);
    EXPECT_EQ(tree.enum_count(), 2U);
    EXPECT_EQ(tree.interface_count(), 1U);
    EXPECT_EQ(tree.impl_count(), 2U);
    EXPECT_EQ(tree.member_count(), 10U);
    EXPECT_EQ(tree.sig_count(), 5U);
    // Five functions in the struct, one in the first impl, two in the second.
    EXPECT_EQ(tree.fn_count(), 7U);
}

// The contextual words as names, in a struct and in a call: the fields called edit, read and take,
// and the methods called take, edit and read, are what they say, and the method take of an option
// is a path.
constexpr std::string_view kContextualWords = "struct S {\n"
                                              "    edit: u8\n"
                                              "    read: u8,\n"
                                              "    take: u8\n"
                                              "    pub take: u8\n"
                                              "    take fn take() { }\n"
                                              "    edit fn edit() { }\n"
                                              "    fn read() { }\n"
                                              "}\n"
                                              "fn f() {\n"
                                              "    option.take()\n"
                                              "}\n";

TEST(DeclarationTree, TheContextualWordsAreNamesInTheirGoldenDump) {
    const nex_test::Parsed parsed = nex_test::parse_checked(std::string{kContextualWords});
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    EXPECT_EQ(nex_test::dump(parsed.result.tree, parsed.fixture.map.text(parsed.fixture.id).value(),
                             nex_test::DumpOptions{.offsets = false, .header = false, .omit = {}}),
              R"golden(decl StructDecl pub=false name=S generics=[] conformance=none members=7
  member Field pub=false name=edit
    type NamedType path=[u8] args=0
  member Field pub=false name=read
    type NamedType path=[u8] args=0
  member Field pub=false name=take
    type NamedType path=[u8] args=0
  member Field pub=true name=take
    type NamedType path=[u8] args=0
  member MethodDecl receiver=take pub=false name=take generics=[] params=[] body=block
    stmt BlockStmt statements=0
  member MethodDecl receiver=edit pub=false name=edit generics=[] params=[] body=block
    stmt BlockStmt statements=0
  member MethodDecl receiver=none pub=false name=read generics=[] params=[] body=block
    stmt BlockStmt statements=0
decl FnDecl pub=false name=f generics=[] params=[] body=block
  stmt BlockStmt statements=1
    stmt ExprStmt
      expr Call args=0
        expr PathExpr path=[option,take]
)golden");
}

TEST(DeclarationTree, ADropBlockIsAMemberWithItsBodyAlone) {
    const nex_test::Parsed parsed =
        nex_test::parse_checked("struct S { drop: u8, drop { return } }\n");
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    EXPECT_EQ(nex_test::dump(parsed.result.tree, parsed.fixture.map.text(parsed.fixture.id).value(),
                             nex_test::DumpOptions{.offsets = false, .header = false, .omit = {}}),
              R"golden(decl StructDecl pub=false name=S generics=[] conformance=none members=2
  member Field pub=false name=drop
    type NamedType path=[u8] args=0
  member DropBlock
    stmt BlockStmt statements=1
      stmt Return
)golden");
    // From the word to the closing brace.
    const nex::LocalSpan span = parsed.result.tree.member(nex::MemberId{.index = 1}).span;
    EXPECT_EQ(span.begin, 21U);
    EXPECT_EQ(span.end, 36U);
}

// The receivers of the methods of the struct that an item is, in order.
void expect_struct_receivers(const nex::SyntaxTree& tree, nex::DeclId item,
                             std::span<const nex::Receiver> expected) {
    const auto* declared = std::get_if<nex::StructId>(&tree.decl(item).data);
    ASSERT_NE(declared, nullptr);
    const auto members = tree.list(tree.struct_decl(*declared).members);
    ASSERT_EQ(members.size(), expected.size());
    for (const auto [member, receiver] : std::views::zip(members, expected)) {
        const auto* method = std::get_if<nex::MethodDecl>(&tree.member(member).data);
        ASSERT_NE(method, nullptr);
        EXPECT_EQ(method->receiver, receiver);
    }
}

// The receivers of the signatures of the interface that an item is, in order.
void expect_interface_receivers(const nex::SyntaxTree& tree, nex::DeclId item,
                                std::span<const nex::Receiver> expected) {
    const auto* declared = std::get_if<nex::InterfaceId>(&tree.decl(item).data);
    ASSERT_NE(declared, nullptr);
    const auto sigs = tree.list(tree.interface_decl(*declared).sigs);
    ASSERT_EQ(sigs.size(), expected.size());
    for (const auto [sig, receiver] : std::views::zip(sigs, expected)) {
        EXPECT_EQ(tree.sig(sig).data.receiver, receiver);
    }
}

// The receiver of each method is read from the tree itself, so that the dump and the parser cannot
// agree on a wrong word.
TEST(DeclarationTree, TheReceiverOfEachMethodIsItsWord) {
    const nex_test::Parsed parsed = nex_test::parse_checked("struct S {\n"
                                                            "    fn a() { }\n"
                                                            "    edit fn b() { }\n"
                                                            "    take fn c() { }\n"
                                                            "    read fn d() { }\n"
                                                            "    static fn e() { }\n"
                                                            "}\n"
                                                            "interface I {\n"
                                                            "    static fn a()\n"
                                                            "    read fn b()\n"
                                                            "    take fn c()\n"
                                                            "    edit fn d()\n"
                                                            "    fn e()\n"
                                                            "}\n");
    ASSERT_TRUE(parsed.result.diagnostics.empty());
    const nex::SyntaxTree& tree = parsed.result.tree;
    constexpr std::array kExpectedStruct{nex::Receiver::none, nex::Receiver::edit,
                                         nex::Receiver::take, nex::Receiver::read,
                                         nex::Receiver::static_fn};
    constexpr std::array kExpectedInterface{nex::Receiver::static_fn, nex::Receiver::read,
                                            nex::Receiver::take, nex::Receiver::edit,
                                            nex::Receiver::none};
    ASSERT_EQ(tree.items().size(), 2U);
    expect_struct_receivers(tree, tree.items()[0], kExpectedStruct);
    expect_interface_receivers(tree, tree.items()[1], kExpectedInterface);
}

// An item with attributes is wrapped, one without is not, and the wrapper is never nested: the
// wrapper begins at the first attribute and the declaration under it at its own first token.
TEST(DeclarationTree, AnAttributedItemIsWrappedAndAPlainOneIsNot) {
    const nex_test::Parsed parsed =
        nex_test::parse_checked("@a @b\npub struct S { }\nstruct T { }\n");
    ASSERT_TRUE(parsed.result.diagnostics.empty());
    const nex::SyntaxTree& tree = parsed.result.tree;
    ASSERT_EQ(tree.items().size(), 2U);
    const nex::DeclNode& wrapper = tree.decl(tree.items()[0]);
    const auto* attributed = std::get_if<nex::AttributedDecl>(&wrapper.data);
    ASSERT_NE(attributed, nullptr);
    EXPECT_EQ(tree.list(attributed->attributes).size(), 2U);
    EXPECT_EQ(wrapper.span.begin, 0U);
    EXPECT_EQ(tree.decl(attributed->inner).span.begin, 6U);
    EXPECT_EQ(wrapper.span.end, tree.decl(attributed->inner).span.end);
    EXPECT_TRUE(std::holds_alternative<nex::StructId>(tree.decl(attributed->inner).data));
    EXPECT_TRUE(std::holds_alternative<nex::StructId>(tree.decl(tree.items()[1]).data));
}

// declaration_of and attributes_of hide the wrapper: an item with attributes gives its inner
// declaration and its list, and one without gives itself and an empty list.
TEST(DeclarationTree, DeclarationOfAndAttributesOfHideTheWrapper) {
    const nex_test::Parsed parsed = nex_test::parse_checked("@a(1) @b\nstruct S { }\nenum E { }\n");
    ASSERT_TRUE(parsed.result.diagnostics.empty());
    const nex::SyntaxTree& tree = parsed.result.tree;
    ASSERT_EQ(tree.items().size(), 2U);
    const nex::DeclId wrapped = tree.items()[0];
    const nex::DeclId plain = tree.items()[1];
    EXPECT_NE(tree.declaration_of(wrapped), wrapped);
    EXPECT_TRUE(
        std::holds_alternative<nex::StructId>(tree.decl(tree.declaration_of(wrapped)).data));
    EXPECT_EQ(tree.attributes_of(wrapped).size(), 2U);
    EXPECT_EQ(tree.declaration_of(plain), plain);
    EXPECT_TRUE(std::holds_alternative<nex::EnumId>(tree.decl(tree.declaration_of(plain)).data));
    EXPECT_TRUE(tree.attributes_of(plain).empty());
}

// ----- The malformed token gives the lexical diagnostic alone -----

// A malformed token where the parser expects something is the lexer's NX0101, and the parser makes
// no diagnostic of its own: it stands for a name or a type, or it ends the item silently. The trees
// are pinned in recovery_test.cpp.
void expect_alone(const std::array<std::string_view, 4>& programs) {
    for (const std::string_view program : programs) {
        SCOPED_TRACE(std::string{program});
        expect_malformed_token_alone(program);
    }
}

TEST(DeclarationMalformedToken, InAnAttributeGivesTheLexicalDiagnosticAlone) {
    expect_alone({
        "@$\nstruct S { }\n",
        "@a($)\nstruct S { }\n",
        "@a(1 $)\nstruct S { }\n",
        "@a $\nstruct S { }\n",
    });
}

TEST(DeclarationMalformedToken, InAStructGivesTheLexicalDiagnosticAlone) {
    expect_alone({
        "struct S { $ }\n",
        "struct S { a: u8 $ }\n",
        "struct $ { }\n",
        "struct S { a: $ }\n",
    });
    expect_alone({
        "struct S: $ { }\n",
        "struct S { a: u8 = $ }\n",
        "enum E { $ }\n",
        "enum E { a $ }\n",
    });
}

TEST(DeclarationMalformedToken, InAnEnumInterfaceOrImplGivesTheLexicalDiagnosticAlone) {
    expect_alone({
        "enum E { a($) }\n",
        "interface I { $ }\n",
        "interface I { fn f() $ }\n",
        "impl I for S { $ }\n",
    });
    expect_alone({
        "impl $ for S { }\n",
        "impl I for S { fn f() { } $ }\n",
        "impl I for $ { }\n",
        "interface $ { }\n",
    });
}

}  // namespace
