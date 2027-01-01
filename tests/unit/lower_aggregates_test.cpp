// The lowering of structs, enums, Option, Result, ?, catch, match, field defaults, methods and test
// blocks. Every expected value is worked out by hand from docs/reference.md, and the
// table of the decoder is that of Nex.md.
#include "analysis_fixture.hpp"
#include "ir/eval.hpp"
#include "ir/ir.hpp"
#include "lower/lower.hpp"
#include "lower_fixture.hpp"
#include "names_fixture.hpp"
#include "repo_root.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <fstream>
#include <memory>
#include <ranges>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

using lower_fixture::calls_of;
using lower_fixture::end_of;
using lower_fixture::Made;
using lower_fixture::made;
using lower_fixture::made_one;
using lower_fixture::reports;
using lower_fixture::result_of;
using lower_fixture::run;
using nex::ir::kOptionNone;
using nex::ir::kOptionSome;
using nex::ir::kResultErr;
using nex::ir::kResultOk;
using nex::ir::eval::chosen;
using nex::ir::eval::number;
using nex::ir::eval::Outcome;
using nex::ir::eval::parts;
using nex::ir::eval::reference_to;
using nex::ir::eval::Storage;
using nex::ir::eval::store;
using nex::ir::eval::Value;
using nex::ir::eval::view_of;
using nex::ir::eval::Window;
using Strings = std::vector<std::string>;

constexpr std::string_view kLimit{" is not lowered yet: a limit of this compiler, not a rule of "
                                  "the language"};

[[nodiscard]] std::string left_out(std::string_view source, std::string_view what) {
    return std::format("NX1001 '{}': {}{}", source, what, kLimit);
}

// A case that is whole: chosen builds a value as a test gives it, with the case set.
[[nodiscard]] Value ok(Value value) { return chosen(kResultOk, {std::move(value)}); }

[[nodiscard]] Value err(std::uint32_t error) { return chosen(kResultErr, {chosen(error)}); }

[[nodiscard]] std::shared_ptr<Storage> bytes(const std::vector<std::uint64_t>& of) {
    std::vector<Value> values;
    values.reserve(of.size());
    for (const std::uint64_t byte : of) {
        values.push_back(number(byte));
    }
    return store(parts(std::move(values)));
}

[[nodiscard]] Value window(const std::shared_ptr<Storage>& storage, std::uint64_t offset,
                           std::uint64_t length) {
    return {Window{.base = {.storage = storage, .path = {}}, .offset = offset, .length = length}};
}

// The value of a run that ends in one; an empty one, with a failure, for any other end.
[[nodiscard]] Value value_of(const Made& made, const Outcome& outcome) {
    const auto* value = std::get_if<Value>(&outcome.end);
    if (value == nullptr) {
        ADD_FAILURE() << end_of(made, outcome);
        return {};
    }
    return *value;
}

[[nodiscard]] Value value_of(const Made& made, std::string_view function,
                             std::vector<Value> arguments = {}) {
    return value_of(made, run(made, function, std::move(arguments)));
}

[[nodiscard]] std::string printed(const Made& made) { return nex::ir::print(made.lowered.module); }

// The instructions of one function in the text of a module, without the jumps to its exit.
[[nodiscard]] Strings body_of(const Made& made, std::string_view header) {
    std::istringstream lines{printed(made)};
    Strings body;
    bool inside = false;
    for (std::string line; std::getline(lines, line);) {
        if (!line.starts_with(' ') && !line.starts_with('b')) {
            inside = line.starts_with(header);
        } else if (inside && (line.contains(" = ") || line.starts_with("  set_case"))) {
            body.push_back(line.substr(2));
        }
    }
    return body;
}

// ----- The payload decoder -----

[[nodiscard]] Made decoder() {
    const std::ifstream input{nex_test::repo_root() / "tests" / "conformance" / "pass" /
                              "payload_decoder.nex"};
    std::ostringstream contents;
    contents << input.rdbuf();
    std::string source = contents.str();
    // Its tests use expect, which is lowered later.
    source.resize(std::min(source.find("\ntest "), source.size()));
    Made result = made_one(std::move(source));
    EXPECT_EQ(reports(result), Strings{});
    return result;
}

constexpr std::uint32_t kMissingLength = 0;
constexpr std::uint32_t kTruncated = 1;

TEST(LowerAggregates, TheFourRowsOfTheDecoder) {
    const Made made = decoder();
    EXPECT_EQ(value_of(made, "main.payload", {view_of(bytes({}))}), err(kMissingLength));
    const std::shared_ptr<Storage> zero = bytes({0x00});
    EXPECT_EQ(value_of(made, "main.payload", {view_of(zero)}), ok(window(zero, 1, 0)));
    const std::shared_ptr<Storage> nex = bytes({0x03, 0x4E, 0x65, 0x78, 0xFF});
    EXPECT_EQ(value_of(made, "main.payload", {view_of(nex)}), ok(window(nex, 1, 3)));
    EXPECT_EQ(value_of(made, "main.payload", {view_of(bytes({0x03, 0x4E, 0x65}))}),
              err(kTruncated));
}

// A body of 100 bytes: a first byte up to that gives a view of so many, and any other is an error.
TEST(LowerAggregates, TheDecoderOnEveryFirstByte) {
    const Made made = decoder();
    for (std::uint64_t first = 0; first < 256; ++first) {
        std::vector<std::uint64_t> input(101, 7);
        input[0] = first;
        const std::shared_ptr<Storage> storage = bytes(input);
        const Value expected = first <= 100 ? ok(window(storage, 1, first)) : err(kTruncated);
        EXPECT_EQ(value_of(made, "main.payload", {view_of(storage)}), expected) << first;
        const std::shared_ptr<Storage> alone = bytes({first});
        EXPECT_EQ(value_of(made, "main.payload", {view_of(alone)}),
                  first == 0 ? ok(window(alone, 1, 0)) : err(kTruncated))
            << first;
    }
}

// ----- Structs -----

constexpr std::string_view kPoint{
    "struct Point {\n"
    "    x: u8\n"
    "    y: u8\n"
    "    fn sum() -> u8 { return x + self.y }\n"
    "    edit fn move_by(dx: u8) { self.x += dx }\n"
    "    take fn swapped() -> Point { return Point { x: y, y: x } }\n"
    "    static fn at(x: u8) -> Point { return Point { x: x, y: 0 } }\n"
    "}\n"};

TEST(LowerAggregates, AStructAndItsMethods) {
    const Made made = made_one(std::string{kPoint} +
                               "fn f() -> u8 {\n"
                               "    var p = Point { y: 2, x: 10 }\n"
                               "    p.move_by(30)\n"
                               "    p.y = p.y + 1\n"
                               "    let q = p.swapped()\n"
                               "    return q.x * 50 + q.sum() + Point.at(1).sum()\n"
                               "}\n"
                               "fn g(p: Point) -> Point { return Point { x: p.y, y: p.x } }\n");
    EXPECT_EQ(reports(made), Strings{});
    // p is 40 and 3, so q is 3 and 40: 150 + 43 + 1.
    EXPECT_EQ(end_of(made, run(made, "main.f", {})), "194");
    EXPECT_EQ(value_of(made, "main.g", {reference_to(store(parts({number(1), number(2)})))}),
              parts({number(2), number(1)}));
}

