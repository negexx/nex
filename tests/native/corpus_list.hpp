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

// The events of a run, from words: "opened ...", "closed ..." and "cleaned ..." as they are, and
// any other is the function that is entered, with its module.
[[nodiscard]] inline Events events_of(const std::vector<std::string_view>& words) {
    Events events;
    events.reserve(words.size());
    for (const std::string_view word : words) {
        const bool is_file = word.starts_with("opened ") || word.starts_with("closed ") ||
                             word.starts_with("cleaned ");
        events.push_back(is_file ? std::string{word} : std::format("called {}", word));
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
    out_of_scope("pass/allocator_heap.nex", kNotSupported),
    out_of_scope("pass/append_marker.nex", kNotSupported),
    out_of_scope("pass/call_arguments_accepted.nex", kNotSupported),
    built("pass/catch_block_converts_error.nex", catch_block_converts_error),
    built("pass/catch_fallback_static.nex", catch_fallback_static),
    built_only("pass/comptime_assert_true.nex",
               "it has a constant and an assertion of the compiler, and no function"),
    built("pass/copy_take_argument.nex", copy_take_argument),
    built("pass/counter_main.nex", counter_main),
    built("pass/discard_with_underscore.nex", discard_with_underscore),
    built("pass/error_type_across_modules", error_type_across_modules),
    built_only(
        "pass/file_closable.nex",
        "its functions are the signature of an interface and close of File, which is built in"),
    out_of_scope("pass/float_literals_with_context.nex", kNotLowered),
    built("pass/for_ranges.nex", for_ranges),
    out_of_scope("pass/from_owner_result.nex", kNotSupported),
    out_of_scope("pass/from_static.nex", kNotSupported),
    out_of_scope("pass/from_self_method.nex", kNotSupported),
    out_of_scope("pass/index_reads_own_length.nex", kNotSupported),
    out_of_scope("pass/indexed_write_reads_root.nex", kNotSupported),
    out_of_scope("pass/inspect_save_length.nex", kNotSupported),
    built("pass/integer_literals_with_context.nex", integer_literals_with_context),
    out_of_scope("pass/interface_constraint.nex", kNotLowered),
    built("pass/lexical_forms.nex", lexical_forms),
    built("pass/lookup_display_code.nex", lookup_display_code),
    built("pass/match_arm_returns_binding.nex", match_arm_returns_binding),
    out_of_scope("pass/match_binds_temporary.nex", kNotSupported),
    out_of_scope("pass/min_generic.nex", kNotLowered),
    out_of_scope("pass/moves_in_loops.nex", kNotSupported),
    out_of_scope("pass/moves_in_unreachable_code.nex", kNotSupported),
    out_of_scope("pass/moves_restored_on_branch.nex", kNotSupported),
    built("pass/multi_module_decoder", multi_module_decoder),
    out_of_scope("pass/nested_read_call.nex", kNotSupported),
    out_of_scope("pass/option_of_allocator.nex", kNotSupported),
    built("pass/option_view_result.nex", option_view_result),
    built("pass/payload_decoder.nex", payload_decoder),
    built("pass/payload_export.nex", payload_export),
    built("pass/opaque_type_alias.nex", opaque_type_alias),
    out_of_scope("pass/pub_import_reexport", kNotLowered),
    out_of_scope("pass/row5_push_fails_midway.nex", kNotSupported),
    out_of_scope("pass/row6_reserve_beyond_capacity.nex", kNotSupported),
    out_of_scope("pass/row7_generic_body_change/rev1", kNotLowered),
    out_of_scope("pass/row7_generic_body_change/rev2", kNotLowered),
    out_of_scope("pass/scratch_reused_under_select_field.nex", kNotSupported),
    out_of_scope("pass/select_field_from_input.nex", kNotSupported),
    out_of_scope("pass/shadowing_in_inner_block.nex", kNotLowered),
    built("pass/static_data_views.nex", static_data_views),
    out_of_scope("pass/struct_parameter_from.nex", kNotSupported),
    built("pass/subview_through_question.nex", subview_through_question),
    out_of_scope("pass/temporary_view_in_statement.nex", kNotSupported),
    out_of_scope("pass/push_takes_file.nex", kNotSupported),
    out_of_scope("pass/two_allocators_from_static.nex", kNotSupported),
    out_of_scope("pass/type_parameter_from.nex", kNotLowered),
    out_of_scope("pass/unused_values.nex", kNotSupported),
    built("pass/unwrap_result_take.nex", unwrap_result_take),
    out_of_scope("pass/vec_allocator.nex", kNotSupported),
    out_of_scope("pass/vec_clone.nex", kNotSupported),
    out_of_scope("pass/vec_extend.nex", kNotSupported),
    out_of_scope("pass/vec_insert.nex", kNotSupported),
    out_of_scope("pass/vec_new.nex", kNotLowered),
    out_of_scope("pass/vec_pop.nex", kNotSupported),
    out_of_scope("pass/vec_remove.nex", kNotSupported),
    out_of_scope("pass/view_rebound_before_edit.nex", kNotSupported),
    built("pass/viewmut_edit_parameter_passed_on.nex", viewmut_edit_parameter_passed_on),
    built("pass/viewmut_part_as_edit_argument.nex", viewmut_part_as_edit_argument),
    out_of_scope("pass/viewmut_reborrow.nex", kNotSupported)};

}  // namespace nex::native::corpus
