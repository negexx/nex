// The declaration nodes of the syntax tree (slice 3, step 8a): attributes, structs, enums,
// interfaces, impls, their members and method signatures. A tree of every kind is built by hand
// with the public add functions, over one text, so that the validator, the dump, the digest and the
// rollback are tested on the nodes with no parser in the way. Each validator rule has a planted
// fault that it must report; the control with no fault must be accepted.
#include "frontend/lexer.hpp"
#include "frontend/syntax.hpp"
#include "frontend/token.hpp"
#include "source_fixture.hpp"
#include "support/source_map.hpp"
#include "syntax_check.hpp"
#include "syntax_dump.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

// One text with every declaration node: an attributed struct (a conformance, a field with a
// default, an attributed method), an enum, an interface and an impl.
constexpr std::string_view kText = "@a(b.c, 1, \"s\")\n"
                                   "struct S: I {\n"
                                   "    pub x: u8 = 1,\n"
                                   "    @m edit fn f() { }\n"
                                   "}\n"
                                   "enum E { c(u8), d }\n"
                                   "interface J { take fn g() -> u8 }\n"
                                   "impl J for S { pub fn h() { } }\n";

// What the builder breaks, one thing at a time: the planted faults of the validator.
enum class Fault : std::uint8_t {
    none,
    impl_holds_field,
    impl_method_has_attribute,
    wrapper_in_wrapper,
    wrapper_begins_late,
    member_listed_twice,
    unreachable_struct,
    arguments_without_parentheses,
    integer_with_path,
    missing_payload_type,
    empty_wrapper,
    wrapper_ends_early,
    method_function_listed_twice,
    drop_block_has_attribute,
    drop_block_has_no_body,
};

[[nodiscard]] std::uint32_t offset_of_needle(std::string_view needle, std::size_t occurrence) {
    std::size_t at = kText.find(needle);
    for (std::size_t seen = 0; seen < occurrence; ++seen) {
        at = kText.find(needle, at + 1);
    }
    return static_cast<std::uint32_t>(at);
}

// The tree of kText, built by hand in the order that the parser would build it.
class DeclarationTree {
public:
    DeclarationTree(nex::FileId file, Fault fault) : fault_{fault}, tree_{file} {}

    // The span of a needle, from its occurrence to the end of the first end needle after it (or of
    // the needle itself).
    [[nodiscard]] static nex::LocalSpan at(std::string_view begin, std::size_t occurrence = 0,
                                           std::string_view end = {}) {
        const std::uint32_t first = offset_of_needle(begin, occurrence);
        const std::string_view last = end.empty() ? begin : end;
        const std::size_t stop = kText.find(last, first) + last.size();
        return nex::LocalSpan{.begin = first, .end = static_cast<std::uint32_t>(stop)};
    }

    // The span of `length` bytes that start `shift` bytes into an occurrence of a needle.
    [[nodiscard]] static nex::LocalSpan part(std::string_view needle, std::uint32_t shift,
                                             std::uint32_t length, std::size_t occurrence = 0) {
        const std::uint32_t first = offset_of_needle(needle, occurrence) + shift;
        return nex::LocalSpan{.begin = first, .end = first + length};
    }

    [[nodiscard]] nex::SyntaxTree build() && {
        const nex::DeclId first = attributed_struct();
        const nex::DeclId second = the_enum();
        const nex::DeclId third = the_interface();
        const nex::DeclId fourth = the_impl();
        for (const nex::DeclId item : {first, second, third, fourth}) {
            tree_.add_item(item);
        }
        if (fault_ == Fault::unreachable_struct) {
            [[maybe_unused]] const nex::StructId orphan = tree_.add(nex::StructDecl{});
        }
        return std::move(tree_);
    }

private:
    [[nodiscard]] nex::TypeId named_type(nex::LocalSpan span) {
        return tree_.add(
            nex::TypeNode{.span = span,
                          .data = nex::NamedType{.path = nex_test::path_of(tree_, std::array{span}),
                                                 .type_args = {}}});
    }