TEST(LowerAggregates, NestedPartsAreReadAndWritten) {
    const Made made = made_one("struct Inner { items: [u8; 2], on: bool }\n"
                               "struct Outer { before: u16, inner: Inner }\n"
                               "fn f(edit o: Outer, i: usize) -> u8 {\n"
                               "    o.inner.items[i] += 5\n"
                               "    o.inner.on = o.inner.items[0] == 6\n"
                               "    let v: View<u8> = o.inner.items\n"
                               "    return v[1] + v[0]\n"
                               "}\n"
                               "fn g(edit o: Outer) { o.inner = Inner { on: false, items: [8, 9] } "
                               "}\n");
    const auto outer = [](std::uint64_t a, std::uint64_t b, bool on) {
        return parts({number(1), parts({parts({number(a), number(b)}), Value{on}})});
    };
    const std::shared_ptr<Storage> storage = store(outer(1, 2, false));
    EXPECT_EQ(end_of(made, run(made, "main.f", {reference_to(storage), number(0)})), "8");
    EXPECT_EQ(storage->value, outer(6, 2, true));
    EXPECT_EQ(end_of(made, run(made, "main.g", {reference_to(storage)})), "nothing");
    EXPECT_EQ(storage->value, outer(8, 9, false));
}

// The fields as they are written, then the defaults as the struct declares them.
TEST(LowerAggregates, FieldsAndThenDefaults) {
    const Made made = made_one("fn one() -> u8 { return 1 }\n"
                               "fn two() -> u8 { return 2 }\n"
                               "struct S {\n"
                               "    a: u8 = one()\n"
                               "    b: u8\n"
                               "    c: u8 = 9\n"
                               "    d: u8\n"
                               "    e: u8 = two()\n"
                               "}\n"
                               "fn f() -> S { return S { d: two(), b: one() } }\n"
                               "fn g() -> S { return S { e: 5, d: 4, b: 3 } }\n");
    const Outcome outcome = run(made, "main.f", {});
    EXPECT_EQ(value_of(made, outcome),
              parts({number(1), number(1), number(9), number(2), number(2)}));
    EXPECT_EQ(calls_of(outcome), (Strings{"main.f", "main.two", "main.one", "main.S.a", "main.one",
                                          "main.S.c", "main.S.e", "main.two"}));
    EXPECT_EQ(value_of(made, "main.g"),
              parts({number(1), number(3), number(9), number(4), number(5)}));
}

// An index of the target is checked before the right side runs.
TEST(LowerAggregates, TheOrderOfAnAssignment) {
    const Made made = made_one("struct S { a: u8 }\n"
                               "fn next() -> u8 { return 1 }\n"
                               "fn at(i: usize) -> usize { return i }\n"
                               "fn g(edit p: [S; 2], i: usize) { p[at(i)].a = next() }\n");
    const auto pair = [] { return store(parts({parts({number(5)}), parts({number(6)})})); };
    const std::shared_ptr<Storage> changed = pair();
    const Outcome written = run(made, "main.g", {reference_to(changed), number(1)});
    EXPECT_EQ(calls_of(written), (Strings{"main.g", "main.at", "main.next"}));
    EXPECT_EQ(changed->value, parts({parts({number(5)}), parts({number(1)})}));
    const Outcome trapped = run(made, "main.g", {reference_to(pair()), number(2)});
    EXPECT_EQ(end_of(made, trapped), "trap index at 'p[at(i)]'");
    EXPECT_EQ(calls_of(trapped), (Strings{"main.g", "main.at"}));
}

// The ownership check rejects a write to a temporary, so it is left out here. The order is that of
// the reference all the same: the right side, then the target.
TEST(LowerAggregates, AWriteToAPartOfATemporaryRunsItsRightSideFirst) {
    Made made{.typed =
                  analysis_fixture::type_check({{.path = "main",
                                                 .text = "struct S { a: u8 }\n"
                                                         "fn next() -> u8 { return 1 }\n"
                                                         "fn make() -> S { return S { a: 0 } }\n"
                                                         "fn f() { make().a = next() }\n"}},
                                               {.keep_constants = true}),
              .lowered = {}};
    const auto& [checked, analysis] = made.typed;
    auto lowered = nex::lower::lower(checked.map, checked.package, checked.resolution, analysis);
    ASSERT_TRUE(lowered.has_value()) << lowered.error();
    made.lowered = *std::move(lowered);
    const Outcome outcome = run(made, "main.f", {});
    EXPECT_EQ(end_of(made, outcome), "nothing");
    EXPECT_EQ(calls_of(outcome), (Strings{"main.f", "main.next", "main.make"}));
}

// ----- Arrays -----

TEST(LowerAggregates, AnArrayLiteralAndItsSpreads) {
    const Made made = made_one("fn f(a: [u8; 2], x: u8) -> [u8; 6] {\n"
                               "    let b = [x, ..a]\n"
                               "    return [..b, ..a, x + 1]\n"
                               "}\n"
                               "const k: [u8; 2] = [7, 8]\n"
                               "fn g() -> [u8; 3] { return [..k, 9] }\n"
                               "fn h() -> [u8; 3] { return [..[1, 2], 3] }\n");
    EXPECT_EQ(value_of(made, "main.f", {reference_to(bytes({2, 3})), number(1)}),
              bytes({1, 2, 3, 2, 3, 2})->value);
    EXPECT_EQ(value_of(made, "main.g"), bytes({7, 8, 9})->value);
    EXPECT_EQ(value_of(made, "main.h"), bytes({1, 2, 3})->value);
}

// ----- Enums and match -----

TEST(LowerAggregates, AMatchTakesTheFirstArmThatFits) {
    const Made made = made_one("enum Shape { none, square(u8), rect(u8, u8), named(Color, bool) }\n"
                               "enum Color { red, green }\n"
                               "fn size(s: Shape) -> u32 {\n"
                               "    return match s {\n"
                               "        .rect(a, b) => u32(a) * 100 + u32(b)\n"
                               "        .square(a) => u32(a)\n"
                               "        .named(.green, _) => 7\n"
                               "        .named(_, flag) => 3\n"
                               "        .none => 0\n"
                               "    }\n"
                               "}\n"
                               "fn f(a: u8, b: u8) -> u32 { return size(.rect(a, b)) }\n"
                               "fn g() -> u32 {\n"
                               "    return size(.square(4)) * 100 + size(.named(.green, true)) * "
                               "10 + size(.named(.red, true)) + size(Shape.none)\n"
                               "}\n");
    EXPECT_EQ(reports(made), Strings{});
    EXPECT_EQ(end_of(made, run(made, "main.f", {number(2), number(5)})), "205");
    EXPECT_EQ(end_of(made, run(made, "main.g", {})), "473");
}

// A match on a temporary moves it into a local first, and takes both payloads out of it.
TEST(LowerAggregates, AMatchOnATemporary) {
    const Made made = made_one("enum Pair { of(u8, u8), none }\n"
                               "fn make(a: u8) -> Pair {\n"
                               "    if a == 0 { return .none }\n"
                               "    return .of(a, a + 1)\n"
                               "}\n"
                               "fn f(a: u8) -> u8 {\n"
                               "    return match make(a) { .of(x, y) => x * 10 + y, .none => 99 }\n"
                               "}\n"
                               "fn whole(a: u8) -> Pair { return match make(a) { p => p } }\n");
    EXPECT_EQ(end_of(made, run(made, "main.f", {number(3)})), "34");
    EXPECT_EQ(end_of(made, run(made, "main.f", {number(0)})), "99");
    EXPECT_EQ(value_of(made, "main.whole", {number(1)}), chosen(0, {number(1), number(2)}));
    EXPECT_EQ(value_of(made, "main.whole", {number(0)}), chosen(1));
}

