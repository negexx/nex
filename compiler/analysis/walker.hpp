// The engine that types the bodies. One stack holds what is left to do: an item is an expression or
// a statement with a step number and, for an expression, the type that is expected of it. A node
// that has children pushes itself at its next step and then the children, so each child has its
// ExprInfo before its parent resumes. Nothing recurses.
//
// walker.cpp has the stack, the bodies and the shared checks, requirements.cpp the constants in
// the order that they need each other, array lengths and comptime assert, sources.cpp synthesizes,
// expressions.cpp the literals and names, operators.cpp the operators and conditions, calls.cpp
// the calls and conversions, generics.cpp the inference of generic calls, substitution.cpp its
// walks over the parts of types, aggregates.cpp members, cases and struct literals, arrays.cpp
// array literals, indexes and the forming of views, patterns.cpp match and its patterns,
// results.cpp ?, catch, throw and return, statements.cpp the other statements, and instances.cpp
// the instance step that follows the bodies. A node kind with no function of its own gets the error
// type, or does nothing as a statement, and its parts are not walked. Once a body is typed,
// handling.cpp checks that its results are handled. Internal to nex_analysis.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/constant_table.hpp"
#include "analysis/constants.hpp"
#include "analysis/context.hpp"
#include "analysis/exhaustiveness.hpp"
#include "analysis/flat_map.hpp"
#include "analysis/handling.hpp"
#include "analysis/needs.hpp"
#include "analysis/persistent_arrays.hpp"
#include "frontend/syntax.hpp"
#include "frontend/token.hpp"
#include "names/builtins.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

// Where the type of an expression can come from (spec, Expected and synthesized types): integer
// literals and untyped constants alone, float ones among them, the context, or the expression
// itself. Of the parts of an operator, the greatest decides.
enum class Source : std::uint8_t { integers, floats, context, itself };

// What is walked, which decides what return, ? and throw can do in it.
enum class BodyKind : std::uint8_t { function, test, constant, field_default };

// The body that the walk is inside.
struct Body {
    names::ModuleId module;
    TypeRef result;                    // what return takes: void in a test and a constant
    std::optional<TypeRef> self_type;  // of the receiver, in a method that has one
    std::optional<TypeRef> thrown = std::nullopt;  // E of throws(E)
    // The error that ? returns with: E of throws(E), or of a Result that is written as the result.
    std::optional<TypeRef> propagated = std::nullopt;
    // Of a function or method: its symbol, whose parameters and receiver say what a return of a
    // part of one needs, and whose type parameters the names in the body stand for.
    std::optional<names::SymbolId> function = std::nullopt;
    // Of a field default: the struct, whose type parameters the names in the default stand for.
    std::optional<names::SymbolId> owner = std::nullopt;
    BodyKind kind{BodyKind::function};
};

// An expression of any module.
struct ExprRef {
    names::ModuleId module;
    ExprId expr;
};

// The places where a view can be formed from an owner, and what view each forms (spec, Views,
// arrays and indexing).
enum class ViewSite : std::uint8_t {
    none,
    read_parameter,  // an argument of a read parameter: a View
    edit_parameter,  // an argument of an edit parameter: a ViewMut
    value,           // a let or var initializer, or a returned value: either
};

[[nodiscard]] constexpr bool may_form(ViewSite site, TypeKind view) noexcept {
    switch (site) {
        case ViewSite::read_parameter:
            return view == TypeKind::view;
        case ViewSite::edit_parameter:
            return view == TypeKind::view_mut;
        case ViewSite::value:
            return view == TypeKind::view || view == TypeKind::view_mut;
        case ViewSite::none:
            break;
    }
    return false;
}

// The site of the argument at a position. A take parameter forms no view, and neither does what has
// no declared modes: a case, or a built-in function or method, whose view parameters are take ones.
[[nodiscard]] inline ViewSite parameter_site(std::span<const AccessMode> modes,
                                             std::size_t at) noexcept {
    if (at >= modes.size() || modes[at] == AccessMode::take) {
        return ViewSite::none;
    }
    return modes[at] == AccessMode::edit ? ViewSite::edit_parameter : ViewSite::read_parameter;
}

struct ExprWork {
    ExprId expr;
    std::uint32_t step{};
    std::optional<TypeRef> expected;  // nullopt: it is synthesized
    ViewSite site{ViewSite::none};    // where a view can be formed from what it gives
    bool returned{};  // its value is a returned one, through parentheses and match arms
};

struct StmtWork {
    StmtId stmt;
    std::uint32_t step{};
    std::size_t reports{};  // those before the statement: of a const and a comptime assert
};

// Types an array length of an annotation, and notes whether that found a mistake.
struct LengthWork {
    ExprId length;
    std::optional<std::size_t> reports;  // those before it: nullopt until it begins
};

// Finds the sources of expressions before they are asked for. What one cannot be found without is
// typed first: the receiver of a method call that name resolution does not name, which has its
// type from a generic call, or the scrutinee of a match, whose bindings are needed in its arms.
struct SourcesWork {
    std::vector<ExprRef> stack;  // what is left to look at
};

// Checks a case that was typed again with the type that its use has solved, and fills its parts.
// With no expression, what no fill has reached in a generic use is finished as deferred.
struct FillWork {
    std::optional<ExprId> expr;
    TypeRef target;
    ViewSite site{ViewSite::none};
    // The reports before the case was typed again, or before the generic use; with the latter, the
    // expressions recorded before it.
    std::size_t reports{};
    std::size_t records{};
    bool rejoin{};  // the expression is an array literal that is typed again from its parts
    // Of the net that runs again after handlers are typed again: what was reported when they were
    // typed first, which is kept unless it is reported again, and the reports before they were.
    std::vector<Report> held;
    std::size_t held_from{};
};

using Work = std::variant<ExprWork, StmtWork, SourcesWork, LengthWork, FillWork>;

// An operator between two operands: a binary expression, or a compound assignment.
struct Operation {
    BinaryOp op{};
    TokenKind token{};  // as it is written, such as += for a compound assignment
    ExprId lhs;
    ExprId rhs;
    Span at;  // of the expression or the statement
};

// What a shape says beside its parts.
struct ShapeRules {
    Source base{Source::itself};  // the source where there are no parts
    bool negated{};               // then a wide part does not make the whole wide
    bool array{};                 // an array literal with elements
    bool passes_array{};          // a match or parentheses: an array where a part is one
    // Of a use of a constant that has a value: whether that has an integer over i64.
    std::optional<bool> constant_wide;
    bool constant_use{};  // the parts are the initializer of a constant that it names
    bool wraps{};         // it puts what its parts give into a type of its own, as Option.some does
    bool unwraps{};       // it takes that out again, as ? and catch do
};

// The parts that decide the source of an expression, and how they do.
struct Shape : ShapeRules {
    std::vector<ExprRef> parts;
    // Of a generic call, the end of each group of parts. A group holds the arguments that fix one
    // type parameter of the result: the source of the whole is that of the weakest group, or base
    // when that is weaker, and of one group that of its strongest part.
    std::vector<std::size_t> groups;
    std::optional<ExprId> waits;  // what must be typed before the parts are known
    std::optional<ExprId> binds;  // a match whose patterns are bound before the parts are
};

// A shape that took lookups, kept while the sources of its parts are found: where its parts and
// groups begin in KeptShapes, whose last ones are those of the last shape.
struct KeptShape {
    ShapeRules rules;
    std::size_t depth{};  // of the stack, with the expression on top
    std::size_t parts{};
    std::size_t groups{};
};

struct KeptShapes {
    std::vector<KeptShape> shapes;  // the innermost last
    std::vector<ExprRef> parts;
    std::vector<std::size_t> groups;  // as in Shape: counted from the first part of the shape
};

// The storage of the searches for sources, which each one leaves as it found it. A search that
// begins inside another adds to it.
struct SourceSearch {
    std::vector<ExprRef> stack;  // what is left to look at
    KeptShapes kept;
    Shape shape;  // of the expression that is looked at, for its vectors
};

// What synthesizes has found of one expression. There is one for each expression of the package,
// so its fields are bit-fields.
struct SourceMark {
    Source source : 2 {};  // once found is set
    bool found : 1 {};
    bool open : 1 {};            // its parts are being found
    bool waited : 1 {};          // a source waited for it: with no type yet, it is being typed
    bool wide : 1 {};            // an integer literal in it is beyond i64: literals that nothing
                                 // types are u64
    bool array : 1 {};           // an array literal with elements, or a match of one
    bool patterns_bound : 1 {};  // of a match
    // Literals give a type here: the source is theirs, or it is the context and literals fix a
    // part that is put together with what needs one.
    bool literals : 1 {};
    // Literals in it are inside a type of their own, such as Option: no scalar is its type, so it
    // can lead, and cannot be asked for the default of a literal.
    bool wraps : 1 {};
};

static_assert(sizeof(SourceMark) <= 2);

// The source that the mark has, or that of a value with a type of its own where it is not found.
[[nodiscard]] constexpr Source source_in(const SourceMark& mark) noexcept {
    return mark.found ? mark.source : Source::itself;
}

constexpr void set_source(SourceMark& mark, Source source) noexcept {
    mark.source = source;
    mark.found = true;
}

// What the values that have to be of one type say of it, where it is not solved or a part of it
// is not.
struct Agreement {
    TypeRef type;  // handed_off where no value has said anything
    // Of the values that are numbers and took the handed-off type: integers or floats.
    std::optional<Source> numbers = std::nullopt;
    // At a view site, the first value that can be viewed and the first that cannot.
    std::optional<TypeRef> viewable = std::nullopt;
    std::optional<TypeRef> unviewable = std::nullopt;
    bool cased{};  // a case written with a dot is among the values
};

// A case that holds one value, `some`, `ok` or `err`, around what it is given.
struct Wrapping {
    TypeKind kind{TypeKind::option};  // or result
    bool failure{};                   // it holds the error of a Result
    ExprId payload;
};

// The variable that an assignment gives a value to, whose type is that of its initializer, and the
// number of indexes between it and the place.
struct AssignedLocal {
    StmtId stmt;
    names::SymbolId symbol;
    std::size_t depth{};
};

