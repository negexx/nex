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
    std::variant_size_v<nex::DeclData> == 12,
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
static_assert(std::variant_size_v<nex::MemberData> == 3,
              "MemberData changed: add kind_of, children, digest_data and describe for it "
              "(syntax_kinds.hpp)");
static_assert(std::variant_size_v<decltype(nex::ImportDecl::tail)> == 3,
              "the import tail changed: add digest_tail, tail_children and describe_tail for it");

[[nodiscard]] constexpr std::string_view kind_of(const nex::ImportDecl& /*import_decl*/) noexcept {
    return "ImportDecl";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::TypeAlias& /*type_alias*/) noexcept {
    return "TypeAlias";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ErrorDecl& /*error_decl*/) noexcept {
    return "ErrorDecl";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ConstDecl& /*const_decl*/) noexcept {
    return "ConstDecl";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::NamedType& /*named_type*/) noexcept {
    return "NamedType";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ArrayType& /*array_type*/) noexcept {
    return "ArrayType";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ErrorType& /*error_type*/) noexcept {
    return "ErrorType";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::Literal& /*literal*/) noexcept {
    return "Literal";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::PathExpr& /*path_expr*/) noexcept {
    return "PathExpr";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ErrorExpr& /*error_expr*/) noexcept {
    return "ErrorExpr";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::SelfExpr& /*self_expr*/) noexcept {
    return "SelfExpr";
}

[[nodiscard]] constexpr std::string_view
kind_of(const nex::ContextCase& /*context_case*/) noexcept {
    return "ContextCase";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::Paren& /*paren*/) noexcept {
    return "Paren";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::Unary& /*unary*/) noexcept {
    return "Unary";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::Binary& /*binary*/) noexcept {
    return "Binary";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::Call& /*call*/) noexcept {
    return "Call";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::Index& /*index*/) noexcept {
    return "Index";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::Member& /*member*/) noexcept {
    return "Member";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::Propagate& /*propagate*/) noexcept {
    return "Propagate";
}

[[nodiscard]] constexpr std::string_view
kind_of(const nex::ArrayLiteral& /*array_literal*/) noexcept {
    return "ArrayLiteral";
}

[[nodiscard]] constexpr std::string_view
kind_of(const nex::StructLiteral& /*struct_literal*/) noexcept {
    return "StructLiteral";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::CatchExpr& /*catch_expr*/) noexcept {
    return "CatchExpr";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::Match& /*match*/) noexcept {
    return "Match";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::BlockExpr& /*block_expr*/) noexcept {
    return "BlockExpr";
}

// The function declaration: its FnId is the alternative of DeclData, and its FnDecl is the node.
[[nodiscard]] constexpr std::string_view kind_of(const nex::FnId& /*fn_id*/) noexcept {
    return "FnDecl";
}

// The declarations whose payload is in an arena of its own are named as their payload is.
[[nodiscard]] constexpr std::string_view kind_of(const nex::StructId& /*struct_id*/) noexcept {
    return "StructDecl";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::EnumId& /*enum_id*/) noexcept {
    return "EnumDecl";
}

[[nodiscard]] constexpr std::string_view
kind_of(const nex::InterfaceId& /*interface_id*/) noexcept {
    return "InterfaceDecl";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ImplId& /*impl_id*/) noexcept {
    return "ImplDecl";
}

[[nodiscard]] constexpr std::string_view
kind_of(const nex::AttributedDecl& /*attributed_decl*/) noexcept {
    return "AttributedDecl";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::Field& /*field*/) noexcept {
    return "Field";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::MethodDecl& /*method_decl*/) noexcept {
    return "MethodDecl";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::DropBlock& /*drop_block*/) noexcept {
    return "DropBlock";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::TestDecl& /*test_decl*/) noexcept {
    return "TestDecl";
}

// One name for the item and for the statement: the two are the same node in the tree's language.
[[nodiscard]] constexpr std::string_view
kind_of(const nex::ComptimeAssert& /*comptime_assert*/) noexcept {
    return "ComptimeAssert";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ErrorStmt& /*error_stmt*/) noexcept {
    return "ErrorStmt";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::Binding& /*binding*/) noexcept {
    return "Binding";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ConstStmt& /*const_stmt*/) noexcept {
    return "ConstStmt";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::Discard& /*discard*/) noexcept {
    return "Discard";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::Assignment& /*assignment*/) noexcept {
    return "Assignment";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::Return& /*return*/) noexcept {
    return "Return";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::Throw& /*throw*/) noexcept {
    return "Throw";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ExprStmt& /*expr_stmt*/) noexcept {
    return "ExprStmt";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::BlockStmt& /*block_stmt*/) noexcept {
    return "BlockStmt";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::If& /*if*/) noexcept { return "If"; }

[[nodiscard]] constexpr std::string_view kind_of(const nex::For& /*for*/) noexcept { return "For"; }

[[nodiscard]] constexpr std::string_view
kind_of(const nex::ErrorPattern& /*error_pattern*/) noexcept {
    return "ErrorPattern";
}

[[nodiscard]] constexpr std::string_view
kind_of(const nex::WildcardPattern& /*wildcard_pattern*/) noexcept {
    return "WildcardPattern";
}

[[nodiscard]] constexpr std::string_view
kind_of(const nex::BindingPattern& /*binding_pattern*/) noexcept {
    return "BindingPattern";
}

[[nodiscard]] constexpr std::string_view
kind_of(const nex::CasePattern& /*case_pattern*/) noexcept {
    return "CasePattern";
}

// The kind of a node, from the alternative its data holds.
template <typename Node> [[nodiscard]] std::string_view kind_of_node(const Node& node) {
    return std::visit([](const auto& data) { return kind_of(data); }, node.data);
}

}  // namespace nex_test
