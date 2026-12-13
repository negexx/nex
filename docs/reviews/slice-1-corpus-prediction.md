# Slice 1 corpus prediction review

13 December 2026 · Blind review of the conformance corpus against `docs/language/reference.md`

## Method

Two reviewer agents (Claude Sonnet 5.5, high effort, read-only) each received only the language reference, the diagnostic registry and half of the corpus. The copy they saw had the `//!` header lines and the `// Reference:` comment lines blanked, which keeps the original line numbers, and every case was renamed `case_NNN` in a shuffled order. They predicted accept or reject, and for a reject the diagnostic code, the reported line and the deciding reference heading. They did not see the expected answers. The corpus author (a separate agent) wrote the programs and headers from the same reference.

## Round 1 (56 programs)

All 56 predictions (23 pass, 33 fail) match the headers: same verdict, same code and same line for every rejected program, and both revisions accepted for the two-revision case. No case was undecidable and none had more than one error.

Limits of this evidence. The reviewers and the author are the same model family, so they may share misreadings that a human or a compiler would not. The reviewers had the diagnostic registry, whose "Defined in" column points at reference headings. No compiler or parser checked any program; slice 3 adds the parser check and later slices add the rest. Round 1 ran against reference commit `4357c84` and corpus commit `fad965a`.

