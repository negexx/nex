// Vec, get and expect (slice 9 spec, IR-PARTS for Vec and IR-TRAP no_capacity). A program
// runs in the interpreter, and its value and events are compared with what
// docs/reference.md says, worked out by hand: Take arguments of failing calls, Cleanup order,
// Bounds-checked indexing and get, and Tests and diagnostics.
#include "ir/eval.hpp"
#include "ir/fakes.hpp"
#include "ir/ir.hpp"
#include "lower_fixture.hpp"
#include "repo_root.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <format>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

using lower_fixture::Made;
using lower_fixture::made_one;
using lower_fixture::reports;
using nex::ir::kOptionNone;
using nex::ir::kOptionSome;
using nex::ir::kResultErr;
using nex::ir::kResultOk;
using nex::ir::eval::allocator;
using nex::ir::eval::chosen;
using nex::ir::eval::file;
using nex::ir::eval::number;
using nex::ir::eval::Outcome;
using nex::ir::eval::parts;
using nex::ir::eval::reference_to;
using nex::ir::eval::Script;
using nex::ir::eval::Storage;
using nex::ir::eval::store;
using nex::ir::eval::Value;
using nex::ir::eval::vec;
using nex::ir::eval::view_of;
using Strings = std::vector<std::string>;

constexpr std::string_view kHelpers{
    "import std.fs.{File, IoError}\n"
    "struct Two { x: File, y: File }\n"
    "enum Fault { lost(File), other }\n"
    "fn open(name: str) -> File throws(IoError) { return File.open(name)? }\n"
    "fn lose(take file: File) -> File throws(Fault) { throw .lost(file) }\n"
    "fn give(take file: File) -> File throws(Fault) { return file }\n"
    "fn touch(file: File) { }\n"};

[[nodiscard]] Made lowered(std::string_view program) {
    Made made = made_one(std::format("{}{}", kHelpers, program));
    EXPECT_EQ(reports(made), Strings{});
    return made;
}

// The events after the entry of the function that runs, such as "cleaned 1 a". The calls of open
// say nothing new.
[[nodiscard]] Strings events_of(const Outcome& outcome) {
    Strings events;
    for (const nex::ir::eval::Event& event : outcome.events) {
        events.push_back(nex::ir::eval::to_string(event));
    }
    if (!events.empty()) {
        events.erase(events.begin());
    }
    std::erase(events, "called main.open");
    return events;
}

// The value of a run that ends in one; an empty one, with a failure, for any other end.
[[nodiscard]] Value value_of(const Made& made, const Outcome& outcome) {
    const auto* value = std::get_if<Value>(&outcome.end);
    if (value == nullptr) {
        ADD_FAILURE() << lower_fixture::end_of(made, outcome);
        return {};
    }
    return *value;
}

[[nodiscard]] Outcome run(const Made& made, std::vector<Value> arguments,
                          const Script& script = {}) {
    return lower_fixture::run(made, "main.f", std::move(arguments), script);
}

[[nodiscard]] Script failing_allocation(std::uint32_t allocation) {
    return {.failing_allocations = {allocation}};
}

[[nodiscard]] Value done() { return chosen(kResultOk); }

[[nodiscard]] Value failed() { return chosen(kResultErr, {chosen(0)}); }

[[nodiscard]] Value some(std::uint64_t value) { return chosen(kOptionSome, {number(value)}); }

[[nodiscard]] Value none() { return chosen(kOptionNone); }

[[nodiscard]] Value bytes(const std::vector<std::uint64_t>& of) {
    std::vector<Value> values;
    values.reserve(of.size());
    for (const std::uint64_t byte : of) {
        values.push_back(number(byte));
    }
    return parts(std::move(values));
}

// The lines of the function in the text of the module.
[[nodiscard]] std::string printed(const Made& made, std::string_view function) {
    const std::string all = nex::ir::print(made.lowered.module);
    const std::size_t from = all.find(std::format("\nfn {}(", function));
    if (from == std::string::npos) {
        ADD_FAILURE() << function << " is not in the text";
        return {};
    }
    return all.substr(from + 1, all.find("\nfn ", from + 1) - from);
}

// ----- push -----