    [[nodiscard]] nex::StmtId empty_block(std::size_t occurrence) {
        return tree_.add(
            nex::StmtNode{.span = at("{ }", occurrence),
                          .data = nex::BlockStmt{.statements = tree_.add_list<nex::StmtListKind>(
                                                     std::span<const nex::StmtId>{})}});
    }

    [[nodiscard]] nex::FnId function(nex::LocalSpan name, bool pub, std::size_t body_at) {
        return tree_.add(nex::FnDecl{.pub = pub,
                                     .signature = nex::FnSignature{.name = name,
                                                                   .generics = {},
                                                                   .params = {},
                                                                   .result = std::nullopt,
                                                                   .from = std::nullopt,
                                                                   .throws = std::nullopt},
                                     .body = empty_block(body_at)});
    }

    // `@a(b.c, 1, "s")`, the attribute with a path, an integer and a string argument.
    [[nodiscard]] nex::AttributeListId first_attributes() {
        const nex::Span path_span = tree_.span(at("b.c"));
        const std::array<nex::AttrArg, 3> args{
            nex::AttrArg{
                .form = nex::AttrArgForm::path,
                .span = path_span,
                .path = nex_test::path_of(tree_, std::array{part("b.c", 0, 1), part("b.c", 2, 1)})},
            nex::AttrArg{.form = nex::AttrArgForm::integer,
                         .span = tree_.span(part("1,", 0, 1)),
                         .path = fault_ == Fault::integer_with_path
                                     ? nex_test::path_of(tree_, std::array{part("b.c", 0, 1)})
                                     : nex::Path{}},
            nex::AttrArg{.form = nex::AttrArgForm::string,
                         .span = tree_.span(at("\"s\"")),
                         .path = nex::Path{}}};
        const std::array<nex::Attribute, 1> attributes{
            nex::Attribute{.span = tree_.span(at("@a", 0, ")")),
                           .name = tree_.span(part("@a", 1, 1)),
                           .args = tree_.add_list<nex::AttrArgKind>(args),
                           .has_parens = true}};
        return tree_.add_list<nex::AttributeKind>(attributes);
    }

    // `@m`: an attribute with no parentheses (and, planted, with an argument).
    [[nodiscard]] nex::AttributeListId method_attributes() {
        std::vector<nex::AttrArg> args;
        if (fault_ == Fault::arguments_without_parentheses) {
            args.push_back(nex::AttrArg{.form = nex::AttrArgForm::integer,
                                        .span = tree_.span(part("1,", 0, 1)),
                                        .path = nex::Path{}});
        }
        const std::array<nex::Attribute, 1> attributes{
            nex::Attribute{.span = tree_.span(at("@m")),
                           .name = tree_.span(part("@m", 1, 1)),
                           .args = tree_.add_list<nex::AttrArgKind>(args),
                           .has_parens = false}};
        return tree_.add_list<nex::AttributeKind>(attributes);
    }

    [[nodiscard]] nex::MemberId field_member() {
        const nex::TypeId type = named_type(part("x: u8", 3, 2));
        const nex::ExprId one =
            tree_.add(nex::ExprNode{.span = part("= 1", 2, 1), .data = nex::Literal{}});
        return tree_.add(nex::MemberNode{
            .span = at("pub x", 0, "= 1"),
            .attributes = {},
            .data = nex::Field{
                .pub = true, .name = part("x: u8", 0, 1), .type = type, .default_value = one}});
    }

    // In the place of the method, whose attribute it may not have.
    [[nodiscard]] nex::MemberId drop_block_member() {
        const bool attributed = fault_ == Fault::drop_block_has_attribute;
        return tree_.add(nex::MemberNode{
            .span = at("@m", 0, "{ }"),
            .attributes = attributed ? method_attributes() : nex::AttributeListId{},
            .data =
                nex::DropBlock{.body = attributed ? empty_block(0) : nex::StmtId{.index = 99}}});
    }

