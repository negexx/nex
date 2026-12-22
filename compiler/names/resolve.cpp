#include "names/resolve.hpp"

#include "names/bodies.hpp"
#include "names/collect.hpp"
#include "names/context.hpp"
#include "names/cycles.hpp"
#include "names/imports.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "names/signatures.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>

namespace nex::names {

std::optional<NameUse> use_at(const ModuleResolution& module, std::uint32_t begin) noexcept {
    const auto found = std::ranges::lower_bound(module.uses, begin, {},
                                                [](const NameUse& use) { return use.name.begin; });
    if (found == module.uses.end() || found->name.begin != begin) {
        return std::nullopt;
    }
    return *found;
}

const Symbol& symbol(const Resolution& resolution, SymbolId id) noexcept {
    return resolution.symbols[id.index];
}

namespace detail {

void run_stages(Context& context) {
    collect_declarations(context);
    resolve_imports(context);
    report_cycles(context);
    resolve_signatures(context);
    // The array lengths of the signatures, which may reject one.
    resolve_signature_lengths(context);
    // Stage 6 (rejected signature): the bodies are not resolved after an error in a signature.
    context.result.signatures_rejected = has_signature_error(context);
    if (!context.result.signatures_rejected) {
        resolve_bodies(context);
    }
}

}  // namespace detail

Resolution resolve(const SourceMap& map, const Package& package, std::size_t max_diagnostics) {
    detail::Context context = detail::make_context(map, package);
    detail::run_stages(context);
    detail::finish(context, max_diagnostics);
    // For queries.hpp. After finish, which empties what refers to the reports of the context.
    context.result.tables = std::move(context.tables);
    return std::move(context.result);
}

}  // namespace nex::names