// The value is taken also where the push fails: the callee cleans it up, once, and what was pushed
// before stays in the Vec.
TEST(LowerBuiltins, APushTakesItsValueAlsoWhereItFails) {
    const Made made = lowered("fn f(edit files: Vec<File>, take first: File, take second: File)"
                              " throws(AllocError) {\n"
                              "    files.push(take first)?\n"
                              "    files.push(take second)?\n"
                              "}\n");

    struct Row {
        Script script;
        Value result;
        Strings events;
        std::vector<Value> kept;
    };

    const std::vector<Row> rows{
        {.script = {},
         .result = done(),
         .events = {"allocated 0 provider 0 size 8 align 8",
                    "allocated 1 provider 0 size 16 align 8",
                    "released 0 provider 0 size 8 align 8"},
         .kept = {file(1, "first"), file(2, "second")}},
        // second is a parameter that is still held.
        {.script = failing_allocation(0),
         .result = failed(),
         .events = {"cleaned 1 first", "cleaned 2 second"},
         .kept = {}},
        {.script = failing_allocation(1),
         .result = failed(),
         .events = {"allocated 0 provider 0 size 8 align 8", "cleaned 2 second"},
         .kept = {file(1, "first")}},
    };
    for (const Row& row : rows) {
        const std::shared_ptr<Storage> files = store(vec(0));
        const Outcome outcome =
            run(made, {reference_to(files), file(1, "first"), file(2, "second")}, row.script);
        EXPECT_EQ(value_of(made, outcome), row.result);
        EXPECT_EQ(events_of(outcome), row.events);
        EXPECT_EQ(files->value, vec(0, row.kept));
    }
}

TEST(LowerBuiltins, TheResultOfAPushIsHandledInEveryWay) {
    for (const std::string_view push :
         {"files.push(take file) catch { }", "_ = files.push(take file)",
          "match files.push(take file) { .ok() => { }, .err(_) => { } }"}) {
        const Made made =
            lowered(std::format("fn f(edit files: Vec<File>, take file: File, "
                                "take other: File) {{\n    {}\n    touch(other)\n}}\n",
                                push));
        const std::shared_ptr<Storage> files = store(vec(0));
        const auto arguments = [&files] {
            return std::vector{reference_to(files), file(1, "a"), file(2, "b")};
        };
        EXPECT_EQ(events_of(run(made, arguments(), failing_allocation(0))),
                  (Strings{"cleaned 1 a", "called main.touch", "cleaned 2 b"}))
            << push;
        EXPECT_EQ(files->value, vec(0)) << push;
        EXPECT_EQ(
            events_of(run(made, arguments())),
            (Strings{"allocated 0 provider 0 size 8 align 8", "called main.touch", "cleaned 2 b"}))
            << push;
        EXPECT_EQ(files->value, vec(0, {file(1, "a")})) << push;
    }
}

TEST(LowerBuiltins, ACopyValueStaysUsableAfterAPush) {
    const Made made = lowered("fn f(edit out: Vec<u8>, x: u8) -> u8 throws(AllocError) {\n"
                              "    out.push(x)?\n"
                              "    out.push(7)?\n"
                              "    return x\n"
                              "}\n");
    const std::shared_ptr<Storage> out = store(vec(0, {number(1)}));
    EXPECT_EQ(value_of(made, run(made, {reference_to(out), number(5)})),
              chosen(kResultOk, {number(5)}));
    // The second push doubles the two slots, of which one is spare.
    EXPECT_EQ(out->value, vec(0, {number(1), number(5), number(7)}, 1));
}

// An argument that fails after the others are made leaves nothing pushed.
TEST(LowerBuiltins, APushOfAFreshValue) {
    const Made made = lowered("fn f(edit pairs: Vec<Two>) throws(IoError) {\n"
                              "    _ = pairs.push(Two { x: open(\"x\")?, y: open(\"y\")? })\n"
                              "}\n");
    const std::shared_ptr<Storage> pairs = store(vec(0));
    EXPECT_EQ(events_of(run(made, {reference_to(pairs)}, {.failing_opens = {1}})),
              (Strings{"opened 1 x", "cleaned 1 x"}));
    EXPECT_EQ(events_of(run(made, {reference_to(pairs)}, failing_allocation(0))),
              (Strings{"opened 1 x", "opened 2 y", "cleaned 2 y", "cleaned 1 x"}));
    EXPECT_EQ(pairs->value, vec(0));
    EXPECT_EQ(events_of(run(made, {reference_to(pairs)})),
              (Strings{"opened 1 x", "opened 2 y", "allocated 0 provider 0 size 16 align 8"}));
    EXPECT_EQ(pairs->value, vec(0, {parts({file(1, "x"), file(2, "y")})}));
}

// ----- reserve and push_reserved -----

TEST(LowerBuiltins, AReserveMakesRoomForPushesThatCannotFail) {
    const Made made = lowered("fn f(edit files: Vec<File>, take a: File, take b: File)"
                              " throws(AllocError) {\n"
                              "    files.reserve(2)?\n"
                              "    files.push_reserved(take a)\n"
                              "    files.push_reserved(take b)\n"
                              "}\n");
    const std::shared_ptr<Storage> files = store(vec(0));
    const auto arguments = [&files] {
        return std::vector{reference_to(files), file(1, "a"), file(2, "b")};
    };
    const Outcome refused = run(made, arguments(), failing_allocation(0));
    EXPECT_EQ(value_of(made, refused), failed());
    EXPECT_EQ(events_of(refused), (Strings{"cleaned 2 b", "cleaned 1 a"}));
    EXPECT_EQ(files->value, vec(0));
    const Outcome outcome = run(made, arguments());
    EXPECT_EQ(value_of(made, outcome), done());
    EXPECT_EQ(events_of(outcome), Strings{"allocated 0 provider 0 size 16 align 8"});
    EXPECT_EQ(files->value, vec(0, {file(1, "a"), file(2, "b")}));
}

