// Shared by the names tests: a package built from texts and resolved, and the lookups that the
// tests make in it.
#pragma once

#include "frontend/diagnostic_list.hpp"
#include "frontend/parser.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "names/resolve.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <ostream>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace names_fixture {

struct Module {
    std::string path;
    std::string text;
};

struct Checked {
    nex::SourceMap map;
    nex::names::Package package;
    nex::names::Resolution resolution;
};

// Adds each text as "src/<path with '.' as '/'>.nex", parses it (ADD_FAILURE on any parse
// diagnostic), then make_package and resolve.
[[nodiscard]] inline Checked check(std::vector<Module> modules, bool standalone = false,
                                   std::size_t max_diagnostics = nex::kDefaultMaxDiagnostics) {
    nex::SourceMap map;
    std::vector<nex::names::ParsedModule> parsed;
    for (auto& [path, text] : modules) {
        std::string file_path = path;
        std::ranges::replace(file_path, '.', '/');
        const auto file = map.add(std::format("src/{}.nex", file_path), std::move(text));
        if (!file) {
            ADD_FAILURE() << path << ": " << nex::to_string(file.error());
            continue;
        }
        auto result =
            nex::parse(map, *file, nex::kDefaultMaxDiagnostics, nex::DropBlocks::accepted);
        if (!result) {
            ADD_FAILURE() << path << ": " << nex::to_string(result.error());
            continue;
        }
        for (const nex::Diagnostic& diagnostic : result->diagnostics) {
            ADD_FAILURE() << path << ": " << diagnostic.message;
        }
        parsed.push_back(
            nex::names::ParsedModule{.path = std::move(path), .tree = std::move(result->tree)});
    }
    nex::names::Package package = nex::names::make_package(std::move(parsed), standalone);
    nex::names::Resolution resolution = nex::names::resolve(map, package, max_diagnostics);
    return Checked{
        .map = std::move(map), .package = std::move(package), .resolution = std::move(resolution)};
}

// One module "main", not standalone.
[[nodiscard]] inline Checked check_one(std::string text) {
    return check({Module{.path = "main", .text = std::move(text)}});
}

// One diagnostic as the tests state it. A PathOnly one has no module and line 0.
struct Reported {
    std::string code;
    std::string module;
    std::uint64_t line{};

    friend bool operator==(const Reported&, const Reported&) = default;

    friend std::ostream& operator<<(std::ostream& out, const Reported& reported) {
        std::print(out, "{{{}, {}, {}}}", reported.code, reported.module, reported.line);
        return out;
    }
};

// Diagnostics of the package, in the order given.
[[nodiscard]] inline std::vector<Reported> reported_of(const Checked& checked,
                                                       std::span<const nex::Diagnostic> found_in) {
    std::vector<Reported> all;
    for (const nex::Diagnostic& diagnostic : found_in) {
        Reported one{.code = diagnostic.code.text(), .module = {}, .line = 0};
        if (const auto* span = std::get_if<nex::Span>(&diagnostic.primary)) {
            const auto found = std::ranges::find(
                checked.package.modules, span->file,
                [](const nex::names::ParsedModule& parsed) { return parsed.tree.file(); });
            if (found != checked.package.modules.end()) {
                one.module = found->path;
            }
            one.line = checked.map.locate(span->file, span->begin).value_or(nex::LineColumn{}).line;
        }
        all.push_back(std::move(one));
    }
    return all;
}

// The diagnostics of the resolution, in order.
[[nodiscard]] inline std::vector<Reported> reported(const Checked& checked) {
    return reported_of(checked, checked.resolution.diagnostics);
}

[[nodiscard]] constexpr bool is_word_character(char character) noexcept {
    return character == '_' || (character >= '0' && character <= '9') ||
           (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z');
}

// The offset of the n-th whole-word match of needle in text, counted from 0.
[[nodiscard]] constexpr std::optional<std::size_t>
whole_word(std::string_view text, std::string_view needle, std::size_t occurrence) noexcept {
    for (std::size_t at = text.find(needle); at != std::string_view::npos;
         at = text.find(needle, at + 1)) {
        const std::size_t after = at + needle.size();
        if ((at > 0 && is_word_character(text[at - 1])) ||
            (after < text.size() && is_word_character(text[after]))) {
            continue;
        }
        if (occurrence == 0) {
            return at;
        }
        --occurrence;
    }
    return std::nullopt;
}

// The use at the n-th whole-word match of needle in module's text (ADD_FAILURE when there is none,
// and then the outcome is Failed).
[[nodiscard]] inline nex::names::NameUse use_of(const Checked& checked, std::string_view module,
                                                std::string_view needle,
                                                std::size_t occurrence = 0) {
    const nex::names::NameUse none{.kind = {}, .name = {}, .outcome = nex::names::Failed{}};
    const auto& modules = checked.package.modules;
    const auto found = std::ranges::find(modules, module, &nex::names::ParsedModule::path);
    if (found == modules.end()) {
        ADD_FAILURE() << "no module " << module;
        return none;
    }
    const std::string_view text = checked.map.text(found->tree.file()).value_or(std::string_view{});
    const std::optional<std::size_t> at = whole_word(text, needle, occurrence);
    if (!at) {
        ADD_FAILURE() << "no match " << occurrence << " of " << needle << " in " << module;
        return none;
    }
    const auto index = static_cast<std::size_t>(found - modules.begin());
    const auto use =
        nex::names::use_at(checked.resolution.modules[index], static_cast<std::uint32_t>(*at));
    if (!use) {
        ADD_FAILURE() << "no use at match " << occurrence << " of " << needle << " in " << module;
    }
    return use.value_or(none);
}

// The symbol that the use resolved to (ADD_FAILURE unless it is Resolved). The use is taken by
// value: with a reference, g++ 15 reports a dangling reference where the caller passes a temporary.
[[nodiscard]] inline const nex::names::Symbol& resolved(const Checked& checked,
                                                        const nex::names::NameUse use) {
    if (const auto* outcome = std::get_if<nex::names::Resolved>(&use.outcome)) {
        return nex::names::symbol(checked.resolution, outcome->symbol);
    }
    ADD_FAILURE() << "the use is not resolved";
    return checked.resolution.symbols.front();
}

// The reason of the use, when it is deferred.
[[nodiscard]] inline std::optional<nex::names::DeferReason>
deferred_reason(const Checked& checked, std::string_view module, std::string_view needle,
                std::size_t occurrence = 0) {
    const nex::names::NameUse use = use_of(checked, module, needle, occurrence);
    if (const auto* deferred = std::get_if<nex::names::Deferred>(&use.outcome)) {
        return deferred->reason;
    }
    return std::nullopt;
}

}  // namespace names_fixture
