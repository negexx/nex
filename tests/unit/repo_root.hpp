// The repository root, for the tests that read files of the repository. It needs no library of the
// compiler.
#pragma once

#include <filesystem>
#include <source_location>
#include <system_error>

namespace nex_test {

// The first directory, from `start` up to the root of the file system, that holds this header at
// tests/unit/repo_root.hpp, or an empty path when none does.
[[nodiscard]] inline std::filesystem::path root_above(std::filesystem::path start) {
    std::error_code error;
    while (!start.empty()) {
        if (std::filesystem::exists(start / "tests" / "unit" / "repo_root.hpp", error)) {
            return start;
        }
        const std::filesystem::path parent = start.parent_path();
        start = parent == start ? std::filesystem::path{} : parent;
    }
    return {};
}

// The repository root, found from the location of this header (tests/unit/repo_root.hpp), so it
// does not depend on the file that includes it or on the working directory. Tests read docs/ and
// tests/conformance/ below it. When the path that the compiler recorded does not exist (the tests
// were built elsewhere and run here), the root is looked for above the current directory instead.
[[nodiscard]] inline std::filesystem::path repo_root() {
    const std::filesystem::path here{std::source_location::current().file_name()};
    std::filesystem::path root = here.parent_path().parent_path().parent_path();
    std::error_code error;
    if (std::filesystem::exists(here, error)) {
        return root;
    }
    const std::filesystem::path found = root_above(std::filesystem::current_path(error));
    return found.empty() ? root : found;
}

}  // namespace nex_test