TEST(LowerAggregates, AnOptionInsideAResult) {
    const Made made = made_one("enum E { bad(u8), worse }\n"
                               "fn f(r: Result<Option<u8>, E>) -> u8 {\n"
                               "    return match r {\n"
                               "        .ok(.some(x)) => x\n"
                               "        .ok(.none) => 1\n"
                               "        .err(.bad(n)) => n + 2\n"
                               "        .err(_) => 4\n"
                               "    }\n"
                               "}\n");
    const auto given = [&made](Value value) {
        return end_of(made, run(made, "main.f", {reference_to(store(std::move(value)))}));
    };
    EXPECT_EQ(given(ok(chosen(kOptionSome, {number(9)}))), "9");
    EXPECT_EQ(given(ok(chosen(kOptionNone))), "1");
    EXPECT_EQ(given(chosen(kResultErr, {chosen(0, {number(5)})})), "7");
    EXPECT_EQ(given(err(1)), "4");
}

// A read parameter of an enum is a reference, whether the argument is Copy or not.
TEST(LowerAggregates, ACopyEnumIsLentToAReadParameter) {
    const Made made =
        made_one("enum Color { red, green }\n"
                 "const plain: Color = .green\n"
                 "interface Coded { fn code() -> u8 }\n"
                 "impl Coded for Color {\n"
                 "    fn code() -> u8 { return match self { .red => 1, .green => 2 } }\n"
                 "}\n"
                 "fn code(c: Color) -> u8 { return c.code() }\n"
                 "fn first(v: Option<View<u8>>) -> u8 {\n"
                 "    return match v { .some(b) => b[0], .none => 0 }\n"
                 "}\n"
                 "fn f(v: View<u8>) -> u8 {\n"
                 "    let red = Color.red\n"
                 "    return code(red) + code(.green) * 10 + code(plain) * 10 + first(.some(v))\n"
                 "}\n");
    EXPECT_EQ(reports(made), Strings{});
    EXPECT_EQ(end_of(made, run(made, "main.f", {view_of(bytes({100}))})), "141");
}

// ----- Result -----

constexpr std::string_view kErrors{"enum E { odd(u8), big }\n"
                                   "fn half(n: u8) -> u8 throws(E) {\n"
                                   "    if n > 100 { throw .big }\n"
                                   "    if n % 2 == 1 { throw .odd(n) }\n"
                                   "    return n / 2\n"
                                   "}\n"
                                   "fn check(n: u8) throws(E) { _ = half(n)? }\n"};

TEST(LowerAggregates, AnErrorLeavesAtOnce) {
    const Made made = made_one(std::string{kErrors} +
                               "fn after() -> u8 { return 1 }\n"
                               "fn f(n: u8) -> u8 throws(E) { return half(half(n)?)? + after() }\n"
                               "fn g(n: u8) -> u8 throws(E) {\n    check(n)?\n    return 0\n}\n");
    EXPECT_EQ(value_of(made, "main.f", {number(12)}), ok(number(4)));
    const Outcome failed = run(made, "main.f", {number(6)});
    EXPECT_EQ(value_of(made, failed), chosen(kResultErr, {chosen(0, {number(3)})}));
    EXPECT_EQ(calls_of(failed), (Strings{"main.f", "main.half", "main.half"}));
    EXPECT_EQ(value_of(made, "main.f", {number(200)}), err(1));
    // A success of void has no payload.
    EXPECT_EQ(value_of(made, "main.check", {number(2)}), chosen(kResultOk));
    EXPECT_EQ(value_of(made, "main.g", {number(2)}), ok(number(0)));
    EXPECT_EQ(value_of(made, "main.g", {number(101)}), err(1));
}

TEST(LowerAggregates, CatchGivesTheFallbackOnlyOnAnError) {
    const Made made =
        made_one(std::string{kErrors} + "fn other() -> u8 { return 77 }\n"
                                        "fn f(n: u8) -> u8 { return half(n) catch other() }\n"
                                        "enum Mapped { map(u8), rest }\n"
                                        "fn g(n: u8) -> u8 throws(Mapped) {\n"
                                        "    let got = half(n) catch |e| {\n"
                                        "        match e {\n"
                                        "            .odd(x) => { throw .map(x + 1) }\n"
                                        "            .big => { throw .rest }\n"
                                        "        }\n"
                                        "    }\n"
                                        "    return got + 1\n"
                                        "}\n");
    const Outcome good = run(made, "main.f", {number(8)});
    EXPECT_EQ(end_of(made, good), "4");
    EXPECT_EQ(calls_of(good), (Strings{"main.f", "main.half"}));
    EXPECT_EQ(end_of(made, run(made, "main.f", {number(7)})), "77");
    EXPECT_EQ(value_of(made, "main.g", {number(8)}), ok(number(5)));
    EXPECT_EQ(value_of(made, "main.g", {number(7)}), chosen(kResultErr, {chosen(0, {number(8)})}));
    EXPECT_EQ(value_of(made, "main.g", {number(255)}), err(1));
}

// The errors of the library have no case that a program names.
TEST(LowerAggregates, AnErrorOfTheLibrary) {
    const Made made = made_one("import std.fs.{IoError}\n"
                               "fn f(r: Result<void, IoError>) -> u8 {\n"
                               "    return match r { .ok() => 1, .err(_) => 2 }\n"
                               "}\n");
    EXPECT_EQ(end_of(made, run(made, "main.f", {reference_to(store(chosen(kResultOk)))})), "1");
    EXPECT_EQ(end_of(made, run(made, "main.f", {reference_to(store(err(0)))})), "2");
}

TEST(LowerAggregates, AnErrorInATestIsAFailure) {
    const Made made = made_one(std::string{kErrors} +
                               "test \"fails\" {\n    let x = half(3)?\n    assert(x == 100)\n}\n"
                               "test \"passes\" {\n    let x = half(4)?\n    assert(x == 2)\n}\n");
    const Outcome failed = run(made, "\"fails\"", {});
    EXPECT_EQ(end_of(made, failed), "nothing");
    EXPECT_EQ(failed.failures.size(), 1U);
    const Outcome passed = run(made, "\"passes\"", {});
    EXPECT_EQ(end_of(made, passed), "nothing");
    EXPECT_EQ(passed.failures.size(), 0U);
}

// An error of void has no value, and fails the test as any other does.
TEST(LowerAggregates, AnErrorOfVoidInATestIsAFailure) {
    const Made made = made_one("fn last() { }\n"
                               "test \"fails\" {\n"
                               "    let r: Result<u8, void> = .err()\n"
                               "    let v = r?\n    assert(v == 1)\n    last()\n}\n"
                               "test \"passes\" {\n"
                               "    let r: Result<u8, void> = .ok(1)\n"
                               "    let v = r?\n    assert(v == 1)\n    last()\n}\n");
    EXPECT_EQ(reports(made), Strings{});
    const Outcome failed = run(made, "\"fails\"", {});
    EXPECT_EQ(end_of(made, failed), "nothing");
    EXPECT_EQ(calls_of(failed), Strings{"\"fails\""});
    EXPECT_EQ(failed.failures.size(), 1U);
    const Outcome passed = run(made, "\"passes\"", {});
    EXPECT_EQ(end_of(made, passed), "nothing");
    EXPECT_EQ(calls_of(passed), (Strings{"\"passes\"", "main.last"}));
    EXPECT_EQ(passed.failures.size(), 0U);
}