| Program | Header | Reviewer prediction | Deciding heading | Reviewer |
|---|---|---|---|---|
| `fail/assign_to_let_binding.nex` | NX0207 line 7 | NX0207 line 7 | Access modes and call sites | A |
| `fail/const_not_compile_time.nex` | NX0701 line 9 | NX0701 line 9 | Overflow and constants | B |
| `fail/const_overflow.nex` | NX0702 line 5 | NX0702 line 5 | Overflow and constants | A |
| `fail/constant_index_outside_array.nex` | NX0406 line 7 | NX0406 line 7 | Bounds-checked indexing and get | A |
| `fail/discarded_result.nex` | NX0501 line 8 | NX0501 line 8 | Discarded results | A |
| `fail/display_code_non_exhaustive.nex` | NX0402 line 14 | NX0402 line 14 | Exhaustive match | A |
| `fail/edit_param_holds_view.nex` | NX0208 line 5 | NX0208 line 5 | Edit parameters that hold views | B |
| `fail/exchange_same_buffer_twice.nex` | NX0204 line 8 | NX0204 line 8 | Edit exclusivity | B |
| `fail/expression_statement_not_call.nex` | NX0103 line 6 | NX0103 line 6 | Statements | A |
| `fail/from_two_names_syntax_error.nex` | NX0102 line 5 | NX0102 line 5 | The from clause names one eligible parameter | B |
| `fail/generic_over_view.nex` | NX0602 line 11 | NX0602 line 11 | Generics over views | B |
| `fail/inspect_clear_while_view_live.nex` | NX0201 line 27 | NX0201 line 27 | Whole-owner conflicts | A |
| `fail/min_struct_without_ordered.nex` | NX0601 line 15 | NX0601 line 15 | Ordered and Copy constraints | A |
| `fail/move_out_of_edit_parameter.nex` | NX0211 line 8 | NX0211 line 8 | Implicit transfer sites | A |
| `fail/narrowing_conversion.nex` | NX0403 line 6 | NX0403 line 6 | Narrowing and sign-changing conversions | B |
| `fail/non_bool_condition.nex` | NX0404 line 6 | NX0404 line 6 | Conditions and operand types | A |
| `fail/partial_move_out_of_struct.nex` | NX0210 line 11 | NX0210 line 11 | Partial moves | B |
| `fail/path_without_value.nex` | NX0504 line 11 | NX0504 line 11 | throw and return forms | A |
| `fail/private_function_other_module` | NX0302 src/main.nex:8 | NX0302 src/main.nex:8 | Private items across modules | A |
| `fail/propagate_outside_fallible.nex` | NX0502 line 8 | NX0502 line 8 | The propagation operator | A |
| `fail/row1_return_view_of_local_array.nex` | NX0202 line 7 | NX0202 line 7 | A view must not outlive its owner | B |
| `fail/row3_clear_before_view_last_use.nex` | NX0201 line 7 | NX0201 line 7 | Whole-owner conflicts | B |
| `fail/row4_move_on_branch_then_read.nex` | NX0203 line 12 | NX0203 line 12 | Moves across branches | A |
| `fail/select_field_returns_scratch.nex` | NX0205 line 12 | NX0205 line 12 | Every return must match the origin | B |
| `fail/struct_literal_missing_field.nex` | NX0407 line 11 | NX0407 line 11 | Struct literals | B |
| `fail/take_and_read_same_binding.nex` | NX0203 line 8 | NX0203 line 8 | Edit exclusivity table | A |
| `fail/throw_other_enum_case.nex` | NX0503 line 9 | NX0503 line 9 | throw and return forms | B |
| `fail/unresolved_name.nex` | NX0301 line 6 | NX0301 line 6 | Unresolved names | B |
| `fail/unterminated_block_comment.nex` | NX0101 line 7 | NX0101 line 7 | Comments / Source text and comments | A |
| `fail/use_after_close.nex` | NX0203 line 12 | NX0203 line 12 | Consuming methods and close | B |
| `fail/user_id_where_order_id_expected.nex` | NX0401 line 14 | NX0401 line 14 | Nominal type identity | A |
| `fail/viewmut_blocks_read.nex` | NX0209 line 9 | NX0209 line 9 | Edit exclusivity | B |
| `fail/viewmut_from_read_origin.nex` | NX0206 line 5 | NX0206 line 5 | ViewMut results need an edit origin | B |
| `pass/add_hot_loop.nex` | ok | ok | Types and matching rules; Typed errors | B |
| `pass/append_marker.nex` | ok | ok | Types and matching rules; Described signatures | B |
| `pass/call_arguments_accepted.nex` | ok | ok | Edit exclusivity; Borrow lifetime and last use | B |
| `pass/catch_fallback_static.nex` | ok | ok | catch with a fallback value; Static data | B |
| `pass/counter_main.nex` | ok | ok | Scope; Structs; Integer types and conversions | A |
| `pass/discard_with_underscore.nex` | ok | ok | Discarded results | A |
| `pass/from_self_method.nex` | ok | ok | The from clause names one eligible parameter; Origin of a returned view | B |
| `pass/inspect_save_length.nex` | ok | ok | Uses of a view; Whole-owner conflicts | B |
| `pass/lexical_forms.nex` | ok | ok | Comments; Literals; Integer literals | A |
| `pass/lookup_display_code.nex` | ok | ok | Exhaustive match; Nominal type identity | A |
| `pass/min_generic.nex` | ok | ok | Ordered and Copy constraints | A |
| `pass/moves_in_loops.nex` | ok | ok | Moves in loops | A |
| `pass/moves_restored_on_branch.nex` | ok | ok | Moves across branches | A |
| `pass/multi_module_decoder` | ok | ok | Modules; Private items across modules | B |
| `pass/option_view_result.nex` | ok | ok | Inferred origin; Views through results, options and match; Exhaustive match | A |
| `pass/payload_decoder.nex` | ok | ok | Tests and diagnostics; Inferred origin; The propagation operator | A |
| `pass/pub_import_reexport` | ok | ok | Modules | A |
| `pass/row5_try_push_fails_midway.nex` | ok | ok | Access modes and call sites; The propagation operator | B |
| `pass/row6_try_reserve_beyond_capacity.nex` | ok | ok | Integer literals; Discarded results | B |
| `pass/row7_generic_body_change` | ok | ok | Ordered and Copy constraints; Private items across modules | B |
| `pass/select_field_from_input.nex` | ok | ok | Two eligible parameters need from | B |
| `pass/static_data_views.nex` | ok | ok | Static data; No eligible parameter | A |
| `pass/viewmut_reborrow.nex` | ok | ok | Forming a ViewMut; Edit exclusivity | B |