// The patterns of a match, as they are typed.
struct PatternTyping {
    std::vector<PatternShape> shapes;
    bool checkable{
        true};  // false after a mistake or a scrutinee with no type: no case is then missing
};

// A pattern that is to be matched against a type, and its shape.
struct PatternItem {
    PatternId pattern;
    TypeRef type;
    std::uint32_t shape{};
};

// The kinds that .case can name a case of, though AllocError and IoError describe none. They are
// what a match takes (R6).
[[nodiscard]] constexpr bool has_cases(TypeKind kind) noexcept {
    using enum TypeKind;
    return kind == enumeration || kind == option || kind == result || kind == alloc_error ||
           kind == io_error;
}

// How the arguments of a call are checked.
enum class CallForm : std::uint8_t {
    parameters,    // each against its parameter
    print,         // one argument, which is synthesized
    wraps,         // Option.some with no T to take: Option of the type of its argument
    expect_equal,  // two integers or two bool values
    expect_error,  // a Result, and then a value of its error type
};

// The segment at a position of a path.
[[nodiscard]] inline Span segment_at(const SegmentList& segments, std::size_t index) noexcept {
    return segments[static_cast<std::ptrdiff_t>(index)];
}

// What name resolution says of one name.
struct FoundName {
    std::optional<names::SymbolId> symbol;       // what it resolved to
    std::optional<names::DeferReason> deferred;  // why it was left to the checker
};

// The segment of a path that names a value, with only types and modules before it.
struct ValueHead {
    std::size_t index{};
    names::SymbolId symbol;
};

// What the signature of a generic function or method says of the type parameters that a use of it
// binds, what a struct or enum says of its own, and what a struct literal or an enum case says of
// those of its struct or enum. Found once for each.
//
// The parameters have positions in a binding state: the first owner_count are those of the struct
// or enum that declares the method, and then come those of the declaration itself. A method of a
// generic struct does not copy the parameters of the struct: it refers to its signature.
struct GenericSignature {
    names::SymbolId symbol;
    // Of a method that is declared in the body of a generic struct: the signature of the struct.
    std::optional<std::reference_wrapper<const GenericSignature>> owner = std::nullopt;
    std::vector<TypeRef> own;  // the generic_param types that it declares, sorted
    // By own: its place in the <...> of the declaration.
    std::vector<std::uint32_t> index;
    // The parameters as two lists, those of the owner and the declaration's own, so that no use
    // has to split one. For a struct or enum, declared_owner holds its parameters.
    std::uint32_t owner_count{};
    ListRef declared_owner;
    ListRef declared;
    // The rest is of a function or method. Where the receiver or an alias gives the arguments of
    // the owner, the parameters of the owner are not counted among those that are inferred.
    std::vector<bool> generic;  // by parameter: its type mentions one that is inferred
    bool in_result{};           // the result mentions one that is inferred
    // For each of those, the positions of the parameters that mention it: each set once.
    std::vector<std::vector<std::uint32_t>> groups;
    bool result_unfixed{};  // one that the result mentions is mentioned by no parameter
    bool wraps{};           // the result is no parameter of its own, but puts them into a type
    // Of a constructor or a case: a use of it is one of the struct or enum, its owner.
    bool of_type{};
    // Of a constructor: its number, which tells its solutions from those for another order of
    // the fields.
    std::uint32_t variant{};
};

// A struct literal as a call: its parameters are the types of the fields that it gives, in the
// order it gives them, and its result is the struct over its own parameters.
struct Constructor {
    GenericSignature signature;
    std::vector<TypeRef> params;
    TypeRef result;
};

// The number of positions of a binding state of the signature.
[[nodiscard]] inline std::size_t parameters_of(const GenericSignature& signature) noexcept {
    return signature.owner ? signature.owner_count + signature.own.size() : signature.own.size();
}

// Whether the parameter is one that the signature binds: one that it declares, or one of its owner.
[[nodiscard]] inline bool is_own(const GenericSignature& signature, TypeRef type) noexcept {
    return std::ranges::binary_search(signature.own, type) ||
           (signature.owner && std::ranges::binary_search(signature.owner->get().own, type));
}

// The position in a state of a parameter that the signature binds.
[[nodiscard]] inline std::size_t position_of(const GenericSignature& signature,
                                             TypeRef parameter) noexcept {
    const auto found = std::ranges::lower_bound(signature.own, parameter);
    if (found != signature.own.end() && *found == parameter) {
        const std::size_t before = signature.owner ? signature.owner_count : 0;
        return before + signature.index[static_cast<std::size_t>(found - signature.own.begin())];
    }
    if (!signature.owner) {
        return 0;  // not reached: the caller has checked that the signature binds the parameter
    }
    const GenericSignature& owner = signature.owner->get();
    const auto at = std::ranges::lower_bound(owner.own, parameter) - owner.own.begin();
    return owner.index[static_cast<std::size_t>(at)];
}

// A type or a list of types: a part of what inference walks.
struct Part {
    bool list{};  // the index is that of a ListRef, else of a TypeRef
    std::uint32_t index{};

    friend auto operator<=>(const Part&, const Part&) = default;
};

[[nodiscard]] constexpr Part part_of(TypeRef type) noexcept {
    return Part{.list = false, .index = type.index};
}

[[nodiscard]] constexpr Part part_of(ListRef list) noexcept {
    return Part{.list = true, .index = list.index};
}

// The part at a place of a node of a list.
[[nodiscard]] inline Part part_at(const ListNode& node, std::size_t at) noexcept {
    return node.height == 0 ? part_of(value_at(node, at)) : part_of(child_at(node, at));
}

// The parameters of a signature that a part mentions: 1 at the position of each, and 0 elsewhere.
struct Mentions {
    ArrayRef positions;
    bool linear{};  // none is mentioned twice
};

// The bindings that matching a part of a parameter type against a part of a value type alone would
// add, by position, and whether the value can be of that part.
struct Fragment {
    ArrayRef bound;
    bool fits{};
};

// What a type parameter is bound to. One that the expected result alone gives is tentative: an
// argument that does not fit it replaces it, so that the call gives what its argument is and the
// place that expects something else reports that.
struct Bound {
    TypeRef type;
    bool tentative{};

    friend auto operator<=>(const Bound&, const Bound&) = default;
};

// What a node of a binding state holds.
struct Tally {
    std::uint32_t fixed{};  // the parameters that are bound to a known type
    bool failed{};          // one is bound to error
};

// The state after a value is matched against a parameter type, and whether it fits.
struct Matched {
    ArrayRef state;
    bool fits{};
};

// What is asked of an argument of a parameter type.
struct Asked {
    bool fixed{};  // every parameter that the type mentions is bound
    TypeRef type;  // with what is unbound as handed_off
};

// What the arguments that have a type of their own and the expected result give, found once for
// each set of them: a call costs no more for long types.
struct Solution {
    ArrayRef state;                         // what they bind
    std::vector<std::uint32_t> mismatched;  // the positions of the arguments that do not fit
    bool expected_refused{};                // the result cannot be of the expected type
};

// What a solution is found for: the function, and what the call gives it before the literals.
struct SolutionKey {
    names::SymbolId callee;
    std::uint32_t variant{};  // of GenericSignature
    ArrayRef state;           // what is bound before the arguments: what the receiver gives
    std::optional<TypeRef> expected;
    // The position and type of each argument that has a type of its own and fixes a parameter.
    std::vector<std::pair<std::uint32_t, TypeRef>> arguments;

    friend auto operator<=>(const SolutionKey&, const SolutionKey&) = default;
};

// What substitute writes for a parameter of the function that is not bound. A binding to an array
// of any length, which only the expected result gives, stands only for hinted: else it is
// written as no binding is. failed is of a use at which nothing fixes it, which makes it error.
enum class Unbound : std::uint8_t { handed_off, kept, hinted, failed };

// The inference of one call. The arguments that have no type of their own are typed one at a time,
// so that each is asked for what the ones before it have fixed.
struct Inference {
    std::reference_wrapper<const GenericSignature> signature;
    // The type arguments that the receiver or an alias gives the owner; unset where they are
    // inferred.
    // NOLINTNEXTLINE(readability-redundant-member-init): -Wmissing-designated-field-initializers
    std::optional<ListRef> receiver{};
    bool arranged{};  // the pending arguments are in order and the others pushed
    // NOLINTNEXTLINE(readability-redundant-member-init): -Wmissing-designated-field-initializers
    std::vector<std::uint32_t> pending{};  // those arguments, in the order they are typed
    std::size_t typed{};                   // of pending, those that are pushed
    // NOLINTNEXTLINE(readability-redundant-member-init): -Wmissing-designated-field-initializers
    std::optional<std::reference_wrapper<Solution>> solution{};  // once the others are typed
    // What is bound so far: by position of the parameter, 0 where it is unbound and else the number
    // of its bound. Equal bindings are one state, whatever the function.
    ArrayRef state{};
    bool mismatched{};  // a pending argument does not fit
    // Of a struct literal: the values of its known fields, which are the arguments.
    // NOLINTNEXTLINE(readability-redundant-member-init): -Wmissing-designated-field-initializers
    std::vector<ExprId> values{};
    // Of a literal with a missing, unknown or repeated field, which is its mistake: nothing is
    // then reported as unfixed.
    bool incomplete{};
    // What a parameter that nothing binds is written as, once the arguments are typed: failed
    // where one of them is unfixed. The state is left as sparse as the arguments made it, so that
    // what a list costs does not grow.
    Unbound unbound{};
    // The reports and recorded expressions before the arguments were typed.
    std::size_t reports{};
    std::size_t records{};
    // Of a call through a constraint: the type parameter that it is made on.
    std::optional<TypeRef> constrained = std::nullopt;
};

// A span into the values of one stays valid when inferences_ grows, which moves the elements.
static_assert(std::is_nothrow_move_constructible_v<Inference>);

// Which side of a call a type is matched for: an argument against its parameter, or the expected
// type against the result.
enum class Side : std::uint8_t { argument, result };