// No cleanup follows the trap: not of the value, of the other parameter or of the local.
TEST(LowerBuiltins, APushReservedWithoutCapacityTraps) {
    const Made made = lowered("fn f(edit files: Vec<File>, take a: File, take b: File) {\n"
                              "    let held = b\n"
                              "    files.push_reserved(take a)\n"
                              "    touch(held)\n"
                              "}\n");
    const auto run_with = [&made](std::uint64_t spare) {
        return run(
            made, {reference_to(store(vec(0, {file(3, "c")}, spare))), file(1, "a"), file(2, "b")});
    };
    EXPECT_EQ(lower_fixture::end_of(made, run_with(0)),
              "trap no capacity at 'files.push_reserved(take a)'");
    EXPECT_EQ(events_of(run_with(0)), Strings{});
    EXPECT_EQ(events_of(run_with(1)), (Strings{"called main.touch", "cleaned 2 b"}));
}

// ----- clear and the cleanup of a Vec -----

TEST(LowerBuiltins, AClearCleansTheElementsFromTheLastAndKeepsTheRoom) {
    const Made made = lowered("fn f(edit pairs: Vec<Two>, take next: Two) throws(AllocError) {\n"
                              "    pairs.clear()\n"
                              "    pairs.push(take next)?\n"
                              "}\n");
    const std::shared_ptr<Storage> pairs =
        store(vec(0, {parts({file(1, "a"), file(2, "b")}), parts({file(3, "c"), file(4, "d")})}));
    const Outcome outcome = run(made, {reference_to(pairs), parts({file(5, "e"), file(6, "f")})});
    EXPECT_EQ(value_of(made, outcome), done());
    EXPECT_EQ(events_of(outcome),
              (Strings{"cleaned 4 d", "cleaned 3 c", "cleaned 2 b", "cleaned 1 a"}));
    EXPECT_EQ(pairs->value, vec(0, {parts({file(5, "e"), file(6, "f")})}, 1));
}

TEST(LowerBuiltins, AVecThatIsAPartIsClearedWhereItIs) {
    const Made made = lowered("struct S {\n"
                              "    n: u8\n"
                              "    files: Vec<File>\n"
                              "    edit fn reset() { files.clear() }\n"
                              "}\n"
                              "fn f(edit s: S, edit rows: Vec<Vec<File>>, i: usize) {\n"
                              "    s.reset()\n"
                              "    rows[i].clear()\n"
                              "}\n");
    const std::shared_ptr<Storage> whole = store(parts({number(9), vec(0, {file(1, "a")})}));
    const std::shared_ptr<Storage> rows =
        store(vec(2, {vec(3, {file(4, "b")}), vec(5, {file(6, "c")})}));
    EXPECT_EQ(events_of(run(made, {reference_to(whole), reference_to(rows), number(1)})),
              (Strings{"called main.S.reset", "cleaned 1 a", "cleaned 6 c"}));
    EXPECT_EQ(whole->value, parts({number(9), vec(0, {}, 1)}));
    EXPECT_EQ(rows->value, vec(2, {vec(3, {file(4, "b")}), vec(5, {}, 1)}));
}

// The memory goes after the elements, and an inner Vec is an element.
TEST(LowerBuiltins, AVecIsCleanedAfterItsElementsFromTheLast) {
    const Made made = lowered("fn f(take rows: Vec<Vec<File>>, take file: File)"
                              " throws(AllocError) {\n"
                              "    rows[0].push(take file)?\n"
                              "}\n");
    const auto arguments = [] {
        return std::vector{vec(0, {vec(1, {file(2, "a")}), vec(3, {file(4, "b")})}), file(5, "c")};
    };
    EXPECT_EQ(
        events_of(run(made, arguments())),
        (Strings{"allocated 3 provider 0 size 16 align 8", "released 1 provider 0 size 8 align 8",
                 "cleaned 4 b", "released 2 provider 0 size 8 align 8", "cleaned 3 Vec",
                 "cleaned 5 c", "cleaned 2 a", "released 3 provider 0 size 16 align 8",
                 "cleaned 1 Vec", "released 0 provider 0 size 64 align 8", "cleaned 0 Vec"}));
    EXPECT_EQ(events_of(run(made, arguments(), failing_allocation(0))),
              (Strings{"cleaned 5 c", "cleaned 4 b", "released 2 provider 0 size 8 align 8",
                       "cleaned 3 Vec", "cleaned 2 a", "released 1 provider 0 size 8 align 8",
                       "cleaned 1 Vec", "released 0 provider 0 size 64 align 8", "cleaned 0 Vec"}));
}