## Reference problems round 1 found


Both reviewers still reached the expected answer. Each item below was a place where they had to assume a rule. The reference was edited to state each one (round 3 in the ledger), and the registry rows that said "Not named in the reference" were updated after that.

| Problem | Case | Disposition |
|---|---|---|
| Type of the `for` variable and range unification not stated | `pass/add_hot_loop` | Rule added |
| Unused `take` parameter: accepted or not | `pass/row5_try_push_fails_midway` | Rule added |
| `try_push` and `push_reserved` value mode for non-`Copy` elements not stated | row 5 | Stub signatures changed to `take value: T` |
| `NX0101`, `NX0103` not named in the reference. Reported lines for `NX0303`, `NX0304`, `NX0305`, `NX0703` missing | `fail/unterminated_block_comment`, `fail/expression_statement_not_call` | Examples and reported lines added |
| `pub import` re-export through a sibling module, and what `import version.{version}` binds | `pass/pub_import_reexport` | Rule added to Modules |
| Float literal typing and range | `pass/lexical_forms` | Rule added |
| `print` stub does not list integer widths | `pass/pub_import_reexport` | Stub changed |
| A module-qualified error type in `throws(...)` has no example | `pass/multi_module_decoder` | Example added |
| `usize` width against literal fit is target dependent | `pass/row6_try_reserve_beyond_capacity` | Stated that conformance assumes a 64-bit target |
| `NX0404` "reported at the operator" for an `if` condition | `fail/non_bool_condition` | Reported at the first line of the condition |
| One-diagnostic rule for a rejected signature easy to miss | `fail/viewmut_from_read_origin` | Own heading added |
| Attribute validity, and whether checking continues after a syntax error | no program | Rules added; no attribute programs |

## Round 2 (all 80 programs, final reference)

The reference changed after round 1 (commits `ebb11f9` and `bd682a3`, and 24 programs were added in `99555ea`), so the whole corpus was reviewed again on a fresh shuffle by three new reviewer agents with the same instructions, against reference commit `26acdb8`. The reviewers did not see round 1.

All 80 predictions (31 pass, 49 fail) match the headers, with no mismatch in verdict, code or line. Five rules the reviewers still had to assume were then written into the reference (round 4): a public signature may name a type the module imported without `pub`; the reported line of NX0102; a bare field name inside a method means the receiver's field and has the receiver as its origin; a ViewMut is live from its creation to its last use for NX0209; a package with no `main` and no `lib.nex` is a library. The reviewers marked five programs medium confidence: a bare field used as a view origin inside a method, a long program of lexical forms, the head restriction line, the Counter example, and an error type reached through a private import. All five were predicted correctly.

