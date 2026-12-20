// The values of required constants (spec, Constants; R12, R15, D3, D4 and D9). An evaluation walks
// a typed expression with its own stack, and a value holds other values by their IDs, so nothing
// nests. An array is kept as its elements and spreads, never expanded. Internal to nex_analysis.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/integer.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

struct Context;

// An index into the values of an Evaluator.
struct ValueId {
    std::uint32_t index{};
};

class Evaluator {
public:
    explicit Evaluator(Context& context);

    // The value of a typed expression of a constant: NX0701 where it is not one, NX0702 where it
    // overflows, NX0406 for an element that an array does not have. nullopt: reported, or depends
    // on something that is.
    [[nodiscard]] std::optional<ValueId> evaluate(names::ModuleId module, ExprId expr,
                                                  TypeRef expected);

    // Whether the last evaluation gave no value because it read what is handed off, directly or
    // through constants and fields.
    [[nodiscard]] bool left_open() const noexcept { return left_open_; }

    // Says what gives a module constant or a const of a block its value: init, or nothing where it
    // is not to be evaluated. It is evaluated when it is first read, or forced.
    void declare(names::SymbolId constant, names::ModuleId module, std::optional<ExprId> init,
                 TypeRef expected);
    // Evaluates what a constant is declared with, where that is not done. One that reads itself on
    // the way is in a cycle: NX0701.
    void force(names::SymbolId constant);
    // Drops what is known of the value of a constant or a default, to evaluate it again.
    void forget(names::SymbolId symbol) noexcept;
    // The value of a constant, which is evaluated here if it is not yet. Not while another
    // evaluation is under way.
    [[nodiscard]] std::optional<ValueId> value_of(names::SymbolId constant);

    // The value of an integer that fits u64.
    [[nodiscard]] std::optional<std::uint64_t> as_unsigned(ValueId value) const noexcept;
    [[nodiscard]] bool is_false(ValueId value) const noexcept;
    // Whether an integer in the value is over i64.
    [[nodiscard]] bool is_wide(ValueId value);
    // Whether every number in the value fits what it has there in a value of the type.
    [[nodiscard]] bool fits(ValueId value, TypeRef type);

private:
    // A part of an array: an element, or a spread array, and the number of elements up to and
    // including it.
    struct Part {
        ValueId value;
        std::uint64_t end{};
        bool spread{};
    };

    // An index goes down the spreads that hold its element. The longest spread of an array, that
    // of it and so on are a chain, with jump pointers (Myers, skew binary) that find the last of
    // the chain that holds the element in O(log n). Any other spread is at most half as long as
    // what holds it, so few chains are gone down.
    struct Elements {
        std::vector<Part> parts;
        std::optional<ValueId> longest = std::nullopt;  // the longest spread, the next of the chain
        std::optional<ValueId> jump = std::nullopt;     // further down the chain, with longest
        std::uint64_t before{};  // the elements before those of the last of the chain
        std::uint32_t depth{};   // the number of those that follow on the chain
    };

    // The fields that a struct literal gives, by symbol. The others have their defaults.
    struct Fields {
        std::vector<std::pair<names::SymbolId, ValueId>> given;
    };

    struct Case {
        names::SymbolId symbol;
        std::vector<ValueId> payload;
    };

    // monostate: a string, which no operator takes.
    using Value = std::variant<std::monostate, ExactInteger, double, bool, Elements, Fields, Case>;

    // An expression that is being evaluated. step counts what is done of it. defines is set for the
    // initializer of a constant and for the default of a field, whose value it gives.
    struct Frame {
        names::ModuleId module;
        ExprId expr;
        std::uint32_t step{};
        std::optional<names::SymbolId> defines = std::nullopt;
    };
    enum class State : std::uint8_t { untried, evaluating, done };

    // The initializer of a constant and the type that its value has.
    struct Definition {
        names::ModuleId module;
        ExprId init;
        TypeRef expected;
    };

    struct Slot {
        std::optional<ValueId> value;
        State state{State::untried};
        bool left_open{};  // there is no value because it reads what is handed off
        std::optional<Definition> definition = std::nullopt;  // of a constant
    };

    // Evaluates from root on. False: it failed, and what was being defined has no value.
    [[nodiscard]] bool run(const Frame& root);
    // Whether the value is of the kind that is expected, where that is a bool or an integer.
    [[nodiscard]] bool is_of(ValueId value, TypeRef expected) const noexcept;
    // Keeps as missed what an evaluation reads before it is typed, and what led it there.
    void note_early(names::SymbolId read);
    // NX0701 where a value is read that is being evaluated: the frames from its own on are a cycle.
    void in_cycle(names::SymbolId read);

