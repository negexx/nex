// What has to be typed before what: the module constants, the field defaults and the written types
// of declarations that hold an array length that is evaluated, and the arcs between them (spec,
// Constants; R12). The arcs follow what typing and evaluation may read, as far as the syntax and
// the declarations show it: a literal needs the fields that it gives and the defaults that it
// leaves to be, and a member needs the field of the type that its base has by the declarations. A
// type that is only named is not needed. They say what to type first; a need that they leave out,
// typing finds (requirements.cpp). Internal to nex_analysis.
//
// An arc is hard where typing the node reads what it reaches. It is soft where only the value is
// read, and only if the evaluation gets there: the right side of && and ||, and a default that a
// literal leaves to be, may never be. A cycle of hard arcs is NX0701; one that a soft arc closes is
// reported by the evaluation, where it happens (constants.cpp).
#pragma once

#include "frontend/syntax.hpp"
#include "names/resolution.hpp"

#include <compare>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <utility>
#include <vector>

namespace nex::analysis::detail {

struct Context;

// A written type of a declaration that needs an evaluated length, and what takes its type: a
// field, an alias, a type of the payload of a case, or a part of a signature. The others, of an
// interface and the target of an impl, are taken by nothing.
struct LengthUnit {
    enum class Slot : std::uint8_t { field, alias, payload, param, result, throws, other };

    names::ModuleId module;
    TypeId type;
    Slot slot{Slot::other};
    std::optional<names::SymbolId> owner = std::nullopt;      // the field, alias, case or function
    std::optional<names::SymbolId> parameter = std::nullopt;  // of a param
    std::uint32_t index{};                                    // of a param or a payload type
};

// Whether an array length is an integer literal, in parentheses or not: what needs no evaluation.
[[nodiscard]] bool is_literal_length(const SyntaxTree& syntax, ExprId length) noexcept;

// The units of the package in diagnostic order. late_aliases are the aliases that need an
// evaluated length.
[[nodiscard]] std::vector<LengthUnit> collect_units(const Context& context,
                                                    const std::set<names::SymbolId>& late_aliases);

// The first length of the written type itself that is evaluated; nullopt where only an alias that
// it names holds one.
[[nodiscard]] std::optional<ExprId> first_length(const SyntaxTree& syntax, TypeId type);

// A module constant and its declaration.
struct ConstantSite {
    names::ModuleId module;
    std::optional<TypeId> annotation;
    ExprId init;
};

[[nodiscard]] std::optional<ConstantSite> constant_site(const Context& context,
                                                        names::SymbolId symbol);

// A field that has a default.
struct DefaultSite {
    names::ModuleId module;
    MemberId member;
    TypeId type;
    ExprId value;
};

[[nodiscard]] std::optional<DefaultSite> default_site(const Context& context,
                                                      names::SymbolId symbol);

// A default_range stands for the defaults of a run of the fields of a struct, so that a literal
// that leaves many of them costs what it writes. A constant_type stands for the type that a
// constant's annotation writes, for one that names the constant and needs only that.
enum class NeedKind : std::uint8_t {
    constant,
    constant_type,
    field_default,
    length_unit,
    default_range
};

struct NeedNode {
    NeedKind kind{};
    std::uint32_t id{};  // the SymbolId, or the place of a unit in Context::units
    std::uint32_t at{};  // of a default_range: its place in the tree over the struct's defaults

    friend auto operator<=>(const NeedNode&, const NeedNode&) = default;
};

// An arc from a node to what it needs.
struct NeedArc {
    NeedNode to;
    bool soft{};
};

// The arcs that only typing has shown, each a node and what it needs. All are hard.
using Learned = std::set<std::pair<NeedNode, NeedNode>>;

// Reads the syntax and name resolution only, so it can be asked before anything is typed. Every
// walk is iterative.
class Needs {
public:
    explicit Needs(const Context& context) : context_{context} {}

    // Adds to out what the node needs.
    void arcs(NeedNode node, std::vector<NeedArc>& out);
    // Adds to out what types the symbol: the constant, or the units of a field, alias, case or
    // function.
    void typing(names::SymbolId symbol, std::vector<NeedNode>& out);

private:
    // What the declarations say that a value is, as far as the needs go.
    enum class FormKind : std::uint8_t {
        unknown,
        structure,
        enumeration,
        sequence,     // an array, a view or a Buffer of element
        option,       // of element
        result,       // of element or error
        function,     // a function or method, which a call takes
        constructor,  // a case, which takes a payload
        some,         // Option.some
    };

    using FormId = std::uint32_t;  // into forms_; 0 is unknown

    struct Form {
        FormKind kind{FormKind::unknown};
        std::optional<names::SymbolId> symbol = std::nullopt;
        FormId element{};
        FormId error{};
    };

    // A written type: the form that it makes, unless it is an alias, and the written types that it
    // is made of, or that it is an alias of.
    struct Written {
        Form made;
        bool alias{};
        std::vector<std::pair<names::ModuleId, TypeId>> parts;
    };

    // The fields of a struct that have a default, in order, under a tree with size leaves.
    struct Defaults {
        std::vector<names::SymbolId> fields;
        std::map<names::SymbolId, std::uint32_t> places;
        std::uint32_t size{};
    };

