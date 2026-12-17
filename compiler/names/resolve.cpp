#include "names/resolve.hpp"

#include "names/collect.hpp"
#include "names/context.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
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
    detail::collect_declarations(context);
    detail::finish(context, max_diagnostics);
    return std::move(context.result);
}

}  // namespace nex::names