| Program | Header | Round 2 prediction |
|---|---|---|
| `fail/assign_to_let_binding.nex` | NX0207 line 7 | NX0207 line 7 |
| `fail/bad_digit_separator.nex` | NX0101 line 6 | NX0101 line 6 |
| `fail/comptime_assert_false.nex` | NX0703 line 6 | NX0703 line 6 |
| `fail/const_not_compile_time.nex` | NX0701 line 9 | NX0701 line 9 |
| `fail/const_overflow.nex` | NX0702 line 5 | NX0702 line 5 |
| `fail/constant_index_outside_array.nex` | NX0406 line 7 | NX0406 line 7 |
| `fail/discarded_result.nex` | NX0501 line 8 | NX0501 line 8 |
| `fail/display_code_non_exhaustive.nex` | NX0402 line 14 | NX0402 line 14 |
| `fail/duplicate_function_name.nex` | NX0303 line 9 | NX0303 line 9 |
| `fail/duplicate_import_name` | NX0303 src/main.nex:6 | NX0303 src/main.nex:6 |
| `fail/edit_param_holds_view.nex` | NX0208 line 5 | NX0208 line 5 |
| `fail/error_type_mismatch_across_modules` | NX0502 src/decode.nex:10 | NX0502 src/decode.nex:10 |
| `fail/exchange_same_buffer_twice.nex` | NX0204 line 8 | NX0204 line 8 |
| `fail/expression_statement_not_call.nex` | NX0103 line 6 | NX0103 line 6 |
| `fail/float_literal_overflows_f32.nex` | NX0403 line 6 | NX0403 line 6 |
| `fail/for_range_mixed_types.nex` | NX0401 line 6 | NX0401 line 6 |
| `fail/from_two_names_syntax_error.nex` | NX0102 line 5 | NX0102 line 5 |
| `fail/generic_over_view.nex` | NX0602 line 11 | NX0602 line 11 |
| `fail/import_cycle` | NX0304 src/b.nex:1 | NX0304 src/b.nex:1 |
| `fail/import_of_private_import` | NX0302 src/main.nex:1 | NX0302 src/main.nex:1 |
| `fail/inspect_clear_while_view_live.nex` | NX0201 line 27 | NX0201 line 27 |
| `fail/integer_literal_out_of_range.nex` | NX0403 line 6 | NX0403 line 6 |
| `fail/min_struct_without_ordered.nex` | NX0601 line 15 | NX0601 line 15 |
| `fail/move_out_of_edit_parameter.nex` | NX0211 line 8 | NX0211 line 8 |
| `fail/narrowing_conversion.nex` | NX0403 line 6 | NX0403 line 6 |
| `fail/non_bool_condition.nex` | NX0404 line 6 | NX0404 line 6 |
| `fail/number_runs_into_letter.nex` | NX0101 line 6 | NX0101 line 6 |
| `fail/partial_move_out_of_struct.nex` | NX0210 line 11 | NX0210 line 11 |
| `fail/path_without_value.nex` | NX0504 line 11 | NX0504 line 11 |
| `fail/private_function_other_module` | NX0302 src/main.nex:8 | NX0302 src/main.nex:8 |
| `fail/propagate_outside_fallible.nex` | NX0502 line 8 | NX0502 line 8 |
| `fail/row1_return_view_of_local_array.nex` | NX0202 line 7 | NX0202 line 7 |
| `fail/row3_clear_before_view_last_use.nex` | NX0201 line 7 | NX0201 line 7 |
| `fail/row4_move_on_branch_then_read.nex` | NX0203 line 12 | NX0203 line 12 |
| `fail/select_field_returns_scratch.nex` | NX0205 line 12 | NX0205 line 12 |
| `fail/struct_literal_in_if_head.nex` | NX0102 line 8 | NX0102 line 8 |
| `fail/struct_literal_missing_field.nex` | NX0407 line 11 | NX0407 line 11 |
| `fail/take_and_read_same_binding.nex` | NX0203 line 8 | NX0203 line 8 |
| `fail/throw_other_enum_case.nex` | NX0503 line 9 | NX0503 line 9 |
| `fail/unknown_attribute.nex` | NX0301 line 5 | NX0301 line 5 |
| `fail/unresolved_name.nex` | NX0301 line 6 | NX0301 line 6 |
| `fail/unterminated_block_comment.nex` | NX0101 line 7 | NX0101 line 7 |
| `fail/untyped_float_literal.nex` | NX0405 line 6 | NX0405 line 6 |
| `fail/untyped_integer_literal.nex` | NX0405 line 6 | NX0405 line 6 |
| `fail/use_after_close.nex` | NX0203 line 12 | NX0203 line 12 |
| `fail/use_after_try_push.nex` | NX0203 line 11 | NX0203 line 11 |
| `fail/user_id_where_order_id_expected.nex` | NX0401 line 14 | NX0401 line 14 |
| `fail/viewmut_blocks_read.nex` | NX0209 line 9 | NX0209 line 9 |
| `fail/viewmut_from_read_origin.nex` | NX0206 line 5 | NX0206 line 5 |
| `pass/add_hot_loop.nex` | ok | ok |
| `pass/append_marker.nex` | ok | ok |
| `pass/call_arguments_accepted.nex` | ok | ok |
| `pass/catch_fallback_static.nex` | ok | ok |
| `pass/comptime_assert_true.nex` | ok | ok |
| `pass/counter_main.nex` | ok | ok |
| `pass/discard_with_underscore.nex` | ok | ok |
| `pass/error_type_across_modules` | ok | ok |
| `pass/float_literals_with_context.nex` | ok | ok |
| `pass/for_ranges.nex` | ok | ok |
| `pass/from_self_method.nex` | ok | ok |
| `pass/inspect_save_length.nex` | ok | ok |
| `pass/integer_literals_with_context.nex` | ok | ok |
| `pass/lexical_forms.nex` | ok | ok |
| `pass/lookup_display_code.nex` | ok | ok |
| `pass/min_generic.nex` | ok | ok |
| `pass/moves_in_loops.nex` | ok | ok |
| `pass/moves_restored_on_branch.nex` | ok | ok |
| `pass/multi_module_decoder` | ok | ok |
| `pass/option_view_result.nex` | ok | ok |
| `pass/payload_decoder.nex` | ok | ok |
| `pass/pub_import_reexport` | ok | ok |
| `pass/row5_try_push_fails_midway.nex` | ok | ok |
| `pass/row6_try_reserve_beyond_capacity.nex` | ok | ok |
| `pass/row7_generic_body_change` | ok | ok |
| `pass/select_field_from_input.nex` | ok | ok |
| `pass/shadowing_in_inner_block.nex` | ok | ok |
| `pass/static_data_views.nex` | ok | ok |
| `pass/try_push_takes_file.nex` | ok | ok |
| `pass/unused_values.nex` | ok | ok |
| `pass/viewmut_reborrow.nex` | ok | ok |

