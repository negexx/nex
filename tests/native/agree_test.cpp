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
#include "native/scripted_rt.hpp"
#include "native/slice9_list.hpp"
#include "repo_root.hpp"
#include "runtime/nex_rt.hpp"
#include "temp_directory.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <ios>
#include <iterator>
#include <memory>
#include <ostream>
#include <regex>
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

// ----- NativeImage: Vecs and Allocators -----

constexpr std::uint64_t kBlockBase = 0x30'0000'0000;
constexpr std::array<std::uint64_t, kProviders> kProviderAt{kProgramBase + 16, kProgramBase + 32,
                                                            kProgramBase + 48};

// A Vec that the run is given is a block of the runtime, in the order of the values: a Vec before
// its elements.
TEST(NativeImage, AVecHasABlockThatTheRuntimeMakes) {
    Builder b;
    const TypeId inner = b.vec(b.type(TypeKind::u16));
    const TypeId outer = b.vec(inner);
    const ir::Function function = signature(b, {outer}, b.type(TypeKind::void_type));
    Value second = ir::eval::vec(2, {number(2), number(3)});
    std::get<ir::eval::FakeVec>(second.data).provider = 2;
    const std::array arguments{ir::eval::vec(0, {ir::eval::vec(1, {number(1)}, 2), second})};
    const auto call = marshal(b.module(), function, arguments);
    ASSERT_TRUE(call.has_value()) << call.error();
    ASSERT_EQ(call->image.blocks.size(), 3U);
    const std::vector<std::uint64_t> sizes{call->image.blocks[0].size, call->image.blocks[1].size,
                                           call->image.blocks[2].size};
    EXPECT_EQ(sizes, (std::vector<std::uint64_t>{64, 6, 4}));
    EXPECT_EQ(call->image.blocks[1].number, 1U);
    EXPECT_EQ(call->image.blocks[2].number, 2U);
    EXPECT_EQ(call->image.blocks[2].provider, 2U);
    EXPECT_EQ(call->image.blocks[2].align, 2U);
    EXPECT_EQ(slice(call->image.bytes, call->image.blocks[2].begin, 4), bytes_of({2, 0, 3, 0}));
    // The length and the capacity of the argument.
    const std::uint64_t at = call->image.arguments.front();
    EXPECT_EQ(slice(call->image.bytes, at + 8, 1), bytes_of({2}));
    EXPECT_EQ(slice(call->image.bytes, at + 16, 1), bytes_of({2}));
}

// What a run left of a Vec of two u16 with room for one more, as the result.
[[nodiscard]] std::expected<Left, std::string>
read_vec(const std::function<void(Dump& dump)>& damage) {
    Builder b;
    const TypeId type = b.vec(b.type(TypeKind::u16));
    const ir::Function function = signature(b, {type}, type);
    const std::array arguments{ir::eval::vec(0, {number(1), number(2)}, 1)};
    const auto call = marshal(b.module(), function, arguments);
    if (!call) {
        return std::unexpected(call.error());
    }
    const std::uint64_t from = call->image.arguments.front();
    Dump dump = dump_after(*call, [&](Bytes& bytes) {
        put_address(bytes, from, kBlockBase);
        put_address(bytes, from + 24, kProviderAt[0]);
        std::ranges::copy(slice(bytes, from, 32),
                          bytes.begin() + static_cast<std::ptrdiff_t>(call->image.result));
    });
    dump.providers = kProviderAt;
    dump.adopted = {kBlockBase};
    dump.blocks = {{.address = kBlockBase, .bytes = bytes_of({1, 0, 2, 0, 0, 0})}};
    damage(dump);
    const Left interpreted = describe(b.module(), *call, arguments.front());
    EXPECT_EQ(interpreted.result, "vec [1, 2] capacity 3 provider 0");
    return read_back(b.module(), *call, dump);
}

TEST(NativeImage, ReadsAVecFromItsBlock) {
    const auto native = read_vec([](Dump& /*dump*/) {});
    ASSERT_TRUE(native.has_value()) << native.error();
    EXPECT_EQ(native->result, "vec [1, 2] capacity 3 provider 0");
    EXPECT_EQ(read_vec([](Dump& dump) { dump.blocks.clear(); }).error_or("no error"),
              "a Vec leads to no block of its size");
}

