#include "analysis/storage.hpp"

#include "analysis/analysis.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <span>
#include <utility>
#include <vector>

namespace nex::analysis::detail {

bool StorageFacts::holds_storage(TypeRef type) { return facts(type).storage; }

bool StorageFacts::holds_parameter(TypeRef type) { return facts(type).parameter; }

bool StorageFacts::visibly_holds(TypeRef type) { return facts(type).visible; }

bool StorageFacts::may_lend(TypeRef type) {
    const Facts& found = facts(type);
    return found.storage || found.parameter || analysis_.get().types.has_handed_off(type);
}

const StorageFacts::Facts& StorageFacts::facts(TypeRef type) {
    std::vector<TypeRef> work{type};
    while (!work.empty()) {
        const TypeRef next = work.back();
        if (facts_.contains(next)) {
            work.pop_back();
            continue;
        }
        const std::vector<TypeRef> parts = analysis_.get().types.arguments(next);
        const std::size_t before = work.size();
        std::ranges::copy_if(parts, std::back_inserter(work),
                             [this](TypeRef part) { return !facts_.contains(part); });
        if (work.size() == before) {
            facts_.emplace(next, facts_from_parts(next, parts));
            work.pop_back();
        }
    }
    return facts_.at(type);
}

StorageFacts::Facts StorageFacts::facts_from_parts(TypeRef type,
                                                   std::span<const TypeRef> parts) const {
    const TypeData& data = analysis_.get().types.get(type);
    const StorageHolders& holders = analysis_.get().storage;
    Facts found;
    switch (data.kind) {
        case TypeKind::view:
        case TypeKind::view_mut:
        case TypeKind::str:
        case TypeKind::string:
        case TypeKind::buffer:
            found.storage = true;
            found.visible = true;
            break;
        case TypeKind::array:
            found.storage = true;
            found.visible = true;
            found.parameter = facts_.at(parts.front()).parameter;
            break;
        case TypeKind::option:
        case TypeKind::result:
            for (const TypeRef part : parts) {
                const Facts& held = facts_.at(part);
                found.storage = found.storage || held.storage;
                found.parameter = found.parameter || held.parameter;
            }
            found.visible = facts_.at(parts.front()).visible;
            break;
        case TypeKind::structure:
        case TypeKind::enumeration:
            if (!data.symbol) {
                break;
            }
            found.storage = holders.borrowable.contains(*data.symbol);
            for (std::size_t at = 0; at < parts.size(); ++at) {
                if (holders.parameters.contains(std::pair{*data.symbol, at})) {
                    const Facts& held = facts_.at(parts[at]);
                    found.storage = found.storage || held.storage;
                    found.parameter = found.parameter || held.parameter;
                }
            }
            break;
        case TypeKind::generic_param:
            found.parameter = true;
            break;
        default:
            break;
    }
    return found;
}

}  // namespace nex::analysis::detail
