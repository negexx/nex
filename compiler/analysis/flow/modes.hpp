// How an instruction takes a value (slice 7 spec, Values; reference, implicit transfer sites):
// whether its type is Copy and holds a view, the access that its site gives, and the modes that a
// callee declares. What is not known is open, and never guessed.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/flow/graph.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace nex::analysis::flow::detail {

enum class Copyness : std::uint8_t { yes, no, open };

// Where a value is taken. transfer: an implicit transfer site of the reference. open: an operand
// whose modes are not known.
enum class Site : std::uint8_t { transfer, read, edit, view_read, view_edit, open };

[[nodiscard]] constexpr Access transfer_of(Copyness copy) noexcept {
    switch (copy) {
        case Copyness::yes:
            return Access::copy;
        case Copyness::no:
            return Access::move;
        case Copyness::open:
            return Access::transfer_open;
    }
    std::unreachable();
}

// A read copies a Copy value that holds no view, and borrows anything else.
[[nodiscard]] constexpr Access access_at(Site site, Copyness copy, bool holds_view) noexcept {
    switch (site) {
        case Site::transfer:
            return transfer_of(copy);
        case Site::read:
            return copy == Copyness::yes && !holds_view ? Access::copy : Access::borrow_read;
        case Site::edit:
            return Access::borrow_edit;
        case Site::view_read:
            return Access::view_read;
        case Site::view_edit:
            return Access::view_edit;
        case Site::open:
            return Access::access_open;
    }
    std::unreachable();
}

enum class ParamMode : std::uint8_t { read, edit, take };

struct CallModes {
    std::optional<ParamMode> receiver;  // none: a static call or a function
    std::vector<ParamMode> params;
    // What a view in the result is borrowed from. A result with none, or a none here, is of static
    // data only.
    std::optional<Origin> origin = std::nullopt;
};

// The parameter modes of a method of a built-in type, both by name, whose table row lists these.
[[nodiscard]] std::vector<ParamMode> builtin_params(std::string_view owner, std::string_view name,
                                                    std::span<const AccessMode> listed);

// The name that the built-in table has for the type of a value of that kind: every array has one
// type, which has no kind of its own among the shapes. Empty for a kind that is not built in.
[[nodiscard]] std::string_view builtin_type_name(TypeKind kind) noexcept;

// What the types and the declarations of an accepted package say. Found once for each type, and
// iteratively. The arguments must outlive it.
class Modes {
public:
    Modes(const SourceMap& map, const names::Package& package, const names::Resolution& resolution,
          const Analysis& analysis);

    [[nodiscard]] Copyness copyness(TypeRef type);
    // Whether the type is a View, a ViewMut or a str, or has a type argument of which that is so,
    // at any depth.
    [[nodiscard]] bool holds_view(TypeRef type);
    // Of a function, a method or a signature of an interface, from its declaration, and of a
    // built-in method from the built-in table, where owner is the name that the table has for its
    // type; print and assert read their argument. A built-in method borrows from its receiver. None
    // for a field, for what the table does not name and for what is no call.
    [[nodiscard]] std::optional<CallModes> call_modes(const Target& target,
                                                      std::string_view owner) const;

private:
    // Of a function, a method or a signature of an interface.
    [[nodiscard]] std::optional<Origin> origin_of(names::SymbolId callee) const;
    // Of an enum: whether no case has a payload.
    [[nodiscard]] bool payload_free(names::SymbolId enumeration);
    // Of a generic parameter: whether a constraint of it is the built-in Copy.
    [[nodiscard]] bool declared_copy(names::SymbolId parameter) const;

    std::reference_wrapper<const names::Package> package_;
    std::reference_wrapper<const names::Resolution> resolution_;
    std::reference_wrapper<const TypeTable> types_;
    std::reference_wrapper<const std::map<names::SymbolId, Origin>> origins_;
    std::map<TypeRef, Copyness> copy_;
    std::map<TypeRef, bool> view_;
    std::map<names::SymbolId, bool> payload_free_;
};

}  // namespace nex::analysis::flow::detail
