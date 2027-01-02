// Every program of the conformance corpus that the checker accepts, once: built as native code,
// with the runs in which it must agree with the interpreter, or out of scope with the code of the
// first diagnostic that nex build gives. A program is a case, or each revision of one. Each
// expected end, event and storage is worked out by hand from docs/reference.md.
#pragma once

#include "ir/eval.hpp"
#include "ir/fakes.hpp"
#include "native/agree_cases.hpp"
#include "native/harness.hpp"

#include <array>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nex::native::corpus {

using cases::boolean;
using cases::given;
using cases::io_error;
using cases::kDone;
using cases::kIoError;
using cases::lent;
using cases::none;
using cases::success;
using cases::viewed;
using ir::eval::chosen;
using ir::eval::file;
using ir::eval::number;
using ir::eval::parts;

// ----- Runs -----

// The events of a run, from words: "opened ...", "closed ...", "cleaned ...", "allocated ..." and
// "released ..." as they are, and any other is the function that is entered, with its module.
[[nodiscard]] inline Events events_of(const std::vector<std::string_view>& words) {
    Events events;
    events.reserve(words.size());
    for (const std::string_view word : words) {
        const bool is_event = word.starts_with("opened ") || word.starts_with("closed ") ||
                              word.starts_with("cleaned ") || word.starts_with("allocated ") ||
                              word.starts_with("released ");
        events.push_back(is_event ? std::string{word} : std::format("called {}", word));
    }
    return events;
}

// A run of the function that is entered first. The source is the program that lists the run.
[[nodiscard]] inline Case run_of(std::string_view name, Arguments arguments, std::string_view end,
                                 const std::vector<std::string_view>& events,
                                 Strings storage = {}) {
    return {.name = std::string{name},
            .source = {},
            .function = events.front(),
            .arguments = std::move(arguments),
            .script = {},
            .expected_end = std::string{end},
            .expected_events = events_of(events),
            .expected_storage = std::move(storage)};
}

// The same run where the first open fails, and where the first close does.
[[nodiscard]] inline Case failing_open(Case of) {
    of.script.failing_opens = {0};
    return of;
}

[[nodiscard]] inline Case failing_close(Case of) {
    of.script.failing_closes = {0};
    return of;
}

// A view of the bytes, as the one argument. It makes the storage anew for each run.
[[nodiscard]] inline Arguments bytes(const std::vector<std::uint64_t>& of) {
    return [of = of] { return std::vector{viewed(of)}; };
}

// ----- The runs of each program that is built -----

[[nodiscard]] inline std::vector<Case> catch_block_converts_error() {
    constexpr std::string_view kOpen{"catch_block_converts_error.open_records"};
    constexpr std::string_view kClose{"catch_block_converts_error.close_records"};
    return {run_of("an open", none, "case 0(file 0 records.bin)", {kOpen, "opened 0 records.bin"}),
            failing_open(run_of("the error of the block", none, "case 1(case 0)", {kOpen})),
            run_of("a close", given({file(0, "a")}), kDone, {kClose, "closed 0 a"}),
            failing_close(
                run_of("a failed close", given({file(0, "a")}), kIoError, {kClose, "closed 0 a"}))};
}

[[nodiscard]] inline std::vector<Case> catch_fallback_static() {
    constexpr std::string_view kSize{"catch_fallback_static.size_or_zero"};
    constexpr std::string_view kPayload{"catch_fallback_static.payload"};
    return {
        run_of("a body and more", bytes({2, 7, 8, 9}), "2", {kSize, kPayload}, {"[2, 7, 8, 9]"}),
        run_of("no input", bytes({}), "0", {kSize, kPayload}, {"[]"}),
        run_of("a body cut short", bytes({3, 1}), "0", {kSize, kPayload}, {"[3, 1]"})};
}

[[nodiscard]] inline std::vector<Case> copy_take_argument() {
    constexpr std::string_view kPair{"copy_take_argument.pair"};
    return {run_of("a copy each time", given({number(5)}), "nothing",
                   {"copy_take_argument.use_pair", kPair, kPair})};
}

[[nodiscard]] inline std::vector<Case> counter_main() {
    constexpr std::string_view kMain{"counter_main.main"};
    constexpr std::string_view kReset{"counter_main.Counter.reset"};
    constexpr std::string_view kIsEmpty{"counter_main.Counter.is_empty"};
    const auto counter = [](std::uint64_t count) -> Arguments {
        return [count] { return std::vector{lent(parts({number(count)}))}; };
    };
    return {run_of("main", none, kDone,
                   {kMain, kReset, "opened 0 records.bin", "closed 0 records.bin"}),
            failing_open(run_of("main without the file", none, kIoError, {kMain, kReset})),
            failing_close(run_of("main with a failed close", none, kIoError,
                                 {kMain, kReset, "opened 0 records.bin", "closed 0 records.bin"})),
            run_of("an empty counter", counter(0), "true", {kIsEmpty}, {"[0]"}),
            run_of("a counter that is not", counter(4096), "false", {kIsEmpty}, {"[4096]"}),
            run_of("a reset", counter(7), "nothing", {kReset}, {"[0]"})};
}

// A _ takes the Result, so no error of a close is passed on without the ?.
[[nodiscard]] inline std::vector<Case> discard_with_underscore() {
    constexpr std::string_view kFinish{"discard_with_underscore.finish"};
    constexpr std::string_view kQuietly{"discard_with_underscore.close_quietly"};
    const Arguments one = given({file(0, "a")});
    return {
        run_of("a close", one, "nothing", {kFinish, "closed 0 a"}),
        failing_close(run_of("an error that is dropped", one, "nothing", {kFinish, "closed 0 a"})),
        run_of("a close with ?", one, kDone, {kQuietly, "closed 0 a"}),
        failing_close(
            run_of("an error that is passed on", one, kIoError, {kQuietly, "closed 0 a"})),
        run_of("a length", bytes({1, 2}), "nothing", {"discard_with_underscore.ignore_len"},
               {"[1, 2]"})};
}

[[nodiscard]] inline std::vector<Case> error_type_across_modules() {
    constexpr std::string_view kFirst{"decode.first_len"};
    constexpr std::string_view kStrict{"strict.checked_len"};
    constexpr std::string_view kPayload{"records.payload"};
    return {run_of("a length through two modules", bytes({1, 2, 3}), "case 0(2)",
                   {kFirst, kStrict, kPayload}, {"[1, 2, 3]"}),
            run_of("the error of the last module", bytes({}), "case 1(case 0)",
                   {kFirst, kStrict, kPayload}, {"[]"}),
            run_of("the most bytes", bytes({1, 2, 3, 4, 5, 6, 7, 8}), "case 0(7)",
                   {kFirst, kStrict, kPayload}, {"[1, 2, 3, 4, 5, 6, 7, 8]"}),
            run_of("one more", bytes({1, 2, 3, 4, 5, 6, 7, 8, 9}), "case 1(case 1)", {kFirst},
                   {"[1, 2, 3, 4, 5, 6, 7, 8, 9]"})};
}

// sum adds 0 + 1 + 2 to the bytes, and first_three adds 1 three times to three of them.
[[nodiscard]] inline std::vector<Case> for_ranges() {
    constexpr std::string_view kSum{"for_ranges.sum"};
    constexpr std::string_view kThree{"for_ranges.first_three"};
    return {run_of("a sum", bytes({5, 6}), "14", {kSum}, {"[5, 6]"}),
            run_of("a sum of none", bytes({}), "3", {kSum}, {"[]"}),
            run_of("three of four", bytes({1, 2, 3, 4}), "9", {kThree}, {"[1, 2, 3, 4]"}),
            run_of("three of two", bytes({1, 2}), "trap index at for_ranges.nex:18:24-18:32",
                   {kThree})};
}

[[nodiscard]] inline std::vector<Case> integer_literals_with_context() {
    constexpr std::string_view kLiterals{"integer_literals_with_context.literals"};
    return {run_of("n + 1", given({number(41)}), "42", {kLiterals}),
            run_of("the largest n", given({number(18446744073709551615U)}),
                   "trap overflow at integer_literals_with_context.nex:6:16-6:21", {kLiterals}),
            run_of("more than 32 bits", none, "5000000000", {"integer_literals_with_context.big"})};
}

[[nodiscard]] inline std::vector<Case> lexical_forms() {
    return {run_of("0b1010_0101", none, "165", {"lexical_forms.low_bits"}),
            run_of("a text with an escape", none, "\"caf\xC3\xA9\n\"", {"lexical_forms.greeting"})};
}

[[nodiscard]] inline std::vector<Case> lookup_display_code() {
    constexpr std::string_view kCode{"lookup_display_code.display_code"};
    return {run_of("found", given({chosen(0, {parts({number(9)})})}), "0", {kCode}),
            run_of("missing", given({chosen(1)}), "1", {kCode}),
            run_of("unavailable", given({chosen(2)}), "2", {kCode}),
            run_of("the sample", none, "0", {"lookup_display_code.sample", kCode})};
}

// The File that is not returned is cleaned up.
[[nodiscard]] inline std::vector<Case> match_arm_returns_binding() {
    constexpr std::string_view kChoose{"match_arm_returns_binding.choose"};
    return {
        run_of("the first",
               [] { return std::vector{file(0, "a"), file(1, "b"), lent(chosen(0, {number(5)}))}; },
               "file 0 a", {kChoose, "cleaned 1 b"}, {"case 0(5)"}),
        run_of("the second",
               [] { return std::vector{file(0, "a"), file(1, "b"), lent(chosen(1))}; }, "file 1 b",
               {kChoose, "cleaned 0 a"}, {"case 1"})};
}