// ----- Where a result is built -----

constexpr std::string_view kReturns{
    "struct P { x: u8 }\n"
    "enum E { bad }\n"
    "fn fresh(x: u8) -> P { return P { x: x } }\n"
    "fn called(x: u8) -> P { return fresh(x) }\n"
    "fn wrapped(x: u8) -> P throws(E) { return fresh(x) }\n"
    "fn built(x: u8) -> P throws(E) { return P { x: x } }\n"
    "fn named(x: u8) -> P {\n    let p = fresh(x)\n    return p\n}\n"
    "fn arrow(x: u8) -> P => fresh(x)\n"
    "enum F { of(P) }\n"
    "fn thrown(x: u8) throws(F) { throw .of(fresh(x)) }\n"};

// A call or an aggregate that stands in the return itself is built in the result, and with throws
// in its payload. A local is moved there.
TEST(LowerAggregates, AFreshValueIsBuiltInTheResult) {
    const Made made = made_one(std::string{kReturns});
    EXPECT_EQ(body_of(made, "fn main.fresh("),
              (Strings{"%2 = copy %0", "%1 = aggregate main.P { x: %2 }"}));
    EXPECT_EQ(body_of(made, "fn main.called("),
              (Strings{"%2 = copy %0", "%1 = call main.fresh(%2)"}));
    EXPECT_EQ(body_of(made, "fn main.wrapped("),
              (Strings{"%2 = copy %0", "%1.ok.0 = call main.fresh(%2)", "set_case %1 .ok"}));
    EXPECT_EQ(body_of(made, "fn main.built("),
              (Strings{"%2 = copy %0", "%1.ok.0 = aggregate main.P { x: %2 }", "set_case %1 .ok"}));
    EXPECT_EQ(body_of(made, "fn main.named("),
              (Strings{"%3 = copy %0", "%4 = call main.fresh(%3)", "%2 = move %4", "%5 = move %2",
                       "%1 = move %5"}));
    EXPECT_EQ(body_of(made, "fn main.arrow("), body_of(made, "fn main.called("));
    EXPECT_EQ(body_of(made, "fn main.thrown("),
              (Strings{"%2 = copy %0", "%3 = call main.fresh(%2)",
                       "%1.err.0 = aggregate main.F.of(%3)", "set_case %1 .err"}));
}

TEST(LowerAggregates, AResultIsTheSameWhereverItIsBuilt) {
    const Made made = made_one(std::string{kReturns});
    const Value seven = parts({number(7)});
    for (const std::string_view function : {"main.fresh", "main.called", "main.named"}) {
        EXPECT_EQ(value_of(made, function, {number(7)}), seven) << function;
    }
    for (const std::string_view function : {"main.wrapped", "main.built"}) {
        EXPECT_EQ(value_of(made, function, {number(7)}), ok(seven)) << function;
    }
}

// ----- Constants -----

TEST(LowerAggregates, StructAndCaseConstantsAreGlobals) {
    const Made made =
        made_one("enum Kind { plain, sized(u8, bool) }\n"
                 "struct Row { name: u16, kind: Kind, cells: [u8; 2] }\n"
                 "const first = Row { cells: [1, 2], name: 700, kind: .sized(9, "
                 "true) }\n"
                 "const rows: [Row; 2] = [first, Row { name: 800, kind: .plain, "
                 "cells: [3, 4] }]\n"
                 "const maybe: Option<u8> = .some(6)\n"
                 "fn cells() -> View<u8> { return first.cells }\n"
                 "fn all() -> View<Row> { return rows }\n"
                 "fn kind(k: Kind) -> u8 { return match k { .sized(n, _) => n, .plain "
                 "=> 0 } }\n"
                 "fn f() -> u8 {\n"
                 "    let v = cells()\n"
                 "    let w = cells()\n"
                 "    return v[1] * 100 + w[0] * 10 + kind(rows[0].kind)\n"
                 "}\n"
                 "fn g() -> u8 { return match maybe { .some(x) => x, .none => 0 } }\n"
                 "fn h() -> u16 { return all()[1].name }\n"
                 "fn copied() -> u8 {\n"
                 "    var r = first\n"
                 "    r.cells[0] = 50\n"
                 "    return r.cells[0] + first.cells[0]\n"
                 "}\n");
    EXPECT_EQ(reports(made), Strings{});
    EXPECT_EQ(end_of(made, run(made, "main.f", {})), "219");
    EXPECT_EQ(end_of(made, run(made, "main.g", {})), "6");
    EXPECT_EQ(end_of(made, run(made, "main.h", {})), "800");
    // The view is of the global and of no copy: only the storage of a global is read only.
    const Value cells = value_of(made, "main.cells");
    EXPECT_TRUE(std::get<Window>(cells.data).base.storage->read_only);
    EXPECT_EQ(end_of(made, run(made, "main.copied", {})), "51");
    EXPECT_TRUE(printed(made).contains(
        "main.Row { name: 700, kind: main.Kind.sized(9, true), cells: [1, 2] }"))
        << printed(made);
}

// The default is what the field's own function gives, wherever the literal stands in the constant.
TEST(LowerAggregates, AConstantTakesOmittedFieldsFromTheirDefaults) {
    const Made made = made_one(
        "fn three() -> u8 { return 3 }\n"
        "struct Config { port: u16, retries: u8 = three(), on: bool = true, bytes: [u8; 3] }\n"
        "const part: [u8; 1] = [6]\n"
        "const c = Config { port: 80, bytes: [..part, 7, ..part] }\n"
        "const list: [Config; 2] = [c, Config { bytes: [0, 0, 0], on: false, port: 9, retries: 4 }]\n"
        "const maybe: Option<Config> = .some(c)\n"
        "fn f() -> Config { return c }\n"
        "fn port() -> u16 { return c.port }\n"
        "fn all() -> [Config; 2] { return list }\n"
        "fn g() -> Option<Config> { return maybe }\n");
    EXPECT_EQ(reports(made), Strings{});
    const Value first = parts({number(80), number(3), Value{true}, bytes({6, 7, 6})->value});
    const Value second = parts({number(9), number(4), Value{false}, bytes({0, 0, 0})->value});
    EXPECT_EQ(value_of(made, "main.f"), first);
    EXPECT_EQ(end_of(made, run(made, "main.port", {})), "80");
    EXPECT_EQ(value_of(made, "main.all"), parts({first, second}));
    EXPECT_EQ(value_of(made, "main.g"), chosen(kOptionSome, {first}));
}

// A part of a constant is transferred by a copy, and the constant stays whole.
TEST(LowerAggregates, APartOfAConstantIsCopied) {
    const Made made = made_one("enum E { big }\n"
                               "const good: Result<[u8; 2], E> = .ok([4, 5])\n"
                               "fn f() -> [u8; 2] throws(E) { return good? }\n"
                               "fn g() -> u8 {\n"
                               "    let a = good catch [0, 0]\n"
                               "    let b = good catch [0, 0]\n"
                               "    return a[0] * 10 + b[1]\n"
                               "}\n");
    EXPECT_EQ(reports(made), Strings{});
    EXPECT_EQ(value_of(made, "main.f"), ok(bytes({4, 5})->value));
    EXPECT_EQ(end_of(made, run(made, "main.g", {})), "45");
}