// A part of a parameter type and the part of a value type that fragment matches against it.
struct PartPair {
    Part wanted;
    Part found;
};

// A part, and what a state binds of the parameters that it mentions.
struct BoundPart {
    Part part;
    ArrayRef bound;
};

// What one substitution is made for: the call, how the unbound are written, and the bindings of
// no parameter.
struct Substitution {
    std::reference_wrapper<const Inference> from;
    Unbound unbound{};
    ArrayRef none;
};

// What a call names: a function, a method, a case with a payload or a constructor.
struct Callee {
    CallForm form{};
    // Of CallForm::parameters: the parameters or the payload. A view of storage that does not move,
    // so that a call costs no more for a long list.
    std::span<const TypeRef> params;
    // Of a declared function or method, the access modes of its parameters.
    std::span<const AccessMode> modes;
    TypeRef result;  // Result<T, E> for a function that throws
    // Set for a generic function or method, and for a method of a generic struct, whose params and
    // result are as declared.
    std::optional<std::reference_wrapper<const GenericSignature>> generic = std::nullopt;
    // Of a method of a generic struct: the instance that the receiver or an alias names, whose
    // type arguments the parameters of the struct have.
    std::optional<TypeRef> receiver = std::nullopt;
    // Of a call through a constraint, a method or a static one: the type parameter that it is made
    // on. The callee is then a signature of an interface.
    std::optional<TypeRef> constrained = std::nullopt;
};

// The number of arguments that the callee takes.
[[nodiscard]] inline std::size_t arity_of(const Callee& callee) noexcept {
    if (callee.form == CallForm::parameters) {
        return callee.params.size();
    }
    return callee.form == CallForm::expect_equal || callee.form == CallForm::expect_error ? 2 : 1;
}

// A field or an instance method that a type holds. The type of a method is what a call of it gives,
// Result<T, E> for one that throws.
struct FoundMember {
    Target target;
    TypeRef type;
    bool method{};
};

// The method of one name that the constraints of a type parameter give: none, one (the first where
// the constraints give it with one signature), or two with different signatures.
struct ConstraintLookup {
    std::optional<names::SymbolId> found;
    bool conflict{};
};

// The methods that the constraints of one type parameter give, by name and whether the method is
// static.
using ConstraintMethods = std::map<std::pair<std::string_view, bool>, ConstraintLookup>;

// What the lookups of one type parameter have cost, against what its constraints have (see
// Walker::constraint_lookup).
struct ConstraintScans {
    std::size_t scanned{};  // constraints looked at, for the names asked so far
    std::size_t methods{};  // that its constraints have in all
    std::optional<ConstraintMethods> listed;
};

// What the fill of a solved use takes to an expression: the type that it has there.
struct Filling {
    ExprId expr;
    TypeRef target;
    ViewSite site{ViewSite::none};
    bool check{};  // what it was compared with held what was not solved yet
    bool quiet{};  // the use has a report, so nothing more is compared
};

// A generic use inside another whose type is not solved yet: it is finished when the fill of the
// other reaches it with that type, so that it is checked once, against what is solved.
struct Suspended {
    Inference inference;
    Callee callee;
    std::span<const ExprId> arguments;  // of the syntax tree, or of the inference
    TypeRef expected;                   // what it was typed with, which has what is not solved
};

// A catch with a name for the error, typed inside a use whose failure type is not solved yet. Its
// handler is typed with its reports held and the name an error, and typed again, with what the use
// has solved, at the end of the use (retype_catches).
struct PendingCatch {
    ExprWork work;   // the catch, as it stood when the handler was pushed
    ExprId operand;  // what is caught: the handler's expressions come after it
    ExprId handler;  // its expressions end with it
    bool muted{};    // the handler is being typed
};

// A case that an expression names, with the type that it makes and the types of its payload.
struct CaseUse {
    names::SymbolId symbol;
    TypeRef type;
    std::span<const TypeRef> payload;
    bool wraps{};  // Option.some with no T to take
    // Of a case of a generic enum with no type arguments to take, which the use infers: type and
    // payload are then as declared.
    std::optional<std::reference_wrapper<const GenericSignature>> generic = std::nullopt;
};

// The parameters and the result of a built-in member, for one receiver type.
struct BuiltinSignature {
    std::vector<TypeRef> params;
    TypeRef result;
};

// A part of a component of needs that is typed together: a member, or those on a cycle of what
// typing needs, which is then broken.
struct NeedGroup {
    std::vector<NeedNode> members;
    bool broken{};
};

// What was read before it was typed, each with the node whose typing or evaluation read it.
using Misses = std::vector<std::pair<NeedNode, NeedNode>>;

// Tarjan's stacks over the graph of needs: the nodes in the order reached, which numbers them.
struct NeedSearch {
    struct Reached {
        std::vector<NeedArc> arcs;
        std::size_t next{};
        std::uint32_t lowest{};
    };

    std::vector<NeedNode> nodes;
    std::vector<Reached> reached;
    std::map<NeedNode, std::uint32_t> numbers;
    std::vector<std::uint32_t> open;  // Tarjan's stack, in number order
    std::vector<std::uint32_t> path;  // the calls
};

class Walker {
public:
    Walker(Context& context, Learned& learned);

    // Types the module constants and field defaults, each after what it needs
    // (requirements.cpp).
    void check_constants();
    // Types the functions, methods, comptime asserts and tests of every module.
    void check_bodies();

    // Whether a constant or a length read what was not typed, which was not known to be needed: all
    // is then to be typed again, with what has been learnt.
    [[nodiscard]] bool missed_a_need() const noexcept { return missed_; }

    // The instance step, after check_bodies (instances.cpp): the generic declarations that the
    // roots reach, from what the checker recorded. NX0605 past kMaxInstances. It lists nothing
    // where a diagnostic has been reported already.
    void list_instances();

    // Types the lengths of Context::units, each after what it needs (requirements.cpp).
    void resolve_lengths();
    // The value of an array length that is not a literal, whose constants are typed and evaluated
    // by now (requirements.cpp). It is typed where no statement has typed it. Where there is no
    // value, the kind of the type of the array: error, or handed_off where the length reads what
    // has no type, which is then handed_off too.
    [[nodiscard]] std::expected<std::uint64_t, TypeKind>
    array_length(names::ModuleId module, ExprId length, Placement placement);

    // Whether the type is Copy (is_copy), for what the declarations are checked against.
    [[nodiscard]] bool copyable(TypeRef type) { return is_copy(type); }

    // The values of the constants, once all are checked.
    [[nodiscard]] ConstantTable constants() const { return evaluator_.table(); }

private:
    // The bodies (walker.cpp).
    void check_item(names::ModuleId module, DeclId id);
    void check_function(names::ModuleId module, FnId fn);
    // NX0504 where a path reaches the } of a function body that needs a value.
    void check_closing_brace(StmtId block);
    void check_field_default(names::ModuleId module, MemberId member, ExprId value);
    void check_test(names::ModuleId module, StmtId body);

    // The stack (walker.cpp).
    // Empties Context::written of the expressions and written types that were typed before. Only
    // where no use is under way, as a use holds places in the log of expressions.
    void empty_logs() noexcept;
    void run();
    void step(const ExprWork& work);
    void step(const StmtWork& work);
    void step(SourcesWork& work);
    void step(const LengthWork& work);
    // Puts the node back at its next step. What is pushed after it runs before it, the last first.
    void resume(const ExprWork& work);
    void resume(const StmtWork& work);
    void push(ExprId expr, std::optional<TypeRef> expected = std::nullopt,
              ViewSite site = ViewSite::none, bool returned = false);
    void push(StmtId stmt);

    // The shared checks and lookups (walker.cpp).
    // D1 and D2: reports the code at the span when a value of actual cannot be where expected is
    // asked for. error and handed_off go with every type.
    void require(TypeRef actual, TypeRef expected, Span at, DiagnosticCode code);
    // Where values are joined into one type, takes into joined the lengths that actual knows and
    // joined leaves open, where actual goes with joined, as such or as a view of it. Those
    // that follow are then compared with them, so their order does not matter.
    void join_lengths(TypeRef& joined, TypeRef actual);
    // The agreement of the values that are joined into the type, where it holds handed_off.
    [[nodiscard]] std::optional<Agreement> agreement_of(TypeRef type) const;
    // join_lengths(), and then agree() where there is an agreement and the value goes with joined.
    // spread: the elements of the value are what is joined.
    void join_value(TypeRef& joined, std::optional<Agreement>& agreed, ExprId value, TypeRef actual,
                    bool spread, bool views = false);
    // Where a value that says it is of said is one of those that have to be of one type, which
    // holds handed_off: NX0401 where no type takes it and those before it. views: the values stand
    // where a view may be formed, so those that can be viewed are not compared with one another.
    void agree(Agreement& agreed, ExprId value, TypeRef said, bool views);
    // NX0401, and false, where a case written with a dot and a value of a type that has no cases
    // are among them.
    [[nodiscard]] bool agree_case(Agreement& agreed, ExprId value, TypeRef given);
    // At a view site: NX0401 where the value and one before it differ in whether they can be
    // viewed. Says whether what it is of is still to be compared.
    [[nodiscard]] bool agree_sort(Agreement& agreed, ExprId value, TypeRef given, bool viewable);
    // What the value says of its type: what it was typed as, with what its parts say where that
    // leaves them unsolved. It changes no recorded type.
    [[nodiscard]] TypeRef said_of(ExprId value);
    void record_said(ExprId expr, TypeRef said, TypeRef typed);
    // record_said() for an array literal, whose elements the agreement is of.
    void record_elements_said(ExprId literal, TypeData array, TypeRef typed,
                              const std::optional<Agreement>& agreed);
    [[nodiscard]] std::optional<Wrapping> wrapping(ExprId value);
    [[nodiscard]] TypeRef wrapped(const Wrapping& wrap, TypeRef said);
    [[nodiscard]] bool is_dot_case(ExprId value) const noexcept;
    // Whether a value that literals give a type is one number, and not what holds some.
    [[nodiscard]] bool is_number_form(ExprId value) const;
    // require() at a place that can form a view from the value, which then records it (arrays.cpp).
    void require_at(ExprId value, TypeRef expected, ViewSite site, Span at, DiagnosticCode code);
    // Records the view that is formed from an owner for a place of the expected type; false where
    // none is formed there.
    bool form_view(ExprId value, TypeRef expected, ViewSite site);
    void report(DiagnosticCode code, Span at, std::string message);
    // NX0401 and the like, "expected `A`, found `B`": spelled once for each pair of types.
    void report_mismatch(DiagnosticCode code, Span at, TypeRef expected, TypeRef actual);
    // Whether a value of actual may stand where expected is wanted. Found once for each pair.
    [[nodiscard]] bool goes_with(TypeRef actual, TypeRef expected);
    [[nodiscard]] const SyntaxTree& syntax() const noexcept;  // of the body's module
    [[nodiscard]] ModuleTypes& tables() noexcept;             // of the body's module
    [[nodiscard]] Span span_of(ExprId expr) const noexcept;
    [[nodiscard]] ExprId without_parentheses(ExprId expr) const noexcept;
    [[nodiscard]] TypeRef of(TypeKind kind);
    [[nodiscard]] const TypeData& data_of(TypeRef type) const noexcept;
    [[nodiscard]] TypeTable& type_table() const noexcept;
    [[nodiscard]] TypeKind kind_of(TypeRef type) const noexcept;
    [[nodiscard]] std::string spell(TypeRef type) const;
    [[nodiscard]] TypeRef type_of(ExprId expr);  // error before it is typed
    void set_type(ExprId expr, TypeRef type);
    // Result<success, failure>, or error when either of them is.
    [[nodiscard]] TypeRef result_type(TypeRef success, TypeRef failure);
    // What name resolution says of the name at that span of the body's module. This and each of the
    // three below is one lookup, so what needs two answers looks up once and keeps this.
    [[nodiscard]] FoundName look_up(Span name) const noexcept;
    // The symbol that the name resolved to.
    [[nodiscard]] std::optional<names::SymbolId> resolved(Span name) const noexcept;
    // Why name resolution left the name to the checker; nullopt for one that it resolved.
    [[nodiscard]] std::optional<names::DeferReason> deferred_reason(Span name) const noexcept;
    // Deferred because it names a module, a type or a constraint where a value stands.
    [[nodiscard]] bool names_no_value(Span name) const noexcept;