[[nodiscard]] inline std::vector<Case> multi_module_decoder() {
    constexpr std::string_view kFirst{"decode.first_len"};
    constexpr std::string_view kDescribe{"decode.describe"};
    constexpr std::string_view kPayload{"records.payload"};
    return {
        run_of("a length", bytes({2, 7, 8}), "case 0(2)", {kFirst, kPayload}, {"[2, 7, 8]"}),
        run_of("no input", bytes({}), "case 1(case 0)", {kFirst, kPayload}, {"[]"}),
        run_of("a body cut short", bytes({2, 7}), "case 1(case 1)", {kFirst, kPayload}, {"[2, 7]"}),
        run_of("a description", bytes({1, 7, 8}), "1", {kDescribe, kPayload}, {"[1, 7, 8]"}),
        run_of("a description of an error", bytes({2, 7}), "0", {kDescribe, kPayload}, {"[2, 7]"})};
}

[[nodiscard]] inline std::vector<Case> opaque_type_alias() {
    return {run_of("a value of the private type", none, "[1]", {"opaque_type_alias.make"})};
}

[[nodiscard]] inline std::vector<Case> option_view_result() {
    constexpr std::string_view kFirst{"option_view_result.first_or_none"};
    constexpr std::string_view kHead{"option_view_result.head_len"};
    return {run_of("a view in an Option", bytes({4, 5}), "case 0(view 1 in storage 0 at 0)",
                   {kFirst}, {"[4, 5]"}),
            run_of("none", bytes({}), "case 1", {kFirst}, {"[]"}),
            run_of("the length of it", bytes({4, 5}), "1", {kHead, kFirst}, {"[4, 5]"}),
            run_of("the length of none", bytes({}), "0", {kHead, kFirst}, {"[]"})};
}

// The rows of the table in Nex.md. The test blocks use expect and are not built.
[[nodiscard]] inline std::vector<Case> payload_decoder() {
    constexpr std::string_view kPayload{"payload_decoder.payload"};
    return {run_of("no input", bytes({}), "case 1(case 0)", {kPayload}, {"[]"}),
            run_of("an empty body", bytes({0}), "case 0(view 0 in storage 0 at 1)", {kPayload},
                   {"[0]"}),
            run_of("a body and more", bytes({3, 78, 101, 120, 255}),
                   "case 0(view 3 in storage 0 at 1)", {kPayload}, {"[3, 78, 101, 120, 255]"}),
            run_of("a body cut short", bytes({3, 78, 101}), "case 1(case 1)", {kPayload},
                   {"[3, 78, 101]"})};
}

// The decoder above, through the function that C calls.
[[nodiscard]] inline std::vector<Case> payload_export() {
    constexpr std::string_view kSize{"payload_export.nex_payload_size"};
    constexpr std::string_view kPayload{"payload_export.payload"};
    return {run_of("no input", bytes({}), "case 1(case 0)", {kSize, kPayload}, {"[]"}),
            run_of("a body and more", bytes({3, 78, 101, 120, 255}), "case 0(3)", {kSize, kPayload},
                   {"[3, 78, 101, 120, 255]"}),
            run_of("a body cut short", bytes({3, 78, 101}), "case 1(case 1)", {kSize, kPayload},
                   {"[3, 78, 101]"})};
}

[[nodiscard]] inline std::vector<Case> static_data_views() {
    constexpr std::string_view kFirst{"static_data_views.first_or_empty"};
    constexpr std::string_view kName{"static_data_views.name"};
    const auto error = [](std::uint32_t of_case) -> Arguments {
        return [of_case] { return std::vector{lent(chosen(of_case))}; };
    };
    return {
        run_of("a constant", none, "view [78, 88]", {"static_data_views.magic"}),
        run_of("a part of a constant", none, "view [3, 4]", {"static_data_views.second_row"}),
        run_of("a constant of a body", none, "view [78]", {"static_data_views.local_constant"}),
        run_of("the first of two", bytes({5, 6}), "view 1 in storage 0 at 0", {kFirst}, {"[5, 6]"}),
        run_of("nothing instead", bytes({}), "view []", {kFirst}, {"[]"}),
        run_of("the first name", error(0), "\"missing length\"", {kName}, {"case 0"}),
        run_of("the second name", error(1), "\"truncated\"", {kName}, {"case 1"})};
}

[[nodiscard]] inline std::vector<Case> subview_through_question() {
    constexpr std::string_view kSecond{"subview_through_question.second"};
    constexpr std::string_view kPayload{"subview_through_question.payload"};
    return {
        run_of("a part of a part", bytes({1, 2, 3}), "case 0(view 1 in storage 0 at 2)",
               {kSecond, kPayload}, {"[1, 2, 3]"}),
        run_of("the error of the call", bytes({1}), "case 1(case 0)", {kSecond, kPayload}, {"[1]"}),
        run_of("no input", bytes({}), "case 1(case 0)", {kSecond}, {"[]"})};
}

[[nodiscard]] inline std::vector<Case> unwrap_result_take() {
    constexpr std::string_view kUnwrap{"unwrap_result_take.unwrap"};
    const Arguments ok = given({success(file(0, "a"))});
    return {run_of("a File", ok, kDone, {kUnwrap, "closed 0 a"}),
            failing_close(run_of("a failed close", ok, kIoError, {kUnwrap, "closed 0 a"})),
            run_of("an error", given({io_error()}), kIoError, {kUnwrap})};
}

[[nodiscard]] inline std::vector<Case> viewmut_edit_parameter_passed_on() {
    constexpr std::string_view kForward{"viewmut_edit_parameter_passed_on.forward"};
    constexpr std::string_view kZero{"viewmut_edit_parameter_passed_on.zero_first"};
    return {
        run_of("a write after the call", bytes({8, 9}), "nothing", {kForward, kZero}, {"[1, 9]"}),
        run_of("the write of the call", bytes({8, 9}), "nothing", {kZero}, {"[0, 9]"}),
        run_of("no first element", bytes({}),
               "trap index at viewmut_edit_parameter_passed_on.nex:5:5-5:11", {kForward, kZero})};
}

[[nodiscard]] inline std::vector<Case> viewmut_part_as_edit_argument() {
    constexpr std::string_view kF{"viewmut_part_as_edit_argument.f"};
    constexpr std::string_view kFill{"viewmut_part_as_edit_argument.fill"};
    return {run_of("a part", bytes({8, 9}), "nothing", {kF, kFill}, {"[8, 9]"}),
            run_of("an empty part", bytes({8}), "nothing", {kF, kFill}, {"[8]"}),
            run_of("no part", bytes({}),
                   "trap range at viewmut_part_as_edit_argument.nex:7:10-7:16", {kF})};
}

// ----- The programs with a Vec or an Allocator -----

using cases::byte_vec;
using ir::eval::allocator;
using ir::eval::vec;

// The one argument of a function that takes a Vec of bytes, or that borrows one.
[[nodiscard]] inline Arguments taken(const std::vector<std::uint64_t>& of) {
    return [of = of] { return std::vector{byte_vec(of)}; };
}

[[nodiscard]] inline Arguments borrowed(const std::vector<std::uint64_t>& of) {
    return [of = of] { return std::vector{lent(byte_vec(of))}; };
}

[[nodiscard]] inline std::vector<Case> allocator_heap() {
    constexpr std::string_view kKeep{"allocator_heap.keep"};
    return {run_of("the heap", none, "allocator 0", {"allocator_heap.pick", kKeep, kKeep})};
}

// The run in which one request for memory fails, counted from 0.
[[nodiscard]] inline Case failing_allocation(std::uint32_t request, Case of) {
    of.script.failing_allocations = {request};
    return of;
}

[[nodiscard]] inline std::vector<Case> row5_push_fails_midway() {
    constexpr std::string_view kEncode{"row5_push_fails_midway.encode"};
    constexpr std::string_view kNoMemory{"case 1(case 0)"};
    constexpr std::string_view kOne{"allocated 0 provider 0 size 1 align 1"};
    constexpr std::string_view kTwo{"allocated 1 provider 0 size 2 align 1"};
    constexpr std::string_view kFirstGone{"released 0 provider 0 size 1 align 1"};
    const auto two = [] { return std::vector{lent(vec(0)), vec(1)}; };
    return {run_of("three pushes", two, kDone,
                   {kEncode, kOne, kTwo, kFirstGone, "allocated 2 provider 0 size 4 align 1",
                    "released 1 provider 0 size 2 align 1"},
                   {"vec [1, 2, 3] capacity 4 provider 0"}),
            failing_allocation(0, run_of("the first push fails", two, kNoMemory, {kEncode},
                                         {"vec [] capacity 0 provider 0"})),
            failing_allocation(1, run_of("the second fails", two, kNoMemory, {kEncode, kOne},
                                         {"vec [1] capacity 1 provider 0"})),
            failing_allocation(2, run_of("the third fails", two, kNoMemory,
                                         {kEncode, kOne, kTwo, kFirstGone},
                                         {"vec [1, 2] capacity 2 provider 0"}))};
}