TEST(LowerAggregates, ConstantsOfTheOtherCases) {
    const Made made = made_one("enum E { big, odd(u8) }\n"
                               "const empty: Option<u8> = .none\n"
                               "const failed: Result<u8, E> = .err(.odd(3))\n"
                               "fn f() -> Option<u8> { return empty }\n"
                               "fn g() -> Result<u8, E> { return failed }\n");
    EXPECT_EQ(reports(made), Strings{});
    EXPECT_EQ(value_of(made, "main.f"), chosen(kOptionNone));
    EXPECT_EQ(value_of(made, "main.g"), chosen(kResultErr, {chosen(1, {number(3)})}));
}

// Only the part that is read is made, so a field that the literal gives runs no default, and the
// default of a field may read another field of the constant.
TEST(LowerAggregates, AReadOfAConstantMakesOnlyThePartThatIsRead) {
    const Made made = made_one("const c = S { a: 1 }\n"
                               "const d = T { s: S { a: 6 }, z: 2 }\n"
                               "struct S { a: u8, n: u8 = helper(), m: u8 = c.a + 1 }\n"
                               "struct T { s: S, z: u8 }\n"
                               "fn helper() -> u8 { return c.a + 4 }\n"
                               "fn f() -> u8 { return c.a }\n"
                               "fn g() -> u8 { return c.m }\n"
                               "fn h() -> u8 { return d.s.n * 10 + d.s.a }\n"
                               "fn whole() -> S { return c }\n"
                               "fn total(s: S) -> u8 { return s.a * 20 + s.n * 6 + s.m }\n"
                               "fn inner() -> u8 { return total(d.s) }\n");
    EXPECT_EQ(reports(made), Strings{});
    const Outcome given = run(made, "main.f", {});
    EXPECT_EQ(end_of(made, given), "1");
    EXPECT_EQ(calls_of(given), (Strings{"main.f"}));
    const Outcome omitted = run(made, "main.g", {});
    EXPECT_EQ(end_of(made, omitted), "2");
    EXPECT_EQ(calls_of(omitted), (Strings{"main.g", "main.S.m"}));
    const Outcome nested = run(made, "main.h", {});
    EXPECT_EQ(end_of(made, nested), "56");
    EXPECT_EQ(calls_of(nested), (Strings{"main.h", "main.S.n", "main.helper"}));
    EXPECT_EQ(value_of(made, "main.whole"), parts({number(1), number(5), number(2)}));
    const Outcome inner = run(made, "main.inner", {});
    EXPECT_EQ(end_of(made, inner), "152");
    EXPECT_EQ(calls_of(inner),
              (Strings{"main.inner", "main.S.n", "main.helper", "main.S.m", "main.total"}));
}

// A field of void has no storage, and its default still runs in its place among the others.
TEST(LowerAggregates, ADefaultOfVoidInAConstantRuns) {
    const Made made = made_one("fn g() -> u8 { return 3 }\n"
                               "struct S { x: void = assert(false) }\n"
                               "struct T { x: void = assert(false), y: u8 = g() }\n"
                               "const s = S {}\n"
                               "const t = T {}\n"
                               "fn whole() -> S { return s }\n"
                               "fn field() { _ = t.x }\n"
                               "fn other() -> u8 { return t.y }\n");
    EXPECT_EQ(reports(made), Strings{});
    EXPECT_EQ(end_of(made, run(made, "main.whole", {})), "trap assertion at 'assert(false)'");
    const Outcome field = run(made, "main.field", {});
    EXPECT_EQ(end_of(made, field), "trap assertion at 'assert(false)'");
    EXPECT_EQ(calls_of(field), (Strings{"main.field", "main.T.x"}));
    const Outcome other = run(made, "main.other", {});
    EXPECT_EQ(end_of(made, other), "3");
    EXPECT_EQ(calls_of(other), (Strings{"main.other", "main.T.y", "main.g"}));
}

constexpr std::string_view kRows{
    "fn g() -> u8 { return 3 }\n"
    "fn note() { }\n"
    "struct Row { a: u8 = g(), gap: void = note(), b: u8 = 4, c: u8 }\n"
    "struct Outer { row: Row, z: u8 }\n"
    "const row = Row { c: 5 }\n"
    "const outer = Outer { z: 1, row: row }\n"
    "const list: [Row; 1] = [row]\n"
    "const maybe: Option<Row> = .some(row)\n"
    "fn all() -> Row { return row }\n"
    "fn in_array() -> [Row; 1] { return list }\n"
    "fn in_case() -> Option<Row> { return maybe }\n"
    "fn gap() { _ = row.gap }\n"
    "fn nested() { _ = outer.row.gap }\n"
    "fn given() -> u8 { return outer.z }\n"};

// The calls that the function makes.
[[nodiscard]] Strings calls_in(const Made& made, std::string_view function) {
    Strings calls = calls_of(run(made, function, {}));
    if (!calls.empty()) {
        calls.erase(calls.begin());
    }
    return calls;
}

TEST(LowerAggregates, ADefaultOfVoidRunsInTheOrderOfTheFields) {
    const Made made = made_one(std::string{kRows});
    const Strings defaults{"main.Row.a", "main.g", "main.Row.gap", "main.note", "main.Row.b"};
    EXPECT_EQ(calls_in(made, "main.all"), defaults);
    EXPECT_EQ(calls_in(made, "main.in_array"), defaults);
    EXPECT_EQ(calls_in(made, "main.in_case"), defaults);
    const Value value = parts({number(3), number(4), number(5)});
    EXPECT_EQ(value_of(made, "main.all"), value);
    EXPECT_EQ(value_of(made, "main.in_array"), parts({value}));
    EXPECT_EQ(value_of(made, "main.in_case"), chosen(kOptionSome, {value}));
}

TEST(LowerAggregates, AReadOfAVoidFieldRunsItsDefaultAlone) {
    const Made made = made_one(std::string{kRows});
    EXPECT_EQ(calls_in(made, "main.gap"), (Strings{"main.Row.gap", "main.note"}));
    EXPECT_EQ(calls_in(made, "main.nested"), (Strings{"main.Row.gap", "main.note"}));
    EXPECT_EQ(calls_in(made, "main.given"), Strings{});
}

// What takes no default is stored once, however often the constant beside it is made.
TEST(LowerAggregates, ThePartsOfAConstantThatTakeNoDefaultAreStoredOnce) {
    const Made made = made_one("struct S { bytes: [u8; 3], n: u8 = 7 }\n"
                               "const c = S { bytes: [200, 201, 202] }\n"
                               "const list: [S; 2] = [c, S { bytes: [1, 2, 3], n: 9 }]\n"
                               "fn f() -> S { return c }\n"
                               "fn g() -> S { return c }\n"
                               "fn h() -> [S; 2] { return list }\n");
    EXPECT_EQ(reports(made), Strings{});
    const Value first = parts({bytes({200, 201, 202})->value, number(7)});
    EXPECT_EQ(value_of(made, "main.f"), first);
    EXPECT_EQ(value_of(made, "main.g"), first);
    EXPECT_EQ(value_of(made, "main.h"),
              parts({first, parts({bytes({1, 2, 3})->value, number(9)})}));
    const std::string text = printed(made);
    EXPECT_EQ(text.find("[200, 201, 202]"), text.rfind("[200, 201, 202]")) << text;
    EXPECT_FALSE(text.contains("const 200")) << text;
}