    // Constants and lengths, in the order that they need each other (requirements.cpp).
    // Notes that no constant and no default is typed yet.
    void await_constants();
    // Adds to missed what the reader read before it was typed, and needs for that.
    void note_missed(NeedNode reader, const std::set<NeedNode>& cycle, Misses& missed);
    // Types and evaluates what the nodes need, and they, where no one has yet.
    void require_needs(std::span<const NeedNode> roots);
    // What the declarations and the typing so far say that the node needs.
    [[nodiscard]] std::vector<NeedArc> arcs_of(NeedNode node);
    // Types the component whose first node is at. False where it missed a need, which is then an
    // arc of the node that read it, and its nodes stay open.
    [[nodiscard]] bool type_component(NeedSearch& search, std::uint32_t at);
    // Types the groups of a component in their order, and then evaluates its constants.
    [[nodiscard]] Misses process_component(std::span<const NeedGroup> groups);
    void evaluate_constants(std::span<const NeedNode> members, const std::set<NeedNode>& cycle,
                            Misses& missed);
    // Says whether the nodes are still to be typed, for the reads that are early.
    void set_pending(std::span<const NeedNode> members, bool pending);
    // Gives the constants of a cycle what their annotations say.
    void declare_broken(std::span<const NeedNode> members, const std::set<NeedNode>& cycle,
                        Misses& missed);
    // Types the node; evaluated says whether a constant is evaluated too.
    void type_node(NeedNode node, bool evaluated);
    // Undoes enough of what typing the nodes wrote that they can be typed again.
    void forget(std::span<const NeedNode> members);
    void check_constant(names::SymbolId constant, bool evaluated);
    // Puts the array lengths of an annotation that are not typed before the work; false where
    // there are none.
    [[nodiscard]] bool awaits_lengths(const StmtWork& work, TypeId written);
    void check_assert(names::ModuleId module, DeclId id, const ComptimeAssert& asserted);
    void verify_assert(ExprId condition, Span at);

    // Where types can come from (sources.cpp).
    // False where the type can only come from the context, or from literals and untyped constants.
    [[nodiscard]] bool synthesizes(ExprId expr);
    // Whether literals give a type in the expression: a binding of one that has no type of its own
    // needs an annotation.
    [[nodiscard]] bool literals_give(ExprId expr);
    [[nodiscard]] Source source_of(ExprRef root);
    // Whether the source is known. That of an expression that no part decides is found here.
    [[nodiscard]] bool source_found(ExprRef at);
    // Looks at what the stack has past that size until every source in it is found. With wait,
    // stops at the first that something must be typed for, and gives that.
    [[nodiscard]] std::optional<ExprId> find_sources(std::vector<ExprRef>& stack, std::size_t from,
                                                     bool wait);
    // Types what a search waits for, before the work that is left of it.
    void push_awaited(ExprId wait);
    // Pushes the work of finding the sources of these, for those that have parts.
    void push_sources(std::span<const ExprId> roots);
    // Finds the sources of these at once. Where something must be typed first, pushes `work`, to be
    // done again, and then what is left of the search.
    [[nodiscard]] bool awaits_sources(const Work& work, std::span<const ExprId> roots);
    // The function or method that a call names, where name resolution does not name that of a path:
    // the method that the type of the receiver has. Sets shape.waits where that type is not known
    // yet.
    [[nodiscard]] std::optional<names::SymbolId> called_function(names::ModuleId module,
                                                                 ExprId callee, Shape& shape);
    [[nodiscard]] std::optional<names::SymbolId> method_named(TypeRef receiver,
                                                              std::string_view name);
    // The static method that the constraints of the type parameter written there give by the name.
    [[nodiscard]] std::optional<names::SymbolId> constraint_static(Span parameter, Span name);
    // Writes the shape of an expression whose source source_found does not find into an empty one.
    void shape_of(Shape& shape, ExprRef at);
    // The shape of a match, of a call and of a path.
    void match_shape(Shape& shape, ExprRef at, const Match& match);
    void call_shape(Shape& shape, names::ModuleId module, const Call& call);
    void path_shape(Shape& shape, names::ModuleId module, const PathExpr& path);
    [[nodiscard]] std::optional<ExprRef> unannotated_initializer(const names::Symbol& named) const;
    // What the initializer of an unannotated constant is asked for: an untyped kind when it is made
    // of literals and untyped constants.
    [[nodiscard]] std::optional<TypeRef> untyped_expected(ExprId init);

    // Literals and names (expressions.cpp).
    void expression(const ExprWork& work, const auto& /*not typed yet*/) {
        set_type(work.expr, of(TypeKind::error));
    }

    void expression(const ExprWork& work, const Literal& literal);
    void expression(const ExprWork& work, const Paren& paren);
    void expression(const ExprWork& work, const SelfExpr& self);
    void expression(const ExprWork& work, const PathExpr& path);
    // A path that no value heads: a case, or what is no value. symbol: what its last segment names.
    void type_path(const ExprWork& work, const SegmentList& segments,
                   std::optional<names::SymbolId> symbol);
    // The first segment that names a value, when only types and modules are before it. last: what
    // the last segment was found to be, where the caller has looked it up.
    [[nodiscard]] std::optional<ValueHead>
    find_value(const SegmentList& segments, std::optional<FoundName> last = std::nullopt) const;
    // The position of that segment.
    [[nodiscard]] std::optional<std::size_t> value_head(const SegmentList& segments) const;
    // The type that a use of a constant made of literals takes; wanted is what is asked of it.
    [[nodiscard]] TypeRef typed_constant(names::SymbolId constant, TypeRef type,
                                         std::optional<TypeRef> wanted, Span at);
    // Types a path from the value at head, records its segments and returns the last one. The
    // error is the type of a path that failed.
    [[nodiscard]] std::expected<FoundMember, TypeRef> value_path(ExprId expr,
                                                                 const SegmentList& segments,
                                                                 ValueHead head,
                                                                 std::optional<TypeRef> expected);
    // The record of a path in ModuleTypes::paths, with every segment set to no target and no type,
    // whatever an earlier record says. A path has as many segments at every record.
    [[nodiscard]] std::span<SegmentInfo> fresh_path(ExprId expr, std::size_t segments);
    // What a path that did not resolve gives: NX0301 for a member of a built-in type name that the
    // appendix does not describe (R13).
    [[nodiscard]] TypeRef unresolved_path(const SegmentList& segments);
    // NX0301 for a member that the appendix does not describe, of a built-in type named as it is or
    // through an alias (R13). A built-in type that takes type arguments is no type without them, so
    // none is made: its name stands for it.
    void missing_library_member(names::SymbolId type, Span name);
    // The expected type, where a literal or untyped constant of that class can take it.
    [[nodiscard]] std::optional<TypeRef> taken(std::optional<TypeRef> expected,
                                               bool floating) const noexcept;
    // The type of an integer or float literal, negated or not. NX0403 when it does not fit.
    [[nodiscard]] TypeRef number_type(Span at, ExprId literal, bool negated,
                                      std::optional<TypeRef> expected);
    [[nodiscard]] TypeRef integer_type(Span at, std::string_view text, bool negated,
                                       std::optional<TypeRef> expected);