// ----- Allocator and the operations of a Vec (ADR 0050, rows 19 to 21) -----

// A Vec of bytes of that provider.
[[nodiscard]] Value byte_vec(std::uint32_t resource, const std::vector<std::uint64_t>& of,
                             std::uint64_t spare = 0, std::uint32_t provider = 0) {
    std::vector<Value> elements;
    elements.reserve(of.size());
    for (const std::uint64_t byte : of) {
        elements.push_back(number(byte));
    }
    Value made = vec(resource, std::move(elements), spare);
    std::get<nex::ir::eval::FakeVec>(made.data).provider = provider;
    return made;
}

TEST(LowerBuiltins, AVecIsMadeWithItsAllocator) {
    const Made made = lowered("fn heap() -> Vec<u8> { return Vec.new() }\n"
                              "fn given(mem: Allocator) -> Vec<u8> => Vec.new_in(mem)\n"
                              "fn another(v: Vec<u8>) -> Vec<u8> => Vec.new_in(v.allocator())\n"
                              "fn asked() -> Allocator => Allocator.heap()\n");
    const auto ran = [&made](std::string_view function, std::vector<Value> arguments) {
        return value_of(made, lower_fixture::run(made, function, std::move(arguments)));
    };
    EXPECT_EQ(ran("main.heap", {}), byte_vec(0, {}));
    EXPECT_EQ(ran("main.given", {reference_to(store(allocator(2)))}), byte_vec(0, {}, 0, 2));
    EXPECT_EQ(ran("main.another", {reference_to(store(byte_vec(4, {}, 0, 3)))}),
              byte_vec(5, {}, 0, 3));
    EXPECT_EQ(ran("main.asked", {}), allocator(0));
    // Vec.new() is the heap allocator and then a Vec made with it.
    const std::string heap = printed(made, "main.heap");
    EXPECT_TRUE(heap.contains("call_builtin allocator_heap()")) << heap;
    EXPECT_TRUE(heap.contains("call_builtin vec_new(")) << heap;
}

TEST(LowerBuiltins, ACloneCopiesThroughTheAllocatorThatItIsGiven) {
    const Made made = lowered("fn f(v: Vec<u8>, mem: Allocator) -> Vec<u8> throws(AllocError) {\n"
                              "    return v.clone(mem)?\n"
                              "}\n");
    const std::shared_ptr<Storage> source = store(byte_vec(0, {7, 8}, 3));
    const Outcome outcome = run(made, {reference_to(source), reference_to(store(allocator(2)))});
    EXPECT_EQ(value_of(made, outcome), chosen(kResultOk, {byte_vec(1, {7, 8}, 0, 2)}));
    EXPECT_EQ(source->value, byte_vec(0, {7, 8}, 3));
    EXPECT_EQ(events_of(outcome), Strings{"allocated 1 provider 2 size 2 align 1"});
}

TEST(LowerBuiltins, InsertRemoveAndPopMoveTheElements) {
    const Made made = lowered("fn f(edit v: Vec<u8>, x: u8) -> u8 throws(AllocError) {\n"
                              "    v.insert(v.len, x)?\n"
                              "    v.insert(0, 1)?\n"
                              "    return v.remove(1)\n"
                              "}\n"
                              "fn last(edit v: Vec<u8>) -> Option<u8> => v.pop()\n");
    const std::shared_ptr<Storage> bytes_held = store(byte_vec(0, {10, 20}));
    EXPECT_EQ(value_of(made, run(made, {reference_to(bytes_held), number(30)})),
              chosen(kResultOk, {number(10)}));
    EXPECT_EQ(bytes_held->value, byte_vec(0, {1, 20, 30}, 1));
    const auto pop = [&made](const std::shared_ptr<Storage>& of) {
        return value_of(made, lower_fixture::run(made, "main.last", {reference_to(of)}));
    };
    EXPECT_EQ(pop(bytes_held), some(30));
    EXPECT_EQ(bytes_held->value, byte_vec(0, {1, 20}, 2));
    EXPECT_EQ(pop(store(byte_vec(0, {}))), none());
}