[[nodiscard]] inline std::vector<Case> push_takes_file() {
    constexpr std::string_view kStore{"push_takes_file.store"};
    constexpr std::string_view kStoreTwo{"push_takes_file.store_two"};
    constexpr std::string_view kNoMemory{"case 1(case 0)"};
    constexpr std::string_view kGrown{"allocated 0 provider 0 size 8 align 8"};
    const auto one = [] { return std::vector{lent(vec(0)), file(1, "a")}; };
    const auto two = [] { return std::vector{lent(vec(0)), file(1, "a"), file(2, "b")}; };
    return {
        run_of("one file", one, kDone, {kStore, kGrown}, {"vec [file 1 a] capacity 1 provider 0"}),
        failing_allocation(0, run_of("one file, no memory", one, kNoMemory, {kStore, "cleaned 1 a"},
                                     {"vec [] capacity 0 provider 0"})),
        run_of("two files", two, kDone,
               {kStoreTwo, kGrown, "allocated 1 provider 0 size 16 align 8",
                "released 0 provider 0 size 8 align 8"},
               {"vec [file 1 a, file 2 b] capacity 2 provider 0"}),
        failing_allocation(0, run_of("two files, no memory", two, kNoMemory,
                                     {kStoreTwo, "cleaned 1 a", "cleaned 2 b"},
                                     {"vec [] capacity 0 provider 0"})),
        failing_allocation(1, run_of("no memory for the second", two, kNoMemory,
                                     {kStoreTwo, kGrown, "cleaned 2 b"},
                                     {"vec [file 1 a] capacity 1 provider 0"}))};
}

[[nodiscard]] inline std::vector<Case> append_marker() {
    constexpr std::string_view kAppend{"append_marker.append_marker"};
    return {run_of("a marker", borrowed({1}), kDone,
                   {kAppend, "allocated 1 provider 0 size 2 align 1",
                    "released 0 provider 0 size 1 align 1"},
                   {"vec [1, 255] capacity 2 provider 0"}),
            failing_allocation(0, run_of("no memory", borrowed({1}), "case 1(case 0)", {kAppend},
                                         {"vec [1] capacity 1 provider 0"}))};
}

[[nodiscard]] inline std::vector<Case> call_arguments_accepted() {
    constexpr std::string_view kSized{"call_arguments_accepted.sized"};
    const auto two = [] { return std::vector{lent(byte_vec({1})), lent(byte_vec({2, 3}))}; };
    return {run_of("a merge", two, "nothing",
                   {"call_arguments_accepted.merge", "call_arguments_accepted.append",
                    "call_arguments_accepted.exchange", "call_arguments_accepted.resize"},
                   {"vec [1] capacity 1 provider 0", "vec [2, 3] capacity 2 provider 0"}),
            run_of("a growth", borrowed({1, 2}), kDone,
                   {"call_arguments_accepted.grow", "allocated 1 provider 0 size 4 align 1",
                    "released 0 provider 0 size 2 align 1"},
                   {"vec [1, 2] capacity 4 provider 0"}),
            run_of("a length read first", taken({1}), "nothing",
                   {"call_arguments_accepted.early_read", kSized,
                    "released 0 provider 0 size 1 align 1"})};
}

// The marked and the unmarked call do the same.
[[nodiscard]] inline std::vector<Case> edit_markers() {
    constexpr std::string_view kRun{"edit_markers.run"};
    constexpr std::string_view kStore{"edit_markers.store"};
    constexpr std::string_view kSame{"edit_markers.same"};
    const auto counter = [] { return std::vector{lent(parts({number(7), number(9)}))}; };
    const auto and_value = [] {
        return std::vector{lent(parts({number(7), number(9)})), number(5)};
    };
    return {run_of("a store twice, then a clear", and_value, "nothing",
                   {kRun, kStore, kStore, "edit_markers.Counter.clear", "edit_markers.reset"},
                   {"[0, 9]"}),
            run_of("a function and a field named edit", counter, "9",
                   {"edit_markers.field_and_function", "edit_markers.edit", kSame}, {"[7, 9]"}),
            run_of("a local named edit", counter, "7", {"edit_markers.local", kSame}, {"[7, 9]"})};
}

// ----- Field moves (ADR 0055): each value is cleaned once -----

// Two files and a count, as field_move_sites and field_move_refill declare them.
[[nodiscard]] inline ir::eval::Value pair_of_files() {
    return parts({file(1, "a"), file(2, "b"), number(7)});
}

[[nodiscard]] inline std::vector<Case> field_move_sites() {
    constexpr std::string_view kKeep{"field_move_sites.keep"};
    constexpr std::string_view kLook{"field_move_sites.look"};
    constexpr std::string_view kMaybe{"field_move_sites.maybe"};
    const auto pair = [] { return std::vector{pair_of_files()}; };
    const auto two = [] { return std::vector{file(1, "a"), file(2, "b")}; };
    const auto picked = [](bool some) -> Arguments {
        return [some] {
            return std::vector{pair_of_files(), lent(some ? chosen(0, {number(1)}) : chosen(1))};
        };
    };
    const auto with_file = [](bool ok) -> Arguments {
        return [ok] { return std::vector{pair_of_files(), file(3, "c"), boolean(ok)}; };
    };
    return {
        run_of("from a take parameter", pair, "file 1 a",
               {"field_move_sites.from_parameter", "cleaned 2 b"}),
        run_of("from a let", two, "nothing",
               {"field_move_sites.from_let", kKeep, "cleaned 1 a", kLook, "cleaned 2 b"}),
        run_of("from a var", two, "file 2 b", {"field_move_sites.from_var", kLook, "cleaned 1 a"}),
        run_of("from a catch capture", pair, "nothing",
               {"field_move_sites.from_capture", "field_move_sites.raise", kKeep, "cleaned 1 a",
                "cleaned 2 b"}),
        run_of("both and a copy", pair, "14",
               {"field_move_sites.both_and_a_copy", kKeep, "cleaned 1 a", kKeep, "cleaned 2 b"}),
        run_of("the first arm", picked(true), "nothing",
               {"field_move_sites.arm_value", kLook, "cleaned 1 a", "cleaned 2 b"}, {"case 0(1)"}),
        run_of("the other arm", picked(false), "nothing",
               {"field_move_sites.arm_value", kLook, "cleaned 2 b", "cleaned 1 a"}, {"case 1"}),
        run_of("no fallback", with_file(true), "nothing",
               {"field_move_sites.fallback", kMaybe, kLook, "cleaned 3 c", "cleaned 2 b",
                "cleaned 1 a"}),
        run_of("the fallback", with_file(false), "nothing",
               {"field_move_sites.fallback", kMaybe, "cleaned 3 c", kLook, "cleaned 1 a",
                "cleaned 2 b"}),
        run_of("into an Option", pair, "case 0(file 1 a)",
               {"field_move_sites.into_a_value", "cleaned 2 b"})};
}

[[nodiscard]] inline std::vector<Case> field_move_in_take_fn() {
    const auto spare = [] {
        return std::vector{parts({file(1, "a"), file(2, "b")}), file(3, "c")};
    };
    const auto pair = [] { return std::vector{parts({file(1, "a"), file(2, "b")})}; };
    constexpr std::string_view kShut{"field_move_in_take_fn.Holder.shut"};
    constexpr std::string_view kOne{"field_move_in_take_fn.shut_one"};
    return {run_of("self.f", spare, "file 1 a",
                   {"field_move_in_take_fn.Pair.named", "cleaned 3 c", "cleaned 2 b"}),
            run_of("a bare field", pair, "file 2 b",
                   {"field_move_in_take_fn.Pair.bare", "cleaned 1 a"}),
            run_of("close self.f", pair, kDone, {kShut, "closed 1 a", "cleaned 2 b"}),
            failing_close(
                run_of("close self.f fails", pair, kIoError, {kShut, "closed 1 a", "cleaned 2 b"})),
            run_of("close a receiver", pair, kDone, {kOne, "closed 1 a", "cleaned 2 b"}),
            failing_close(run_of("close a receiver fails", pair, kIoError,
                                 {kOne, "closed 1 a", "cleaned 2 b"}))};
}

[[nodiscard]] inline std::vector<Case> field_move_refill() {
    constexpr std::string_view kKeep{"field_move_refill.keep"};
    constexpr std::string_view kLook{"field_move_refill.look"};
    const auto three = [] { return std::vector{file(1, "a"), file(2, "b"), file(3, "c")}; };
    const auto two = [] { return std::vector{file(1, "a"), file(2, "b")}; };
    const auto four = [] {
        return std::vector{file(1, "a"), file(2, "b"), file(3, "c"), file(4, "d")};
    };
    const auto how = [](std::uint64_t n) -> Arguments {
        return [n] { return std::vector{file(1, "a"), file(2, "b"), file(3, "c"), number(n)}; };
    };
    return {run_of("a field again", three, "nothing",
                   {"field_move_refill.field_again", kKeep, "cleaned 1 a", kLook, "cleaned 2 b",
                    "cleaned 3 c"}),
            run_of("the whole again", four, "nothing",
                   {"field_move_refill.whole_again", kKeep, "cleaned 1 a", "cleaned 2 b", kLook,
                    "cleaned 4 d", "cleaned 3 c"}),
            run_of("from itself", three, "nothing",
                   {"field_move_refill.from_itself", "cleaned 2 b", "cleaned 3 c", "cleaned 1 a"}),
            run_of("back into itself", two, "nothing",
                   {"field_move_refill.back_into_itself", "cleaned 2 b", "cleaned 1 a"}),
            run_of("swapped", two, "nothing",
                   {"field_move_refill.swapped", "cleaned 1 a", "cleaned 2 b"}),
            run_of("a held field replaced", how(0), "nothing",
                   {"field_move_refill.held_field", "cleaned 1 a", "cleaned 2 b", "cleaned 3 c"}),
            run_of("a moved field filled", how(1), "nothing",
                   {"field_move_refill.held_field", kKeep, "cleaned 1 a", "cleaned 2 b",
                    "cleaned 3 c"})};
}

