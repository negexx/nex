# The cases of the conformance corpus that expect an ownership code (NX02xx) which nex check does
# not yet give for that case. CMakeLists.txt passes -DPENDING=ok to run_corpus_case.cmake for them,
# so each must be clean: a case that starts to be reported fails its test until it is removed from
# this list. An entry is the id of a case, and one that is not a case stops the configure.
set(nex_corpus_pending
    fail/inspect_clear_while_view_live.nex
    fail/return_binding_with_other_origin.nex
    fail/select_field_returns_scratch.nex)