// The value that an insert takes is cleaned up once where it fails, and an index that is past the
// elements traps.
TEST(LowerBuiltins, AnInsertTakesItsValueAlsoWhereItFails) {
    const Made made = lowered("fn f(edit files: Vec<File>, i: usize, take a: File, take b: File)"
                              " throws(AllocError) {\n"
                              "    files.insert(i, take a)?\n"
                              "    touch(b)\n"
                              "}\n"
                              "fn g(edit files: Vec<File>, i: usize) -> File {\n"
                              "    return files.remove(i)\n"
                              "}\n");
    const std::shared_ptr<Storage> files = store(vec(0));
    const auto inserted = [&](std::uint64_t index, const Script& script) {
        return run(made, {reference_to(files), number(index), file(1, "a"), file(2, "b")}, script);
    };
    const Outcome failed_one = inserted(0, failing_allocation(0));
    EXPECT_EQ(value_of(made, failed_one), failed());
    EXPECT_EQ(events_of(failed_one), (Strings{"cleaned 1 a", "cleaned 2 b"}));
    EXPECT_EQ(files->value, vec(0));
    EXPECT_EQ(lower_fixture::end_of(made, inserted(1, {})),
              "trap index at 'files.insert(i, take a)'");
    EXPECT_EQ(events_of(inserted(1, {})), Strings{});
    EXPECT_EQ(lower_fixture::end_of(
                  made, lower_fixture::run(made, "main.g", {reference_to(files), number(0)})),
              "trap index at 'files.remove(i)'");
}

TEST(LowerBuiltins, AnExtendCopiesAVecAnArrayASliceOrAView) {
    const Made made =
        lowered("fn f(edit out: Vec<u8>, more: Vec<u8>, part: View<u8>) throws(AllocError) {\n"
                "    let fixed: [u8; 2] = [3, 4]\n"
                "    out.extend(more)?\n"
                "    out.extend(fixed)?\n"
                "    out.extend(fixed[1..])?\n"
                "    out.extend(part)?\n"
                "}\n");
    const std::shared_ptr<Storage> out = store(byte_vec(0, {}));
    const Outcome outcome = run(made, {reference_to(out), reference_to(store(byte_vec(1, {1, 2}))),
                                       view_of(store(bytes({5})))});
    EXPECT_EQ(value_of(made, outcome), done());
    // 2 slots, then 4, then 8, of which 6 are held.
    EXPECT_EQ(out->value, byte_vec(0, {1, 2, 3, 4, 4, 5}, 2));
}

// ----- get -----

TEST(LowerBuiltins, AGetReadsAnElementOrNone) {
    struct Row {
        std::string_view type;
        Value (*lent)(const std::shared_ptr<Storage>&);
        Value of;
    };

    const auto by_view = [](const std::shared_ptr<Storage>& of) { return view_of(of); };
    const auto by_reference = [](const std::shared_ptr<Storage>& of) { return reference_to(of); };
    const std::vector<Row> rows{
        {.type = "View<u8>", .lent = by_view, .of = bytes({10, 20, 30})},
        {.type = "[u8; 3]", .lent = by_reference, .of = bytes({10, 20, 30})},
        {.type = "Vec<u8>",
         .lent = by_reference,
         .of = vec(0, {number(10), number(20), number(30)}, 5)},
    };
    for (const Row& row : rows) {
        const Made made = lowered(
            std::format("fn f(v: {}, i: usize) -> Option<u8> {{ return v.get(i) }}\n", row.type));
        const Value lent = row.lent(store(row.of));
        const auto get = [&](std::uint64_t index) {
            return value_of(made, run(made, {lent, number(index)}));
        };
        EXPECT_EQ(get(0), some(10)) << row.type;
        EXPECT_EQ(get(2), some(30)) << row.type;
        EXPECT_EQ(get(3), none()) << row.type;
        EXPECT_EQ(get(18446744073709551615U), none()) << row.type;
    }
}

TEST(LowerBuiltins, AGetOfWhatIsNoParameter) {
    const Made made =
        lowered("const table: [u8; 3] = [4, 5, 6]\n"
                "fn seven() -> u8 => 7\n"
                "struct S { n: u8, bytes: [u8; 2] = [seven(), 8] }\n"
                "const left_out: S = S { n: 1 }\n"
                "fn three() -> [u8; 3] => [1, 2, 3]\n"
                "fn of(o: Option<u8>) -> u8 => match o { .some(x) => x, .none => 0 }\n"
                "fn constant(i: usize) -> u8 => of(table.get(i))\n"
                "fn temporary(i: usize) -> u8 => of(three().get(i))\n"
                "fn field(s: S, i: usize) -> u8 => of(s.bytes.get(i))\n"
                "fn cut(v: View<u8>, i: usize) -> u8 => of(v[1..].get(i))\n"
                "fn omitted(i: usize) -> u8 => of(left_out.bytes.get(i))\n");

    struct Row {
        std::string_view function;
        std::vector<Value> arguments;
        std::uint64_t result;
    };

    const std::vector<Row> rows{
        {.function = "main.constant", .arguments = {number(1)}, .result = 5},
        {.function = "main.constant", .arguments = {number(3)}, .result = 0},
        {.function = "main.temporary", .arguments = {number(2)}, .result = 3},
        {.function = "main.field",
         .arguments = {reference_to(store(parts({number(1), bytes({8, 9})}))), number(1)},
         .result = 9},
        {.function = "main.cut",
         .arguments = {view_of(store(bytes({8, 9}))), number(0)},
         .result = 9},
        {.function = "main.cut",
         .arguments = {view_of(store(bytes({8, 9}))), number(1)},
         .result = 0},
        {.function = "main.omitted", .arguments = {number(0)}, .result = 7},
    };
    for (const auto& [function, arguments, result] : rows) {
        EXPECT_EQ(value_of(made, lower_fixture::run(made, function, arguments)), number(result))
            << function;
    }
}

