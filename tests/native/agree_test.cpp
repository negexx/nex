// Native code against the interpreter. NativeImage has the memory that a call is given and leaves,
// with no native code: the test stands in for the function. Every expected byte, offset and text is
// written by hand.
#include "analysis_fixture.hpp"
#include "ir/eval.hpp"
#include "ir/fakes.hpp"
#include "ir/ir.hpp"
#include "ir_fixture.hpp"
#include "llvm/native.hpp"
#include "lower/lower.hpp"
#include "lower_fixture.hpp"
#include "native/agree_cases.hpp"
#include "native/harness.hpp"
#include "native/image.hpp"
#include "repo_root.hpp"
#include "runtime/nex_rt.hpp"
#include "temp_directory.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <ios>
#include <iterator>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace nex::native {
namespace {

using ir::TypeId;
using ir::TypeKind;
using ir::eval::chosen;
using ir::eval::number;
using ir::eval::parts;
using ir::eval::reference_to;
using ir::eval::Storage;
using ir::eval::store;
using ir::eval::text;
using ir::eval::Value;
using ir::eval::view_of;
using ir::eval::Window;
using ir::fixture::Builder;
using Bytes = std::vector<std::byte>;

[[nodiscard]] Value boolean(bool value) { return {.data = value}; }

[[nodiscard]] std::string contents_of(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

// ----- NativeImage: a function that is only a signature -----

[[nodiscard]] ir::Function& signature(Builder& builder, const std::vector<TypeId>& parameters,
                                      TypeId result) {
    const ir::FunctionId id = builder.function("m.f", result);
    for (const TypeId parameter : parameters) {
        const ir::SlotId slot = builder.slot(id, parameter);
        builder.get(id).parameters.push_back(slot);
    }
    return builder.get(id);
}

[[nodiscard]] Bytes bytes_of(std::initializer_list<unsigned> values) {
    Bytes bytes;
    for (const unsigned value : values) {
        bytes.push_back(static_cast<std::byte>(value));
    }
    return bytes;
}

[[nodiscard]] Bytes slice(const Bytes& bytes, std::uint64_t begin, std::uint64_t size) {
    const auto part =
        std::span{bytes}.subspan(static_cast<std::size_t>(begin), static_cast<std::size_t>(size));
    return {part.begin(), part.end()};
}

void put_address(Bytes& bytes, std::uint64_t at, std::uint64_t address) {
    for (std::size_t byte = 0; byte < 8; ++byte) {
        bytes[static_cast<std::size_t>(at) + byte] =
            static_cast<std::byte>((address >> (8 * byte)) & 0xFFU);
    }
}

constexpr std::uint64_t kImageBase = 0x20'0000'0000;
constexpr std::uint64_t kProgramBase = 0x7FFA'0000'0000;

// The memory after a run that does what is given to the bytes of the placed image.
template <typename Work> [[nodiscard]] Dump dump_after(const Marshalled& call, const Work& work) {
    Image image = call.image;
    relocate(image, kImageBase);
    work(image.bytes);
    return {.image_base = kImageBase,
            .program_base = kProgramBase,
            .image = std::move(image.bytes),
            .program = bytes_of({'x', 'a', 0xC3, 0xA9, 7, 0, 8, 0})};
}

// A function of one parameter that returns it, and what is read of its run, which is the same from
// native memory and from the interpreter's values.
[[nodiscard]] Left passed_through(Builder& builder, TypeId type, const Value& value) {
    const ir::Function function = signature(builder, {type}, type);
    const auto call = marshal(builder.module(), function, std::span{&value, 1});
    if (!call) {
        ADD_FAILURE() << call.error();
        return {};
    }
    const std::uint64_t from = call->image.arguments.front();
    const std::uint64_t size = call->objects.front().size;
    const Dump dump = dump_after(*call, [&](Bytes& bytes) {
        std::ranges::copy(slice(bytes, from, size),
                          bytes.begin() + static_cast<std::ptrdiff_t>(call->image.result));
    });
    const auto native = read_back(builder.module(), *call, dump);
    if (!native) {
        ADD_FAILURE() << native.error();
        return {};
    }
    EXPECT_EQ(*native, describe(builder.module(), *call, value));
    return *native;
}

[[nodiscard]] std::string result_through(TypeKind kind, const Value& value) {
    Builder builder;
    return passed_through(builder, builder.type(kind), value).result;
}

TEST(NativeImage, PutsEachScalarInItsOwnWidth) {
    Builder b;
    const ir::Function function = signature(b,
                                            {b.type(TypeKind::i8), b.type(TypeKind::boolean),
                                             b.type(TypeKind::u16), b.type(TypeKind::i64)},
                                            b.type(TypeKind::i32));
    const std::array arguments{number(128, true), boolean(true), number(0x1234), number(2, true)};
    const auto call = marshal(b.module(), function, arguments);
    ASSERT_TRUE(call.has_value()) << call.error();
    const Image& image = call->image;
    ASSERT_EQ(image.arguments.size(), 4U);
    EXPECT_EQ(slice(image.bytes, image.arguments[0], 1), bytes_of({0x80}));
    EXPECT_EQ(slice(image.bytes, image.arguments[1], 1), bytes_of({0x01}));
    EXPECT_EQ(slice(image.bytes, image.arguments[2], 2), bytes_of({0x34, 0x12}));
    EXPECT_EQ(slice(image.bytes, image.arguments[3], 8),
              bytes_of({0xFE, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}));
    EXPECT_EQ(image.arguments[2] % 2, 0U);
    EXPECT_EQ(image.arguments[3] % 8, 0U);
    EXPECT_EQ(image.result % 4, 0U);
    EXPECT_EQ(image.relocations, std::vector<Relocation>{});
}

TEST(NativeImage, ScalarsComeBackAsTheyWere) {
    EXPECT_EQ(result_through(TypeKind::i8, number(128, true)), "-128");
    EXPECT_EQ(result_through(TypeKind::u8, number(255)), "255");
    EXPECT_EQ(result_through(TypeKind::i16, number(1, true)), "-1");
    EXPECT_EQ(result_through(TypeKind::u16, number(65535)), "65535");
    EXPECT_EQ(result_through(TypeKind::i32, number(2147483648, true)), "-2147483648");
    EXPECT_EQ(result_through(TypeKind::u32, number(4294967295)), "4294967295");
    EXPECT_EQ(result_through(TypeKind::i64, number(9223372036854775808U, true)),
              "-9223372036854775808");
    EXPECT_EQ(result_through(TypeKind::isize, number(9223372036854775807)), "9223372036854775807");
    EXPECT_EQ(result_through(TypeKind::usize, number(18446744073709551615U)),
              "18446744073709551615");
    EXPECT_EQ(result_through(TypeKind::boolean, boolean(false)), "false");
    EXPECT_EQ(result_through(TypeKind::boolean, boolean(true)), "true");
    EXPECT_EQ(result_through(TypeKind::void_type, {}), "nothing");
}

// A u8, a gap of three bytes and a u32; then an enum of a u8 case and a u64 case, whose payload is
// at 8; and an array of the enum.
TEST(NativeImage, StructsEnumsAndArraysHaveTheLayoutOfTheirType) {
    Builder b;
    const TypeId u8 = b.type(TypeKind::u8);
    const TypeId pair = b.structure(
        "m.Pair", {{.name = "a", .type = u8}, {.name = "b", .type = b.type(TypeKind::u32)}});
    const TypeId either =
        b.enumeration("m.Either", {{.name = "none", .payloads = {}},
                                   {.name = "wide", .payloads = {b.type(TypeKind::u64), pair}}});
    EXPECT_EQ(passed_through(b, pair, parts({number(1), number(2)})).result, "[1, 2]");
    EXPECT_EQ(
        passed_through(b, b.array(either, 2),
                       parts({chosen(1, {number(5), parts({number(6), number(7)})}), chosen(0)}))
            .result,
        "[case 1(5, [6, 7]), case 0]");

    const ir::Function function = signature(b, {pair}, b.type(TypeKind::void_type));
    const std::array arguments{parts({number(1), number(0x01020304)})};
    const auto call = marshal(b.module(), function, arguments);
    ASSERT_TRUE(call.has_value()) << call.error();
    const std::uint64_t at = call->image.arguments.front();
    EXPECT_EQ(slice(call->image.bytes, at, 1), bytes_of({1}));
    EXPECT_EQ(slice(call->image.bytes, at + 4, 4), bytes_of({4, 3, 2, 1}));
}

// A view keeps which storage it is of, from which byte on, and the storage is there once.
TEST(NativeImage, ViewsReferencesAndTextsKeepWhatTheyAreOf) {
    Builder b;
    const TypeId u16 = b.type(TypeKind::u16);
    const std::shared_ptr<Storage> shared = store(parts({number(10), number(11), number(12)}));
    Value tail = view_of(shared);
    std::get<Window>(tail.data).offset = 1;
    std::get<Window>(tail.data).length = 2;
    const TypeId both =
        b.structure("m.Both", {{.name = "view", .type = b.view(u16)},
                               {.name = "all", .type = b.reference(b.array(u16, 3))}});
    EXPECT_EQ(passed_through(b, both, parts({tail, reference_to(shared)})),
              (Left{.result = "[view 2 in storage 0 at 2, ref storage 0 at 0]",
                    .storage = {"[10, 11, 12]"}}));

    Value end = text("abc");
    std::get<ir::eval::Text>(end.data).offset = 3;
    std::get<ir::eval::Text>(end.data).length = 0;
    EXPECT_EQ(passed_through(b, b.type(TypeKind::str), end).result, "\"\" in text 0 at 3");
    EXPECT_EQ(passed_through(b, b.type(TypeKind::str), text("a\xC3\xA9")).result,
              "\"a\xC3\xA9\" in text 0 at 0");
    EXPECT_EQ(passed_through(b, b.type(TypeKind::file), ir::eval::file(3, "a.bin")).result,
              "file 3 a.bin");
}

// What a run writes through a reference is read from the storage, in both.
TEST(NativeImage, ReadsWhatIsLeftInTheStorages) {
    Builder b;
    const TypeId u16 = b.type(TypeKind::u16);
    const ir::Function function =
        signature(b, {b.reference(u16), b.view_mut(u16)}, b.type(TypeKind::void_type));
    const std::shared_ptr<Storage> one = store(number(1));
    const std::shared_ptr<Storage> two = store(parts({number(2), number(3)}));
    const std::array arguments{reference_to(one), view_of(two)};
    const auto call = marshal(b.module(), function, arguments);
    ASSERT_TRUE(call.has_value()) << call.error();
    ASSERT_EQ(call->image.relocations.size(), 2U);
    const Dump dump = dump_after(*call, [&](Bytes& bytes) {
        bytes[static_cast<std::size_t>(call->image.relocations[0].target)] = std::byte{9};
        bytes[static_cast<std::size_t>(call->image.relocations[1].target) + 2] = std::byte{8};
    });
    const Left expected{.result = "nothing", .storage = {"9", "[2, 8]"}};
    const auto native = read_back(b.module(), *call, dump);
    ASSERT_TRUE(native.has_value()) << native.error();
    EXPECT_EQ(*native, expected);
    one->value = number(9);
    two->value = parts({number(2), number(8)});
    EXPECT_EQ(describe(b.module(), *call, {}), expected);
}

// A constant of the program is known by what it holds.
TEST(NativeImage, ReadsAResultInTheMemoryOfTheProgram) {
    Builder b;
    const TypeId u16 = b.type(TypeKind::u16);
    const TypeId both = b.structure("m.Both", {{.name = "text", .type = b.type(TypeKind::str)},
                                               {.name = "view", .type = b.view(u16)}});
    const ir::Function function = signature(b, {}, both);
    const auto call = marshal(b.module(), function, {});
    ASSERT_TRUE(call.has_value()) << call.error();
    const std::uint64_t at = call->image.result;
    const Dump dump = dump_after(*call, [at](Bytes& bytes) {
        put_address(bytes, at, kProgramBase + 1);
        put_address(bytes, at + 8, 3);
        put_address(bytes, at + 16, kProgramBase + 4);
        put_address(bytes, at + 24, 2);
    });
    const std::string expected = "[\"a\xC3\xA9\", view [7, 8]]";
    const auto native = read_back(b.module(), *call, dump);
    ASSERT_TRUE(native.has_value()) << native.error();
    EXPECT_EQ(native->result, expected);
    const Value interpreted =
        parts({text("a\xC3\xA9"), view_of(store(parts({number(7), number(8)})))});
    EXPECT_EQ(describe(b.module(), *call, interpreted).result, expected);
}

// ----- NativeImage: what no correct run leaves -----

using Damage = std::function<void(Bytes& bytes, const Image& image)>;

// The error of a run of fn(type) -> type on the value, that does this.
[[nodiscard]] std::string error_after(TypeKind kind, const Value& value, const Damage& damage) {
    Builder b;
    const TypeId type = b.type(kind);
    const ir::Function function = signature(b, {type}, type);
    const auto call = marshal(b.module(), function, std::span{&value, 1});
    if (!call) {
        return call.error();
    }
    const Dump dump = dump_after(*call, [&](Bytes& bytes) { damage(bytes, call->image); });
    return read_back(b.module(), *call, dump).error_or("no error");
}

TEST(NativeImage, FindsValuesThatTheTypeDoesNotHave) {
    EXPECT_EQ(error_after(TypeKind::boolean, boolean(true),
                          [](Bytes& bytes, const Image& image) {
                              bytes[static_cast<std::size_t>(image.result)] = std::byte{2};
                          }),
              "a bool is 2");
    EXPECT_EQ(error_after(TypeKind::str, text("a"),
                          [](Bytes& bytes, const Image& image) {
                              put_address(bytes, image.result, 16);
                              put_address(bytes, image.result + 8, 1);
                          }),
              "0x10 leads to nothing");
    Builder b;
    const TypeId either = b.enumeration("m.Only", {{.name = "one", .payloads = {}}});
    const ir::Function function = signature(b, {}, either);
    const auto call = marshal(b.module(), function, {});
    ASSERT_TRUE(call.has_value()) << call.error();
    const Dump dump = dump_after(*call, [&](Bytes& bytes) {
        bytes[static_cast<std::size_t>(call->image.result)] = std::byte{1};
    });
    EXPECT_EQ(read_back(b.module(), *call, dump).error_or("no error"), "m.Only has no case 1");
}

TEST(NativeImage, FindsAWriteOutsideTheResultAndTheStorages) {
    const Damage past_the_result = [](Bytes& bytes, const Image& image) {
        bytes[static_cast<std::size_t>(image.result)] = std::byte{1};
        bytes[static_cast<std::size_t>(image.result) + 1] = std::byte{0};
    };
    EXPECT_TRUE(error_after(TypeKind::u8, number(1), past_the_result)
                    .starts_with("the run wrote outside the result and the storages"));
    const Damage to_the_argument = [](Bytes& bytes, const Image& image) {
        bytes[static_cast<std::size_t>(image.arguments.front())] = std::byte{5};
    };
    EXPECT_TRUE(error_after(TypeKind::u8, number(1), to_the_argument)
                    .starts_with("the run wrote outside the result and the storages"));
}

TEST(NativeImage, RefusesAnArgumentThatDoesNotSuitItsType) {
    const Damage nothing = [](Bytes& /*bytes*/, const Image& /*image*/) {};
    EXPECT_EQ(error_after(TypeKind::u8, boolean(true), nothing),
              "an argument does not suit the type of its parameter");
    EXPECT_EQ(error_after(TypeKind::string, ir::eval::string(0, "a"), nothing),
              "native code has no Buffer or String yet");
    Builder b;
    const ir::Function function = signature(b, {b.type(TypeKind::u8)}, b.type(TypeKind::u8));
    const auto call = marshal(b.module(), function, {});
    ASSERT_FALSE(call.has_value());
    EXPECT_EQ(call.error(), "the call has 0 arguments for 1 parameters");
}

// ----- NativeImage: between the processes -----

TEST(NativeImage, ImagesAndDumpsSurviveAFile) {
    const Image image{.bytes = bytes_of({1, 2, 3, 4, 5, 6, 7, 8, 9}),
                      .relocations = {{.at = 1, .target = 9}},
                      .arguments = {0, 1},
                      .result = 9};
    EXPECT_EQ(decode_image(encode(image)), image);
    const Dump dump{.image_base = kImageBase,
                    .program_base = kProgramBase,
                    .image = bytes_of({1, 2}),
                    .program = bytes_of({3})};
    EXPECT_EQ(decode_dump(encode(dump)), dump);

    const Bytes whole = encode(image);
    for (std::size_t size = 0; size < whole.size(); ++size) {
        EXPECT_FALSE(decode_image(std::span{whole}.first(size)).has_value()) << size;
    }
    EXPECT_FALSE(decode_dump(std::span{whole}.first(3)).has_value());
    EXPECT_FALSE(decode_image(encode(Image{.bytes = bytes_of({1}),
                                           .relocations = {{.at = 0, .target = 0}},
                                           .arguments = {},
                                           .result = 0}))
                     .has_value());
}

TEST(NativeImage, RelocationWritesTheAddress) {
    Image image{
        .bytes = Bytes(10), .relocations = {{.at = 1, .target = 9}}, .arguments = {}, .result = 0};
    relocate(image, 0x0102030405060700);
    EXPECT_EQ(image.bytes, bytes_of({0, 0x09, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0}));
}

// ----- NativeAgree: cases that must agree -----

TEST(NativeAgree, SignedArithmeticAtTheEdgesOfEachWidth) {
    for (const cases::Signed& of : cases::kSigned) {
        SCOPED_TRACE(of.type);
        expect_agreement(cases::signed_cases(of, cases::arithmetic_source(of.type, true)));
    }
}

TEST(NativeAgree, UnsignedArithmeticAtTheEdgesOfEachWidth) {
    for (const cases::Unsigned& of : cases::kUnsigned) {
        SCOPED_TRACE(of.type);
        expect_agreement(cases::unsigned_cases(of, cases::arithmetic_source(of.type, false)));
    }
}

TEST(NativeAgree, ValuesConversionsAndArguments) { expect_agreement(cases::value_cases()); }

TEST(NativeAgree, CallsControlFlowAndTheirEvents) { expect_agreement(cases::call_cases()); }

// Without its tests, which use expect.
[[nodiscard]] std::string decoder() {
    const std::string source = contents_of(
        (nex_test::repo_root() / "tests" / "conformance" / "pass" / "payload_decoder.nex")
            .string());
    EXPECT_TRUE(source.contains("pub fn payload("));
    return source.substr(0, source.find("\ntest "));
}

TEST(NativeAgree, TheFourRowsOfTheDecoder) { expect_agreement(cases::decoder_cases(decoder())); }

TEST(NativeAgree, TheDecoderOnEveryFirstByte) {
    const std::string source = decoder();
    const std::vector<cases::FirstByte> rows = cases::first_bytes();
    ASSERT_EQ(rows.size(), 256U);
    expect_agreement(cases::first_byte_cases(source, rows));
}

TEST(NativeAgree, StructsAndResultsThatAliasTheirArguments) {
    expect_agreement(cases::struct_cases());
}

TEST(NativeAgree, ArraysSpreadsAndElements) { expect_agreement(cases::array_cases()); }

TEST(NativeAgree, BoundsOfViews) { expect_agreement(cases::view_cases()); }

TEST(NativeAgree, ViewsOfArraysAndWritesThroughThem) { expect_agreement(cases::more_view_cases()); }

TEST(NativeAgree, EnumsAndTheirPayloads) { expect_agreement(cases::enum_cases()); }

TEST(NativeAgree, ResultsAndOptionsInEachOther) { expect_agreement(cases::result_cases()); }

TEST(NativeAgree, AGetGivesAnElementOrNone) { expect_agreement(cases::get_cases()); }

TEST(NativeAgree, EveryCutOfAStr) {
    const std::vector<cases::CutEnd> rows = cases::cut_ends();
    ASSERT_EQ(rows.size(), 169U);
    expect_agreement(cases::cut_cases(rows));
}

TEST(NativeAgree, PartsOfTexts) { expect_agreement(cases::text_cases()); }

TEST(NativeAgree, ConstantsAndViewsOfThem) { expect_agreement(cases::constant_cases()); }

TEST(NativeAgree, WhatTakesNoSpace) { expect_agreement(cases::nothing_cases()); }

TEST(NativeAgree, ATagOfTwoBytes) {
    const std::string source = cases::many_source();
    expect_agreement(cases::many_cases(source));
}

// ----- NativeAgree: File -----

void expect_file_agreement(std::span<const cases::FileProgram> programs) {
    for (const cases::FileProgram& of : programs) {
        SCOPED_TRACE(of.program);
        const std::string source = cases::source_of(of);
        expect_agreement(cases::file_cases(source, of.runs));
    }
}

TEST(NativeAgree, CleanupOfBindingsAndParameters) {
    expect_file_agreement(cases::binding_programs());
}

TEST(NativeAgree, CleanupOfWhatIsMovedOnSomePaths) {
    expect_file_agreement(cases::move_programs());
}

TEST(NativeAgree, CleanupOfTemporaries) { expect_file_agreement(cases::temporary_programs()); }

TEST(NativeAgree, CleanupOfTheErrorOfAHandler) { expect_file_agreement(cases::handler_programs()); }

TEST(NativeAgree, CleanupAtAStore) { expect_file_agreement(cases::store_programs()); }

TEST(NativeAgree, CleanupAtAStoreToAPart) { expect_file_agreement(cases::part_store_programs()); }

TEST(NativeAgree, CleanupAtAStoreToATemporary) {
    const cases::FileProgram of = cases::temporary_store_program();
    const std::string source = cases::source_of(of);
    Made made{.typed = analysis_fixture::type_check({{.path = "main", .text = source}},
                                                    {.keep_constants = true}),
              .lowered = {}};
    const auto& [checked, analysis] = made.typed;
    auto lowering = lower::lower(checked.map, checked.package, checked.resolution, analysis);
    ASSERT_TRUE(lowering.has_value()) << lowering.error();
    made.lowered = *std::move(lowering);
    expect_agreement(made, cases::file_cases(source, of.runs));
}

TEST(NativeAgree, CleanupOfErrorsAndResults) { expect_file_agreement(cases::error_programs()); }

TEST(NativeAgree, CleanupOfThePartsOfAValue) { expect_file_agreement(cases::part_programs()); }

TEST(NativeAgree, CleanupByATagOfTwoBytes) {
    const cases::FileProgram of = cases::wide_tag_program();
    expect_file_agreement({&of, 1});
}

TEST(NativeAgree, ATrapCleansNothing) { expect_file_agreement(cases::held_programs()); }

// ----- NativeAgree: the comparison finds what is wrong -----

constexpr std::array kProfiles{Profile::debug, Profile::release};

// main.f(9) as native code of one source and in the interpreter from another, against what the
// second one does: the result 3, after the calls of a and b. Both profiles find the same.
[[nodiscard]] Strings found_between(std::string_view native, std::string_view interpreted) {
    const Case of = cases::scalar_case("control", interpreted, "main.f", {number(9)}, "3",
                                       {"called main.f", "called main.a", "called main.b"});
    const Made one = lower_fixture::made_one(std::string{native});
    const Made other = lower_fixture::made_one(std::string{interpreted});
    const NativeOutcome expected = run_interpreted(other, of);
    Strings found = disagreements(of, run_native(one, of, Profile::debug), expected);
    EXPECT_EQ(disagreements(of, run_native(one, of, Profile::release), expected), found);
    return found;
}

constexpr std::string_view kControl{"fn a(n: u8) -> u8 { return n }\n"
                                    "fn b(n: u8) -> u8 { return n / 3 }\n"
                                    "fn f(n: u8) -> u8 { return a(n) / b(n) }\n"};

TEST(NativeAgree, FindsNothingBetweenOneSourceAndItself) {
    EXPECT_EQ(found_between(kControl, kControl), Strings{});
}

TEST(NativeAgree, FindsAWrongResult) {
    EXPECT_EQ(found_between("fn a(n: u8) -> u8 { return n }\n"
                            "fn b(n: u8) -> u8 { return n / 3 }\n"
                            "fn f(n: u8) -> u8 { return a(n) - b(n) }\n",
                            kControl),
              (Strings{"end: native code gives 6, the interpreter 3",
                       "end: native code gives 6, expected 3"}));
}

TEST(NativeAgree, FindsAWrongOrderOfEvents) {
    EXPECT_EQ(found_between("fn a(n: u8) -> u8 { return n }\n"
                            "fn b(n: u8) -> u8 { return n / 3 }\n"
                            "fn f(n: u8) -> u8 { return 9 / (b(n) * a(n) / 9) }\n",
                            kControl),
              (Strings{"events: native code gives (called main.f; called main.b; called main.a), "
                       "the interpreter (called main.f; called main.a; called main.b)",
                       "events: native code gives (called main.f; called main.b; called main.a), "
                       "expected (called main.f; called main.a; called main.b)"}));
}

// The kind of a trap and each end of its range count.
TEST(NativeAgree, FindsAWrongTrap) {
    const std::string_view source{"fn f(n: u8) -> u8 { return n / 3 }\n"
                                  "fn g(n: u8) -> u8 { return n + 255 }\n"};
    const auto expecting = [source](std::string_view end) {
        return cases::leaf_case("control", source, "main.g", {number(9)}, end);
    };
    const Made made = lower_fixture::made_one(std::string{source});
    const std::string_view right{"trap overflow at main.nex:2:28-2:35"};
    const NativeOutcome native = run_native(made, expecting(right), Profile::debug);
    EXPECT_EQ(run_native(made, expecting(right), Profile::release).end, right);
    const NativeOutcome interpreted = run_interpreted(made, expecting(right));
    EXPECT_EQ(disagreements(expecting(right), native, interpreted), Strings{});
    for (const std::string_view wrong :
         {"trap zero divisor at main.nex:2:28-2:35", "trap overflow at main.nex:1:28-2:35",
          "trap overflow at main.nex:2:27-2:35", "trap overflow at main.nex:2:28-3:35",
          "trap overflow at main.nex:2:28-2:36", "trap overflow at other.nex:2:28-2:35"}) {
        EXPECT_EQ(disagreements(expecting(wrong), native, interpreted).size(), 2U) << wrong;
    }
    NativeOutcome other = native;
    other.end = "trap zero divisor at main.nex:2:28-2:35";
    EXPECT_EQ(disagreements(expecting(right), other, interpreted).size(), 2U);
}

TEST(NativeAgree, FindsAWrongStorage) {
    const Case of = cases::leaf_case("control", kControl, "main.a", {number(9)}, "9");
    const NativeOutcome right{.end = "9", .events = {"called main.a"}, .storage = {}};
    NativeOutcome wrong = right;
    wrong.storage = {"[1, 2]"};
    EXPECT_EQ(disagreements(of, wrong, right),
              (Strings{"storage: native code gives ([1, 2]), the interpreter ()",
                       "storage: native code gives ([1, 2]), expected ()"}));
}

// ----- NativeAgree: runs that do not end well -----

// The files of a program that still runs cannot be removed. Release code finds the result without
// the loop, so only debug code runs on.
TEST(NativeAgree, ARunPastItsLimitLeavesNoProcess) {
    const std::string_view source{"fn f(n: u64) -> u64 {\n"
                                  "    var all: u64 = 0\n"
                                  "    for i in 0..n { all = i }\n"
                                  "    return all\n"
                                  "}\n"};
    const Case of =
        cases::leaf_case("endless", source, "main.f", {number(18446744073709551615U)}, "timeout");
    const Made made = lower_fixture::made_one(std::string{source});
    const auto program = NativeProgram::build(made, Profile::debug);
    ASSERT_TRUE(program.has_value()) << program.error();
    const NativeOutcome outcome = program->run(of, std::chrono::seconds{1});
    EXPECT_EQ(outcome.end, "timeout");
    EXPECT_EQ(outcome.events, Events{"called main.f"});
    std::error_code error;
    EXPECT_TRUE(std::filesystem::remove(program->directory() / kProgramFile, error))
        << error.message();
}

// Endless recursion ends in the system's stack overflow, which is no trap of Nex.
TEST(NativeAgree, ACrashIsNotATrap) {
    const std::string_view source{"fn f(n: u64) -> u64 { return f(n) + 1 }\n"};
    const Case of = cases::leaf_case("deep", source, "main.f", {number(1)}, "");
    const Made made = lower_fixture::made_one(std::string{source});
    for (const Profile profile : kProfiles) {
        EXPECT_EQ(run_native(made, of, profile).end, "crashed with 0xC00000FD");
    }
}

// A probe that is wrong is a fault that emit names, not a symbol that is quietly renamed.
TEST(NativeAgree, AProbeNeedsAFunctionAndASymbolOfItsOwn) {
    const Made made = lower_fixture::made_one("fn f() -> u8 { return 1 }\n");
    const auto error_of = [&made](std::uint32_t function, std::string symbol) {
        return emit(made.lowered.module, made.typed.checked.map,
                    {.form = Form::object,
                     .path_prefix = {},
                     .probes = {{.function = {function}, .symbol = std::move(symbol)}}})
            .error_or("no error");
    };
    EXPECT_EQ(error_of(0, "probe"), "no error");
    EXPECT_EQ(error_of(1, "probe"), "the probe probe is of no function");
    EXPECT_EQ(error_of(0, "nex$main$f"), "the symbol nex$main$f of a probe is taken");
}

// ----- NativeAgree: the scripted runtime, called by the test itself -----

// Before the first call of the runtime, which reads its environment once.
void set_environment(const char* name, const std::string& value) {
    // NOLINTNEXTLINE(misc-include-cleaner): its only header, <stdlib.h>, is rejected as deprecated
    ASSERT_EQ(_putenv_s(name, value.c_str()), 0);
}

[[nodiscard]] void* opened(std::string_view path) {
    void* file = nullptr;
    const std::uint32_t is_open = nex_rt_file_open(path.data(), path.size(), &file);
    EXPECT_EQ(is_open == 1, file != nullptr);
    return file;
}

// Opens and closes are counted from 0, also those that fail. An open that fails is no event and
// takes no number, and a close that fails is one.
TEST(NativeAgree, TheScriptedRuntimeRecordsFilesAndFailsWhatTheScriptSays) {
    const nex_test::TempDirectory directory;
    const std::string events = directory.file("events.txt");
    set_environment(kEventsVariable, events);
    set_environment(kOpensVariable, "1,3");
    set_environment(kClosesVariable, "1");
    set_environment(kFirstFileVariable, "5");

    void* const a = opened("a.bin");
    EXPECT_EQ(opened("b.bin"), nullptr);
    void* const c = opened("c.bin");
    EXPECT_EQ(opened("d.bin"), nullptr);
    void* const e = opened("");
    ASSERT_TRUE(a != nullptr && c != nullptr && e != nullptr);
    EXPECT_EQ(static_cast<const FileRecord*>(c)->resource, 6U);
    EXPECT_EQ(nex_rt_file_close(c), 1U);
    EXPECT_EQ(nex_rt_file_close(a), 0U);
    nex_rt_file_drop(e);
    nex_rt_called("main.f", 6);
    nex_rt_report_error("E.bad", 5);
    EXPECT_EQ(contents_of(events), "opened 5 a.bin\n"
                                   "opened 6 c.bin\n"
                                   "opened 7 \n"
                                   "closed 6 c.bin\n"
                                   "closed 5 a.bin\n"
                                   "cleaned 7 \n"
                                   "called main.f\n"
                                   "error E.bad\n");
}

}  // namespace
}  // namespace nex::native
