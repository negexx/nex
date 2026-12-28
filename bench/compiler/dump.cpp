// nex_dump <file or package>: prints what the checker's library gives for a package, for the
// library comparison of the slice 6 refactor (docs/specs/2026-12-26-slice-6-refactor.md): the dump
// of the determinism tests, then with their raw numbers the uses of generics of each module, the
// instances in the order reached, the list of arguments of each type and every list node. Build it
// from two trees and compare the outputs with compare.mjs --dump. Exit status 0 when the package
// was analyzed, 1 when it did not get that far (its diagnostics are on standard error), 2 for wrong
// usage, 70 when the tool itself failed, as with nex.
#include "analysis/analysis.hpp"
#include "analysis_dump.hpp"
#include "frontend/parser.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "names/resolve.hpp"
#include "nex/native_path.hpp"
#include "nex/package_load.hpp"
#include "nex/source_input.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"
#include "support/text_render.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <format>
#include <iterator>
#include <map>
#include <print>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {

constexpr int kStoppedStatus = 1;
constexpr int kUsageStatus = 2;
constexpr int kFailedStatus = 70;

[[nodiscard]] nex::LoadedPackage load(std::string_view argument) {
    if (const auto native = nex::native_path(argument)) {
        std::error_code error;
        if (std::filesystem::is_directory(*native, error)) {
            return nex::load_directory(argument, *native, nex::kSourceSizeLimit);
        }
    }
    return nex::load_file(argument, nex::kSourceSizeLimit);
}

// One line for each use: the number of the expression or type, the declaration and the two lists.
[[nodiscard]] std::string uses(std::string_view what,
                               const std::map<std::uint32_t, nex::analysis::GenericUse>& found) {
    std::string out;
    for (const auto& [id, use] : found) {
        std::format_to(std::back_inserter(out), "{} {} declaration {} lists {} {}\n", what, id,
                       use.declaration.index, use.type_arguments.index, use.arguments.index);
    }
    return out;
}

// The list of arguments of each type, and what each list node holds, by their numbers.
[[nodiscard]] std::string numbered(const nex::analysis::TypeTable& types) {
    std::string out;
    for (std::uint32_t id = 0; id < types.size(); ++id) {
        std::format_to(std::back_inserter(out), "arguments {} list {}\n", id,
                       types.get(nex::analysis::TypeRef{.index = id}).arguments.index);
    }
    for (std::uint32_t id = 0; id < types.lists(); ++id) {
        const nex::analysis::ListNode node = types.list_node(nex::analysis::ListRef{.index = id});
        std::format_to(std::back_inserter(out), "list {} size {} height {} count {}:", id,
                       node.size, node.height, node.count);
        for (const std::uint32_t item : node.items | std::views::take(node.count)) {
            std::format_to(std::back_inserter(out), " {}", item);
        }
        out += '\n';
    }
    std::format_to(std::back_inserter(out), "types {} lists {}\n", types.size(), types.lists());
    return out;
}

[[nodiscard]] std::string raw_tables(const nex::analysis::Analysis& analysis) {
    std::string out;
    for (std::size_t index = 0; index < analysis.modules.size(); ++index) {
        std::format_to(std::back_inserter(out), "generics of module {}\n", index);
        out += uses("use", analysis.modules[index].generic_uses);
        out += uses("written", analysis.modules[index].generic_types);
    }
    for (const nex::analysis::Instance& instance : analysis.instances) {
        std::format_to(std::back_inserter(out), "instance {} lists {} {}\n",
                       instance.declaration.index, instance.type_arguments.index,
                       instance.arguments.index);
    }
    out += numbered(analysis.types);
    return out;
}

[[nodiscard]] constexpr bool has_error(std::span<const nex::Diagnostic> found) noexcept {
    return std::ranges::contains(found, nex::Severity::error, &nex::Diagnostic::severity);
}

// Says why the package was not analyzed.
[[nodiscard]] int stopped(const nex::SourceMap& map, std::span<const nex::Diagnostic> found) {
    std::print(stderr, "{}", nex::render_text(map, found));
    return kStoppedStatus;
}

[[nodiscard]] int dump_package(std::string_view argument) {
    // Each stage stops at what stops tools/nex/check.cpp: any diagnostic of the loader or of the
    // parser, and an error of the names.
    const nex::LoadedPackage loaded = load(argument);
    if (!loaded.diagnostics.empty()) {
        return stopped(loaded.map, loaded.diagnostics);
    }
    std::vector<nex::names::ParsedModule> modules;
    std::vector<nex::Diagnostic> unparsed;
    for (const nex::LoadedModule& module : loaded.modules) {
        auto parsed = nex::parse(loaded.map, module.file);
        if (!parsed) {
            std::println(stderr, "nex_dump: {} cannot be parsed", module.path);
            return kFailedStatus;
        }
        std::ranges::move(parsed->diagnostics, std::back_inserter(unparsed));
        modules.push_back({.path = module.path, .tree = std::move(parsed->tree)});
    }
    if (!unparsed.empty()) {
        return stopped(loaded.map, unparsed);
    }
    const nex::names::Package package =
        nex::names::make_package(std::move(modules), loaded.standalone);
    const nex::names::Resolution resolution = nex::names::resolve(loaded.map, package);
    if (has_error(resolution.diagnostics)) {
        return stopped(loaded.map, resolution.diagnostics);
    }
    const nex::analysis::Analysis analysis =
        nex::analysis::analyze(loaded.map, package, resolution);
    std::print("{}{}", analysis_fixture::dump(package, resolution, analysis), raw_tables(analysis));
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    const std::span<char*> arguments{argv, static_cast<std::size_t>(argc)};
    if (arguments.size() != 2) {
        std::println(stderr, "usage: nex_dump <file or package>");
        return kUsageStatus;
    }
    try {
        return dump_package(arguments[1]);
    } catch (const std::exception& error) {
        std::println(stderr, "nex_dump: {}", error.what());
        return kFailedStatus;
    }
}