    // An expression of the walk: what it is asked to be, and how far its children are done.
    struct Frame {
        ExprId expr;
        FormId expected{};
        std::uint8_t step{};
    };

    struct Walk {
        names::ModuleId module;
        std::vector<Frame> frames;
        std::vector<FormId> forms;  // of the frames that are done, not yet taken
        std::reference_wrapper<std::vector<NeedArc>> out;
    };

    void index_declarations();
    void index_units();
    void index_payloads(names::ModuleId module, EnumId enumeration);

    [[nodiscard]] FormId add(Form form);

    [[nodiscard]] const Form& form(FormId id) const noexcept { return forms_[id]; }

    // The form of a value: a case that is no call is a value of its enum.
    [[nodiscard]] FormId value_form(FormId id);
    [[nodiscard]] FormId element_of(FormId id) const noexcept;

    [[nodiscard]] static FormKind builtin_form(std::string_view name) noexcept;
    [[nodiscard]] std::optional<std::pair<names::ModuleId, TypeId>>
    aliased(const names::Symbol& alias) const;
    [[nodiscard]] Written read_written(names::ModuleId module, TypeId type) const;
    // The form of a written type, through aliases.
    [[nodiscard]] FormId written_form(names::ModuleId module, TypeId type);
    // Finds the forms of the constants that the range names, which a walk of it reads. A constant
    // of a cycle has none.
    void find_forms(names::ModuleId module, Span range);
    // The arcs to the constants that the range names. All are hard where the range is a length,
    // which is evaluated as it is typed.
    void constant_arcs(names::ModuleId module, Span range, bool length, std::vector<NeedArc>& out);
    // Whether the written type itself has a length that is evaluated where it is typed.
    [[nodiscard]] bool evaluates_length(names::SymbolId constant, names::ModuleId module,
                                        TypeId type);
    // The needs of an expression, and of the lengths of a written type.
    void expression_arcs(names::ModuleId module, ExprId expr, FormId expected, bool length,
                         std::vector<NeedArc>& out);
    void type_arcs(names::ModuleId module, TypeId type, std::vector<NeedArc>& out);
    // The units of the field, alias, case or function.
    void unit_arcs(names::SymbolId owner, std::vector<NeedArc>& out) const;

    [[nodiscard]] FormId walk(names::ModuleId module, ExprId root, FormId expected,
                              std::vector<NeedArc>& out);
    void step(Walk& walk);
    void step_literal(Walk& walk, const StructLiteral& literal);
    void step_array(Walk& walk, const ArrayLiteral& array);
    void step_call(Walk& walk, const Call& call);
    // Leaves the form of the callee, or pushes it to be walked. asked: what the call is asked to
    // be.
    void step_callee(Walk& walk, const Call& call, FormId asked);
    void step_index(Walk& walk, const Index& index);
    // Leaves the form of the top frame in place of those of its children.
    static void done(Walk& walk, FormId result, std::size_t children = 0);
    static void push(Walk& walk, ExprId expr, FormId expected = 0);

    [[nodiscard]] std::optional<names::SymbolId> resolved(names::ModuleId module, Span name) const;
    [[nodiscard]] FormId path_form(names::ModuleId module, const Path& path,
                                   std::vector<NeedArc>& out);
    [[nodiscard]] FormId member_form(FormId base, std::string_view name, std::vector<NeedArc>& out);
    // A member of the type as a segment or a case names it: a case or a method.
    [[nodiscard]] FormId named_member(names::SymbolId symbol, std::vector<NeedArc>& out);
    // What the arguments of a call of the form are asked to be, and what it gives.
    [[nodiscard]] std::vector<FormId> parameters(FormId callee);
    [[nodiscard]] FormId result_of(FormId callee, std::span<const FormId> arguments);

    // The arcs to the defaults that a literal of the struct with these fields leaves to be.
    void left_defaults(names::SymbolId structure, std::span<const names::SymbolId> given,
                       std::vector<NeedArc>& out);
    [[nodiscard]] const Defaults& defaults_of(names::SymbolId structure);
    static void emit_default(names::SymbolId structure, const Defaults& defaults,
                             std::uint32_t place, std::vector<NeedArc>& out);

    std::reference_wrapper<const Context> context_;
    std::vector<Form> forms_{Form{}};
    std::map<std::pair<std::uint32_t, std::uint32_t>, FormId> written_;  // by module and TypeId
    std::map<names::SymbolId, FormId> constants_;
    std::map<names::SymbolId, bool> evaluated_annotations_;  // of evaluates_length
    std::set<names::SymbolId> open_;                         // constants whose form is being found
    std::map<names::SymbolId, Defaults> defaults_;

    bool declarations_indexed_{};
    std::map<names::SymbolId, std::pair<names::ModuleId, FnId>> functions_;
    std::map<names::SymbolId, std::pair<names::ModuleId, std::vector<TypeId>>> payloads_;
    bool units_indexed_{};
    std::map<names::SymbolId, std::vector<std::uint32_t>> units_;  // by owner
};

}  // namespace nex::analysis::detail