Remaining limit: NX0305 (ambiguous root) has no program, because a corpus case has no manifest.

## Round 3 (24 programs added or changed after the branch reviews)

Two branch reviews (an Opus 5.5 reviewer and the GPT-6.3 Astra report in [slice-1-final-branch-review.md](slice-1-final-branch-review.md)) led to reference rounds 5 and 6 (commits `707b668` and `73e182d`) and to 22 new programs (commit `15bf7e4`) plus two changed ones (`pass/row7_generic_body_change`, whose revisions now print different output, and the new `fail/use_after_failed_try_push`). One fresh reviewer agent, again blind, predicted these 24 programs from the final reference and the registry.

All 24 predictions match the headers (verdict, code and line). The reviewer was medium confident on one case and asked for one rule to be stated: a `take` argument in a `match` scrutinee moves before any arm runs (`fail/use_after_failed_try_push`). The reference now says so. The reviewer also noted that `fail/nested_move_in_call` and `fail/nested_edit_in_call` put the call and the later argument on one line, so their line numbers do not test the "reported at the later argument" rule, and that the two `row7` revisions cannot be told apart by acceptance, so the check of different output belongs to a runner in a later slice.

Round 4 below repeats the blind prediction for every program after the last reference change.

## Round 4 (all 103 programs, final reference)

After reference commit `3393468` (the last change to the reference) and corpus commit `15bf7e4`, three fresh reviewer agents, blind and on a new shuffle, predicted all 103 programs (36 pass, 67 fail) from the reference and the registry alone.

All 103 predictions match the headers (verdict, code and line). No program was undecidable and none had a second error. Two cases were medium confidence (error type identity through a private import, and a `0xFFFF_FFFF_FFFF_FFFF` literal as `usize`).

Soft spots the reviewers named that no verdict depended on, left open on purpose: the reference does not state the largest `usize` literal outright (it only says 64 bits on the first targets); unused imports are never mentioned; the reporting token for `from a, b` and the line of a multi-line struct literal for NX0407 are decided by the general NX0102 and NX0407 rules, and no program has a multi-line case; an integer literal as the value of a generic `T` parameter relies on the integer-literal context rule. A future reference edit may state them.

The limits stand: the reviewers are the same model family as the author, and no compiler or parser has checked any program.