// No function of these programs cleans a value, so the block itself is run, on a value that stays.
[[nodiscard]] inline std::vector<Case> drop_block_fields() {
    constexpr std::string_view kBlock{"drop_block_fields.Guard.{drop}"};
    constexpr std::string_view kLower{"drop_block_fields.Inner.lower"};
    const auto active = [] {
        return std::vector{lent(parts({byte_vec({5}, 1), chosen(0, {ir::eval::vec(1, {number(7)})}),
                                       parts({number(3)}), boolean(true)}))};
    };
    const auto idle = [] {
        return std::vector{
            lent(parts({byte_vec({5}), chosen(1), parts({number(3)}), boolean(false)}))};
    };
    return {run_of("every field changed", active, "nothing",
                   {kBlock, kLower, "released 0 provider 0 size 2 align 1"},
                   {"[vec [] capacity 1 provider 0, case 1, [0], false]"}),
            run_of("nothing to clear", idle, "nothing", {kBlock, kLower},
                   {"[vec [5] capacity 1 provider 0, case 1, [0], false]"})};
}

[[nodiscard]] inline std::vector<Case> drop_block_names() {
    const auto both = [] {
        return std::vector{lent(parts({number(9)})), lent(parts({boolean(true)}))};
    };
    return {run_of("a block beside a field drop",
                   [] { return std::vector{lent(parts({boolean(true)}))}; }, "nothing",
                   {"drop_block_names.Flagged.{drop}"}, {"[false]"}),
            run_of("a function and a method drop", both, "true",
                   {"drop_block_names.drop", "drop_block_names.Named.drop"}, {"[0]", "[true]"})};
}

[[nodiscard]] inline std::vector<Case> drop_block_reads_self() {
    return {run_of("self read twice",
                   [] { return std::vector{lent(parts({number(0), boolean(false)}))}; }, "nothing",
                   {"drop_block_reads_self.Guard.{drop}", "drop_block_reads_self.Guard.is_empty",
                    "drop_block_reads_self.look"},
                   {"[0, true]"})};
}

[[nodiscard]] inline std::vector<Case> drop_block_return() {
    constexpr std::string_view kBlock{"drop_block_return.Guard.{drop}"};
    const auto guard = [](bool active) -> Arguments {
        return [active] { return std::vector{lent(parts({byte_vec({5}), boolean(active)}))}; };
    };
    return {run_of("to the end", guard(true), "nothing", {kBlock},
                   {"[vec [] capacity 1 provider 0, false]"}),
            run_of("an early return", guard(false), "nothing", {kBlock},
                   {"[vec [5] capacity 1 provider 0, false]"})};
}

[[nodiscard]] inline std::vector<Case> field_move_exits() {
    constexpr std::string_view kKeep{"field_move_exits.keep"};
    constexpr std::string_view kLook{"field_move_exits.look"};
    constexpr std::string_view kExits{"field_move_exits.exits"};
    constexpr std::string_view kCheck{"field_move_exits.check"};
    constexpr std::string_view kStopped{"case 1(case 0)"};
    const auto three = [] { return parts({file(1, "a"), file(2, "b"), file(3, "c")}); };
    const auto how = [three](std::uint64_t n) -> Arguments {
        return [three, n] { return std::vector{three(), number(n)}; };
    };
    const auto exits = [three](std::uint64_t n, bool some) -> Arguments {
        return [three, n, some] {
            return std::vector{three(), file(4, "s"), number(n),
                               lent(some ? chosen(0, {number(1)}) : chosen(1))};
        };
    };
    const auto spare = [three](std::uint64_t rounds) -> Arguments {
        return [three, rounds] { return std::vector{three(), file(4, "s"), number(rounds)}; };
    };
    Case no_second_open = run_of(
        "the open in a loop fails", how(1), "case 1(case 0)",
        {"field_move_exits.loop_refills", kKeep, "cleaned 2 b", "cleaned 3 c", "cleaned 1 a"});
    no_second_open.script.failing_opens = {0};
    return {
        run_of("not moved", how(0), "nothing",
               {"field_move_exits.one_branch", "cleaned 3 c", "cleaned 2 b", "cleaned 1 a"}),
        run_of("moved on one branch", how(1), "nothing",
               {"field_move_exits.one_branch", kKeep, "cleaned 2 b", "cleaned 3 c", "cleaned 1 a"}),
        run_of("return", exits(1, true), kDone,
               {kExits, kKeep, "cleaned 2 b", "cleaned 3 c", "cleaned 1 a", "cleaned 4 s"},
               {"case 0(1)"}),
        run_of("throw", exits(2, true), kStopped,
               {kExits, kKeep, "cleaned 2 b", "cleaned 3 c", "cleaned 1 a", "cleaned 4 s"},
               {"case 0(1)"}),
        run_of("a failing ?", exits(3, true), kStopped,
               {kExits, kKeep, "cleaned 2 b", kCheck, "cleaned 3 c", "cleaned 1 a", "cleaned 4 s"},
               {"case 0(1)"}),
        run_of("a leaving arm", exits(0, false), kDone,
               {kExits, kKeep, "cleaned 2 b", kCheck, "cleaned 3 c", "cleaned 1 a", "cleaned 4 s"},
               {"case 1"}),
        run_of("refilled", exits(0, true), kDone,
               {kExits, kKeep, "cleaned 2 b", kCheck, "cleaned 3 c", "cleaned 4 s", "cleaned 1 a"},
               {"case 0(1)"}),
        run_of("a loop that refills", how(1), kDone,
               {"field_move_exits.loop_refills", kKeep, "cleaned 2 b", "opened 4 again",
                "cleaned 3 c", "cleaned 4 again", "cleaned 1 a"}),
        std::move(no_second_open),
        run_of("moved before a loop", spare(2), "nothing",
               {"field_move_exits.refill_then_move", kKeep, "cleaned 1 a", kLook, kLook,
                "cleaned 3 c", "cleaned 2 b", "cleaned 4 s"}),
        run_of("a field moved", how(1), "nothing",
               {"field_move_exits.whole_or_field", kKeep, "cleaned 2 b", "cleaned 3 c",
                "cleaned 1 a"}),
        run_of("the whole moved", how(2), "nothing",
               {"field_move_exits.whole_or_field", "field_move_exits.eat", "cleaned 3 c",
                "cleaned 2 b", "cleaned 1 a"}),
        run_of("nothing moved", how(0), "nothing",
               {"field_move_exits.whole_or_field", "cleaned 3 c", "cleaned 2 b", "cleaned 1 a"})};
}

[[nodiscard]] inline std::vector<Case> partial_move_out_of_struct() {
    return {run_of("the other field is released",
                   [] { return std::vector{parts({byte_vec({1}), byte_vec({2})})}; },
                   "vec [1] capacity 1 provider 0",
                   {"partial_move_out_of_struct.split", "released 1 provider 0 size 1 align 1"})};
}

// ----- replace (ADR 0036, ADR 0055): nothing is dropped by the call -----

// ----- A plain match on a place (ADR 0056): its payloads stay with their owner -----

[[nodiscard]] inline std::vector<Case> match_lends_payload() {
    const auto some = [](const std::vector<std::uint64_t>& of) {
        return chosen(0, {cases::byte_vec(of)});
    };
    const auto one = [](const ir::eval::Value& value) -> Arguments {
        return [value] { return std::vector{lent(value)}; };
    };
    const std::string kept{"case 0(vec [7, 8, 9] capacity 3 provider 0)"};
    return {
        run_of("the length of a payload", one(some({7, 8, 9})), "3", {"match_lends_payload.size"},
               {kept}),
        run_of("no payload", one(chosen(1)), "0", {"match_lends_payload.size"}, {"case 1"}),
        run_of("a view of a payload", one(some({7, 8, 9})), "view [8, 9]",
               {"match_lends_payload.rest"}, {kept}),
        run_of("a payload of a payload", one(chosen(0, {some({7, 8, 9})})), "7",
               {"match_lends_payload.nested"}, {std::format("case 0({})", kept)}),
        run_of("the inner case", one(chosen(0, {chosen(1)})), "1", {"match_lends_payload.nested"},
               {"case 0(case 1)"}),
        run_of("each element behind a view",
               [some] {
                   return std::vector{ir::eval::view_of(
                       ir::eval::store(parts({some({7, 8, 9}), chosen(1), some({5})})))};
               },
               "46",
               {"match_lends_payload.total", "match_lends_payload.size", "match_lends_payload.size",
                "match_lends_payload.rest"},
               {std::format("[{}, case 1, case 0(vec [5] capacity 1 provider 0)]", kept)}),
        run_of("two beside a Copy one",
               one(chosen(0, {cases::byte_vec({1, 2}), number(3), cases::byte_vec({4})})), "231",
               {"match_lends_payload.framed"},
               {"case 0(vec [1, 2] capacity 2 provider 0, 3, vec [4] capacity 1 provider 0)"}),
    };
}