// ----- The result -----

// What return gives directly is built in the result, slot %1, and under throws in its payload.
TEST(LowerBuiltins, AReturnedBuiltinIsBuiltInTheResult) {
    const Made made = lowered("enum E { bad }\n"
                              "fn plain(v: View<u8>) -> Option<u8> { return v.get(0) }\n"
                              "fn f(v: View<u8>) -> Option<u8> throws(E) { return v.get(0) }\n");
    const std::string plain = printed(made, "main.plain");
    EXPECT_TRUE(plain.contains("  %1 = call_builtin get(")) << plain;
    EXPECT_FALSE(plain.contains("move")) << plain;
    const std::string wrapped = printed(made, "main.f");
    EXPECT_TRUE(wrapped.contains("  %1.ok.0 = call_builtin get(")) << wrapped;
    EXPECT_FALSE(wrapped.contains("move")) << wrapped;
    EXPECT_EQ(value_of(made, run(made, {view_of(store(bytes({6})))})),
              chosen(kResultOk, {some(6)}));
}

// ----- expect -----

[[nodiscard]] Outcome run_test(const Made& made, std::string_view name, const Script& script = {}) {
    return lower_fixture::run(made, std::format("\"{}\"", name), {}, script);
}

TEST(LowerBuiltins, TheTestsOfThePayloadDecoderPass) {
    const std::ifstream input{nex_test::repo_root() / "tests" / "conformance" / "pass" /
                              "payload_decoder.nex"};
    std::ostringstream contents;
    contents << input.rdbuf();
    const Made made = made_one(contents.str());
    EXPECT_EQ(reports(made), Strings{});
    for (const std::string_view name : {"empty input", "empty payload"}) {
        const Outcome outcome = run_test(made, name);
        EXPECT_EQ(lower_fixture::end_of(made, outcome), "nothing") << name;
        EXPECT_EQ(events_of(outcome), Strings{"called main.payload"}) << name;
        EXPECT_EQ(outcome.failures.size(), 0U) << name;
    }
}

// Each failure is counted, and what comes after it still runs.
TEST(LowerBuiltins, AFailedExpectationIsRecordedAndTheTestGoesOn) {
    const Made made = lowered("enum E { low, high }\n"
                              "fn check(x: u8) -> u8 throws(E) {\n"
                              "    if x < 10 { throw .low }\n"
                              "    if x > 20 { throw .high }\n"
                              "    return x\n"
                              "}\n"
                              "fn last() { }\n"
                              "const wanted: E = .low\n"
                              "test \"met\" {\n"
                              "    expect.equal(check(15)?, 15)\n"
                              "    expect.equal(check(15)? > 3, true)\n"
                              "    expect.error(check(1), .low)\n"
                              "    expect.error(check(1), wanted)\n"
                              "    expect.error(check(21), .high)\n"
                              "    last()\n"
                              "}\n"
                              "test \"not met\" {\n"
                              "    expect.equal(check(15)?, 16)\n"
                              "    expect.equal(check(15)? > 3, false)\n"
                              "    expect.error(check(1), .high)\n"
                              "    expect.error(check(15), .low)\n"
                              "    last()\n"
                              "}\n"
                              "test \"left early\" {\n"
                              "    expect.equal(check(15)?, 16)\n"
                              "    expect.equal(check(1)?, 1)\n"
                              "    last()\n"
                              "}\n");
    const auto failures = [&made](std::string_view name, bool ends) {
        const Outcome outcome = run_test(made, name);
        EXPECT_EQ(lower_fixture::end_of(made, outcome), "nothing") << name;
        EXPECT_EQ(lower_fixture::calls_of(outcome).back() == "main.last", ends) << name;
        return outcome.failures.size();
    };
    EXPECT_EQ(failures("met", true), 0U);
    EXPECT_EQ(failures("not met", true), 4U);
    // The error that is passed on fails the test too, and ends it.
    EXPECT_EQ(failures("left early", false), 2U);
}