    [[nodiscard]] nex::MemberId method_member() {
        if (fault_ == Fault::drop_block_has_attribute || fault_ == Fault::drop_block_has_no_body) {
            return drop_block_member();
        }
        const nex::FnId fn = function(part("f()", 0, 1), false, 0);
        return tree_.add(
            nex::MemberNode{.span = at("@m", 0, "{ }"),
                            .attributes = method_attributes(),
                            .data = nex::MethodDecl{.receiver = nex::Receiver::edit, .fn = fn}});
    }

    [[nodiscard]] nex::DeclId attributed_struct() {
        const nex::MemberId field = field_member();
        const nex::MemberId method = method_member();
        std::vector<nex::MemberId> members{field, method};
        if (fault_ == Fault::member_listed_twice) {
            members.push_back(field);
        }
        const nex::StructId id = tree_.add(
            nex::StructDecl{.pub = false,
                            .name = part("struct S", 7, 1),
                            .generics = {},
                            .conformances = tree_.add_list<nex::ConstraintKind>(std::array{
                                nex_test::path_of(tree_, std::array{part(": I", 2, 1)})}),
                            .members = tree_.add_list<nex::StructMemberKind>(members)});
        const nex::DeclId inner =
            tree_.add(nex::DeclNode{.span = at("struct S", 0, "\n}"), .data = id});
        const nex::AttributeListId attributes =
            fault_ == Fault::empty_wrapper ? nex::AttributeListId{} : first_attributes();
        const nex::DeclId wrapper = wrap(attributes, inner);
        if (fault_ != Fault::wrapper_in_wrapper) {
            return wrapper;
        }
        return wrap(attributes, wrapper);
    }

    [[nodiscard]] nex::DeclId wrap(nex::AttributeListId attributes, nex::DeclId inner) {
        nex::LocalSpan span = tree_.decl(inner).span;
        if (fault_ != Fault::wrapper_begins_late) {
            span.begin = offset_of_needle("@a", 0);
        }
        if (fault_ == Fault::wrapper_ends_early) {
            span.end -= 1;
        }
        return tree_.add(nex::DeclNode{
            .span = span, .data = nex::AttributedDecl{.attributes = attributes, .inner = inner}});
    }

    [[nodiscard]] nex::DeclId the_enum() {
        const nex::TypeId payload = named_type(part("c(u8)", 2, 2));
        const std::array<nex::TypeId, 1> types{
            fault_ == Fault::missing_payload_type ? nex::TypeId{.index = 99} : payload};
        const std::array<nex::EnumCase, 2> cases{
            nex::EnumCase{.name = tree_.span(part("c(u8)", 0, 1)),
                          .payload = tree_.add_list<nex::PayloadTypeKind>(types)},
            nex::EnumCase{.name = tree_.span(part("d }", 0, 1)), .payload = {}}};
        const nex::EnumId id =
            tree_.add(nex::EnumDecl{.pub = false,
                                    .name = part("enum E", 5, 1),
                                    .generics = {},
                                    .conformances = {},
                                    .cases = tree_.add_list<nex::EnumCaseKind>(cases),
                                    .methods = {}});
        return tree_.add(nex::DeclNode{.span = at("enum E", 0, "d }"), .data = id});
    }

    [[nodiscard]] nex::DeclId the_interface() {
        const nex::TypeId result = named_type(part("-> u8", 3, 2));
        const nex::SigId sig = tree_.add(nex::SigNode{
            .span = at("take fn g()", 0, "u8"),
            .data = nex::MethodSig{.receiver = nex::Receiver::take,
                                   .signature = nex::FnSignature{.name = part("g()", 0, 1),
                                                                 .generics = {},
                                                                 .params = {},
                                                                 .result = result,
                                                                 .from = std::nullopt,
                                                                 .throws = std::nullopt}}});
        const std::array<nex::SigId, 1> sigs{sig};
        const nex::InterfaceId id =
            tree_.add(nex::InterfaceDecl{.pub = false,
                                         .name = part("interface J", 10, 1),
                                         .sigs = tree_.add_list<nex::SigListKind>(sigs)});
        return tree_.add(nex::DeclNode{.span = at("interface J", 0, "u8 }"), .data = id});
    }