    // Array literals, indexes and ranges, and the views that are formed (arrays.cpp).
    void expression(const ExprWork& work, const ArrayLiteral& literal);
    // The first step: asks the elements for their types. element: what is expected of them.
    void begin_array(const ExprWork& work, std::span<const ArrayElement> elements,
                     std::optional<TypeRef> element);
    void expression(const ExprWork& work, const Index& index);
    // What the expected type says of the elements of a literal: the element of an array or a view,
    // and what is not known as it is.
    [[nodiscard]] std::optional<TypeRef> expected_element(std::optional<TypeRef> expected) const;
    // Whether the element is a literal whose type says more than its source: a literal of literals.
    [[nodiscard]] bool leads_as_literal(ArrayElement element) const;
    // The element whose type the others take when nothing is expected of them; nullopt where
    // literals and untyped constants alone give it.
    [[nodiscard]] std::optional<ArrayElement> lead_element(std::span<const ArrayElement> elements);
    // The one type of elements that are literals and untyped constants alone (R1).
    [[nodiscard]] TypeRef literal_element(std::span<const ArrayElement> elements);
    void push_elements(std::span<const ArrayElement> elements, TypeRef element);
    // The element that array_of checks the others against; nullopt where an empty literal gives
    // none, which it reports.
    [[nodiscard]] std::optional<TypeRef>
    spread_element(ExprId literal, std::span<const ArrayElement> elements, TypeRef element);
    // The type of a literal whose elements are typed, each checked against the element.
    [[nodiscard]] TypeRef array_of(ExprId literal, std::span<const ArrayElement> elements,
                                   TypeRef element);
    // Whether the type is, or holds, an array of any length, which only an expected type does.
    [[nodiscard]] bool is_open(TypeRef type) const noexcept;
    // [element; _], an array of any length, which is what a spread is asked for.
    [[nodiscard]] TypeRef any_length(TypeRef element);
    // The type of an index or a range, whose base and bounds are typed.
    [[nodiscard]] TypeRef index_type(ExprId expr, const Index& index);
    void check_bounds(TypeRef base, const Index& index);
    // The value of a bound that is constant: an integer literal or a constant name.
    [[nodiscard]] std::optional<std::uint64_t> constant_bound(std::optional<ExprId> bound,
                                                              bool from_end);
    // Reference, Copy types. What is not known here counts as Copy. Iterative.
    [[nodiscard]] bool is_copy(TypeRef type);
    // get needs a Copy element (NX0401); a type parameter is Copy where it declares it.
    void require_copy_element(TypeRef receiver, ExprId call);
    // A spread copies the elements of its source, so they are Copy (NX0401).
    void require_copy_spreads(std::span<const ArrayElement> elements, TypeRef element);
    void require_copy_spread(ExprId source, TypeRef element);

    // Operators and what a condition takes (operators.cpp).
    void expression(const ExprWork& work, const Unary& unary);
    void expression(const ExprWork& work, const Binary& binary);
    void logical_operator(const ExprWork& work, const Binary& binary);
    // The type of - over the operand, which is typed.
    [[nodiscard]] TypeRef negated_type(ExprId operand, Span at);
    // What is asked of the one of two operands that is typed first, where both take one type and
    // expected is the type that is asked of them.
    [[nodiscard]] std::optional<TypeRef> shared_expected(ExprId lhs, ExprId rhs,
                                                         std::optional<TypeRef> expected);
    // What literals and untyped constants take together where nothing is expected (R1).
    [[nodiscard]] TypeRef literal_default(Source source, bool wide);
    // Checks the typed operands of an arithmetic operator or a comparison: their one type, or
    // error or handed_off where there is none to check.
    TypeRef check_operands(const Operation& operation);
    // The span of the operator that stands between two operands.
    [[nodiscard]] Span operator_span(ExprId lhs, ExprId rhs, TokenKind token) const;
    void require_condition(ExprId expr);
    // Whether the type is a type parameter that declares Ordered, which gives it the four order
    // comparisons.
    [[nodiscard]] bool orders(TypeRef type);

    // Calls (calls.cpp).
    void expression(const ExprWork& work, const Call& call);
    void begin_call(const ExprWork& work, const Call& call);
    void begin_path_call(const ExprWork& work, const Call& call, const PathExpr& path);
    // A call of a path that begins at a value: a method, or something that is no function.
    void begin_value_path_call(const ExprWork& work, const Call& call, const SegmentList& segments,
                               ValueHead head);
    // After the base of a member callee is typed.
    void begin_member_call(const ExprWork& work, const Call& call, const Member& access);
    void begin_method_call(const ExprWork& work, const Call& call, TypeRef receiver,
                           const FoundMember& method);
    // A method without a receiver, named through its type.
    void begin_static_call(const ExprWork& work, const Call& call, const SegmentList& segments,
                           names::SymbolId method);
    void begin_case_call(const ExprWork& work, const Call& call,
                         const std::expected<CaseUse, TypeRef>& use);
    // expect.equal or expect.error.
    void begin_expect_call(const ExprWork& work, const Call& call, names::SymbolId method);
    void begin_checked_call(const ExprWork& work, const Call& call, const Callee& callee,
                            std::string_view name);
    // A call with nothing to check the arguments against: each is typed with that type, which
    // is error or handed_off and is also the type of the call.
    void skip_call(const ExprWork& work, const Call& call, TypeRef type);
    void finish_call(const ExprWork& work, const Call& call);
    void finish_wraps(const ExprWork& work, const Call& call);
    // Takes into the type of a call that makes an Option or a Result the lengths that its value
    // knows and the type leaves open.
    void join_case_lengths(ExprId call, std::span<const ExprId> arguments);
    // The second argument of expect, once the first is typed.
    void continue_expect(const ExprWork& work, const Call& call, CallForm form);
    void finish_expect(const Call& call, CallForm form);
    // Records what the call and its callee name. The callee has no type.
    void name_callee(const ExprWork& work, const Call& call, const Target& target);
    // Gives the callee and the parentheses round it a type.
    void set_callee_type(ExprId callee, TypeRef type);
    // T(x) for a scalar T.
    void begin_conversion(const ExprWork& work, const Call& call, TypeRef target);
    void finish_conversion(const ExprWork& work, const Call& call, TypeRef target);
    // The scalar type that a call of this type name converts to; nullopt for any other type.
    [[nodiscard]] std::optional<TypeRef> conversion_target(names::SymbolId type);
    void not_a_function(const ExprWork& work, const Call& call);
    // The function or method that the symbol declares; nullopt for one with no signature.
    [[nodiscard]] std::optional<Callee> callee_of(names::SymbolId function);
    [[nodiscard]] bool printable(TypeRef type);
    // Whether no case of the enum has a payload. Found once for each enum.
    [[nodiscard]] bool payload_free(names::SymbolId enumeration);

