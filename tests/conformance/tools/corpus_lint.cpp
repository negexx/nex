// corpus_lint checks corpus layout, headers, coverage and the diagnostic registry.
// See docs/contracts/conformance-corpus.md. The tool does not parse Nex. Unreadable input throws
// std::runtime_error, which run_cli reports; no other code throws on purpose.

#include "corpus_lint.hpp"

#include <cstddef>
#include <iostream>
#include <ranges>
#include <span>

int main(int argc, char** argv) {
    const std::span<char* const> args(argv, static_cast<std::size_t>(argc));
    return corpus_lint::run_cli(args | std::views::drop(1), std::cout, std::cerr);
}