[[nodiscard]] inline std::vector<Case> match_lends_owner() {
    constexpr std::string_view kLook{"match_lends_owner.look"};
    const auto job = [] { return chosen(0, {file(1, "a"), file(2, "b")}); };
    const auto taken = [job] { return std::vector{job()}; };
    return {run_of("cleaned by its owner", taken, "nothing",
                   {"match_lends_owner.seen", kLook, kLook, "cleaned 2 b", "cleaned 1 a"}),
            run_of("replaced after the last use", [job] { return std::vector{lent(job())}; },
                   "nothing", {"match_lends_owner.finish", kLook, "cleaned 2 b", "cleaned 1 a"},
                   {"case 1"}),
            run_of("moved on after the last use", taken, "nothing",
                   {"match_lends_owner.passed", kLook, "match_lends_owner.keep", "cleaned 2 b",
                    "cleaned 1 a"}),
            run_of("another case", [] { return std::vector{chosen(1)}; }, "nothing",
                   {"match_lends_owner.passed"})};
}

// ----- match edit (ADR 0056): a store cleans the old payload, and the owner the last -----

[[nodiscard]] inline std::vector<Case> match_edit_payloads() {
    constexpr std::string_view kLook{"match_edit_payloads.look"};
    const auto job = [] { return chosen(0, {file(1, "a"), file(2, "b")}); };
    const auto store = [job](bool early) -> Arguments {
        return [job, early] { return std::vector{lent(job()), file(3, "c"), boolean(early)}; };
    };
    return {
        run_of("a store", store(false), "nothing",
               {"match_edit_payloads.store", "cleaned 1 a", kLook}, {"case 0(file 3 c, file 2 b)"}),
        run_of("a store, left early", store(true), "nothing",
               {"match_edit_payloads.store", "cleaned 1 a"}, {"case 0(file 3 c, file 2 b)"}),
        run_of("nothing to store in",
               [] { return std::vector{lent(chosen(1)), file(3, "c"), boolean(false)}; }, "nothing",
               {"match_edit_payloads.store", "cleaned 3 c"}, {"case 1"}),
        run_of("one payload moves to the other",
               [job] { return std::vector{lent(job()), file(3, "c")}; }, "nothing",
               {"match_edit_payloads.swap", "match_edit_payloads.exchange", kLook, "cleaned 2 b"},
               {"case 0(file 3 c, file 1 a)"}),
        run_of("the whole after a payload", [job] { return std::vector{job(), file(3, "c")}; },
               "nothing",
               {"match_edit_payloads.finish", "cleaned 2 b", "cleaned 3 c", "cleaned 1 a"})};
}

[[nodiscard]] inline std::vector<Case> match_edit_places() {
    const auto some = [](const std::vector<std::uint64_t>& of) {
        return chosen(0, {cases::byte_vec(of)});
    };
    const auto one = [](const ir::eval::Value& value) -> Arguments {
        return [value] { return std::vector{lent(value)}; };
    };
    return {
        run_of("cleared", one(some({7, 8})), "nothing", {"match_edit_places.reset"},
               {"case 0(vec [] capacity 2 provider 0)"}),
        run_of("nothing to clear", one(chosen(1)), "nothing", {"match_edit_places.reset"},
               {"case 1"}),
        run_of("self",
               [some] { return std::vector{lent(parts({some({7, 8}), number(4)})), number(9)}; },
               "nothing", {"match_edit_places.Cell.mark"},
               {"[case 0(vec [9, 8] capacity 2 provider 0), 5]"}),
        run_of("each element behind a ViewMut",
               [some] {
                   return std::vector{
                       ir::eval::view_of(ir::eval::store(parts({some({7}), chosen(1), some({5})}))),
                       number(3)};
               },
               "nothing", {"match_edit_places.each"},
               {"[case 0(vec [3] capacity 1 provider 0), case 1, case 0(vec [3] capacity 1 "
                "provider 0)]"}),
        run_of("a payload of a payload", one(chosen(0, {some({7, 8})})), "nothing",
               {"match_edit_places.nested"}, {"case 0(case 0(vec [7, 0] capacity 2 provider 0))"}),
        run_of("the inner case", one(chosen(0, {chosen(1)})), "nothing",
               {"match_edit_places.nested"}, {"case 0(case 1)"}),
        run_of("the whole", one(chosen(1)), "nothing", {"match_edit_places.nested"},
               {"case 0(case 1)"}),
        run_of("two beside a Copy one",
               one(chosen(0, {cases::byte_vec({1, 2}), number(3), cases::byte_vec({4})})), "3",
               {"match_edit_places.framed"},
               {"case 0(vec [9, 2] capacity 2 provider 0, 3, vec [] capacity 1 provider 0)"}),
        run_of("a view that is given back",
               [some] { return std::vector{lent(some({7, 8})), number(6)}; }, "nothing",
               {"match_edit_places.filled", "match_edit_places.first"},
               {"case 0(vec [6, 8] capacity 2 provider 0)"})};
}

[[nodiscard]] inline std::vector<Case> match_edit_name() {
    const auto some = chosen(0, {number(5)});
    const auto one = [some] { return std::vector{lent(some)}; };
    return {run_of("a value named edit", one, "5", {"match_edit_name.named"}, {"case 0(5)"}),
            run_of("a member of it", [] { return std::vector{lent(parts({chosen(1)}))}; }, "1",
                   {"match_edit_name.member"}, {"[case 1]"}),
            run_of("the mode and the name", one, "5", {"match_edit_name.both"}, {"case 0(5)"})};
}

// ----- match take (ADR 0056): each payload is cleaned once -----

[[nodiscard]] inline std::vector<Case> match_take_payloads() {
    constexpr std::string_view kTwo{"match_take_payloads.two"};
    constexpr std::string_view kOne{"match_take_payloads.one"};
    constexpr std::string_view kLook{"match_take_payloads.look"};
    const auto job = [] { return chosen(0, {file(1, "a"), file(2, "b"), file(3, "c")}); };
    const auto whole = [job] { return std::vector{job()}; };
    const auto left = [job](bool early) -> Arguments {
        return [job, early] { return std::vector{job(), boolean(early)}; };
    };
    return {run_of("two bound", whole, "nothing",
                   {kTwo, "cleaned 2 b", kLook, kLook, "cleaned 3 c", "cleaned 1 a"}),
            run_of("one bound", left(false), "nothing",
                   {kOne, "cleaned 3 c", "cleaned 1 a", kLook, "cleaned 2 b"}),
            run_of("left early", left(true), "nothing",
                   {kOne, "cleaned 3 c", "cleaned 1 a", "cleaned 2 b"})};
}

[[nodiscard]] inline std::vector<Case> match_take_temporary() {
    constexpr std::string_view kMake{"match_take_temporary.make"};
    constexpr std::string_view kLook{"match_take_temporary.look"};
    const auto two = [] { return std::vector{file(1, "a"), file(2, "b")}; };
    return {run_of("a temporary", two, "nothing",
                   {"match_take_temporary.temporary", kMake, "cleaned 1 a", kLook, "cleaned 2 b"}),
            run_of("with the word", two, "nothing",
                   {"match_take_temporary.worded", kMake, "cleaned 2 b", kLook, "cleaned 1 a"})};
}

[[nodiscard]] inline std::vector<Case> match_take_copy_and_name() {
    const auto some = [](std::uint64_t n) -> Arguments {
        return [n] { return std::vector{lent(chosen(0, {number(n)}))}; };
    };
    return {run_of("a Copy value stays", some(5), "10", {"match_take_copy_and_name.copied"},
                   {"case 0(5)"}),
            run_of("a value named take", some(3), "3", {"match_take_copy_and_name.named"},
                   {"case 0(3)"}),
            run_of("a function named take", [] { return std::vector<ir::eval::Value>{}; }, "4",
                   {"match_take_copy_and_name.called", "match_take_copy_and_name.take"})};
}

[[nodiscard]] inline std::vector<Case> match_take_field() {
    constexpr std::string_view kLook{"match_take_field.look"};
    const auto holder = [] {
        return std::vector{parts({chosen(0, {file(1, "a")}), file(2, "b")})};
    };
    const auto held = [] { return std::vector{chosen(0, {parts({file(1, "x"), file(2, "y")})})}; };
    return {run_of("a field taken", holder, "nothing",
                   {"match_take_field.field", kLook, "cleaned 1 a", kLook, "cleaned 2 b"}),
            run_of("a field of a binding", held, "nothing",
                   {"match_take_field.bound", "match_take_field.keep", "cleaned 1 x", kLook,
                    "cleaned 2 y"})};
}

[[nodiscard]] inline std::vector<Case> replace_places() {
    constexpr std::string_view kLook{"replace_places.look"};
    const auto two = [] { return std::vector{file(1, "a"), file(2, "b")}; };
    const auto three = [] { return std::vector{file(1, "a"), file(2, "b"), file(3, "c")}; };
    return {run_of("a local", two, "nothing",
                   {"replace_places.local", kLook, "cleaned 1 a", "cleaned 2 b"}),
            run_of("an edit parameter",
                   [] { return std::vector{lent(file(1, "a")), file(2, "b")}; }, "file 1 a",
                   {"replace_places.parameter"}, {"file 2 b"}),
            run_of("a field", three, "nothing",
                   {"replace_places.field", kLook, "cleaned 1 a", "cleaned 2 b", "cleaned 3 c"}),
            run_of("an element", three, "nothing",
                   {"replace_places.element", "cleaned 2 b", kLook, "cleaned 3 c", "cleaned 1 a"}),
            run_of("an Option", [] { return std::vector{lent(chosen(0, {file(1, "a")}))}; },
                   "case 0(file 1 a)", {"replace_places.slot"}, {"case 1"}),
            run_of("self", two, "nothing",
                   {"replace_places.receiver", "replace_places.Holder.swap", kLook, "cleaned 1 a",
                    "cleaned 2 b"})};
}