// The image names each provider where its address is to be written.
void expect_provider(const Marshalled& call, std::uint32_t number) {
    ASSERT_EQ(call.image.providers.size(), 1U);
    EXPECT_EQ(call.image.providers[0].at, call.image.arguments.front());
    EXPECT_EQ(call.image.providers[0].number, number);
}

TEST(NativeImage, AnAllocatorIsAProvider) {
    Builder b;
    const TypeId allocator = b.type(TypeKind::allocator);
    const ir::Function function = signature(b, {allocator}, allocator);
    const std::array arguments{ir::eval::allocator(2)};
    const auto call = marshal(b.module(), function, arguments);
    ASSERT_TRUE(call.has_value()) << call.error();
    ASSERT_NO_FATAL_FAILURE(expect_provider(*call, 2U));
    Dump dump = dump_after(*call, [&](Bytes& bytes) {
        put_address(bytes, call->image.arguments.front(), kProviderAt[2]);
        put_address(bytes, call->image.result, kProviderAt[1]);
    });
    dump.providers = kProviderAt;
    const auto native = read_back(b.module(), *call, dump);
    ASSERT_TRUE(native.has_value()) << native.error();
    EXPECT_EQ(native->result, "allocator 1");
    EXPECT_EQ(describe(b.module(), *call, ir::eval::allocator(1)).result, "allocator 1");
}