// Each failure has its call and the values that it compared, or the error that ended the test.
TEST(LowerBuiltins, AFailureRecordsItsSiteAndValues) {
    const Made made = lowered("enum E { low, odd(u8) }\n"
                              "fn check(x: u8) -> u8 throws(E) {\n"
                              "    if x % 2 == 1 { throw .odd(x) }\n"
                              "    return x\n"
                              "}\n"
                              "test \"t\" {\n"
                              "    expect.equal(check(4)?, 4)\n"
                              "    expect.equal(check(4)?, 5)\n"
                              "    expect.error(check(6), .low)\n"
                              "    expect.error(check(7), .odd(8))\n"
                              "    expect.equal(check(9)?, 9)\n"
                              "}\n");
    const Outcome outcome = run_test(made, "t");
    EXPECT_EQ(lower_fixture::failures_of(made, outcome),
              (Strings{"expect.equal(check(4)?, 5)", "expect.error(check(6), .low)",
                       "expect.error(check(7), .odd(8))", "check(9)?"}));
    ASSERT_EQ(outcome.failures.size(), 4U);
    using Values = std::vector<Value>;
    EXPECT_EQ(outcome.failures[0].values, (Values{number(4), number(5)}));
    EXPECT_EQ(outcome.failures[1].values, (Values{chosen(kResultOk, {number(6)}), chosen(0)}));
    EXPECT_EQ(outcome.failures[2].values,
              (Values{chosen(kResultErr, {chosen(1, {number(7)})}), chosen(1, {number(8)})}));
    EXPECT_EQ(outcome.failures[3].values, (Values{chosen(1, {number(9)})}));
}

// An expectation is recorded where it stands, and an error that is passed on after the cleanup.
TEST(LowerBuiltins, AnErrorIsRecordedAfterTheCleanup) {
    const Made made = lowered("test \"t\" {\n"
                              "    let kept = open(\"a\")?\n"
                              "    expect.equal(1, 2)\n"
                              "    let other = open(\"b\")?\n"
                              "    touch(lose(open(\"c\")?)?)\n"
                              "}\n");
    const Outcome outcome = run_test(made, "t");
    EXPECT_EQ(events_of(outcome),
              (Strings{"opened 0 a", "failed 0", "opened 1 b", "opened 2 c", "called main.lose",
                       "cleaned 2 c", "cleaned 1 b", "cleaned 0 a", "failed 1"}));
    ASSERT_EQ(outcome.failures.size(), 2U);
    EXPECT_EQ(outcome.failures[1].values, (std::vector<Value>{chosen(0, {file(2, "c")})}));
}

// A Result that is Copy is no loan yet, and neither is an error that is a scalar.
TEST(LowerBuiltins, AnExpectedErrorMayBeOfAnyType) {
    const Made made = lowered("fn number(x: u8) -> u8 throws(u8) { throw x }\n"
                              "fn first(v: View<u8>) -> View<u8> throws(bool) { return v }\n"
                              "test \"met\" {\n"
                              "    expect.error(number(4), 4)\n"
                              "    let r = number(5)\n"
                              "    expect.error(r, 5)\n"
                              "}\n"
                              "test \"not met\" {\n"
                              "    expect.error(number(4), 5)\n"
                              "    expect.error(first([1, 2]), true)\n"
                              "}\n");
    const Outcome met = run_test(made, "met");
    EXPECT_EQ(lower_fixture::end_of(made, met), "nothing");
    EXPECT_EQ(met.failures.size(), 0U);
    const Outcome other = run_test(made, "not met");
    EXPECT_EQ(lower_fixture::end_of(made, other), "nothing");
    EXPECT_EQ(other.failures.size(), 2U);
}

