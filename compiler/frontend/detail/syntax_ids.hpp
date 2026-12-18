// The typed IDs of the syntax tree and the span that its nodes store. Part of syntax.hpp, which
// documents them: include that.
#pragma once

#include "support/source_map.hpp"

#include <compare>
#include <cstdint>

namespace nex {

// A typed index into one arena of one tree. The six types are distinct and do not convert.
struct DeclId {
    std::uint32_t index{};

    friend bool operator==(const DeclId&, const DeclId&) = default;
    friend std::strong_ordering operator<=>(const DeclId&, const DeclId&) = default;
};

// The index of a function declaration in the function arena (FnDecl). A declaration of a function
// holds one, so that DeclNode stays at 36 bytes: its span (8) and the largest alternative of its
// variant, with the tag. An alternative larger than that goes out of line.
struct FnId {
    std::uint32_t index{};

    friend bool operator==(const FnId&, const FnId&) = default;
    friend std::strong_ordering operator<=>(const FnId&, const FnId&) = default;
};

// The indexes of the declaration payloads that live out of line, as FnId does, so that DeclNode
// stays at 36 bytes (the rule: no alternative of DeclData is larger than an ImportDecl or a
// ConstDecl, 24 bytes each): a struct, an enum, an interface and an impl each have an arena of
// their own. The members of a struct or an impl and the method signatures of an interface are nodes
// of two more.
struct StructId {
    std::uint32_t index{};

    friend bool operator==(const StructId&, const StructId&) = default;
    friend std::strong_ordering operator<=>(const StructId&, const StructId&) = default;
};

struct EnumId {
    std::uint32_t index{};

    friend bool operator==(const EnumId&, const EnumId&) = default;
    friend std::strong_ordering operator<=>(const EnumId&, const EnumId&) = default;
};

struct InterfaceId {
    std::uint32_t index{};

    friend bool operator==(const InterfaceId&, const InterfaceId&) = default;
    friend std::strong_ordering operator<=>(const InterfaceId&, const InterfaceId&) = default;
};

struct ImplId {
    std::uint32_t index{};

    friend bool operator==(const ImplId&, const ImplId&) = default;
    friend std::strong_ordering operator<=>(const ImplId&, const ImplId&) = default;
};

struct MemberId {
    std::uint32_t index{};

    friend bool operator==(const MemberId&, const MemberId&) = default;
    friend std::strong_ordering operator<=>(const MemberId&, const MemberId&) = default;
};

struct SigId {
    std::uint32_t index{};

    friend bool operator==(const SigId&, const SigId&) = default;
    friend std::strong_ordering operator<=>(const SigId&, const SigId&) = default;
};

struct StmtId {
    std::uint32_t index{};

    friend bool operator==(const StmtId&, const StmtId&) = default;
    friend std::strong_ordering operator<=>(const StmtId&, const StmtId&) = default;
};

struct ExprId {
    std::uint32_t index{};

    friend bool operator==(const ExprId&, const ExprId&) = default;
    friend std::strong_ordering operator<=>(const ExprId&, const ExprId&) = default;
};

struct TypeId {
    std::uint32_t index{};

    friend bool operator==(const TypeId&, const TypeId&) = default;
    friend std::strong_ordering operator<=>(const TypeId&, const TypeId&) = default;
};

struct PatternId {
    std::uint32_t index{};

    friend bool operator==(const PatternId&, const PatternId&) = default;
    friend std::strong_ordering operator<=>(const PatternId&, const PatternId&) = default;
};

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