// The defaults of a part that a constant holds twice run once, and the second place is a copy.
TEST(LowerAggregates, APartThatAConstantHoldsTwiceIsMadeOnce) {
    const Made made = made_one("fn four() -> u8 { return 4 }\n"
                               "struct S { a: u8, n: u8 = four() }\n"
                               "const c = S { a: 1 }\n"
                               "const list: [S; 2] = [c, c]\n"
                               "fn f() -> [S; 2] { return list }\n");
    EXPECT_EQ(reports(made), Strings{});
    const Outcome outcome = run(made, "main.f", {});
    EXPECT_EQ(calls_of(outcome), (Strings{"main.f", "main.S.n", "main.four"}));
    EXPECT_EQ(value_of(made, "main.f"),
              parts({parts({number(1), number(4)}), parts({number(1), number(4)})}));
}

// The test of a case reads a part as well, and so do the patterns after it.
TEST(LowerAggregates, AMatchOnAPartOfAConstant) {
    const Made made = made_one("enum E { x, y }\n"
                               "struct S { e: E, o: Option<u8> = .some(four()), n: u8 = four() }\n"
                               "const c = S { e: .y }\n"
                               "fn four() -> u8 { return 4 }\n"
                               "fn f() -> u8 { return match c.e { .x => 1, .y => 2 } }\n"
                               "fn g() -> u8 { return match c.o { .some(v) => v, .none => 0 } }\n");
    const Outcome given = run(made, "main.f", {});
    EXPECT_EQ(end_of(made, given), "2");
    EXPECT_EQ(calls_of(given), (Strings{"main.f"}));
    const Outcome omitted = run(made, "main.g", {});
    EXPECT_EQ(end_of(made, omitted), "4");
    EXPECT_EQ(calls_of(omitted), (Strings{"main.g", "main.S.o", "main.four"}));
}

// A default that needs itself through a constant would never end.
TEST(LowerAggregates, ADefaultThatNeedsItselfThroughAConstantIsNotLowered) {
    constexpr std::string_view kWhat{"a constant whose omitted default uses the same constant"};
    const Made direct = made_one("const c = S { a: 1 }\n"
                                 "fn first() -> u8 { return c.n }\n"
                                 "struct S { a: u8, n: u8 = c.n }\n"
                                 "fn last(x: f32) { }\n");
    EXPECT_EQ(reports(direct),
              (Strings{left_out("c.n", kWhat), left_out("x", "a value of type f32")}));
    const Made far = made_one("const list: [S; 1] = [S { a: 1 }]\n"
                              "struct S { a: u8, n: u8 = helper() }\n"
                              "fn helper() -> u8 { return other(0) }\n"
                              "fn other(i: usize) -> u8 { return list[i].a }\n"
                              "fn again(n: u8) -> u8 {\n"
                              "    if n == 0 { return S { a: 3, n: 4 }.a }\n"
                              "    return again(n - 1)\n"
                              "}\n");
    EXPECT_EQ(reports(far), (Strings{left_out("list", kWhat)}));
    EXPECT_EQ(end_of(far, run(far, "main.again", {number(2)})), "3");
}

// A function that calls itself may use such a constant, as its default does not lead back.
TEST(LowerAggregates, ARecursiveFunctionMayUseAnOmittedDefault) {
    EXPECT_EQ(result_of("fn two() -> u8 { return 2 }\n"
                        "struct S { a: u8, n: u8 = two() }\n"
                        "const c = S { a: 1 }\n"
                        "fn f(n: u8) -> u8 {\n"
                        "    if n == 0 { return 0 }\n"
                        "    return c.n + f(n - 1)\n"
                        "}\n",
                        "main.f", {number(3)}),
              "6");
}

// The fields as they are written and then the defaults as they are declared, from the outer literal
// to the inner ones, and the elements from the left.
TEST(LowerAggregates, TheDefaultsOfAConstantRunFromTheLeft) {
    const Made made = made_one("fn one() -> u8 { return 1 }\n"
                               "fn two() -> u8 { return 2 }\n"
                               "struct A { x: u8, p: u8 = one(), q: u8 = two() }\n"
                               "struct B { x: u8, r: u8 = one() }\n"
                               "struct Both { a: A, b: B, c: u8 = two() }\n"
                               "const both = Both { b: B { x: 1 }, a: A { x: 2 } }\n"
                               "const same = Both { a: A { x: 3 }, b: B { x: 4 } }\n"
                               "const list: [Option<A>; 3] = [.some(A { x: 1 }), .some(A { q: 9, "
                               "x: 1 }), .none]\n"
                               "fn f() -> Both { return both }\n"
                               "fn g() -> [Option<A>; 3] { return list }\n"
                               "fn h() -> Both { return same }\n");
    const Outcome nested = run(made, "main.f", {});
    EXPECT_EQ(value_of(made, nested), parts({parts({number(2), number(1), number(2)}),
                                             parts({number(1), number(1)}), number(2)}));
    EXPECT_EQ(calls_of(nested), (Strings{"main.f", "main.B.r", "main.one", "main.A.p", "main.one",
                                         "main.A.q", "main.two", "main.Both.c", "main.two"}));
    EXPECT_EQ(calls_of(run(made, "main.h", {})),
              (Strings{"main.h", "main.A.p", "main.one", "main.A.q", "main.two", "main.B.r",
                       "main.one", "main.Both.c", "main.two"}));
    EXPECT_EQ(calls_of(run(made, "main.g", {})),
              (Strings{"main.g", "main.A.p", "main.one", "main.A.q", "main.two", "main.A.p",
                       "main.one"}));
}

// A constant is made where it is read, before what stands after it.
TEST(LowerAggregates, AConstantArgumentIsMadeInItsPlace) {
    const Made made = made_one("fn two() -> u8 { return 2 }\n"
                               "struct S { a: u8, n: u8 = two() }\n"
                               "const c = S { a: 1 }\n"
                               "fn add(s: S, t: u8) -> u8 { return s.n + t }\n"
                               "fn next() -> u8 { return 5 }\n"
                               "fn f() -> u8 { return add(c, next()) }\n");
    const Outcome outcome = run(made, "main.f", {});
    EXPECT_EQ(end_of(made, outcome), "7");
    EXPECT_EQ(calls_of(outcome),
              (Strings{"main.f", "main.S.n", "main.two", "main.next", "main.add"}));
}

// A part that takes a default is made where it is used, so a view of it would not be one of static
// data. A part with every field given is.
TEST(LowerAggregates, AViewOfAConstantWithAnOmittedDefaultIsNotLowered) {
    const Made made = made_one("struct S { n: u8 = 1, items: [u8; 2], more: [u8; 2] = [7, 8] }\n"
                               "const c = S { items: [1, 2] }\n"
                               "const rows: [S; 1] = [c]\n"
                               "fn all(a: [u8; 2]) -> View<u8> { return a }\n"
                               "fn whole() -> View<S> { return rows }\n"
                               "fn part() -> View<u8> { return c.more[1..] }\n"
                               "fn passed() -> View<u8> { return all(c.more) }\n"
                               "fn given() -> View<u8> { return all(c.items) }\n"
                               "fn cut() -> View<u8> { return c.items[1..] }\n"
                               "fn read() -> u8 { return c.items[1] + c.more[0] + rows[0].n }\n");
    constexpr std::string_view kWhat{"a view of a constant that leaves out the default of a field"};
    EXPECT_EQ(reports(made), (Strings{left_out("rows", kWhat), left_out("c.more[1..]", kWhat),
                                      left_out("all(c.more)", kWhat)}));
    EXPECT_EQ(end_of(made, run(made, "main.read", {})), "10");
    for (const std::string_view function : {"main.given", "main.cut"}) {
        const Value view = value_of(made, function);
        EXPECT_TRUE(std::get<Window>(view.data).base.storage->read_only) << function;
    }
}

