// The typed IDs of the syntax tree and the span that its nodes store. Part of syntax.hpp, which
// documents them: include that.
#pragma once

#include "support/source_map.hpp"

#include <compare>
#include <concepts>
#include <cstdint>
#include <type_traits>

namespace nex {

// A typed index into one arena of one tree: an aggregate of one 32-bit index. Each Tag makes a type
// of its own, so two IDs of different kinds do not convert and do not compare.
template <typename Tag> struct Id {
    std::uint32_t index{};

    friend bool operator==(const Id&, const Id&) = default;
    friend std::strong_ordering operator<=>(const Id&, const Id&) = default;
};

using DeclId = Id<struct DeclTag>;

// The index of a function declaration in the function arena (FnDecl). A declaration of a function
// holds one, so that DeclNode stays at 36 bytes: its span (8) and the largest alternative of its
// variant, with the tag. An alternative larger than that goes out of line.
using FnId = Id<struct FnTag>;

// The indexes of the declaration payloads that live out of line, as FnId does, so that DeclNode
// stays at 36 bytes (the rule: no alternative of DeclData is larger than an ImportDecl or a
// ConstDecl, 24 bytes each): a struct, an enum, an interface and an impl each have an arena of
// their own. The members of a struct or an impl and the method signatures of an interface are nodes
// of two more.
using StructId = Id<struct StructTag>;
using EnumId = Id<struct EnumTag>;
using InterfaceId = Id<struct InterfaceTag>;
using ImplId = Id<struct ImplTag>;
using MemberId = Id<struct MemberTag>;
using SigId = Id<struct SigTag>;

using StmtId = Id<struct StmtTag>;
using ExprId = Id<struct ExprTag>;
using TypeId = Id<struct TypeTag>;
using PatternId = Id<struct PatternTag>;

// What the twelve IDs must be, checked once for all: an index and nothing else, made by writing the
// index (never by a conversion), and never mixed with another kind or with a bare number.
namespace id_checks {

template <typename First, typename Second>
concept Separate =
    !std::convertible_to<First, Second> && !std::constructible_from<First, Second> &&
    !std::equality_comparable_with<First, Second> && !std::three_way_comparable_with<First, Second>;

template <typename Candidate>
concept Plain =
    sizeof(Candidate) == sizeof(std::uint32_t) && std::is_aggregate_v<Candidate> &&
    std::is_trivially_copyable_v<Candidate> && std::is_standard_layout_v<Candidate> &&
    !std::convertible_to<std::uint32_t, Candidate> &&
    !std::convertible_to<Candidate, std::uint32_t> &&
    std::same_as<decltype(Candidate{.index = 3}), Candidate> && std::totally_ordered<Candidate> &&
    std::three_way_comparable<Candidate, std::strong_ordering>;

template <typename... Ids> inline constexpr bool kAllDistinct = true;

template <typename First, typename... Rest>
inline constexpr bool kAllDistinct<First, Rest...> =
    (... && (Separate<First, Rest> && Separate<Rest, First>)) && kAllDistinct<Rest...>;

}  // namespace id_checks

static_assert((id_checks::Plain<DeclId> && id_checks::Plain<FnId> && id_checks::Plain<StructId> &&
               id_checks::Plain<EnumId> && id_checks::Plain<InterfaceId> &&
               id_checks::Plain<ImplId> && id_checks::Plain<MemberId> && id_checks::Plain<SigId> &&
               id_checks::Plain<StmtId> && id_checks::Plain<ExprId> && id_checks::Plain<TypeId> &&
               id_checks::Plain<PatternId>),
              "an ID is one 32-bit index, written by name and never converted");

static_assert(id_checks::kAllDistinct<DeclId, FnId, StructId, EnumId, InterfaceId, ImplId, MemberId,
                                      SigId, StmtId, ExprId, TypeId, PatternId>,
              "two kinds of ID convert or compare");

// A span without its file, which is the tree's: the two offsets. It is what a node or a payload
// stores, and what a list of spans stores. Read it as a Span with SyntaxTree::span.
struct LocalSpan {
    std::uint32_t begin{};
    std::uint32_t end{};
};

struct SpanCodec {
    using Local = LocalSpan;
    using Value = Span;

    [[nodiscard]] static constexpr Local encode(const Span& span) noexcept {
        return Local{.begin = span.begin, .end = span.end};
    }

    [[nodiscard]] static constexpr Value decode(const Local& local, FileId file) noexcept {
        return Span{.file = file, .begin = local.begin, .end = local.end};
    }
};

}  // namespace nex