[[nodiscard]] inline std::vector<Case> replace_own_function() {
    return {run_of("its own meaning", [] { return std::vector<ir::eval::Value>{}; }, "5",
                   {"replace_own_function.f", "replace_own_function.replace"})};
}

[[nodiscard]] inline std::vector<Case> inspect_save_length() {
    constexpr std::string_view kPayload{"inspect_save_length.payload"};
    constexpr std::string_view kInspect{"inspect_save_length.inspect"};
    return {run_of("no length", [] { return std::vector{viewed({})}; }, "case 1(case 0)",
                   {kPayload}, {"[]"}),
            run_of("a payload", [] { return std::vector{viewed({1, 7, 9})}; },
                   "case 0(view 1 in storage 0 at 1)", {kPayload}, {"[1, 7, 9]"}),
            run_of("a size", borrowed({2, 5, 6}), "case 0(2)", {kInspect, kPayload},
                   {"vec [] capacity 3 provider 0"}),
            run_of("cut short", borrowed({5}), "case 1(case 1)", {kInspect, kPayload},
                   {"vec [5] capacity 1 provider 0"})};
}

[[nodiscard]] inline std::vector<Case> row6_reserve_beyond_capacity() {
    constexpr std::string_view kMore{"row6_reserve_beyond_capacity.reserve_more"};
    const auto two = [] { return std::vector{lent(byte_vec({1})), number(2)}; };
    return {run_of("room for two more", two, "true",
                   {kMore, "allocated 1 provider 0 size 3 align 1",
                    "released 0 provider 0 size 1 align 1"},
                   {"vec [1] capacity 3 provider 0"}),
            run_of("too much", borrowed({1}), "false",
                   {"row6_reserve_beyond_capacity.reserve_all", kMore},
                   {"vec [1] capacity 1 provider 0"})};
}

[[nodiscard]] inline std::vector<Case> scratch_reused_under_select_field() {
    constexpr std::string_view kTwo{"scratch_reused_under_select_field.two_fields"};
    constexpr std::string_view kSelect{"scratch_reused_under_select_field.select_field"};
    const auto of = [](const std::vector<std::uint64_t>& packet) -> Arguments {
        return
            [packet = packet] { return std::vector{lent(byte_vec(packet)), lent(byte_vec({1}))}; };
    };
    return {run_of("two fields", of({9, 8, 7}), "case 0(3)", {kTwo, kSelect, kSelect},
                   {"vec [] capacity 3 provider 0", "vec [] capacity 1 provider 0"}),
            run_of("no field", of({}), "case 1(case 0)", {kTwo, kSelect},
                   {"vec [] capacity 0 provider 0", "vec [1] capacity 1 provider 0"})};
}

[[nodiscard]] inline std::vector<Case> select_field_from_input() {
    const auto of = [](const std::vector<std::uint64_t>& input) -> Arguments {
        return [input = input] { return std::vector{viewed(input), lent(byte_vec({1}))}; };
    };
    return {run_of("a field", of({9, 8, 7}), "case 0(2)",
                   {"select_field_from_input.run", "select_field_from_input.select_field",
                    "select_field_from_input.reset"},
                   {"[9, 8, 7]", "vec [] capacity 1 provider 0"}),
            run_of("no field", of({}), "case 1(case 0)",
                   {"select_field_from_input.run", "select_field_from_input.select_field"},
                   {"[]", "vec [1] capacity 1 provider 0"})};
}

[[nodiscard]] inline std::vector<Case> view_rebound_before_edit() {
    const auto two = [] { return std::vector{lent(byte_vec({1, 2})), lent(byte_vec({3, 4, 5}))}; };
    return {run_of("a view of the other", two, "3", {"view_rebound_before_edit.rebound"},
                   {"vec [] capacity 2 provider 0", "vec [3, 4, 5] capacity 3 provider 0"})};
}

[[nodiscard]] inline std::vector<Case> from_owner_result() {
    const auto two = [] { return std::vector{lent(allocator(1)), lent(allocator(2))}; };
    return {run_of("of the receiver", [] { return std::vector{lent(parts({allocator(1)}))}; },
                   "allocator 1", {"from_owner_result.Pool.allocator"}, {"[allocator 1]"}),
            run_of("in an Option", [] { return std::vector{lent(allocator(2))}; },
                   "case 0(allocator 2)", {"from_owner_result.single"}, {"allocator 2"}),
            run_of("the second", two, "allocator 2", {"from_owner_result.named"},
                   {"allocator 1", "allocator 2"}),
            run_of("a Vec that is passed on", taken({1, 2}), "vec [1, 2] capacity 2 provider 0",
                   {"from_owner_result.pass_on"})};
}

// A File never comes into it: parse fails only for no length, and the size that it gives is never
// over the limit.
[[nodiscard]] inline std::vector<Case> error_from_case() {
    constexpr std::string_view kLoad{"error_from_case.load"};
    constexpr std::string_view kParse{"error_from_case.parse"};
    return {
        run_of("a length", given({number(3)}), "case 0(1)",
               {kLoad, kParse, "error_from_case.check_size"}),
        run_of("a wrapped error", given({number(0)}), "case 1(case 0(case 0))", {kLoad, kParse})};
}

[[nodiscard]] inline std::vector<Case> leaving_match_arms() {
    constexpr std::string_view kRead{"leaving_match_arms.read"};
    const auto sample = [](std::uint32_t of, const std::vector<ir::eval::Value>& payload = {}) {
        return Arguments{[of, held = payload] { return std::vector{lent(chosen(of, held))}; }};
    };
    return {run_of("a value", sample(0, {number(7)}), "case 0(7)", {kRead}, {"case 0(7)"}),
            run_of("an arm that returns", sample(1), "case 0(0)", {kRead}, {"case 1"}),
            run_of("an arm that throws", sample(2), "case 1(case 0)", {kRead}, {"case 2"})};
}

[[nodiscard]] inline std::vector<Case> from_self_method() {
    constexpr std::string_view kBody{"from_self_method.Frame.body"};
    const auto frame = [] { return std::vector{lent(parts({byte_vec({1, 2, 3})}))}; };
    const std::string left{"[vec [1, 2, 3] capacity 3 provider 0]"};
    return {run_of("a view of the body", frame, "view [2, 3]", {kBody}, {left}),
            run_of("its length", frame, "2", {"from_self_method.body_len", kBody}, {left})};
}

[[nodiscard]] inline std::vector<Case> from_static() {
    constexpr std::string_view kKind{"from_static.Frame.kind"};
    constexpr std::string_view kDiscard{"from_static.discard"};
    constexpr std::string_view kReleased{"released 0 provider 0 size 3 align 1"};
    const auto frame = [] { return std::vector{parts({byte_vec({1, 2, 3})})}; };
    return {run_of("a kind", [] { return std::vector{lent(parts({byte_vec({})}))}; }, "\"frame\"",
                   {kKind}, {"[vec [] capacity 0 provider 0]"}),
            run_of("a discard", frame, "nothing", {kDiscard, kReleased}),
            run_of("the length of the kind", frame, "5",
                   {"from_static.kind_len", kKind, kDiscard, kReleased})};
}

[[nodiscard]] inline std::vector<Case> index_reads_own_length() {
    constexpr std::string_view kLast{"index_reads_own_length.last_index"};
    return {run_of("the last index", borrowed({5, 6, 7}), "2", {kLast},
                   {"vec [5, 6, 7] capacity 3 provider 0"}),
            run_of("a rotation", borrowed({1, 2, 3}), "3", {"index_reads_own_length.rotate", kLast},
                   {"vec [2, 2, 3] capacity 3 provider 0"})};
}

[[nodiscard]] inline std::vector<Case> indexed_write_reads_root() {
    return {run_of("three writes",
                   [] { return std::vector{lent(vec(0, {number(10), number(20), number(30)}))}; },
                   "nothing", {"indexed_write_reads_root.f"},
                   {"vec [3, 20, 1] capacity 3 provider 0"})};
}

[[nodiscard]] inline std::vector<Case> match_binds_temporary() {
    constexpr std::string_view kConsume{"match_binds_temporary.consume"};
    constexpr std::string_view kReleased{"released 0 provider 0 size 1 align 1"};
    const auto some = [] { return std::vector{chosen(0, {byte_vec({1})})}; };
    return {run_of("a Vec", some, "nothing", {kConsume, kReleased}),
            run_of("none", none, "case 1", {"match_binds_temporary.make"}),
            run_of("a temporary", none, "nothing",
                   {"match_binds_temporary.bind", "match_binds_temporary.make", kConsume}),
            run_of("a wildcard", some, "nothing",
                   {"match_binds_temporary.ignore", kConsume, kReleased})};
}

