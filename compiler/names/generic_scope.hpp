// The generic parameters in scope where a type is written (slice 4 spec, Name lookup): one frame
// for each declaration that declares some, which is indexed once when its generics are known and
// shared by everything inside the declaration. A method's frame links to the frame of its type, so
// the parameters of a type are stored once, whatever the number of its methods. Internal to
// nex_names.
#pragma once

#include "names/resolution.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nex::names::detail {

// An index into the frames of GenericScopes, never a pointer: the frames are added to.
struct GenericFrameId {
    std::uint32_t index{};

    friend bool operator==(const GenericFrameId&, const GenericFrameId&) = default;
};

// The generic parameters in scope at a place: the innermost frame, which links to the frames around
// it. No frame means that none is in scope.
struct TypeScope {
    std::optional<GenericFrameId> frame;

    friend bool operator==(const TypeScope&, const TypeScope&) = default;
};

// A generic parameter as its declaration lists it. The name is a copy, so nothing depends on the
// storage of the symbols.
struct GenericName {
    std::string name;
    SymbolId symbol;
};

// What the lookups of the generic scopes have done. It measures work and not time, so a test can
// bound it.
struct GenericWork {
    std::uint64_t frames{};   // frames made
    std::uint64_t entries{};  // names indexed, in all the frames
    std::uint64_t lookups{};  // names looked up
    std::uint64_t probes{};   // names compared by the lookups
};

class GenericScopes {
public:
    // The scope inside outer with these generics, in the order written. A name that is declared
    // twice is the later one. Gives outer itself when nothing is declared.
    [[nodiscard]] TypeScope open(TypeScope outer, std::vector<GenericName> declared);

    // The innermost generic parameter of that name: the frame of scope first, then the frames
    // around it. A search of each frame is a bisection, so its work grows with the logarithm of the
    // number of its names.
    [[nodiscard]] std::optional<SymbolId> find(const TypeScope& scope,
                                               std::string_view name) const noexcept;

    // Every generic parameter of the scope in the order written, the outermost frame first.
    [[nodiscard]] std::vector<SymbolId> declared(const TypeScope& scope) const;

    [[nodiscard]] GenericWork work() const noexcept { return work_; }

private:
    struct Entry {
        std::string name;
        SymbolId symbol;
    };

    struct Frame {
        std::optional<GenericFrameId> parent;
        std::vector<SymbolId> declared;  // in the order written
        std::vector<Entry> index;        // by name, one for each
    };

    std::vector<Frame> frames_;
    // Counted by find, which changes nothing else, so find stays const for every reader of the
    // tables. It is not synchronized: a const call on one object from two threads would race on
    // these counters. That cannot happen today, because the resolver is one thread (the project
    // starts none), and the counters are a statistic that no result depends on. A parallel resolver
    // must make them atomic or per thread first.
    mutable GenericWork work_;
};

}  // namespace nex::names::detail