    [[nodiscard]] nex::DeclId the_impl() {
        const nex::TypeId type = named_type(part("for S", 4, 1));
        const nex::FnId fn = function(part("h()", 0, 1), true, 1);
        const nex::MemberId method = tree_.add(nex::MemberNode{
            .span = at("pub fn h", 0, "{ }"),
            .attributes = fault_ == Fault::impl_method_has_attribute ? method_attributes()
                                                                     : nex::AttributeListId{},
            .data = nex::MethodDecl{.receiver = nex::Receiver::none, .fn = fn}});
        std::vector<nex::MemberId> methods{method};
        if (fault_ == Fault::impl_holds_field) {
            methods.push_back(field_member());
        }
        if (fault_ == Fault::method_function_listed_twice) {
            methods.push_back(tree_.add(nex::MemberNode{
                .span = at("pub fn h", 0, "{ }"),
                .attributes = {},
                .data = nex::MethodDecl{.receiver = nex::Receiver::none, .fn = fn}}));
        }
        const nex::ImplId id = tree_.add(
            nex::ImplDecl{.path = nex_test::path_of(tree_, std::array{part("impl J", 5, 1)}),
                          .type = type,
                          .methods = tree_.add_list<nex::ImplMethodKind>(methods)});
        return tree_.add(nex::DeclNode{.span = at("impl J", 0, "{ } }"), .data = id});
    }

    Fault fault_;
    nex::SyntaxTree tree_;
};

// The messages of the validator for a tree of kText with the fault.
struct Planted {
    nex_test::Fixture fixture;
    nex::SyntaxTree tree;
    std::vector<std::string> messages;
};

[[nodiscard]] Planted plant(Fault fault) {
    nex_test::Fixture fixture = nex_test::make_fixture(std::string{kText});
    nex::SyntaxTree tree = DeclarationTree{fixture.id, fault}.build();
    const std::string_view text = fixture.map.text(fixture.id).value();
    const std::vector<nex::Token> tokens = nex::lex(fixture.map, fixture.id).value().tokens;
    std::vector<std::string> messages = nex_test::validate_syntax(tree, text, tokens, fixture.id);
    return Planted{
        .fixture = std::move(fixture), .tree = std::move(tree), .messages = std::move(messages)};
}

[[nodiscard]] bool reported(std::span<const std::string> messages, std::string_view part) {
    return std::ranges::any_of(messages,
                               [part](std::string_view message) { return message.contains(part); });
}

[[nodiscard]] std::string listing(std::span<const std::string> messages) {
    std::string out;
    for (const std::string& message : messages) {
        out += message + '\n';
    }
    return out;
}

// The validator's problems for a tree of the fixture's text, with the fixture's tokens and file.
[[nodiscard]] std::vector<std::string> problems_of(const nex_test::Fixture& fixture,
                                                   const nex::SyntaxTree& tree) {
    const std::string_view text = fixture.map.text(fixture.id).value();
    const std::vector<nex::Token> tokens = nex::lex(fixture.map, fixture.id).value().tokens;
    return nex_test::validate_syntax(tree, text, tokens, fixture.id);
}

TEST(DeclarationTree, AHandBuiltTreeOfEveryDeclarationNodeIsValid) {
    const Planted planted = plant(Fault::none);
    EXPECT_TRUE(planted.messages.empty()) << listing(planted.messages);
    EXPECT_EQ(planted.tree.struct_count(), 1U);
    EXPECT_EQ(planted.tree.enum_count(), 1U);
    EXPECT_EQ(planted.tree.interface_count(), 1U);
    EXPECT_EQ(planted.tree.impl_count(), 1U);
    EXPECT_EQ(planted.tree.member_count(), 3U);
    EXPECT_EQ(planted.tree.sig_count(), 1U);
    EXPECT_EQ(planted.tree.fn_count(), 2U);
}

// Every kind and every field of the nodes above is in the dump. The offsets are those of kText.
constexpr std::string_view kDump =
    R"(tree file=0:1 items=4 decls=5 stmts=2 exprs=1 types=4 patterns=0