[[nodiscard]] inline std::vector<Case> moves_in_loops() {
    constexpr std::string_view kConsume{"moves_in_loops.consume"};
    constexpr std::string_view kPeek{"moves_in_loops.peek"};
    constexpr std::string_view kFirst{"moves_in_loops.first_only"};
    constexpr std::string_view kReleased{"released 0 provider 0 size 2 align 1"};
    const auto rounds = [](std::uint64_t count) -> Arguments {
        return [count] { return std::vector{byte_vec({1, 2}), number(count)}; };
    };
    return {run_of("a packet", taken({1, 2}), "nothing", {kConsume, kReleased}),
            run_of("a look", borrowed({1}), "nothing", {kPeek}, {"vec [1] capacity 1 provider 0"}),
            run_of("a file opened again", given({number(1)}), kDone,
                   {"moves_in_loops.reopen", "opened 0 a.bin", "closed 0 a.bin", "opened 1 a.bin",
                    "closed 1 a.bin"}),
            run_of("a file in each round", given({number(2)}), kDone,
                   {"moves_in_loops.each", "opened 0 a.bin", "closed 0 a.bin", "opened 1 a.bin",
                    "closed 1 a.bin"}),
            run_of("taken in the first round", rounds(1), "nothing", {kFirst, kConsume, kReleased}),
            run_of("no round", rounds(0), "nothing", {kFirst, kPeek, kReleased})};
}

[[nodiscard]] inline std::vector<Case> moves_in_unreachable_code() {
    constexpr std::string_view kConsume{"moves_in_unreachable_code.consume"};
    constexpr std::string_view kReleased{"released 0 provider 0 size 1 align 1"};
    return {run_of("a packet", taken({1}), "nothing", {kConsume, kReleased}),
            run_of("a look", borrowed({1}), "nothing", {"moves_in_unreachable_code.peek"},
                   {"vec [1] capacity 1 provider 0"}),
            run_of("what comes before the return", taken({1}), "nothing",
                   {"moves_in_unreachable_code.done", kConsume, kReleased})};
}

[[nodiscard]] inline std::vector<Case> moves_restored_on_branch() {
    constexpr std::string_view kConsume{"moves_restored_on_branch.consume"};
    constexpr std::string_view kPeek{"moves_restored_on_branch.peek"};
    constexpr std::string_view kRoute{"moves_restored_on_branch.route"};
    constexpr std::string_view kSwap{"moves_restored_on_branch.swap_in"};
    constexpr std::string_view kFirst{"released 0 provider 0 size 1 align 1"};
    constexpr std::string_view kSecond{"released 1 provider 0 size 2 align 1"};
    const auto routed = [](bool flag) -> Arguments {
        return [flag] { return std::vector{byte_vec({1}), boolean(flag)}; };
    };
    const auto swapped = [](bool flag) -> Arguments {
        return [flag] { return std::vector{byte_vec({1}), byte_vec({2, 3}), boolean(flag)}; };
    };
    return {run_of("a packet", taken({1}), "nothing", {kConsume, kFirst}),
            run_of("a look", borrowed({1}), "nothing", {kPeek}, {"vec [1] capacity 1 provider 0"}),
            run_of("the branch", routed(true), "nothing", {kRoute, kConsume, kFirst}),
            run_of("past the branch", routed(false), "nothing", {kRoute, kPeek, kFirst}),
            run_of("no swap", swapped(false), "nothing", {kSwap, kPeek, kFirst, kSecond}),
            run_of("a swap", swapped(true), "nothing", {kSwap, kConsume, kFirst, kPeek, kSecond})};
}

[[nodiscard]] inline std::vector<Case> nested_read_call() {
    constexpr std::string_view kResize{"nested_read_call.resize"};
    constexpr std::string_view kPeek{"nested_read_call.peek_len"};
    const std::string left{"vec [1, 2] capacity 2 provider 0"};
    return {run_of("a resize", [] { return std::vector{lent(byte_vec({1, 2})), number(1)}; },
                   "nothing", {kResize}, {left}),
            run_of("a length", borrowed({1, 2}), "2", {kPeek}, {left}),
            run_of("one in the other", borrowed({1, 2}), "nothing",
                   {"nested_read_call.nested_read", kPeek, kResize}, {left})};
}

[[nodiscard]] inline std::vector<Case> option_of_allocator() {
    const auto all = [] {
        return std::vector{lent(chosen(1)), lent(chosen(0, {allocator(1)})),
                           lent(vec(0, {parts({allocator(0)}), parts({allocator(2)})})),
                           lent(vec(1, {byte_vec({9})}))};
    };
    return {run_of("two arenas and one Vec", all, "3", {"option_of_allocator.count"},
                   {"case 1", "case 0(allocator 1)",
                    "vec [[allocator 0], [allocator 2]] capacity 2 provider 0",
                    "vec [vec [9] capacity 1 provider 0] capacity 1 provider 0"})};
}

[[nodiscard]] inline std::vector<Case> struct_parameter_from() {
    const auto one = [] { return std::vector{lent(parts({byte_vec({1, 2})}))}; };
    const auto two = [] { return std::vector{lent(parts({byte_vec({1})})), viewed({7, 8, 9})}; };
    return {run_of("the head", one, "view [1]", {"struct_parameter_from.head"},
                   {"[vec [1, 2] capacity 2 provider 0]"}),
            run_of("the tail", two, "view 2 in storage 1 at 1", {"struct_parameter_from.tail"},
                   {"[vec [1] capacity 1 provider 0]", "[7, 8, 9]"})};
}

[[nodiscard]] inline std::vector<Case> temporary_view_in_statement() {
    constexpr std::string_view kPass{"temporary_view_in_statement.pass"};
    return {run_of("a buffer", taken({1}), "vec [1] capacity 1 provider 0", {kPass}),
            run_of("a view of a temporary", taken({1, 2, 3}), "3",
                   {"temporary_view_in_statement.temp_len", kPass,
                    "released 0 provider 0 size 3 align 1"})};
}

[[nodiscard]] inline std::vector<Case> two_allocators_from_static() {
    return {run_of("the heap", [] { return std::vector{lent(allocator(1)), lent(allocator(2))}; },
                   "allocator 0", {"two_allocators_from_static.heap"},
                   {"allocator 1", "allocator 2"})};
}

[[nodiscard]] inline std::vector<Case> unused_values() {
    return {run_of("a packet", [] { return std::vector{byte_vec({1}), number(0)}; }, "nothing",
                   {"unused_values.ignore", "released 0 provider 0 size 1 align 1"}),
            run_of("a buffer", [] { return std::vector{lent(byte_vec({1})), viewed({2})}; },
                   "nothing", {"unused_values.more_unused"},
                   {"vec [1] capacity 1 provider 0", "[2]"})};
}

[[nodiscard]] inline std::vector<Case> vec_allocator() {
    return {run_of("another of the same provider",
                   [] { return std::vector{lent(byte_vec({4}, 0, 2))}; },
                   "vec [] capacity 0 provider 2", {"vec_allocator.another"},
                   {"vec [4] capacity 1 provider 2"})};
}

[[nodiscard]] inline std::vector<Case> viewmut_reborrow() {
    constexpr std::string_view kZero{"viewmut_reborrow.zero_first"};
    return {run_of("a view", [] { return std::vector{viewed({1, 2})}; }, "nothing", {kZero},
                   {"[0, 2]"}),
            run_of("a whole Vec", borrowed({1, 2}), "nothing",
                   {"viewmut_reborrow.clear_head", kZero}, {"vec [0, 2] capacity 2 provider 0"}),
            run_of("a view twice", borrowed({3, 2}), "nothing",
                   {"viewmut_reborrow.reborrow", kZero, kZero},
                   {"vec [1, 2] capacity 2 provider 0"})};
}

[[nodiscard]] inline std::vector<Case> vec_clone() {
    const auto numbers = [] {
        ir::eval::Value held = vec(0, {number(1), number(2)});
        std::get<ir::eval::FakeVec>(held.data).provider = 2;
        return std::vector{lent(held)};
    };
    const std::string kept{"vec [1, 2] capacity 2 provider 2"};
    return {run_of("a copy", numbers, "case 0(vec [1, 2] capacity 2 provider 2)",
                   {"vec_clone.copied", "allocated 1 provider 2 size 8 align 4"}, {kept}),
            failing_allocation(
                0, run_of("no memory", numbers, "case 1(case 0)", {"vec_clone.copied"}, {kept}))};
}

[[nodiscard]] inline std::vector<Case> vec_extend() {
    const auto three = [] {
        return std::vector{lent(byte_vec({})), lent(byte_vec({9})), viewed({5})};
    };
    return {
        run_of("four extends", three, "case 0",
               {"vec_extend.gather", "allocated 1 provider 0 size 1 align 1",
                "allocated 2 provider 0 size 5 align 1", "released 1 provider 0 size 1 align 1",
                "allocated 3 provider 0 size 10 align 1", "released 2 provider 0 size 5 align 1"},
               {"vec [9, 1, 2, 3, 4, 2, 3, 4, 5] capacity 10 provider 0",
                "vec [9] capacity 1 provider 0", "[5]"})};
}

