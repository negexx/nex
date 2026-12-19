// A diagnostic of the resolver that is not yet a message: what a lookup found, in a few words, so
// that a name that fails again and again costs one small record each and not one message each.
// Messages embed names of declarations, which can be long, so formatting every failure would take
// memory in proportion to the uses times the length of the name, and a missing name is reported
// once for each module and place anyway (slice 4 spec, Diagnostics; ADR 0011, decision 10). Only
// the diagnostics that the limit keeps are formatted, when the resolver orders them. Internal to
// nex_names.
#pragma once

#include "names/missing_name.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <cstdint>
#include <optional>
#include <string_view>

namespace nex::names::detail {

// Each kind has one message, which `format_pending` (messages.cpp) writes. The comments name the
// fields that it reads.
enum class PendingKind : std::uint8_t {
    // NX0301 about a name that does not exist. The first group has the place of the name in
    // `owner`.
    needs_value_of_type,  // `text` needs a value of type `owner`
    no_static_or_case,    // `owner` has no static fn or case `text`
    not_a_module,         // `owner` is not a module, so it has no `text`
    no_module_item,       // module `owner` has no item `text`
    no_case,              // `owner` has no case `text`
    no_member,            // `owner` has no member `text`
    is_a_case,            // `text` is a case and needs its type
    is_static_fn,         // `text` is a static fn and takes no receiver
    // The place of these is a name space.
    not_declared,         // `text` is not declared
    not_declared_method,  // the same, with the help to call the method of self
    self_outside_method,  // `self` is declared only in a method with a receiver
    no_module_path,       // module `text` does not exist
    unknown_attribute,    // unknown attribute `@text`
    // NX0301 about a name that exists, so each use is reported.
    not_a_type,  // `text` is not a type
    // NX0302. `subject` is the symbol whose name is "declared here without pub".
    private_member,       // `owner` is private to its module
    private_module_item,  // `text` is private to module `owner`
    // NX0303. `owner` is the repeated symbol, `subject` the first one that was found. Of a member,
    // the first one is the member that holds the name when the resolver is done (an impl method in
    // an earlier place replaces it after the repeat was found), so the message reads it then.
    duplicate,  // `owner` is already declared in this scope, or is a member of its parent
};

struct Pending {
    PendingKind kind{};
    Span primary{};
    SymbolId owner{};
    SymbolId subject{};
    std::string_view text;  // as written; views the source map or keep_module_path
};

// What a diagnostic of this kind is about when it is about a name that does not exist. Of the
// diagnostics with one Missing in one module, the first in diagnostic order is kept.
[[nodiscard]] constexpr std::optional<Missing> missing_of(const Pending& pending) noexcept {
    using enum PendingKind;
    switch (pending.kind) {
        case needs_value_of_type:
        case no_static_or_case:
        case not_a_module:
        case no_module_item:
        case no_case:
        case no_member:
        case is_a_case:
        case is_static_fn:
            return Missing{.place = pending.owner, .name = pending.text};
        case not_declared:
        case not_declared_method:
        case self_outside_method:
            return Missing{.place = NameSpace::bare, .name = pending.text};
        case no_module_path:
            return Missing{.place = NameSpace::module_path, .name = pending.text};
        case unknown_attribute:
            return Missing{.place = NameSpace::attribute, .name = pending.text};
        case not_a_type:
        case private_member:
        case private_module_item:
        case duplicate:
            break;
    }
    return std::nullopt;
}

}  // namespace nex::names::detail