// So is a view of what a pattern lends of such a part, also through a second pattern.
TEST(LowerAggregates, AViewOfAPayloadOfAnOmittedDefaultIsNotLowered) {
    const Made made =
        made_one("struct S { n: u8, o: Option<Option<[u8; 2]>> = .some(.some([7, 8])) }\n"
                 "const c = S { n: 1 }\n"
                 "const g = S { n: 1, o: .some(.some([5, 6])) }\n"
                 "fn all(a: [u8; 2]) -> View<u8> { return a }\n"
                 "fn cut() -> View<u8> => match c.o { .some(.some(a)) => a[1..], _ => [] }\n"
                 "fn passed() -> View<u8> => match c.o { .some(.some(b)) => all(b), _ => [] }\n"
                 "fn twice() -> View<u8> => match c.o {\n"
                 "    .some(d) => match d { .some(e) => e[..], .none => [] }\n    .none => []\n}\n"
                 "fn given() -> View<u8> => match g.o { .some(.some(a)) => a[..], _ => [] }\n"
                 "fn read() -> u8 => match c.o { .some(.some(a)) => a[1], _ => 0 }\n");
    constexpr std::string_view kWhat{"a view of a constant that leaves out the default of a field"};
    EXPECT_EQ(reports(made), (Strings{left_out("a[1..]", kWhat), left_out("all(b)", kWhat),
                                      left_out("e[..]", kWhat)}));
    EXPECT_EQ(end_of(made, run(made, "main.read", {})), "8");
    EXPECT_TRUE(std::get<Window>(value_of(made, "main.given").data).base.storage->read_only);
}

// And a call that may store such a view: it has an `edit` ViewMut of views beside the constant. The
// callee is not read, and the parameters may be in either order.
TEST(LowerAggregates, ACallThatMayStoreAViewOfAnOmittedDefaultIsNotLowered) {
    const Made made =
        made_one("struct S {\n"
                 "    n: u8, items: [u8; 2] = [7, 8], o: Option<[u8; 2]> = .some([7, 8])\n"
                 "    fn keep(edit w: ViewMut<View<u8>>) { w[0] = self.items[..] }\n"
                 "}\n"
                 "const c = S { n: 1 }\n"
                 "fn put(edit w: ViewMut<View<u8>>, a: [u8; 2]) { w[0] = a[..] }\n"
                 "fn late(a: [u8; 2], edit w: ViewMut<View<u8>>) { w[0] = a[..] }\n"
                 "fn some(edit w: ViewMut<Option<View<u8>>>, s: S) { w[0] = .some(s.items[..]) }\n"
                 "fn deep(edit w: ViewMut<ViewMut<View<u8>>>, a: [u8; 2]) { w[0][0] = a[..] }\n"
                 "fn part(edit w: ViewMut<View<u8>>) { put(edit w, c.items) }\n"
                 "fn lent(edit w: ViewMut<View<u8>>) {\n"
                 "    match c.o { .some(a) => put(edit w, a), .none => {} }\n"
                 "}\n"
                 "fn other(edit w: ViewMut<View<u8>>) { late(c.items, edit w) }\n"
                 "fn method(edit w: ViewMut<View<u8>>) { c.keep(edit w) }\n"
                 "fn whole(edit w: ViewMut<Option<View<u8>>>) { some(edit w, c) }\n"
                 "fn inner(edit w: ViewMut<ViewMut<View<u8>>>) { deep(edit w, c.items) }\n");
    constexpr std::string_view kWhat{"a view of a constant that leaves out the default of a field"};
    EXPECT_EQ(
        reports(made),
        (Strings{left_out("put(edit w, c.items)", kWhat), left_out("put(edit w, a)", kWhat),
                 left_out("late(c.items, edit w)", kWhat), left_out("c.keep(edit w)", kWhat),
                 left_out("some(edit w, c)", kWhat), left_out("deep(edit w, c.items)", kWhat)}));
}

// Not a call that stores no view of it: the constant gives every field, the argument is a copy, or
// no argument takes views.
TEST(LowerAggregates, ACallThatStoresNoViewOfAnOmittedDefaultIsLowered) {
    const Made made = made_one("struct S { n: u8, m: u8 = 3, items: [u8; 2] = [7, 8] }\n"
                               "const c = S { n: 1 }\n"
                               "const g = S { n: 1, items: [5, 6] }\n"
                               "fn put(edit w: ViewMut<View<u8>>, a: [u8; 2]) { w[0] = a[..] }\n"
                               "fn count(edit w: ViewMut<View<u8>>, n: u8) { }\n"
                               "fn look(w: View<View<u8>>, a: [u8; 2]) { }\n"
                               "fn fill(edit w: ViewMut<u8>, a: [u8; 2]) { w[0] = a[0] }\n"
                               "fn given(edit w: ViewMut<View<u8>>) { put(edit w, g.items) }\n"
                               "fn copied(edit w: ViewMut<View<u8>>) { count(edit w, c.m) }\n"
                               "fn read(w: View<View<u8>>) { look(w, c.items) }\n"
                               "fn bytes(edit w: ViewMut<u8>) { fill(edit w, c.items) }\n");
    EXPECT_EQ(reports(made), Strings{});
}

// A binding that a `match edit` lends may be given such a constant, which is made in it, and may be
// viewed. One that is a ViewMut of views may not store a view of the constant.
TEST(LowerAggregates, AConstantWithAnOmittedDefaultAndAMatchEdit) {
    constexpr std::string_view kShared{
        "struct S { n: u8, items: [u8; 2] = [7, 8], o: Option<[u8; 2]> = .some([7, 8]) }\n"
        "const c = S { n: 1 }\n"
        "fn slots(edit w: ViewMut<View<u8>>) -> Option<ViewMut<View<u8>>> => slots(edit w)\n"
        "fn put(edit w: ViewMut<View<u8>>, a: [u8; 2]) { w[0] = a[..] }\n"};
    const Made stored = made_one(std::format(
        "{}fn all(edit o: Option<S>) -> View<u8> from o {{\n"
        "    match edit o {{\n        .some(a) => {{\n            a = c\n"
        "            return a.items[..]\n        }}\n        .none => {{ return [] }}\n    }}\n}}\n"
        "fn f() -> u8 {{\n    var o: Option<S> = .some(S {{ n: 2, items: [1, 2] }})\n"
        "    let v = all(edit o)\n    return v[0] * 10 + v[1]\n}}\n",
        kShared));
    EXPECT_EQ(reports(stored), Strings{});
    EXPECT_EQ(end_of(stored, run(stored, "main.f", {})), "78");

    const Made viewed = made_one(
        std::format("{}fn call(edit w: ViewMut<View<u8>>) {{\n    var m = slots(edit w)\n"
                    "    match edit m {{ .some(v) => put(edit v, c.items), .none => {{}} }}\n}}\n"
                    "fn write(edit w: ViewMut<View<u8>>) {{\n    var m = slots(edit w)\n"
                    "    match edit m {{ .some(v) => {{ v[0] = c.items[..] }}, .none => {{}} }}\n"
                    "}}\n"
                    "fn both(edit w: ViewMut<View<u8>>) {{\n    var m = slots(edit w)\n"
                    "    match edit m {{\n        .some(v) => {{\n            match c.o {{\n"
                    "                .some(a) => put(edit v, a)\n                .none => {{}}\n"
                    "            }}\n        }}\n        .none => {{}}\n    }}\n}}\n",
                    kShared));
    constexpr std::string_view kWhat{"a view of a constant that leaves out the default of a field"};
    EXPECT_EQ(reports(viewed),
              (Strings{left_out("put(edit v, c.items)", kWhat), left_out("c.items[..]", kWhat),
                       left_out("put(edit v, a)", kWhat)}));
}

