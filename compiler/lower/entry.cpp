// The entry of a package that nex build makes a program of: which main it is, and what is wrong
// with one that is none.
#include "analysis/analysis.hpp"
#include "frontend/syntax.hpp"
#include "lower/codes.hpp"
#include "lower/lowerer.hpp"
#include "names/package.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace nex::lower::detail {

std::vector<Lowerer::MainFunction> Lowerer::mains() const {
    std::vector<MainFunction> found;
    for (std::uint32_t at = 0; at < package_.get().modules.size(); ++at) {
        const names::ModuleId module{.index = at};
        const SyntaxTree& syntax = tree(module);
        for (const DeclId item : syntax.items()) {
            const auto* fn = std::get_if<FnId>(&syntax.decl(syntax.declaration_of(item)).data);
            if (fn == nullptr) {
                continue;
            }
            const Span name = syntax.span(syntax.fn(*fn).signature.name);
            if (spelled(name) == "main") {
                found.push_back({.module = module, .fn = *fn, .name = name});
            }
        }
    }
    return found;
}

bool Lowerer::starts_program(const MainFunction& main) const {
    const SyntaxTree& syntax = tree(main.module);
    const FnSignature& written = syntax.fn(main.fn).signature;
    if (!syntax.list(written.generics).empty() || !syntax.list(written.params).empty()) {
        return false;
    }
    if (!written.result) {
        return true;
    }
    // The type and not its spelling: an alias of i32 is i32, and a written `-> void` is no result.
    const std::optional<names::Signature> resolved = queries_.function(main.module, main.fn);
    if (!resolved) {
        return false;
    }
    const std::map<names::SymbolId, analysis::TypeRef>& returned = analysis_.get().returned;
    const auto result = returned.find(resolved->symbol);
    if (result == returned.end()) {
        return false;
    }
    if (written.throws) {
        // What is returned is a Result, whose value here must be void.
        return kind_of(analysis_.get().types.argument(result->second, 0)) ==
               analysis::TypeKind::void_type;
    }
    const analysis::TypeKind kind = kind_of(result->second);
    return kind == analysis::TypeKind::void_type || kind == analysis::TypeKind::i32;
}

void Lowerer::find_entry() {
    const std::vector<MainFunction> found = mains();
    if (found.empty()) {
        return;
    }
    const std::size_t earlier = build_reports_.size();
    const auto invalid = [this](Span at, std::string message,
                                std::vector<RelatedLocation> related) {
        build_reports_.push_back({.code = kInvalidMain,
                                  .severity = Severity::error,
                                  .message = std::move(message),
                                  .primary = at,
                                  .related = std::move(related),
                                  .help = std::nullopt});
    };
    const MainFunction& first = found.front();
    for (std::size_t at = 1; at < found.size(); ++at) {
        invalid(found[at].name, "a package has one `main`, and this is another",
                {{.span = first.name, .message = "the first `main` is here"}});
    }
    if (std::ranges::contains(package_.get().modules, "lib", &names::ParsedModule::path)) {
        invalid(first.name, "a package with `lib.nex` is a library, and a library has no `main`",
                {});
    }
    if (found.size() == 1 && !starts_program(first)) {
        invalid(first.name,
                "`main` must be `fn main()`, `fn main() -> i32` or `fn main() throws(E)`", {});
    }
    const auto declared = declared_.find({first.module, first.fn});
    if (build_reports_.size() == earlier && declared != declared_.end()) {
        // None where the error has a type with no IR, which the lowering of the body reports.
        module_.entry = declared->second.function;
    }
}

}  // namespace nex::lower::detail