// expect.error only reads, so the statement cleans both temporaries, the last one made first.
TEST(LowerBuiltins, WhatAnExpectationReadIsCleanedOnce) {
    const Made made = lowered("test \"a result\" {\n"
                              "    expect.error(give(open(\"a\")?), .other)\n"
                              "    touch(open(\"b\")?)\n"
                              "}\n"
                              "test \"both\" {\n"
                              "    expect.error(lose(open(\"a\")?), .lost(open(\"b\")?))\n"
                              "    touch(open(\"c\")?)\n"
                              "}\n"
                              "test \"bindings\" {\n"
                              "    let r = lose(open(\"a\")?)\n"
                              "    expect.error(r, .other)\n"
                              "    expect.error(r, .other)\n"
                              "    touch(open(\"b\")?)\n"
                              "}\n");
    const Outcome result = run_test(made, "a result");
    EXPECT_EQ(events_of(result),
              (Strings{"opened 0 a", "called main.give", "failed 0", "cleaned 0 a", "opened 1 b",
                       "called main.touch", "cleaned 1 b"}));
    EXPECT_EQ(result.failures.size(), 1U);

    EXPECT_EQ(events_of(run_test(made, "both")),
              (Strings{"opened 0 a", "called main.lose", "opened 1 b", "failed 0", "cleaned 1 b",
                       "cleaned 0 a", "opened 2 c", "called main.touch", "cleaned 2 c"}));
    // The expected error is never made, and the error of the open fails the test.
    const Outcome left = run_test(made, "both", {.failing_opens = {1}});
    EXPECT_EQ(events_of(left),
              (Strings{"opened 0 a", "called main.lose", "cleaned 0 a", "failed 0"}));
    EXPECT_EQ(left.failures.size(), 1U);

    const Outcome bound = run_test(made, "bindings");
    EXPECT_EQ(events_of(bound),
              (Strings{"opened 0 a", "called main.lose", "failed 0", "failed 1", "opened 1 b",
                       "called main.touch", "cleaned 1 b", "cleaned 0 a"}));
    EXPECT_EQ(bound.failures.size(), 2U);
}

// ----- Addressable capacity -----

// Whether an empty Vec of the element takes the reserve. One that it refuses stays as it was.
[[nodiscard]] bool reserves(std::string_view element, std::uint64_t more) {
    const Made made = lowered(std::format("struct Wide {{ a: u64, b: [u32; 6] }}\n"
                                          "struct Gap {{ gap: void }}\n"
                                          "fn f(edit b: Vec<{}>, n: usize)"
                                          " throws(AllocError) {{\n    b.reserve(n)?\n}}\n",
                                          element));
    const std::shared_ptr<Storage> storage = store(vec(0));
    const Value result = value_of(made, run(made, {reference_to(storage), number(more)}));
    const bool reserved = result == done();
    EXPECT_TRUE(reserved || result == failed());
    EXPECT_EQ(storage->value, reserved ? vec(0, {}, more) : vec(0));
    return reserved;
}

// More bytes than an isize counts are never allocated, and the size is found without wrapping.
TEST(LowerBuiltins, AReserveBeyondAddressableCapacityFails) {
    constexpr std::uint64_t kLimit = 0x7FFF'FFFF'FFFF'FFFF;
    EXPECT_FALSE(reserves("u64", 0xFFFF'FFFF'FFFF'FFFF));
    EXPECT_TRUE(reserves("u8", kLimit));
    EXPECT_FALSE(reserves("u8", kLimit + 1));
    EXPECT_TRUE(reserves("u64", kLimit / 8));
    EXPECT_FALSE(reserves("u64", (kLimit / 8) + 1));
    EXPECT_TRUE(reserves("Wide", kLimit / 32));
    EXPECT_FALSE(reserves("Wide", (kLimit / 32) + 1));
    EXPECT_FALSE(reserves("[[u64; 0x1_0000_0000]; 0x1_0000_0000]", 1));
    // Nothing is stored for an element of no size, so only the count is limited.
    EXPECT_TRUE(reserves("Gap", 0xFFFF'FFFF'FFFF'FFFF));
}

// An element is as large as its largest case, so this value has no room anywhere.
TEST(LowerBuiltins, APushBeyondAddressableCapacityFails) {
    const Made made = lowered("enum Large { small(File), large([u8; 0x8000_0000_0000_0000]) }\n"
                              "fn f(edit b: Vec<Large>, take x: File) throws(AllocError) {\n"
                              "    b.push(.small(x))?\n}\n");
    const std::shared_ptr<Storage> storage = store(vec(0));
    const Outcome outcome = run(made, {reference_to(storage), file(1, "a")});
    EXPECT_EQ(value_of(made, outcome), failed());
    EXPECT_EQ(events_of(outcome), Strings{"cleaned 1 a"});
    EXPECT_EQ(storage->value, vec(0));
}

// ----- What is not lowered -----

TEST(LowerBuiltins, EveryOtherBuiltinIsNotLowered) {
    const Made made = made_one("fn a() { print(\"text\") }\n"
                               "fn b(s: str) -> usize { return s.bytes().len }\n"
                               "fn nothing() { }\n"
                               "test \"void\" {\n"
                               "    let r: Result<u8, void> = .ok(1)\n"
                               "    expect.error(r, nothing())\n"
                               "}\n");
    const std::string_view limit =
        "is not lowered yet: a limit of this compiler, not a rule of the language";
    EXPECT_EQ(reports(made),
              (Strings{std::format("NX1001 'print(\"text\")': a call of print {}", limit),
                       std::format("NX1001 's.bytes()': a call of str.bytes {}", limit),
                       std::format("NX1001 'expect.error(r, nothing())': a call of expect.error "
                                   "for an error of void {}",
                                   limit)}));
}

}  // namespace
