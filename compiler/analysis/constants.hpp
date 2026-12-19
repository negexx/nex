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

    // Evaluates and keeps the value of a module constant or of a const of a block, whose
    // initializer init is; none where it is not to be evaluated.
    void define(names::SymbolId constant, names::ModuleId module, std::optional<ExprId> init,
                TypeRef expected);
    // Drops what is known of the value of a constant or a default, to evaluate it again.
    void forget(names::SymbolId symbol) noexcept;
    [[nodiscard]] std::optional<ValueId> value_of(names::SymbolId constant) const noexcept;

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

    struct Elements {
        std::vector<Part> parts;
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

    // An expression that is being evaluated. step counts what is done of it. field is set for the
    // default of a field, whose value it defines.
    struct Frame {
        names::ModuleId module;
        ExprId expr;
        std::uint32_t step{};
        std::optional<names::SymbolId> field = std::nullopt;
    };
    enum class State : std::uint8_t { untried, evaluating, done };

    struct Slot {
        std::optional<ValueId> value;
        State state{State::untried};
        bool left_open{};  // there is no value because it reads what is handed off
    };

    void step(const Frame& frame);
    void literal(const Frame& frame, const Literal& node);
    void unary(const Frame& frame, const Unary& node);
    void binary(const Frame& frame, const Binary& node);
    void short_circuit(const Frame& frame, const Binary& node);
    void check_form(names::ModuleId module, ExprId root);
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
    // The value of the head of a path.
    [[nodiscard]] std::optional<ValueId> named_value(const Target& target);
    // The member of a value that the target names. nullopt: failed, or the default of the field is
    // being evaluated first.
    [[nodiscard]] std::optional<ValueId> member_value(ValueId base,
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
