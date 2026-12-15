// The kind names of the syntax tree's node alternatives (test support, slice 3, step 4b). The
// validator and the dump both name a node with these, so the names are kept in one place.
//
// A new node type needs these parts, and the build breaks until each has one:
//   - kind_of, below, and the variant-size check that names the variant (here);
//   - a children overload in syntax_check.cpp: the validator's rules for its spans and children;
//   - a digest_data overload in syntax_check.cpp: the digest's fields of the alternative;
//   - a describe overload in syntax_dump.cpp: the fields that the dump prints;
//   - a row in field_sensitivity_test.cpp: a pair of programs that differ in its field;
//   - a planted fault in syntax_support_test.cpp: the validator rule that it must satisfy.
// The visits in the validator, the digest and the dump call one overload per alternative, so an
// alternative with no overload does not compile.
#pragma once

#include "frontend/syntax.hpp"

#include <string_view>
#include <variant>

namespace nex_test {

static_assert(
    std::variant_size_v<nex::DeclData> == 7,
    "DeclData changed: add kind_of, children, digest_data and describe for it (syntax_kinds.hpp)");
static_assert(
    std::variant_size_v<nex::TypeData> == 3,
    "TypeData changed: add kind_of, children, digest_data and describe for it (syntax_kinds.hpp)");
static_assert(std::variant_size_v<nex::ExprData> == 17,
              "ExprData changed: add kind_of, digest_data and describe for it (syntax_kinds.hpp)");
static_assert(std::variant_size_v<nex::StmtData> == 12,
              "StmtData changed: add kind_of, children, digest_data and describe for it "
              "(syntax_kinds.hpp)");
static_assert(
    std::variant_size_v<nex::PatternData> == 4,
    "PatternData changed: add kind_of, digest_data and describe for it (syntax_kinds.hpp)");
static_assert(std::variant_size_v<decltype(nex::ImportDecl::tail)> == 3,
              "the import tail changed: add digest_tail, tail_children and describe_tail for it");

[[nodiscard]] constexpr std::string_view kind_of(const nex::ImportDecl&) noexcept {
    return "ImportDecl";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::TypeAlias&) noexcept {
    return "TypeAlias";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ErrorDecl&) noexcept {
    return "ErrorDecl";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ConstDecl&) noexcept {
    return "ConstDecl";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::NamedType&) noexcept {
    return "NamedType";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ArrayType&) noexcept {
    return "ArrayType";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ErrorType&) noexcept {
    return "ErrorType";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::Literal&) noexcept { return "Literal"; }

[[nodiscard]] constexpr std::string_view kind_of(const nex::PathExpr&) noexcept {
    return "PathExpr";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ErrorExpr&) noexcept {
    return "ErrorExpr";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::SelfExpr&) noexcept {
    return "SelfExpr";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ContextCase&) noexcept {
    return "ContextCase";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::Paren&) noexcept { return "Paren"; }

[[nodiscard]] constexpr std::string_view kind_of(const nex::Unary&) noexcept { return "Unary"; }

[[nodiscard]] constexpr std::string_view kind_of(const nex::Binary&) noexcept { return "Binary"; }

[[nodiscard]] constexpr std::string_view kind_of(const nex::Call&) noexcept { return "Call"; }

[[nodiscard]] constexpr std::string_view kind_of(const nex::Index&) noexcept { return "Index"; }

[[nodiscard]] constexpr std::string_view kind_of(const nex::Member&) noexcept { return "Member"; }

[[nodiscard]] constexpr std::string_view kind_of(const nex::Propagate&) noexcept {
    return "Propagate";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ArrayLiteral&) noexcept {
    return "ArrayLiteral";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::StructLiteral&) noexcept {
    return "StructLiteral";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::CatchExpr&) noexcept {
    return "CatchExpr";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::Match&) noexcept { return "Match"; }

[[nodiscard]] constexpr std::string_view kind_of(const nex::BlockExpr&) noexcept {
    return "BlockExpr";
}

// The function declaration: its FnId is the alternative of DeclData, and its FnDecl is the node.
[[nodiscard]] constexpr std::string_view kind_of(const nex::FnId&) noexcept { return "FnDecl"; }

[[nodiscard]] constexpr std::string_view kind_of(const nex::TestDecl&) noexcept {
    return "TestDecl";
}

// One name for the item and for the statement: the two are the same node in the tree's language.
[[nodiscard]] constexpr std::string_view kind_of(const nex::ComptimeAssert&) noexcept {
    return "ComptimeAssert";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ErrorStmt&) noexcept {
    return "ErrorStmt";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::Binding&) noexcept { return "Binding"; }

[[nodiscard]] constexpr std::string_view kind_of(const nex::ConstStmt&) noexcept {
    return "ConstStmt";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::Discard&) noexcept { return "Discard"; }

[[nodiscard]] constexpr std::string_view kind_of(const nex::Assignment&) noexcept {
    return "Assignment";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::Return&) noexcept { return "Return"; }

[[nodiscard]] constexpr std::string_view kind_of(const nex::Throw&) noexcept { return "Throw"; }

[[nodiscard]] constexpr std::string_view kind_of(const nex::ExprStmt&) noexcept {
    return "ExprStmt";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::BlockStmt&) noexcept {
    return "BlockStmt";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::If&) noexcept { return "If"; }

[[nodiscard]] constexpr std::string_view kind_of(const nex::For&) noexcept { return "For"; }

[[nodiscard]] constexpr std::string_view kind_of(const nex::ErrorPattern&) noexcept {
    return "ErrorPattern";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::WildcardPattern&) noexcept {
    return "WildcardPattern";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::BindingPattern&) noexcept {
    return "BindingPattern";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::CasePattern&) noexcept {
    return "CasePattern";
}

// The kind of a node, from the alternative its data holds.
template <typename Node> [[nodiscard]] std::string_view kind_of_node(const Node& node) {
    return std::visit([](const auto& data) { return kind_of(data); }, node.data);
}

}  // namespace nex_test