decl #1 AttributedDecl 0..73 attributes=[a@1..2{0..15}(path [b@3..4,c@5..6],int 1@8..9,string "s"@11..14)]
  decl #0 StructDecl 16..73 pub=false name=S@23..24 generics=[] conformance=[I@26..27] members=2
    member #0 Field 34..47 pub=true name=x@38..39
      type #0 NamedType 41..43 path=[u8@41..43] args=0
      expr #0 Literal 46..47 kind=integer spelling="1"
    member #1 MethodDecl 53..71 receiver=edit pub=false name=f@64..65 generics=[] params=[] body=block attributes=[m@54..55{53..55}]
      stmt #0 BlockStmt 68..71 statements=0
decl #2 EnumDecl 74..93 pub=false name=E@79..80 generics=[] conformance=none cases=[c@83..84(1),d@90..91]
  type #1 NamedType 85..87 path=[u8@85..87] args=0
decl #3 InterfaceDecl 94..127 pub=false name=J@104..105 sigs=1
  sig #0 MethodSig 108..125 receiver=take name=g@116..117 generics=[] params=[]
    type #2 NamedType 123..125 path=[u8@123..125] args=0
decl #4 ImplDecl 128..159 path=[J@133..134] methods=1
  type #3 NamedType 139..140 path=[S@139..140] args=0
  member #2 MethodDecl 143..157 receiver=none pub=true name=h@150..151 generics=[] params=[] body=block
    stmt #1 BlockStmt 154..157 statements=0
)";

TEST(DeclarationTree, TheDumpIsItsGoldenText) {
    const Planted planted = plant(Fault::none);
    EXPECT_EQ(nex_test::dump(planted.tree, planted.fixture.map.text(planted.fixture.id).value()),
              kDump);
}

TEST(DeclarationTree, TheDumpIsDeterministicAndNamesEveryNode) {
    const Planted planted = plant(Fault::none);
    const std::string_view text = planted.fixture.map.text(planted.fixture.id).value();
    const std::string first = nex_test::dump(planted.tree, text);
    EXPECT_EQ(first, nex_test::dump(planted.tree, text));
    for (const std::string_view word :
         {"AttributedDecl", "StructDecl", "EnumDecl", "InterfaceDecl", "ImplDecl", "Field",
          "MethodDecl", "MethodSig", "conformance=[I@", "receiver=edit", "receiver=take",
          "receiver=none", "cases=[c@", "sigs=1", "methods=1", "members=2", "attributes=[m@"}) {
        EXPECT_TRUE(first.contains(word)) << word << "\n" << first;
    }
}

// A struct, an enum, an interface and an impl hold an ID, as a function does, so a declaration is
// no larger than before; the items of the hand-built tree are the four kinds, the first under its
// attributes.
TEST(DeclarationTree, ADeclarationHoldsItsPayloadOutOfLine) {
    static_assert(sizeof(nex::DeclNode) == 36);
    const Planted planted = plant(Fault::none);
    const nex::SyntaxTree& tree = planted.tree;
    ASSERT_EQ(tree.items().size(), 4U);
    const auto* wrapper = std::get_if<nex::AttributedDecl>(&tree.decl(tree.items()[0]).data);
    ASSERT_NE(wrapper, nullptr);
    EXPECT_TRUE(std::holds_alternative<nex::StructId>(tree.decl(wrapper->inner).data));
    EXPECT_TRUE(std::holds_alternative<nex::EnumId>(tree.decl(tree.items()[1]).data));
    EXPECT_TRUE(std::holds_alternative<nex::InterfaceId>(tree.decl(tree.items()[2]).data));
    EXPECT_TRUE(std::holds_alternative<nex::ImplId>(tree.decl(tree.items()[3]).data));
}