[[nodiscard]] inline std::vector<Case> vec_insert() {
    const auto both = [] {
        return std::vector{lent(vec(0, {number(1)})), lent(vec(1, {})), byte_vec({9})};
    };
    constexpr std::string_view kBoth{"vec_insert.both"};
    constexpr std::string_view kWider{"allocated 2 provider 0 size 8 align 4"};
    constexpr std::string_view kFirstGone{"released 0 provider 0 size 4 align 4"};
    return {run_of("a number and a group", both, "case 0",
                   {kBoth, kWider, kFirstGone, "allocated 3 provider 0 size 32 align 8"},
                   {"vec [1, 7] capacity 2 provider 0",
                    "vec [vec [9] capacity 1 provider 0] capacity 1 provider 0"}),
            failing_allocation(
                1, run_of("no memory for the group", both, "case 1(case 0)",
                          {kBoth, kWider, kFirstGone, "released 1 provider 0 size 1 align 1"},
                          {"vec [1, 7] capacity 2 provider 0", "vec [] capacity 0 provider 0"}))};
}

[[nodiscard]] inline std::vector<Case> vec_pop() {
    return {run_of("the last", [] { return std::vector{lent(vec(0, {number(4), number(5)}))}; },
                   "5", {"vec_pop.last"}, {"vec [4] capacity 2 provider 0"}),
            run_of("none", [] { return std::vector{lent(vec(0))}; }, "0", {"vec_pop.last"},
                   {"vec [] capacity 0 provider 0"})};
}

[[nodiscard]] inline std::vector<Case> vec_remove() {
    const auto two = [] {
        return std::vector{lent(vec(0, {vec(1, {number(1)}), vec(2, {number(2), number(3)})}))};
    };
    return {run_of("the first", two, "vec [1] capacity 1 provider 0", {"vec_remove.first"},
                   {"vec [vec [2, 3] capacity 2 provider 0] capacity 2 provider 0"})};
}

// ----- The list -----

inline constexpr std::string_view kNotLowered{"NX1001"};
inline constexpr std::string_view kNotSupported{"NX1002"};

struct Listed {
    std::string_view program;
    std::string_view first;       // the first diagnostic of nex build; none where it is built
    std::vector<Case> (*runs)();  // of a program that is built
    std::string_view why_no_run;  // of one that is built and has nothing to run
};

[[nodiscard]] constexpr Listed built(std::string_view program,
                                     std::vector<Case> (*runs)()) noexcept {
    return {.program = program, .first = {}, .runs = runs, .why_no_run = {}};
}

[[nodiscard]] constexpr Listed built_only(std::string_view program, std::string_view why) noexcept {
    return {.program = program, .first = {}, .runs = nullptr, .why_no_run = why};
}

[[nodiscard]] constexpr Listed out_of_scope(std::string_view program,
                                            std::string_view first) noexcept {
    return {.program = program, .first = first, .runs = nullptr, .why_no_run = {}};
}

inline constexpr std::array kPrograms{
    out_of_scope("pass/add_hot_loop.nex", kNotLowered),
    built("pass/allocator_heap.nex", corpus::allocator_heap),
    built("pass/append_marker.nex", corpus::append_marker),
    built("pass/call_arguments_accepted.nex", corpus::call_arguments_accepted),
    built("pass/catch_block_converts_error.nex", catch_block_converts_error),
    built("pass/catch_fallback_static.nex", catch_fallback_static),
    built_only("pass/comptime_assert_true.nex",
               "it has a constant and an assertion of the compiler, and no function"),
    built("pass/copy_take_argument.nex", copy_take_argument),
    built("pass/counter_main.nex", counter_main),
    built("pass/discard_with_underscore.nex", discard_with_underscore),
    built("pass/drop_block_fields.nex", corpus::drop_block_fields),
    out_of_scope("pass/drop_block_generic.nex", kNotLowered),
    built("pass/drop_block_names.nex", corpus::drop_block_names),
    built("pass/drop_block_reads_self.nex", corpus::drop_block_reads_self),
    built("pass/drop_block_return.nex", corpus::drop_block_return),
    built("pass/edit_markers.nex", corpus::edit_markers),
    built("pass/error_type_across_modules", error_type_across_modules),
    built_only(
        "pass/file_closable.nex",
        "its functions are the signature of an interface and close of File, which is built in"),
    out_of_scope("pass/enum_methods.nex", kNotLowered),
    built("pass/error_from_case.nex", corpus::error_from_case),
    built("pass/field_move_exits.nex", corpus::field_move_exits),
    out_of_scope("pass/field_move_generic.nex", kNotLowered),
    built("pass/field_move_in_take_fn.nex", corpus::field_move_in_take_fn),
    built("pass/field_move_refill.nex", corpus::field_move_refill),
    built("pass/field_move_sites.nex", corpus::field_move_sites),
    out_of_scope("pass/float_literals_with_context.nex", kNotLowered),
    built("pass/for_ranges.nex", for_ranges),
    built("pass/from_owner_result.nex", corpus::from_owner_result),
    built("pass/from_static.nex", corpus::from_static),
    built("pass/from_self_method.nex", corpus::from_self_method),
    built("pass/index_reads_own_length.nex", corpus::index_reads_own_length),
    built("pass/indexed_write_reads_root.nex", corpus::indexed_write_reads_root),
    built("pass/inspect_save_length.nex", corpus::inspect_save_length),
    built("pass/integer_literals_with_context.nex", integer_literals_with_context),
    out_of_scope("pass/interface_constraint.nex", kNotLowered),
    built("pass/leaving_match_arms.nex", corpus::leaving_match_arms),
    built("pass/lexical_forms.nex", lexical_forms),
    built("pass/lookup_display_code.nex", lookup_display_code),
    built("pass/match_arm_returns_binding.nex", match_arm_returns_binding),
    built("pass/match_binds_temporary.nex", corpus::match_binds_temporary),
    built("pass/match_edit_name.nex", corpus::match_edit_name),
    built("pass/match_edit_payloads.nex", corpus::match_edit_payloads),
    built("pass/match_edit_places.nex", corpus::match_edit_places),
    built("pass/match_lends_owner.nex", corpus::match_lends_owner),
    built("pass/match_lends_payload.nex", corpus::match_lends_payload),
    built("pass/match_take_copy_and_name.nex", corpus::match_take_copy_and_name),
    built("pass/match_take_field.nex", corpus::match_take_field),
    built("pass/match_take_payloads.nex", corpus::match_take_payloads),
    built("pass/match_take_temporary.nex", corpus::match_take_temporary),
    out_of_scope("pass/min_generic.nex", kNotLowered),
    built("pass/moves_in_loops.nex", corpus::moves_in_loops),
    built("pass/moves_in_unreachable_code.nex", corpus::moves_in_unreachable_code),
    built("pass/moves_restored_on_branch.nex", corpus::moves_restored_on_branch),
    built("pass/multi_module_decoder", multi_module_decoder),
    built("pass/nested_read_call.nex", corpus::nested_read_call),
    built("pass/option_of_allocator.nex", corpus::option_of_allocator),
    built("pass/option_view_result.nex", option_view_result),
    built("pass/partial_move_out_of_struct.nex", corpus::partial_move_out_of_struct),
    built("pass/payload_decoder.nex", payload_decoder),
    built("pass/payload_export.nex", payload_export),
    built("pass/opaque_type_alias.nex", opaque_type_alias),
    out_of_scope("pass/pub_import_reexport", kNotLowered),
    out_of_scope("pass/replace_generic.nex", kNotLowered),
    built("pass/replace_own_function.nex", corpus::replace_own_function),
    built("pass/replace_places.nex", corpus::replace_places),
    built("pass/row5_push_fails_midway.nex", corpus::row5_push_fails_midway),
    built("pass/row6_reserve_beyond_capacity.nex", corpus::row6_reserve_beyond_capacity),
    out_of_scope("pass/row7_generic_body_change/rev1", kNotLowered),
    out_of_scope("pass/row7_generic_body_change/rev2", kNotLowered),
    built("pass/scratch_reused_under_select_field.nex", corpus::scratch_reused_under_select_field),
    built("pass/select_field_from_input.nex", corpus::select_field_from_input),
    out_of_scope("pass/shadowing_in_inner_block.nex", kNotLowered),
    built("pass/static_data_views.nex", static_data_views),
    built("pass/struct_parameter_from.nex", corpus::struct_parameter_from),
    built("pass/subview_through_question.nex", subview_through_question),
    built("pass/temporary_view_in_statement.nex", corpus::temporary_view_in_statement),
    built("pass/push_takes_file.nex", corpus::push_takes_file),
    built("pass/two_allocators_from_static.nex", corpus::two_allocators_from_static),
    out_of_scope("pass/type_parameter_from.nex", kNotLowered),
    built("pass/unused_values.nex", corpus::unused_values),
    built("pass/unwrap_result_take.nex", unwrap_result_take),
    built("pass/vec_allocator.nex", corpus::vec_allocator),
    built("pass/vec_clone.nex", corpus::vec_clone),
    built("pass/vec_extend.nex", corpus::vec_extend),
    built("pass/vec_insert.nex", corpus::vec_insert),
    out_of_scope("pass/vec_new.nex", kNotLowered),
    built("pass/vec_pop.nex", corpus::vec_pop),
    built("pass/vec_remove.nex", corpus::vec_remove),
    built("pass/view_rebound_before_edit.nex", corpus::view_rebound_before_edit),
    built("pass/viewmut_edit_parameter_passed_on.nex", viewmut_edit_parameter_passed_on),
    built("pass/viewmut_part_as_edit_argument.nex", viewmut_part_as_edit_argument),
    built("pass/viewmut_reborrow.nex", corpus::viewmut_reborrow)};

}  // namespace nex::native::corpus
