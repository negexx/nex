# The cases of the conformance corpus that expect an ownership code (NX02xx) which nex check does
# not yet give for that case. CMakeLists.txt passes -DPENDING=ok to run_corpus_case.cmake for them,
# so each must be clean: a case that starts to be reported fails its test until it is removed from
# this list. An entry is the id of a case, and one that is not a case stops the configure.
set(nex_corpus_pending
    fail/assign_to_let_binding.nex
    fail/catch_fallback_owner_consumed_while_live.nex
    fail/catch_fallback_view_of_local.nex
    fail/edit_argument_and_converted_mention.nex
    fail/edit_param_holds_view.nex
    fail/exchange_same_buffer_twice.nex
    fail/indexed_write_edit_in_index.nex
    fail/indexed_write_edit_in_value.nex
    fail/indexed_write_move_in_value.nex
    fail/inspect_clear_while_view_live.nex
    fail/nested_edit_in_call.nex
    fail/nested_move_in_call.nex
    fail/result_error_holds_view.nex
    fail/result_error_holds_view_local.nex
    fail/return_binding_with_local_origin.nex
    fail/return_binding_with_other_origin.nex
    fail/row1_return_view_of_local_array.nex
    fail/row3_clear_before_view_last_use.nex
    fail/select_field_returns_scratch.nex
    fail/view_of_temporary_bound.nex
    fail/viewmut_blocks_read.nex
    fail/viewmut_from_read_origin.nex
    fail/viewmut_read_parameter_passed_on.nex
    fail/viewmut_read_parameter_written.nex
    fail/viewmut_result_no_eligible_parameter.nex)