TEST(NativeImage, RefusesAnArgumentThatDoesNotSuitItsType) {
    const Damage nothing = [](Bytes& /*bytes*/, const Image& /*image*/) {};
    EXPECT_EQ(error_after(TypeKind::u8, boolean(true), nothing),
              "an argument does not suit the type of its parameter");
    EXPECT_EQ(error_after(TypeKind::string, ir::eval::string(0, "a"), nothing),
              "native code has no String yet");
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

// Without its tests, which use expect.
[[nodiscard]] std::string decoder() {
    const std::string source = contents_of(
        (nex_test::repo_root() / "tests" / "conformance" / "pass" / "payload_decoder.nex")
            .string());
    EXPECT_TRUE(source.contains("pub fn payload("));
    return source.substr(0, source.find("\ntest "));
}

[[nodiscard]] std::vector<Case> all_signed_cases() {
    std::vector<Case> all;
    for (const cases::Signed& of : cases::kSigned) {
        all.append_range(cases::signed_cases(of, cases::arithmetic_source(of.type, true)));
    }
    return all;
}

[[nodiscard]] std::vector<Case> all_unsigned_cases() {
    std::vector<Case> all;
    for (const cases::Unsigned& of : cases::kUnsigned) {
        all.append_range(cases::unsigned_cases(of, cases::arithmetic_source(of.type, false)));
    }
    return all;
}

[[nodiscard]] Made checked(const std::string& source) { return lower_fixture::made_one(source); }

// The ownership check rejects a write to a temporary, so this is without it.
[[nodiscard]] Made unchecked(const std::string& source) {
    Made made{.typed = analysis_fixture::type_check({{.path = "main", .text = source}},
                                                    {.keep_constants = true}),
              .lowered = {}};
    const auto& [checked, analysis] = made.typed;
    auto lowering = lower::lower(checked.map, checked.package, checked.resolution, analysis);
    if (!lowering) {
        ADD_FAILURE() << lowering.error();
        return made;
    }
    made.lowered = *std::move(lowering);
    return made;
}

[[nodiscard]] Made with_math(const std::string& source) {
    return lower_fixture::made(
        {{.path = "main", .text = source}, {.path = "math", .text = std::string{slice9::kMath}}});
}

struct Group {
    std::string_view name;
    // How many there are. Another number says that cases were added or taken out on purpose.
    std::size_t count{};
    std::vector<Case> (*cases)() = nullptr;
    Made (*lowering)(const std::string&) = checked;

    friend std::ostream& operator<<(std::ostream& out, const Group& of) { return out << of.name; }
};

// Every case that must agree, besides those of the corpus: a test for each group runs it and
// compares the number that ran.
constexpr std::array kGroups{
    Group{.name = "signed_cases", .count = 160, .cases = all_signed_cases},
    Group{.name = "unsigned_cases", .count = 90, .cases = all_unsigned_cases},
    Group{.name = "value_cases", .count = 12, .cases = cases::value_cases},
    Group{.name = "call_cases", .count = 10, .cases = cases::call_cases},
    Group{.name = "decoder_cases",
          .count = 4,
          .cases = [] { return cases::decoder_cases(decoder()); }},
    Group{.name = "first_byte_cases",
          .count = 256,
          .cases = [] { return cases::first_byte_cases(decoder(), cases::first_bytes()); }},
    Group{.name = "lone_byte_cases",
          .count = 256,
          .cases = [] { return cases::lone_byte_cases(decoder()); }},
    Group{.name = "struct_cases", .count = 7, .cases = cases::struct_cases},
    Group{.name = "array_cases", .count = 7, .cases = cases::array_cases},
    Group{.name = "view_cases", .count = 15, .cases = cases::view_cases},
    Group{.name = "more_view_cases", .count = 5, .cases = cases::more_view_cases},
    Group{.name = "enum_cases", .count = 14, .cases = cases::enum_cases},
    Group{.name = "result_cases", .count = 11, .cases = cases::result_cases},
    Group{.name = "vec_access_cases", .count = 16, .cases = cases::vec_access_cases},
    Group{.name = "vec_change_cases", .count = 33, .cases = cases::vec_change_cases},
    Group{.name = "change_programs",
          .count = 8,
          .cases = [] { return slice9::cases_of(slice9::change_programs()); }},
    Group{.name = "vec_failure_cases", .count = 17, .cases = cases::vec_failure_cases},
    Group{.name = "push_programs",
          .count = 21,
          .cases = [] { return slice9::cases_of(slice9::push_programs()); }},
    Group{.name = "reserve_programs",
          .count = 6,
          .cases = [] { return slice9::cases_of(slice9::reserve_programs()); }},
    Group{.name = "push_corpus_programs",
          .count = 9,
          .cases = [] { return slice9::cases_of(slice9::push_corpus_programs()); }},
    Group{.name = "vec_programs",
          .count = 2,
          .cases = [] { return slice9::cases_of(slice9::vec_programs()); }},
    Group{.name = "get_cases", .count = 7, .cases = cases::get_cases},
    Group{.name = "cut_cases",
          .count = 169,
          .cases = [] { return cases::cut_cases(cases::cut_ends()); }},
    Group{.name = "text_cases", .count = 12, .cases = cases::text_cases},
    Group{.name = "constant_cases", .count = 15, .cases = cases::constant_cases},
    Group{.name = "nothing_cases", .count = 3, .cases = cases::nothing_cases},
    Group{.name = "many_cases",
          .count = 4,
          .cases = [] { return cases::many_cases(cases::many_source()); }},
    Group{.name = "binding_programs",
          .count = 12,
          .cases = [] { return cases::file_cases(cases::binding_programs()); }},
    Group{.name = "move_programs",
          .count = 18,
          .cases = [] { return cases::file_cases(cases::move_programs()); }},
    Group{.name = "temporary_programs",
          .count = 20,
          .cases = [] { return cases::file_cases(cases::temporary_programs()); }},
    Group{.name = "handler_programs",
          .count = 8,
          .cases = [] { return cases::file_cases(cases::handler_programs()); }},
    Group{.name = "store_programs",
          .count = 8,
          .cases = [] { return cases::file_cases(cases::store_programs()); }},
    Group{.name = "part_store_programs",
          .count = 12,
          .cases = [] { return cases::file_cases(cases::part_store_programs()); }},
    Group{.name = "temporary_store_program",
          .count = 4,
          .cases = [] { return cases::file_cases(cases::temporary_store_program()); },
          .lowering = unchecked},
    Group{.name = "error_programs",
          .count = 11,
          .cases = [] { return cases::file_cases(cases::error_programs()); }},
    Group{.name = "part_programs",
          .count = 15,
          .cases = [] { return cases::file_cases(cases::part_programs()); }},
    Group{.name = "wide_tag_program",
          .count = 2,
          .cases = [] { return cases::file_cases(cases::wide_tag_program()); }},
    Group{.name = "held_programs",
          .count = 4,
          .cases = [] { return cases::file_cases(cases::held_programs()); }},
    Group{.name = "field_programs",
          .count = 25,
          .cases = [] { return cases::file_cases(cases::field_programs()); }},
    Group{.name = "field_exit_programs",
          .count = 7,
          .cases = [] { return cases::file_cases(cases::field_exit_programs()); }},
    Group{.name = "match_lend_programs",
          .count = 7,
          .cases = [] { return cases::file_cases(cases::match_lend_programs()); }},
    Group{.name = "match_edit_programs",
          .count = 10,
          .cases = [] { return cases::file_cases(cases::match_edit_programs()); }},
    Group{.name = "match_take_programs",
          .count = 36,
          .cases = [] { return cases::file_cases(cases::match_take_programs()); }},
    Group{.name = "replace_programs",
          .count = 22,
          .cases = [] { return cases::file_cases(cases::replace_programs()); }},
    Group{.name = "drop_block_programs",
          .count = 12,
          .cases = [] { return cases::file_cases(cases::drop_block_programs()); }},
    Group{.name = "drop_block_error_programs",
          .count = 4,
          .cases = [] { return cases::file_cases(cases::drop_block_error_programs()); }},
    Group{.name = "drop_block_mixed_programs",
          .count = 6,
          .cases = [] { return cases::file_cases(cases::drop_block_mixed_programs()); }},
    Group{.name = "drop_block_matrix_cases", .count = 303, .cases = cases::drop_block_matrix_cases},
    Group{.name = "replace_cases", .count = 4, .cases = cases::replace_cases},
    Group{.name = "control_cases", .count = 2, .cases = cases::control_cases},
    Group{.name = "main_trap_cases", .count = 5, .cases = cases::main_trap_cases},
    Group{.name = "scalar_programs",
          .count = 21,
          .cases = [] { return slice9::cases_of(slice9::scalar_programs()); }},
    Group{.name = "control_programs",
          .count = 27,
          .cases = [] { return slice9::cases_of(slice9::control_programs()); }},
    Group{.name = "index_programs",
          .count = 25,
          .cases = [] { return slice9::cases_of(slice9::index_programs()); }},
    Group{.name = "str_programs",
          .count = 69,
          .cases = [] { return slice9::cases_of(slice9::str_programs()); }},
    Group{.name = "constant_programs",
          .count = 17,
          .cases = [] { return slice9::cases_of(slice9::constant_programs()); }},
    Group{.name = "deep_programs",
          .count = 1,
          .cases = [] { return slice9::cases_of(slice9::deep_programs()); }},
    Group{.name = "aggregate_programs",
          .count = 26,
          .cases = [] { return slice9::cases_of(slice9::aggregate_programs()); }},
    Group{.name = "temporary_write_program",
          .count = 1,
          .cases = [] { return slice9::cases_of(slice9::temporary_write_program()); },
          .lowering = unchecked},
    Group{.name = "result_programs",
          .count = 22,
          .cases = [] { return slice9::cases_of(slice9::result_programs()); }},
    Group{.name = "struct_constant_programs",
          .count = 9,
          .cases = [] { return slice9::cases_of(slice9::struct_constant_programs()); }},
    Group{.name = "void_default_programs",
          .count = 9,
          .cases = [] { return slice9::cases_of(slice9::void_default_programs()); }},
    Group{.name = "default_programs",
          .count = 27,
          .cases = [] { return slice9::cases_of(slice9::default_programs()); }},
    Group{.name = "builtin_programs",
          .count = 24,
          .cases = [] { return slice9::cases_of(slice9::builtin_programs()); }},
    Group{
        .name = "module_cases", .count = 1, .cases = slice9::module_cases, .lowering = with_math}};

[[nodiscard]] std::string test_of(const Group& group) {
    return std::format("EveryCaseAgrees/{}", group.name);
}

// One fixture for the groups and for the tests without a group, which TEST_F declares, so that all
// are in one suite.
class NativeAgree : public testing::TestWithParam<Group> {};

TEST_P(NativeAgree, EveryCaseAgrees) {
    EXPECT_EQ(expect_agreement(GetParam().cases(), GetParam().lowering), GetParam().count);
}

INSTANTIATE_TEST_SUITE_P(, NativeAgree, testing::ValuesIn(kGroups),
                         [](const auto& group) { return std::string{group.param.name}; });

// ----- NativeAgree: nothing is left out of the groups -----

[[nodiscard]] std::string source_of_test(std::string_view name) {
    std::string text = contents_of((nex_test::repo_root() / "tests" / name).string());
    EXPECT_FALSE(text.empty()) << name;
    return text;
}

[[nodiscard]] std::size_t times(std::string_view text, std::string_view word) {
    std::size_t found = 0;
    for (std::size_t at = text.find(word); at != std::string_view::npos;
         at = text.find(word, at + 1)) {
        ++found;
    }
    return found;
}

// The functions of a file that give cases, without the two that make the cases of any program.
[[nodiscard]] Strings lists_in(std::string_view file) {
    static const std::regex gives{
        R"re(inline std::vector<(?:Case|FileProgram|Program)> (?!file_cases|cases_of)(\w+)\()re"};
    const std::string source = source_of_test(file);
    Strings lists;
    for (std::sregex_iterator at{source.begin(), source.end(), gives}, end; at != end; ++at) {
        lists.push_back((*at)[1]);
    }
    return lists;
}

// The checks of the slice run the tests of the suites NativeAgree and NativeCorpus by name, so a
// group in another suite would be left out of them.
TEST_F(NativeAgree, EveryGroupIsATestOfThisSuite) {
    const testing::TestSuite* const suite = testing::UnitTest::GetInstance()->current_test_suite();
    ASSERT_NE(suite, nullptr);
    Strings tests;
    for (int at = 0; at < suite->total_test_count(); ++at) {
        tests.emplace_back(suite->GetTestInfo(at)->name());
    }
    for (const Group& group : kGroups) {
        EXPECT_EQ(std::ranges::count(tests, test_of(group)), 1) << group;
    }
}

// A function that gives cases and is in no group would run nowhere.
TEST_F(NativeAgree, EveryListOfCasesIsAGroup) {
    const std::string tests = source_of_test("native/agree_test.cpp");
    Strings lists = lists_in("native/agree_cases.hpp");
    lists.append_range(lists_in("native/slice9_list.hpp"));
    EXPECT_GE(lists.size(), 46U);
    for (const std::string& name : lists) {
        EXPECT_TRUE(std::ranges::contains(kGroups, name, &Group::name)) << name;
        EXPECT_TRUE(tests.contains(std::format("::{}", name))) << name;
    }
}

// Cases that another test compares would not be counted. The words are not whole here, as this
// file is read too.
TEST_F(NativeAgree, OnlyTheCountedTestsCompareCases) {
    for (const std::string_view file : {"native/agree_test.cpp", "native/corpus_test.cpp"}) {
        const std::string tests = source_of_test(file);
        EXPECT_EQ(times(tests, std::format("expect{}agreement(", '_')), 1U) << file;
        EXPECT_EQ(times(tests, std::format("DISABLED{}", '_')), 0U) << file;
        EXPECT_EQ(times(tests, std::format("GTEST{}SKIP", '_')), 0U) << file;
    }
}

// ----- NativeAgree: every test of the lowering is in the list -----

struct FoundTest {
    std::string name;
    std::string body;
};

// The tests in the text of a file. The body ends at the first line that is a } alone.
[[nodiscard]] std::vector<FoundTest> tests_in(const std::string& source) {
    static const std::regex head{R"re((?:^|\n)TEST(?:_F|_P)?\(\s*(\w+)\s*,\s*(\w+)\s*\))re"};
    std::vector<FoundTest> found;
    for (std::sregex_iterator at{source.begin(), source.end(), head}, end; at != end; ++at) {
        const auto from = static_cast<std::size_t>(at->position() + at->length());
        found.push_back({.name = std::format("{}.{}", (*at)[1].str(), (*at)[2].str()),
                         .body = source.substr(from, source.find("\n}\n", from) - from)});
    }
    return found;
}

[[nodiscard]] std::vector<FoundTest> lowering_tests() {
    std::vector<FoundTest> found;
    for (const auto& file :
         std::filesystem::directory_iterator{nex_test::repo_root() / "tests" / "unit"}) {
        const std::string name = file.path().filename().string();
        if (name.starts_with("lower_") && name.ends_with("_test.cpp")) {
            found.append_range(tests_in(contents_of(file.path().string())));
        }
    }
    return found;
}

// By the names of the helpers of those files that run a function in the interpreter.
[[nodiscard]] bool runs_a_program(std::string_view body) {
    constexpr std::array<std::string_view, 9> kRuns{
        "run(",      "run_test(",   "result_of(",
        "value_of(", "calls_in(",   "reserves(",
        "cleaned(",  "expect_run(", "expect_one_bound_cuts("};
    return std::ranges::any_of(kRuns,
                               [body](std::string_view word) { return body.contains(word); });
}

// What an entry can name: each group, and each of its cases.
[[nodiscard]] Strings named_cases() {
    Strings names;
    for (const Group& group : kGroups) {
        names.emplace_back(group.name);
        for (const Case& of : group.cases()) {
            names.push_back(std::format("{}: {}", group.name, of.name));
        }
    }
    return names;
}

// What is wrong with an entry for a test that was found.
[[nodiscard]] Strings faults_of(const slice9::Listed& entry, const FoundTest& test,
                                const Strings& cases) {
    Strings faults;
    if (entry.native.empty() && entry.why_not.empty()) {
        faults.push_back(std::format("{} has no case and no reason", test.name));
    }
    if (runs_a_program(test.body) == (entry.why_not == slice9::kNoRun)) {
        faults.push_back(
            std::format("{} is listed wrongly as one that {}", test.name,
                        entry.why_not == slice9::kNoRun ? "runs no program" : "runs a program"));
    }
    for (const std::string& native : entry.native) {
        if (!std::ranges::contains(cases, native)) {
            faults.push_back(std::format("{} names no case: {}", test.name, native));
        }
    }
    return faults;
}

// None: each test is there once, with cases that exist or with a reason, and nothing else is.
[[nodiscard]] Strings faults_of(const std::vector<slice9::Listed>& list,
                                const std::vector<FoundTest>& found, const Strings& cases) {
    Strings faults;
    for (const FoundTest& test : found) {
        const auto count = std::ranges::count(list, test.name, &slice9::Listed::test);
        if (count != 1) {
            faults.push_back(std::format("{} is listed {} times", test.name, count));
            continue;
        }
        faults.append_range(
            faults_of(*std::ranges::find(list, test.name, &slice9::Listed::test), test, cases));
    }
    for (const slice9::Listed& entry : list) {
        if (!std::ranges::contains(found, entry.test, &FoundTest::name)) {
            faults.push_back(std::format("{} is no test", entry.test));
        }
    }
    return faults;
}

TEST_F(NativeAgree, EveryTestOfTheLoweringIsListedOnce) {
    const std::vector<FoundTest> found = lowering_tests();
    EXPECT_GE(found.size(), 167U);
    EXPECT_EQ(faults_of(slice9::tests(), found, named_cases()), Strings{});
}

// A copy that no entry names would be of a test that is gone.
TEST_F(NativeAgree, EveryCopiedProgramIsListed) {
    const std::vector<slice9::Listed> list = slice9::tests();
    for (const std::string& name : named_cases()) {
        if (name.contains(": Lower")) {
            EXPECT_TRUE(std::ranges::any_of(list, [&name](const slice9::Listed& entry) {
                return std::ranges::contains(entry.native, name);
            })) << name;
        }
    }
}

[[nodiscard]] std::vector<slice9::Listed> two_listed() {
    return {{.test = "Lower.Runs", .native = {"some_cases: one"}, .why_not = {}},
            {.test = "Lower.Prints", .native = {}, .why_not = slice9::kNoRun}};
}

constexpr std::string_view kTwoTests{"TEST(Lower, Runs) {\n    run(made);\n}\n\n"
                                     "TEST(Lower,\n     Prints) {\n    print(made);\n}\n"};

[[nodiscard]] Strings faults_with(const std::vector<slice9::Listed>& list,
                                  std::string_view source) {
    return faults_of(list, tests_in(std::string{source}), {"some_cases", "some_cases: one"});
}

TEST_F(NativeAgree, AListOfTestsThatIsRightHasNoFaults) {
    EXPECT_EQ(faults_with(two_listed(), kTwoTests), Strings{});
}

TEST_F(NativeAgree, FindsATestThatIsNotListedOrTwice) {
    EXPECT_EQ(faults_with(two_listed(),
                          std::format("{}TEST(Lower, More) {{\n    run(made);\n}}\n", kTwoTests)),
              Strings{"Lower.More is listed 0 times"});
    std::vector<slice9::Listed> twice = two_listed();
    twice.push_back(twice.front());
    EXPECT_EQ(faults_with(twice, kTwoTests), Strings{"Lower.Runs is listed 2 times"});
}

TEST_F(NativeAgree, FindsAnEntryOfNoTest) {
    std::vector<slice9::Listed> stale = two_listed();
    stale.push_back({.test = "Lower.Gone", .native = {}, .why_not = slice9::kNoRun});
    EXPECT_EQ(faults_with(stale, kTwoTests), Strings{"Lower.Gone is no test"});
}

TEST_F(NativeAgree, FindsAnEntryWithoutItsCaseOrReason) {
    std::vector<slice9::Listed> list = two_listed();
    list.front().native = {"some_cases: another"};
    EXPECT_EQ(faults_with(list, kTwoTests),
              Strings{"Lower.Runs names no case: some_cases: another"});
    list.front().native = {};
    EXPECT_EQ(faults_with(list, kTwoTests), Strings{"Lower.Runs has no case and no reason"});
}

TEST_F(NativeAgree, FindsATestThatRunsAProgramAfterAll) {
    std::vector<slice9::Listed> list = two_listed();
    list.front() = {.test = "Lower.Runs", .native = {}, .why_not = slice9::kNoRun};
    EXPECT_EQ(faults_with(list, kTwoTests),
              Strings{"Lower.Runs is listed wrongly as one that runs no program"});
}

// ----- NativeAgree: what the failure cases expect -----

// The events of that kind without the word, in the order of the blocks.
[[nodiscard]] Strings blocks_of(const Events& events, std::string_view kind) {
    Strings blocks;
    for (const std::string& event : events) {
        if (event.starts_with(kind)) {
            blocks.push_back(event.substr(kind.size()));
        }
    }
    std::ranges::sort(blocks);
    return blocks;
}

// The cases are compared with these events, so each block of each run is released once, by its
// provider and with its size and alignment. A release that does not match ends a native run.
TEST_F(NativeAgree, EveryBlockOfAFailureCaseIsReleasedOnce) {
    for (const Case& of : cases::vec_failure_cases()) {
        const Strings made = blocks_of(of.expected_events, "allocated ");
        EXPECT_EQ(blocks_of(of.expected_events, "released "), made) << of.name;
    }
}

// ----- NativeAgree: the comparison finds what is wrong -----

constexpr std::array kProfiles{Profile::debug, Profile::release};

// main.f(9) as native code of one source and in the interpreter from another, against what the
// second one does: the result 3, after the calls of a and b. Both profiles find the same.
[[nodiscard]] Strings found_between(std::string_view native, std::string_view interpreted) {
    const Case of = cases::control_cases().front();
    const Made one = lower_fixture::made_one(std::string{native});
    const Made other = lower_fixture::made_one(std::string{interpreted});
    const NativeOutcome expected = run_interpreted(other, of);
    Strings found = disagreements(of, run_native(one, of, Profile::debug), expected);
    EXPECT_EQ(disagreements(of, run_native(one, of, Profile::release), expected), found);
    return found;
}

TEST_F(NativeAgree, FindsNothingBetweenOneSourceAndItself) {
    EXPECT_EQ(found_between(cases::kControl, cases::kControl), Strings{});
}

TEST_F(NativeAgree, FindsAWrongResult) {
    EXPECT_EQ(found_between("fn a(n: u8) -> u8 { return n }\n"
                            "fn b(n: u8) -> u8 { return n / 3 }\n"
                            "fn f(n: u8) -> u8 { return a(n) - b(n) }\n",
                            cases::kControl),
              (Strings{"end: native code gives 6, the interpreter 3",
                       "end: native code gives 6, expected 3"}));
}

TEST_F(NativeAgree, FindsAWrongOrderOfEvents) {
    EXPECT_EQ(found_between("fn a(n: u8) -> u8 { return n }\n"
                            "fn b(n: u8) -> u8 { return n / 3 }\n"
                            "fn f(n: u8) -> u8 { return 9 / (b(n) * a(n) / 9) }\n",
                            cases::kControl),
              (Strings{"events: native code gives (called main.f; called main.b; called main.a), "
                       "the interpreter (called main.f; called main.a; called main.b)",
                       "events: native code gives (called main.f; called main.b; called main.a), "
                       "expected (called main.f; called main.a; called main.b)"}));
}

// The kind of a trap and each end of its range count.
TEST_F(NativeAgree, FindsAWrongTrap) {
    const auto expecting = [](std::string_view end) {
        return cases::leaf_case("control", cases::kControlTrap, "main.g", {number(9)}, end);
    };
    const Made made = lower_fixture::made_one(std::string{cases::kControlTrap});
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

TEST_F(NativeAgree, FindsAWrongStorage) {
    const Case of = cases::leaf_case("control", cases::kControl, "main.a", {number(9)}, "9");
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
TEST_F(NativeAgree, ARunPastItsLimitLeavesNoProcess) {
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
TEST_F(NativeAgree, ACrashIsNotATrap) {
    const std::string_view source{"fn f(n: u64) -> u64 { return f(n) + 1 }\n"};
    const Case of = cases::leaf_case("deep", source, "main.f", {number(1)}, "");
    const Made made = lower_fixture::made_one(std::string{source});
    for (const Profile profile : kProfiles) {
        EXPECT_EQ(run_native(made, of, profile).end, "crashed with 0xC00000FD");
    }
}

// A probe that is wrong is a fault that emit names, not a symbol that is quietly renamed.
TEST_F(NativeAgree, AProbeNeedsAFunctionAndASymbolOfItsOwn) {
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
TEST_F(NativeAgree, TheScriptedRuntimeRecordsFilesAndFailsWhatTheScriptSays) {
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

// Blocks are numbered in the order in which they are made, and a request that fails takes no
// number. Requests are counted from 0 over all providers, and an adopted block is no request.
TEST_F(NativeAgree, TheScriptedProvidersRecordBlocksAndFailWhatTheScriptSays) {
    const nex_test::TempDirectory directory;
    const std::string events = directory.file("events.txt");
    set_environment(kEventsVariable, events);
    set_environment(kAllocationsVariable, "1");

    const RtProvider* const one = nex_test_provider(1);
    ASSERT_EQ(nex_test_provider(0), &nex_rt_heap);
    void* const adopted = nex_test_adopt(4, 2, 6, 2);
    ASSERT_NE(adopted, nullptr);
    void* const first = nex_rt_heap.allocate(8, 8);
    EXPECT_EQ(one->allocate(16, 4), nullptr);
    void* const second = one->allocate(3, 1);
    ASSERT_TRUE(first != nullptr && second != nullptr);
    EXPECT_EQ(std::bit_cast<std::uintptr_t>(first) % 16, 0U);

    const void* block = nullptr;
    std::uint64_t size = 0;
    ASSERT_EQ(nex_test_live(2, &block, &size), 1U);
    EXPECT_EQ(block, second);
    EXPECT_EQ(size, 3U);
    EXPECT_EQ(nex_test_live(3, &block, &size), 0U);

    nex_rt_heap.release(first, 8, 8);
    nex_test_provider(2)->release(adopted, 6, 2);
    one->release(second, 3, 1);
    EXPECT_EQ(nex_test_live(0, &block, &size), 0U);
    EXPECT_EQ(contents_of(events), "allocated 5 provider 0 size 8 align 8\n"
                                   "allocated 6 provider 1 size 3 align 1\n"
                                   "released 5 provider 0 size 8 align 8\n"
                                   "released 4 provider 2 size 6 align 2\n"
                                   "released 6 provider 1 size 3 align 1\n");
}

// A release by another provider, with another size or alignment, or a second one ends the run.
TEST_F(NativeAgree, TheScriptedProvidersCheckWhatTheyTakeBack) {
    const nex_test::TempDirectory directory;
    set_environment(kEventsVariable, directory.file("events.txt"));
    void* const block = nex_rt_heap.allocate(8, 8);
    const auto ends = testing::ExitedWithCode(kRunnerFault);
    constexpr const char* kSaid = "a release that does not match its block";
    EXPECT_EXIT(nex_test_provider(1)->release(block, 8, 8), ends, kSaid);
    EXPECT_EXIT(nex_rt_heap.release(block, 4, 8), ends, kSaid);
    EXPECT_EXIT(nex_rt_heap.release(block, 8, 4), ends, kSaid);
    nex_rt_heap.release(block, 8, 8);
    EXPECT_EXIT(nex_rt_heap.release(block, 8, 8), ends, kSaid);
}

}  // namespace
}  // namespace nex::native