TEST(DeclarationTree, EveryPlantedFaultIsReported) {
    struct Case {
        Fault fault;
        std::string_view message;
    };

    const std::array cases{
        Case{.fault = Fault::impl_holds_field, .message = "holds a member that is not a method"},
        Case{.fault = Fault::impl_method_has_attribute,
             .message = "holds a method with an attribute"},
        Case{.fault = Fault::wrapper_in_wrapper, .message = "holds another attributed declaration"},
        Case{.fault = Fault::wrapper_begins_late,
             .message = "does not begin at its first attribute"},
        Case{.fault = Fault::member_listed_twice, .message = "is reachable twice"},
        Case{.fault = Fault::unreachable_struct, .message = "StructDecl #1 is not reachable"},
        Case{.fault = Fault::arguments_without_parentheses,
             .message = "has arguments and no parentheses"},
        Case{.fault = Fault::integer_with_path,
             .message = "has a path in an argument that is no path"},
        Case{.fault = Fault::missing_payload_type, .message = "names no type node #99"},
        Case{.fault = Fault::empty_wrapper, .message = "has no attribute"},
        Case{.fault = Fault::wrapper_ends_early,
             .message = "does not end where its declaration ends"},
        Case{.fault = Fault::method_function_listed_twice,
             .message = "MethodDecl #2 at offset 143: is reachable twice"},
        Case{.fault = Fault::drop_block_has_attribute,
             .message = "holds a drop block with an attribute"},
        Case{.fault = Fault::drop_block_has_no_body, .message = "names no statement node #99"},
    };
    for (const Case& planted_case : cases) {
        const Planted planted = plant(planted_case.fault);
        EXPECT_TRUE(reported(planted.messages, planted_case.message))
            << planted_case.message << "\n"
            << listing(planted.messages);
    }
}

// The digest of a tree changes with each planted fault, which each change one thing in a different
// node (a member, an attribute, an argument, a payload type, a wrapper's span, a shared function):
// it is the same for the same tree and different for each of the others.
TEST(DeclarationTree, TheDigestChangesWithEachPlantedChange) {
    const std::uint64_t base = nex_test::digest(plant(Fault::none).tree);
    EXPECT_EQ(base, nex_test::digest(plant(Fault::none).tree));
    constexpr std::array kChanges{Fault::impl_holds_field,    Fault::impl_method_has_attribute,
                                  Fault::wrapper_in_wrapper,  Fault::wrapper_begins_late,
                                  Fault::member_listed_twice, Fault::arguments_without_parentheses,
                                  Fault::integer_with_path,   Fault::empty_wrapper,
                                  Fault::wrapper_ends_early,  Fault::method_function_listed_twice};
    for (const Fault change : kChanges) {
        EXPECT_NE(base, nex_test::digest(plant(change).tree))
            << std::format("fault {}", std::to_underlying(change));
    }
}

TEST(DeclarationTree, ARollbackRemovesEveryDeclarationArena) {
    Planted planted = plant(Fault::none);
    // The empty tree is valid: the validator finds no problem, and its mark is the empty one.
    const nex::SyntaxTree empty_tree{planted.fixture.id};
    const std::vector<std::string> empty_problems = problems_of(planted.fixture, empty_tree);
    EXPECT_TRUE(empty_problems.empty()) << listing(empty_problems);
    const nex::SyntaxTree::Mark empty = empty_tree.mark();
    const std::uint64_t before = planted.tree.node_count();
    EXPECT_EQ(before, 22U);
    const std::uint64_t removed = planted.tree.rollback(empty);
    EXPECT_EQ(removed, before);
    EXPECT_EQ(planted.tree.struct_count(), 0U);
    EXPECT_EQ(planted.tree.enum_count(), 0U);
    EXPECT_EQ(planted.tree.interface_count(), 0U);
    EXPECT_EQ(planted.tree.impl_count(), 0U);
    EXPECT_EQ(planted.tree.member_count(), 0U);
    EXPECT_EQ(planted.tree.sig_count(), 0U);
    EXPECT_EQ(planted.tree.mark(), empty);
    // Invalid on purpose: a rollback leaves items() alone, so the four items name removed nodes.
    EXPECT_FALSE(problems_of(planted.fixture, planted.tree).empty());
}

}  // namespace