    // Generic calls (generics.cpp).
    // The generic parameters that a type mentions, sorted. Found once for each type.
    [[nodiscard]] const std::vector<TypeRef>& mentioned(TypeRef type);
    // Of a function, method, struct, enum or enum case; nullopt for one that declares no type
    // parameters and has no generic owner. owner_fixed: an alias gives the arguments of the owner,
    // as a receiver does for every method that has one.
    [[nodiscard]] std::optional<std::reference_wrapper<const GenericSignature>>
    generic_signature(names::SymbolId declared, bool owner_fixed = false);
    // The signature of a struct or enum: its parameters.
    [[nodiscard]] std::optional<std::reference_wrapper<const GenericSignature>>
    nominal_signature(names::SymbolId nominal);
    // Sets the list and the sorted parameters that the declaration at the site declares.
    void declare_parameters(GenericSignature& signature, names::ModuleId module,
                            names::SymbolSite site, std::size_t count);
    // Sets which parameters the arguments mention (generic, groups) and whether the result takes
    // part (in_result, wraps, result_unfixed). fixed: the owner's parameters are not inferred.
    void classify_parameters(GenericSignature& signature, std::span<const TypeRef> params,
                             TypeRef result, bool fixed);
    // Of the literals of the struct that give these fields, in this order. Found once for each.
    [[nodiscard]] const Constructor& constructor(names::SymbolId structure,
                                                 std::span<const names::SymbolId> fields);
    // The source of a use of a generic declaration, where the arguments decide it.
    static void generic_shape(Shape& shape, const GenericSignature& signature,
                              names::ModuleId module, std::span<const ExprId> arguments);
    // The binding state that binds each position to the type of the list at it. Found once for
    // each node of a list. Iterative.
    [[nodiscard]] ArrayRef state_of(ListRef arguments);
    // The state that a use of the signature starts from, on a receiver of that instance of the
    // owner: the parameters of the owner bound to its type arguments, and no other. For the
    // signature of a struct or enum, the instance is one of it.
    [[nodiscard]] ArrayRef receiver_state(const GenericSignature& signature, TypeRef receiver);
    // What substitutes the parameters of a generic struct or enum in the declared types of its
    // members with the type arguments of the instance; nullopt for any other type.
    [[nodiscard]] std::optional<Inference> of_instance(TypeRef instance);
    // The declared type of the field, with the type arguments of the receiver.
    [[nodiscard]] TypeRef member_type(TypeRef receiver, names::SymbolId field);
    // The declared type with what the inference binds: error where it mentions a parameter that is
    // bound to error, and handed_off where it mentions one that nothing has bound.
    [[nodiscard]] TypeRef instantiated(const Inference& from, TypeRef declared);
    // The type of the parameter of a call, with what the inference binds.
    [[nodiscard]] TypeRef parameter_type(const Inference& from, TypeRef parameter);
    // The number of a bound in a state, from 1, and the bound that a number names; none for 0.
    [[nodiscard]] std::uint32_t element_of(Bound bound);
    [[nodiscard]] std::optional<Bound> bound_of(std::uint32_t element) const;
    [[nodiscard]] std::optional<Bound> bound_to(const Inference& inference,
                                                TypeRef parameter) const;
    // What the state holds, found once for each of its nodes. Iterative.
    [[nodiscard]] Tally tally(ArrayRef state);
    // Binds the parameters that pattern mentions to what stands at their places in value. False
    // where value cannot be of pattern. error and handed_off go with every type.
    // site is where the argument stands, which decides whether a view may be formed from it.
    // A pattern that names no parameter twice is matched by fragment(), whose bindings are merged
    // into those of the inference. Another is matched leaf by leaf, at its written size each time.
    [[nodiscard]] bool unify(Inference& into, TypeRef pattern, TypeRef value, Side side,
                             ViewSite site = ViewSite::none);
    [[nodiscard]] bool unify_leaves(Inference& into, TypeRef pattern, TypeRef value, Side side);
    [[nodiscard]] bool bind(Inference& into, TypeRef parameter, TypeRef value, Side side);
    // What is bound at a place that holds bound and is given added, both of them numbers of
    // bounds or 0, and whether the two go together.
    [[nodiscard]] Combined combine(std::uint32_t bound, std::uint32_t added, Side side);
    // What unify matches first. A view that is formed where the whole argument or the whole result
    // stands: the elements are matched. An argument forms one only at a site of a view.
    [[nodiscard]] std::pair<TypeRef, TypeRef> match_start(TypeRef pattern, TypeRef value, Side side,
                                                          ViewSite site);
    // Binds each parameter of the function that wanted mentions to what is not known.
    [[nodiscard]] bool bind_mentioned(Inference& into, TypeRef wanted, TypeRef value, Side side);
    // Over the parts of types (substitution.cpp).
    [[nodiscard]] bool mentions_generic(Part part) const noexcept;
    // The parameters of the signature that the part mentions, found once for each. Iterative.
    [[nodiscard]] Mentions mentions(const GenericSignature& signature, Part part);
    // What mentions gives for a part without a walk, and for a type or a list node from what is
    // under it; where something under it is not known yet, that is added to waiting.
    [[nodiscard]] std::optional<Mentions> known_mentions(const GenericSignature& signature,
                                                         Part part);
    [[nodiscard]] std::optional<Mentions> type_mentions(const GenericSignature& signature,
                                                        TypeRef type, std::vector<Part>& waiting);
    [[nodiscard]] std::optional<Mentions> list_mentions(const GenericSignature& signature,
                                                        ListRef list, std::vector<Part>& waiting);
    // The positions that each item of a node of a declared list mentions, found once for it.
    [[nodiscard]] const std::vector<ArrayRef>& item_positions(const GenericSignature& signature,
                                                              ListRef list);
    // What a parameter is written as, where bound holds what the state binds at its position.
    [[nodiscard]] TypeRef substituted_parameter(const Inference& from, TypeRef parameter,
                                                ArrayRef bound, Unbound unbound);
    // For a pattern that names no parameter twice: what matching it against the value alone would
    // bind, found once for each pair of parts. Iterative (substitution.cpp).
    [[nodiscard]] Fragment fragment(const Inference& into, TypeRef pattern, TypeRef value,
                                    Side side);
    // What fragment gives for a pair without a walk, and for two types or two list nodes from
    // what is under them; where a pair under it is not matched yet, that is added to waiting.
    [[nodiscard]] std::optional<Fragment> known_fragment(const Inference& into,
                                                         const PartPair& pair, Side side);
    [[nodiscard]] std::optional<Fragment> pair_fragment(const Inference& into, const PartPair& pair,
                                                        Side side, std::vector<PartPair>& waiting);
    [[nodiscard]] std::optional<Fragment> list_fragment(const Inference& into, const PartPair& pair,
                                                        Side side, std::vector<PartPair>& waiting);
    // The fragment of two types where their argument lists do not decide it; else nullopt.
    [[nodiscard]] std::optional<Fragment> type_fragment(const Inference& into, TypeRef pattern,
                                                        TypeRef value, Side side);
    // The type with what is bound in the place of each parameter. A part is rebuilt once for what
    // is bound of the parameters that it mentions. Iterative.
    [[nodiscard]] TypeRef substitute(const Inference& from, TypeRef type, Unbound unbound);
    // The same for each type of a list.
    [[nodiscard]] ListRef substitute(const Inference& from, ListRef list, Unbound unbound);
    // substitute() of a type or a list: the index of what is made.
    [[nodiscard]] std::uint32_t substitute_part(const Inference& from, Part part, Unbound unbound);
    [[nodiscard]] bool is_parameter(Part part) const noexcept;
    // The part under one whose bindings are bound, with what of them it mentions. A parameter
    // reads them as they are.
    [[nodiscard]] BoundPart bound_under(const Substitution& by, Part part, ArrayRef bound);
    // The index of what stands for the item where no walk is needed for it, and for a type or a
    // list node from what is under it; where something under it is not made yet, that is added to
    // waiting.
    [[nodiscard]] std::optional<std::uint32_t> known_substitution(const Substitution& by,
                                                                  const BoundPart& item);
    [[nodiscard]] std::optional<std::uint32_t>
    substitute_type(const Substitution& by, const BoundPart& item, std::vector<BoundPart>& waiting);
    [[nodiscard]] std::optional<std::uint32_t>
    substitute_list(const Substitution& by, const BoundPart& item, std::vector<BoundPart>& waiting);
    // Whether the part, under these bindings, binds nothing of what it mentions.
    [[nodiscard]] bool binds_nothing(const Substitution& by, const BoundPart& item) const;
    [[nodiscard]] ViewSite view_parameter_site(const Callee& callee, std::size_t at) const noexcept;
    // The arguments of a call, the values of a struct literal or the payload of a case.
    void begin_generic_call(const ExprWork& work, std::span<const ExprId> arguments,
                            const Callee& callee, const GenericSignature& signature);
    // The type of an argument, with each part that was unsolved as it was typed taken from what
    // its values say: a value is typed before a parameter of what is called is fixed.
    [[nodiscard]] TypeRef given_by(ExprId argument);
    // After the arguments that are independent of each other, and after each of the others.
    void continue_generic_call(const ExprWork& work, std::span<const ExprId> arguments);
    // Once the sources of the arguments are found: orders the pending ones and types the others.
    void arrange_generic_call(const ExprWork& work, std::span<const ExprId> arguments,
                              Inference& inference, const Callee& callee);
    void solve(const ExprWork& work, std::span<const ExprId> arguments, Inference& inference,
               const Callee& callee);
    // A case of a generic enum that holds nothing, which has nothing to wait for.
    void infer_case(const ExprWork& work, const CaseUse& use);
    // What is asked of an argument that has no type of its own.
    [[nodiscard]] std::optional<TypeRef> asked_of(const Inference& inference, TypeRef parameter,
                                                  ExprId argument);
    void report_argument(const Inference& inference, TypeRef parameter, ExprId argument);
    // agree() for the arguments of parameters of one type.
    void agree_arguments(const Callee& callee, const GenericSignature& signature,
                         std::span<const ExprId> arguments);
    void finish_generic_call(const ExprWork& work, std::span<const ExprId> arguments);
    // Makes each parameter that nothing fixes error, with one NX0405 for the use unless it has a
    // mistake already. What is bound to a type that is deferred elsewhere is left as it is.
    void close_unfixed(const ExprWork& work, std::span<const ExprId> arguments,
                       Inference& inference);
    // The NX0405 of a use for the first parameter of wanted that held does not fix.
    void report_unfixed(const ExprWork& work, const GenericSignature& signature, ArrayRef held,
                        ArrayRef wanted, bool deferred);
    // The first position at which wanted has an element and held no bound that counts: any bound
    // where deferred, and else one that is fixed. O(kFanout * height).
    [[nodiscard]] std::size_t first_unfixed(ArrayRef held, ArrayRef wanted, bool deferred);
    // Whether a bound is to a known type.
    [[nodiscard]] bool is_fixed(const Bound& bound) const noexcept;
    // poisoned: an argument or the expected type is error, so what depends on it is.
    [[nodiscard]] TypeRef generic_result(Inference& inference, TypeRef declared, bool poisoned);
    // Whether the expected type has parts that the use around may still solve.
    [[nodiscard]] bool may_be_solved(std::optional<TypeRef> expected) const;
    // Keeps a use whose expected type is not solved until the fill of the use around it.
    void suspend(const ExprWork& work, std::span<const ExprId> arguments, bool poisoned);
    // Checks and records a use whose expected type is final, and adds its arguments to parts.
    void conclude(const ExprWork& use, const Callee& callee, Inference& inference,
                  std::span<const ExprId> arguments, std::vector<Filling>& parts);
    void resume_use(Suspended& use, const Filling& part, std::vector<Filling>& parts);
    // Takes each solved type to an expression and to what gives it its value: what was typed with
    // a part not solved takes it, a suspended use is concluded and a case that could not be named
    // is typed. It stops at a concluded use, which has filled its own.
    void fill(std::vector<Filling>& parts);
    void fill_node(const Filling& part, std::vector<Filling>& parts);
    // An array literal that a spread left with no type: its parts are filled, and it is then typed
    // from them, so that it never takes a type that an array literal cannot have.
    void fill_untyped_array(const Filling& part, const ArrayLiteral& literal,
                            std::vector<Filling>& parts);
    void rejoin_array(const Filling& part);
    // The parts that give the expression its value, each with the type that it has in that of the
    // expression.
    void fill_parts(const Filling& part, TypeRef type, bool holed, std::vector<Filling>& parts);
    void fill_case(const Filling& part, const Call& node, TypeRef type, bool holed,
                   std::vector<Filling>& parts);
    // Of an array literal, each element of which has the element type.
    void fill_elements(const Filling& part, const ArrayLiteral& literal, TypeRef type, bool holed,
                       std::vector<Filling>& parts);
    // Of an index, a range of it, or the fields of a struct literal.
    void fill_indexed(const Filling& part, const Index& index, TypeRef type, bool holed,
                      std::vector<Filling>& parts);
    void fill_catch(const Filling& part, const CatchExpr& caught, TypeRef type, bool holed,
                    std::vector<Filling>& parts);
    void fill_fields(const Filling& part, const StructLiteral& literal, TypeRef type, bool holed,
                     std::vector<Filling>& parts);
    // The result type of the operand of a `?` or `catch` that gives this success value.
    [[nodiscard]] TypeRef with_success(TypeRef success, ExprId operand);
    // Gives a literal number, negated or not, the type that it takes now; false for another.
    [[nodiscard]] bool fill_number(const Filling& part);
    void fill_operator(const Filling& part, std::vector<Filling>& parts);
    // NX0401 where the expression, which was compared with a type that was not solved, is not of
    // the solved one.
    void check_filled(const Filling& part);
    // What holds elements as holder does, with that element.
    [[nodiscard]] TypeRef of_elements(TypeRef holder, TypeRef element);
    // Records another type for an expression that is typed; a view formed of it stays.
    void retype(ExprId expr, TypeRef type);
    // Types a case again, with the type that says what it names.
    void type_again(const Filling& part);
    void step(const FillWork& work);
    // Makes error what a mistake has left unsolved in the records of the expressions written
    // since that many.
    void close_records(std::size_t since);
    [[nodiscard]] std::optional<ExprId> first_open(std::size_t since);
    // At the end of a use: types again the handler of each catch whose failure the use has solved,
    // before the net, and keeps what was reported of the others. Says whether it pushed any, with
    // the net pushed below them.
    [[nodiscard]] bool retype_catches(const FillWork& net);
    // Keeps what the handlers that were typed again reported first, where they did not report it
    // again.
    void keep_held(const FillWork& net);
    // Forgets what was typed of the expressions after the first and up to the last, which are those
    // of a handler, and what waits in them.
    void take_back(ExprId after, ExprId last);
    // Records the type arguments that the use at the expression has, in ModuleTypes::generic_uses.
    // It answers the use when it is new or differs from the one recorded before for the expression.
    [[nodiscard]] std::optional<GenericUse> record_use(ExprId at, const Inference& inference);
    // Whether the owner's type arguments of a method, case or literal are given: by the receiver,
    // or by an expected type that has them, so that they are checked where that is written.
    [[nodiscard]] bool owner_is_given(const ExprWork& use, const Inference& inference,
                                      const GenericUse& recorded) const;