    void step(const Frame& frame);
    void literal(const Frame& frame, const Literal& node);
    void unary(const Frame& frame, const Unary& node);
    void binary(const Frame& frame, const Binary& node);
    void short_circuit(const Frame& frame, const Binary& node);
    void check_form(names::ModuleId module, ExprId root);
    void check_open_forms();
    [[nodiscard]] bool names_case(names::ModuleId module, ExprId callee) const;
    // Whether the node may stand in a constant; adds to parts those of it that must too.
    [[nodiscard]] bool is_constant_form(names::ModuleId module, ExprId expr,
                                        std::vector<ExprId>& parts) const;
    [[nodiscard]] bool is_constant_path(const std::vector<SegmentInfo>& segments) const noexcept;
    // Whether the symbol is a module constant or a const of a block.
    [[nodiscard]] bool names_constant(names::SymbolId symbol) const noexcept;
    void path(const Frame& frame);
    void member(const Frame& frame, const Member& node);
    void context_case(const Frame& frame);
    void call(const Frame& frame, const Call& node);
    void array(const Frame& frame, const ArrayLiteral& node);
    void structure(const Frame& frame, const StructLiteral& node);
    void element(const Frame& frame, const Index& node);
    // Puts the array on the chain of its longest spread, which starts at start in it.
    void link(Elements& made, ValueId longest, std::uint64_t start) const noexcept;
    // The element of the array at a position that is within it.
    [[nodiscard]] ValueId element_at(const Elements& array, std::uint64_t at) const noexcept;
    [[nodiscard]] static std::uint64_t length_of(const Elements& array) noexcept;
    // Of a value that is an array.
    [[nodiscard]] const Elements& elements_of(ValueId value) const noexcept;
    // The value of the head of a path.
    [[nodiscard]] std::optional<ValueId> named_value(const Target& target);
    // The member of a value that the target names. nullopt: failed, or the default of the field is
    // being evaluated first.
    // Whether the type is an array whose length is left to slice 6: what depends on the length of a
    // value of it is left open, though the value has its elements.
    [[nodiscard]] bool open_length(TypeRef type) const noexcept;
    // base_type is that of what has the member.
    [[nodiscard]] std::optional<ValueId> member_value(ValueId base, TypeRef base_type,
                                                      const std::optional<Target>& target);
    [[nodiscard]] std::optional<ValueId> field_value(ValueId base, names::SymbolId field);
    [[nodiscard]] std::optional<ValueId> integer_operation(const Frame& frame, const Binary& node,
                                                           const ExactInteger& left,
                                                           const ExactInteger& right);

    // Puts the children before the node, the first on top.
    void await(std::span<const ExprId> children);
    // Takes the node off, with the values of its children, and leaves its value.
    void finish(const Frame& frame, ValueId value, std::size_t children = 0);
    void finish(const Frame& frame, Value value, std::size_t children = 0);
    [[nodiscard]] ValueId add(Value value);

    [[nodiscard]] const Value& get(ValueId value) const noexcept { return values_[value.index]; }

    // Ends the evaluation: with no diagnostic, or with NX0701, NX0702 or NX0406.
    void fail() noexcept { failed_ = true; }

    void not_constant();
    void overflow(const Frame& frame, std::string message);
    void report(names::ModuleId module, DiagnosticCode code, Span at, std::string message);

    [[nodiscard]] const SyntaxTree& syntax(names::ModuleId module) const noexcept;
    [[nodiscard]] Span span_of(names::ModuleId module, ExprId expr) const noexcept;
    [[nodiscard]] TypeKind kind_of(TypeRef type) const noexcept;
    // The error type where none is recorded.
    [[nodiscard]] TypeRef type_of(const Frame& frame) const;
    [[nodiscard]] std::optional<Target> target_of(const Frame& frame) const noexcept;

    std::reference_wrapper<Context> context_;
    std::deque<Value> values_;
    std::vector<Slot> slots_;             // by SymbolId: of constants and of fields with defaults
    std::map<std::uint32_t, bool> wide_;  // by ValueId, of is_wide
    using FitKey = std::tuple<std::uint32_t, TypeRef, bool>;  // ValueId, type and spliced
    std::map<FitKey, bool> fits_;
    // Whether the value of the key fits as far as it alone says; adds to parts what it holds.
    [[nodiscard]] bool fits_itself(const FitKey& key, std::vector<FitKey>& parts) const;
    std::vector<Frame> frames_;     // of the evaluation under way, the next one last
    std::vector<ValueId> results_;  // of the frames that are done, not yet taken
    Frame root_{};
    bool failed_{};
    bool left_open_{};  // of the evaluation that last failed
};

}  // namespace nex::analysis::detail