// ----- Types -----

TEST(LowerAggregates, TheTypesAreInSourceOrder) {
    const names_fixture::Module a{.path = "a",
                                  .text = "pub struct Late { pub e: Early, pub n: Option<u8> }\n"
                                          "pub enum Early { one, two(u16) }\n"};
    const names_fixture::Module b{.path = "b",
                                  .text = "import a\n"
                                          "struct Mine { l: a.Late }\n"
                                          "fn f(m: Mine) -> bool { return true }\n"};
    const std::string text = printed(made({a, b}));
    EXPECT_EQ(printed(made({b, a})), text);
    EXPECT_TRUE(text.starts_with("struct a.Late { e: a.Early, n: Option<u8> }\n"
                                 "struct b.Mine { l: a.Late }\n"
                                 "enum a.Early { one, two(u16) }\n"
                                 "enum Option<u8> { some(u8), none }\n"))
        << text;
}

// A type may hold itself through a Vec, and then every type that it leads to is found.
TEST(LowerAggregates, TypesThatHoldThemselves) {
    const Made made = made_one("struct Node { children: Vec<Node>, more: Option<Vec<Node>> }\n"
                               "struct Bad { others: Vec<Bad>, x: f64 }\n"
                               "struct Uses { bad: Vec<Bad> }\n"
                               "fn f(n: Node) { }\n"
                               "fn g(u: Uses) { }\n"
                               "fn h() -> u8 { return 1 }\n");
    EXPECT_EQ(reports(made), Strings{left_out("u", "a value of type Uses")});
    const std::string text = printed(made);
    EXPECT_TRUE(text.starts_with(
        "struct main.Node { children: Vec<main.Node>, more: Option<Vec<main.Node>> }\n"
        "enum Option<Vec<main.Node>> { some(Vec<main.Node>), none }\n"))
        << text;
    EXPECT_EQ(end_of(made, run(made, "main.h", {})), "1");
}

// The text of a long type is cut, and its name in the IR is still its own.
TEST(LowerAggregates, LongTypesHaveNamesOfTheirOwn) {
    std::string before;
    std::string after;
    for (int at = 0; at < 40; ++at) {
        before += "Option<";
        after += '>';
    }
    const Made made =
        made_one(std::format("fn f(a: {0}u8{1}, b: {0}u16{1}) {{ }}\n", before, after));
    Strings names = made.lowered.module.enums | std::views::transform(&nex::ir::Enum::name) |
                    std::ranges::to<std::vector>();
    EXPECT_EQ(names.size(), 80U);
    std::ranges::sort(names);
    EXPECT_EQ(std::ranges::adjacent_find(names), names.end());
}

// Structs that hold one another are found with no recursion.
TEST(LowerAggregates, ADeepStruct) {
    constexpr int kDepth = 5'000;
    std::string source = "struct A0 { x: u8 }\n";
    for (int at = 1; at <= kDepth; ++at) {
        source += std::format("struct A{} {{ inner: A{} }}\n", at, at - 1);
    }
    source += std::format("fn f(a: A{}) {{ }}\n", kDepth);
    const Made made = made_one(std::move(source));
    EXPECT_EQ(reports(made), Strings{});
    EXPECT_EQ(made.lowered.module.structs.size(), std::size_t{kDepth} + 1);
}

// A part of void has no value. The other parts keep their places.
TEST(LowerAggregates, PartsOfVoid) {
    const Made made =
        made_one("fn nothing() { }\n"
                 "struct S { a: u8, gap: void, b: u8 }\n"
                 "enum E { of(void, u8), none }\n"
                 "fn f() -> u8 {\n"
                 "    let s = S { a: 1, gap: nothing(), b: 2 }\n"
                 "    let e = E.of(nothing(), 5)\n"
                 "    return match e { .of(_, x) => s.b * 10 + x, .none => 0 }\n"
                 "}\n"
                 "fn second(x: void, take s: S) -> u8 { return s.b }\n"
                 "fn h() -> u8 { return second(nothing(), S { b: 8, a: 7, gap: nothing() }) }\n"
                 "fn g() -> usize {\n"
                 "    let all = [nothing(), nothing()]\n"
                 "    return all.len\n"
                 "}\n");
    EXPECT_EQ(end_of(made, run(made, "main.f", {})), "25");
    EXPECT_EQ(end_of(made, run(made, "main.h", {})), "8");
    EXPECT_EQ(reports(made), (Strings{left_out("all", "a value of type [void; 2]")}));
}

// ----- What is not lowered -----

TEST(LowerAggregates, AGenericStructIsNotLowered) {
    const Made made =
        made_one("struct Box<T> { value: T, n: u8 = 1 }\n"
                 "fn f() -> u8 {\n    let b = Box { value: true }\n    return b.n\n}\n");
    EXPECT_EQ(reports(made), (Strings{left_out("n", "the default of a field of a generic struct"),
                                      left_out("b", "a value of type Box<bool>")}));
}

// ADR 0044: `?` through a `from` case is lowered as the catch that throws the case is.
TEST(LowerAggregates, AWrappedErrorIsLoweredAsACatchThatThrowsTheCase) {
    constexpr std::string_view kDecls{"enum Io { failed, code(u8) }\n"
                                      "enum E { io(from Io), other }\n"
                                      "fn open(n: u8) -> u8 throws(Io) {\n"
                                      "    if n == 0 { return 7 }\n"
                                      "    throw .code(n)\n"
                                      "}\n"
                                      "fn seen(n: u8) -> u8 {\n"
                                      "    return run(n) catch |e| match e {\n"
                                      "        .io(.code(c)) => c + 100,\n"
                                      "        _ => 0,\n"
                                      "    }\n"
                                      "}\n"};
    const std::string wrapped =
        std::format("{}fn run(n: u8) -> u8 throws(E) {{ return open(n)? }}\n", kDecls);
    EXPECT_EQ(lower_fixture::result_of(wrapped, "main.seen", {number(0)}), "7");
    EXPECT_EQ(lower_fixture::result_of(wrapped, "main.seen", {number(3)}), "103");
    // The case is built in the payload of the result, as `throw .io(e)` in a catch builds it.
    const std::string caught = std::format(
        "{}fn run(n: u8) -> u8 throws(E) {{ return open(n) catch |e| {{ throw .io(e) }} }}\n",
        kDecls);
    EXPECT_EQ(body_of(made_one(wrapped), "fn main.run"),
              (Strings{"%2 = copy %0", "%3 = call main.open(%2)", "%4 = copy %3.ok.0",
                       "%1 = aggregate Result<u8, main.E>.ok(%4)", "%5 = move %3.err.0",
                       "%1.err.0 = aggregate main.E.io(%5)", "set_case %1 .err"}));
    EXPECT_EQ(lower_fixture::result_of(caught, "main.seen", {number(3)}), "103");
}

}  // namespace