    // The instance step (instances.cpp).
    // The instance that a use names where its arguments are concrete. A use of an interface method
    // names the method that implements it for the receiver type; nullopt for a use that holds
    // error, handed_off or a type parameter, and for one that names no generic declaration.
    [[nodiscard]] std::optional<Instance> instance_of(const GenericUse& use);
    // What the instance binds, for the substitution of the uses in its declaration: the type
    // arguments of its owner and then its own, by position. nullopt where the lists have not the
    // sizes of the parameters.
    [[nodiscard]] std::optional<ArrayRef> instance_state(const GenericSignature& signature,
                                                         const Instance& instance);

    // Members, cases and struct literals (aggregates.cpp).
    void expression(const ExprWork& work, const Member& access);
    void expression(const ExprWork& work, const ContextCase& name);
    void expression(const ExprWork& work, const StructLiteral& literal);
    // The field or instance method of that name that a type holds, a built-in one included;
    // nullopt when it holds none. Its type has the type arguments of the receiver in place of the
    // parameters of the struct. Reports nothing.
    [[nodiscard]] std::optional<FoundMember> member(TypeRef receiver, std::string_view name);
    // member(), with what a lookup that fails means: NX0301 or NX0302, or, on a type that a use has
    // not solved, no type yet (unsolved). The error is the type that the expression then has.
    [[nodiscard]] std::expected<FoundMember, TypeRef> value_member(TypeRef receiver, Span name);
    // The interface method of that name, instance or static, that the constraints of the type
    // parameter give (spec, Inside a generic body). Where `at` is given, NX0401 is reported at it
    // where two constraints give different signatures, and NX0301 where none gives the name.
    [[nodiscard]] std::optional<FoundMember>
    constraint_member(TypeRef parameter, std::string_view name, bool is_static,
                      std::optional<Span> at = std::nullopt);
    // The method of the name that the constraints of the parameter give, or none, or a conflict.
    [[nodiscard]] ConstraintLookup constraint_lookup(names::SymbolId parameter,
                                                     std::string_view name, bool is_static);
    // The type parameter that a name in the body stands for: one of the function, or of the struct
    // that declares it.
    [[nodiscard]] std::optional<TypeRef> generic_named(Span name);
    // Records the use of an interface method through a constraint (S12): the receiver type is the
    // one type argument, and the method's own arguments are `arguments`.
    void record_constraint_use(ExprId at, names::SymbolId method, TypeRef parameter,
                               ListRef arguments);
    // T.f(...) through the constraints of the type parameter T.
    void begin_constraint_static_call(const ExprWork& work, const Call& call, TypeRef parameter,
                                      Span name);
    // Marks a callee as made on the type parameter, and records its use where it has no generic
    // parameter of its own.
    void mark_constrained(const ExprWork& work, names::SymbolId method, TypeRef parameter,
                          Callee& callee);
    // The symbol whose namespace holds the members of a type.
    [[nodiscard]] std::optional<names::SymbolId> owner_of(TypeRef type) const;
    // A generic struct or enum that is not the one of its own declaration.
    [[nodiscard]] bool substitutes(TypeRef type) const;
    [[nodiscard]] const BuiltinSignature& builtin_signature(TypeRef receiver,
                                                            const names::BuiltinMember& member);
    // NX0301, once for each module, type and name, at the first in the source order.
    void missing_member(TypeRef type, Span name);
    // Whether this use of a missing member is the one to report. The caller then reports it at
    // once.
    [[nodiscard]] bool first_missing(TypeKind kind, std::optional<names::SymbolId> symbol,
                                     Span name);
    // In these, given is the number of values that the use gives the case.
    // The case that .name names where expected is asked for.
    [[nodiscard]] std::expected<CaseUse, TypeRef> context_case(std::optional<TypeRef> expected,
                                                               Span name, std::size_t given);
    // The case that a path names.
    [[nodiscard]] std::expected<CaseUse, TypeRef> path_case(std::optional<TypeRef> expected,
                                                            const SegmentList& segments,
                                                            names::SymbolId name,
                                                            std::size_t given);
    [[nodiscard]] CaseUse case_of(TypeRef type, names::SymbolId name, std::size_t given);
    // The payload of a declared case, with the type arguments of the enum in place: made once for
    // each case and type. A use that gives another number of values is a mistake, for which the
    // payload is as declared, so that it costs nothing for the type.
    [[nodiscard]] std::span<const TypeRef> case_payload(TypeRef type, names::SymbolId name,
                                                        std::size_t given);
    // A case that is declared with no payload. some, ok and err are declared with one, so .ok()
    // stays the success of Result<void, E>.
    [[nodiscard]] bool declares_no_payload(names::SymbolId name) const;
    // Records the type arguments of a use whose type is an instance of a generic struct or enum,
    // at the expression that makes it.
    void record_instance(ExprId at, TypeRef type);
    // A case that is not called.
    void case_value(const ExprWork& work, const std::expected<CaseUse, TypeRef>& use);
    // The type of a construct that needs a type which a generic use has not solved: unsolved too
    // inside the use, whose end reports what nothing solves (NX0405), and error with no use around,
    // where what made the type unknown is reported already.
    [[nodiscard]] TypeRef unsolved();
    void note_unnamed(ExprId expr, TypeRef type);
    // Whether the case takes no arguments from the expected type, which is not solved.
    [[nodiscard]] bool awaits_inference(TypeRef expected, names::SymbolId name) const;
    // The case of a generic enum, whose arguments are inferred.
    [[nodiscard]] CaseUse generic_case(names::SymbolId name);
    // The struct of a literal whose type arguments the literal infers: a generic one that no alias
    // names.
    [[nodiscard]] std::optional<names::SymbolId> inferred_struct(names::ModuleId module,
                                                                 const StructLiteral& literal);
    void begin_literal(const ExprWork& work, const StructLiteral& literal);
    // The literal as a call of the constructor, whose arguments are the values of its known fields.
    void infer_literal(const ExprWork& work, names::SymbolId structure, const FieldInitList& fields,
                       std::span<const std::optional<names::SymbolId>> initialized, bool complete);
    // The source of a literal that infers its arguments.
    void literal_shape(Shape& shape, names::ModuleId module, const StructLiteral& literal);
    // A literal whose path names no struct: its values are typed, with no field to ask for.
    void literal_of_no_struct(const ExprWork& work, const StructLiteral& literal);
    void finish_literal(const ExprWork& work, const StructLiteral& literal);
    // The type of a field of a literal of that type.
    [[nodiscard]] TypeRef field_of(TypeRef structure, names::SymbolId field);
    // The struct that the path of a literal names.
    [[nodiscard]] std::optional<names::SymbolId> literal_struct(const StructLiteral& literal) const;
    // The field that each initializer gives a value; nullopt for an unknown or a repeated one.
    [[nodiscard]] std::vector<std::optional<names::SymbolId>>
    initialized_fields(names::SymbolId structure, const FieldInitList& fields) const;
    [[nodiscard]] bool has_default(names::SymbolId field) const;
    // The fields with no default, in source order. Found once for each struct.
    [[nodiscard]] const std::vector<names::SymbolId>& required_fields(names::SymbolId structure);

    // Matches (patterns.cpp).
    void expression(const ExprWork& work, const Match& match);
    void expression(const ExprWork& work, const BlockExpr& block);
    // The arm whose type the others take when nothing is expected; nullopt where literals and
    // untyped constants alone give it.
    [[nodiscard]] std::optional<ExprId> lead_arm(std::span<const ArrayElement> bodies);
    [[nodiscard]] TypeRef arm_type(const ExprWork& work, std::span<const ArrayElement> bodies);
    // The one type of the arms of a returned match where the result takes none of them.
    [[nodiscard]] std::optional<TypeRef> wrong_arm_type(std::span<const ArrayElement> bodies,
                                                        TypeRef expected, ViewSite site);
    void push_arms(std::span<const ArrayElement> bodies, TypeRef type, ViewSite site,
                   bool returned);
    // Whether the arms of a match can form a view that the use around it finds.
    [[nodiscard]] bool may_view_later(TypeRef type, ViewSite site) const noexcept;
    // Types the patterns of a match, whose scrutinee is typed, and checks that they cover it.
    void bind_patterns(ExprId expr);
    [[nodiscard]] TypeRef scrutinee_type(ExprId scrutinee, PatternTyping& typing);
    [[nodiscard]] std::uint32_t type_pattern(PatternId pattern, TypeRef type,
                                             PatternTyping& typing);
    void bind_pattern(PatternId pattern, TypeRef type);
    void case_pattern(const PatternItem& item, const CasePattern& node,
                      std::vector<PatternItem>& stack, PatternTyping& typing);
    [[nodiscard]] std::expected<CaseUse, TypeRef> pattern_case(const CasePattern& node,
                                                               TypeRef type);
    // The number of cases of a declared enum.
    [[nodiscard]] std::uint32_t case_count(names::SymbolId enumeration) const;

