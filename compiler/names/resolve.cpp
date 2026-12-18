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

Resolution resolve(const SourceMap& map, const Package& package, std::size_t max_diagnostics) {
    detail::Context context = detail::make_context(map, package);
    // The stages in order. tests/unit/names_diagnostic_work.hpp (and names_generic_work.hpp, for
    // the stages up to the bodies) replay them, so a change to the order is a change there.
    detail::collect_declarations(context);
    detail::resolve_imports(context);
    detail::report_cycles(context);
    detail::resolve_signatures(context);
    // The array lengths of the signatures, which may reject one.
    detail::resolve_signature_lengths(context);
    // Stage 6 (rejected signature): the bodies are not resolved after an error in a signature.
    context.result.signatures_rejected = detail::has_signature_error(context);
    if (!context.result.signatures_rejected) {
        detail::resolve_bodies(context);
    }
    detail::finish(context, max_diagnostics);
    // For queries.hpp. After finish, which empties what refers to the reports of the context.
    context.result.tables = std::move(context.tables);
    return std::move(context.result);
}

}  // namespace nex::names
