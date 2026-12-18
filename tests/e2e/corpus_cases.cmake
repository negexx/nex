# What the scripts and CMakeLists.txt of the corpus tests share: which entries are the cases of
# the corpus, and what the test of a case is called. A case is an entry of pass/ or fail/ that
# holds a .nex file: the id of a case is pass/<entry> or fail/<entry>, the name of its test is
# nex_corpus_ and the id with "/" replaced by "_". Every name below pass/ and fail/ is made of
# letters, digits, "_", "." and "-" (conformance-corpus contract), so no id holds ";" or "/".

# Sets the variable named by out to the ids of the cases that the given .nex files belong to, each
# once, in byte order. corpus is the conformance directory, files the .nex files below pass/ and
# fail/.
function(nex_corpus_cases_of corpus files out)
    set(cases "")
    foreach(file IN LISTS files)
        file(RELATIVE_PATH relative "${corpus}" "${file}")
        string(REGEX MATCH "^(pass|fail)/[^/]+" case "${relative}")
        list(APPEND cases "${case}")
    endforeach()
    list(REMOVE_DUPLICATES cases)
    list(SORT cases)
    set(${out} "${cases}" PARENT_SCOPE)
endfunction()

# Sets the variable named by out to the name of the test of the case with this id.
function(nex_corpus_test_name case out)
    string(REPLACE "/" "_" name "nex_corpus_${case}")
    set(${out} "${name}" PARENT_SCOPE)
endfunction()