    // Results, throw and return (results.cpp).
    void expression(const ExprWork& work, const Propagate& propagate);
    void expression(const ExprWork& work, const CatchExpr& node);
    void statement(const StmtWork& work, const Throw& node);
    void statement(const StmtWork& work, const Return& value);
    // False where every way through the block ends in return or throw: a block with such a
    // statement, an if with an else or a match statement whose branches all do. A for can be
    // passed. It asks nothing of the types, and is found once for each statement.
    [[nodiscard]] bool completes_normally(names::ModuleId module, StmtId block);
    // .name, or a path whose last segment names a case, one that its enum does not have included.
    [[nodiscard]] bool writes_case(names::ModuleId module, ExprId named) const;
    // A call, through parentheses, of no case.
    [[nodiscard]] bool calls_function(names::ModuleId module, ExprId expr) const;
    // What is asked of the call before ? or catch, where a success is expected of the whole.
    [[nodiscard]] std::optional<TypeRef>
    asked_of_result(ExprId operand, std::optional<TypeRef> success, TypeRef failure);
    [[nodiscard]] TypeRef propagated_type(ExprId expr, ExprId operand);
    [[nodiscard]] std::pair<TypeRef, TypeRef> caught_types(ExprId caught);
    // Records the type of the |name| of a catch.
    void bind_error(ExprId expr, TypeRef type);
    void check_handler_block(ExprId handler, StmtId block, TypeRef success);
    void check_fallback(const ExprWork& work, ExprId fallback);
    // What a thrown value names: the callee of a call, else the value itself.
    [[nodiscard]] ExprId thrown_name(ExprId thrown) const noexcept;
    [[nodiscard]] bool wrong_case(ExprId thrown, TypeRef failure);
    void skip_thrown(ExprId thrown);
    // False where the call is not of a thrown case; else its values are checked for the throw.
    [[nodiscard]] bool check_thrown_case(ExprId call, const Callee& callee,
                                         std::span<const ExprId> arguments);
    // NX0404 where a value of a type parameter that is not Copy is returned from a read or edit
    // parameter, or from a part of one or of self.
    void check_returned(ExprId value);
    // Whether the place is, or is a part of, a parameter that is not taken, or self where the
    // receiver is not taken: for a part of a match or a catch, of any place that it passes on.
    // Iterative.
    [[nodiscard]] bool is_borrowed_place(ExprId place);
    // The same for the name, or self, that a place starts at.
    [[nodiscard]] bool is_borrowed_name(ExprId named);

    // The other statements (statements.cpp).
    void statement(const StmtWork& /*work*/, const auto& /*not typed yet*/) {}

    void statement(const StmtWork& work, const Binding& binding);
    void statement(const StmtWork& work, const ConstStmt& constant);
    void statement(const StmtWork& work, const Discard& discard);
    void statement(const StmtWork& work, const Assignment& assignment);
    // =, once the place and the value are typed. A variable that was declared without a type has
    // one type, which takes what each value that is assigned to it or to an element of it knows.
    void assign(const Assignment& assignment);
    // +=, -= and the others give a value of the type of the place too.
    void agree_compound(const Assignment& assignment);
    // agree() for a value given to a part of the variable, which holds handed_off. The first one
    // is compared with what the initializer says of that part.
    void agree_assigned(const AssignedLocal& local, TypeRef part, ExprId value);
    [[nodiscard]] std::optional<AssignedLocal> assigned_local(ExprId place) const;
    void statement(const StmtWork& work, const ExprStmt& statement);
    void statement(const StmtWork& work, const BlockStmt& block);
    void statement(const StmtWork& work, const If& branch);
    void statement(const StmtWork& work, const For& loop);
    void statement(const StmtWork& work, const ComptimeAssert& asserted);
    // A let, var or const: the annotation, the initializer and the type of the binding.
    void bind(const StmtWork& work, std::optional<TypeId> written, ExprId init, bool constant);
    // The variable that a let, var, const or for declares.
    [[nodiscard]] std::optional<names::SymbolId> local_of(StmtId stmt) const;
    // Records the type of the binding of one, whose variable is local.
    void set_binding(StmtId stmt, std::optional<names::SymbolId> local, TypeRef type);
    // The type of the counter of a for, whose bounds are typed.
    [[nodiscard]] TypeRef counter_type(const For& loop);

    std::reference_wrapper<Context> context_;
    Body body_{};
    std::vector<Work> work_;                        // what is left, the next one last
    std::vector<Callee> calls_;                     // of the calls under way, the innermost last
    std::vector<std::vector<SourceMark>> sources_;  // by module and ExprId
    SourceSearch search_;
    Evaluator evaluator_;
    HandlingChecker handling_;
    // Of the function that is checked, for handling_: its take parameters that hold a Result or a
    // conditional value, and the type parameters whose values count as results, sorted.
    std::vector<Owned> owned_;
    std::vector<TypeRef> conditional_;
    Needs needs_;
    std::set<NeedNode> typed_;
    std::reference_wrapper<Learned> learned_;
    bool missed_{};
    std::vector<std::optional<bool>> payload_free_;  // by SymbolId, of an enum that is printed
    std::map<std::pair<TypeRef, std::string_view>, BuiltinSignature> signatures_;
    std::map<names::SymbolId, std::vector<names::SymbolId>> required_;  // by struct
    // The report of each missing member, by module, type and name.
    std::map<std::tuple<std::uint32_t, TypeKind, std::optional<names::SymbolId>, std::string_view>,
             std::size_t>
        missing_;
    std::map<TypeRef, std::vector<TypeRef>> mentioned_;
    // By symbol, and by whether the arguments of its owner are given.
    std::map<std::pair<names::SymbolId, bool>, std::optional<GenericSignature>> generics_;
    std::map<SolutionKey, Solution> solutions_;
    // By struct and the fields that a literal gives, in its order.
    std::map<std::pair<names::SymbolId, std::vector<names::SymbolId>>, Constructor> constructors_;
    // Of the merges of close_unfixed.
    MergeMemo closing_;
    // Of the generic use that is under way, by ExprId of the body's module: the uses inside it that
    // wait for its solved types, those that are concluded, and the cases that could not be named.
    std::map<std::uint32_t, Suspended> suspended_;
    std::set<std::uint32_t> concluded_;
    std::set<std::uint32_t> unnamed_;
    // The catches of the use that is under way whose handler is typed again, by ExprId.
    std::map<std::uint32_t, PendingCatch> catches_;
    PersistentArrays bindings_;  // the states of the inferences, and the masks of the signatures
    std::vector<Bound> bounds_;  // by number, from 1
    std::map<Bound, std::uint32_t> bound_numbers_;
    std::vector<std::optional<Tally>> tallies_;  // by node of bindings_
    std::map<ListRef, ArrayRef> states_;         // of state_of, by node of a list of types
    // Equal bindings are one state whatever the function, so what is found for a state is kept by
    // the function too. By function, state, parameter, value and whether a view may be formed
    // there.
    std::map<std::tuple<names::SymbolId, ArrayRef, TypeRef, TypeRef, ViewSite>, Matched> matched_;
    // By function, state and parameter.
    std::map<std::tuple<names::SymbolId, ArrayRef, TypeRef>, Asked> asked_;
    std::map<std::pair<names::SymbolId, Part>, Mentions> mentions_;
    std::map<std::pair<names::SymbolId, ListRef>, std::vector<ArrayRef>> item_positions_;
    // By function, side, part of the pattern and part of the value.
    FlatMap<4, Fragment> fragments_;
    std::array<MergeMemo, 2> merged_;  // by Side, of the fragments that are merged into a state
    // By function, how the unbound are written, part and what is bound of the parameters that it
    // mentions: the index of the type or list that is made.
    FlatMap<4, std::uint32_t> substitutions_;
    // The argument that some, ok or err holds, by the type and whether it is the last one. The
    // payload of a CaseUse views it.
    std::map<std::pair<TypeRef, bool>, TypeRef> case_arguments_;
    // Of case_payload. The payload of a CaseUse views it too.
    std::map<std::pair<names::SymbolId, TypeRef>, std::vector<TypeRef>> case_payloads_;
    std::map<std::pair<TypeRef, TypeRef>, bool> accepted_;  // of goes_with
    std::map<TypeRef, bool> copy_;                          // of is_copy
    // Of constraint_lookup: the names looked for in the constraints of a type parameter, by it,
    // name and whether the method is static, what that has cost each, and the methods of each
    // interface.
    std::map<std::tuple<names::SymbolId, std::string_view, bool>, ConstraintLookup> constrained_;
    std::map<names::SymbolId, ConstraintScans> constraint_scans_;
    std::map<names::SymbolId, std::size_t> interface_sizes_;
    // The type parameters that generic_named looks in: those of this function or struct, by name.
    std::optional<names::SymbolId> scope_function_;
    std::map<std::string_view, TypeRef> scope_names_;
    // Of the values assigned to a variable whose type holds handed_off, by the variable and the
    // number of indexes to the place.
    std::map<std::pair<names::SymbolId, std::size_t>, Agreement> assigned_;
    // Of said_of, by module and expression: where it is not the recorded type.
    std::map<std::pair<std::uint32_t, std::uint32_t>, TypeRef> said_;
    TypedParts typed_parts_;             // of typed_as
    std::vector<Inference> inferences_;  // of the generic calls under way, the innermost last
    // The span of the throw of each call of a case that is thrown, by module and ExprId.
    std::map<std::pair<std::uint32_t, std::uint32_t>, Span> thrown_calls_;
    // By module and StmtId, of completes_normally.
    std::vector<std::vector<std::optional<bool>>> completes_;
    TypeRef boolean_;  // the parameter list of assert
};

}  // namespace nex::analysis::detail
