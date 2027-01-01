// The state of one lowering, internal to nex_lower. lower.cpp has the function table and the frame
// of a body, entry.cpp finds the entry of a program, exports.cpp what C may call, scope.cpp says
// what has no IR yet, types.cpp gives the types, values.cpp lowers the instructions, aggregates.cpp
// those that make or test a value of parts, builtins.cpp the calls of built-ins, and cleanup.cpp
// the drops and stores. A body is lowered only when scope.cpp finds nothing in it, so what the
// others do not know is a fault of the compiler.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/constant_table.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/ownership/cleanup.hpp"
#include "frontend/syntax.hpp"
#include "ir/ir.hpp"
#include "lower/lower.hpp"
#include "names/package.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::lower::detail {

namespace flow = analysis::flow;
using analysis::ownership::Point;

// A construct that has no IR yet.
struct Unlowered {
    Span at{};
    std::string what;  // as a message begins, such as "a match"
};

// The kNotLowered of it.
[[nodiscard]] Diagnostic not_lowered(const Unlowered& found);

// One function, method, test block, field default or drop block of the package.
struct Declared {
    bool generic{};  // it, or the struct that it is in, has type parameters
    Span name{};
    // None where the signature has a type with no IR, as that of a generic one may.
    std::optional<ir::FunctionId> function = std::nullopt;
};

// The value of a constant that has no parts.
using Scalar = std::variant<ir::Integer, bool, std::string>;

[[nodiscard]] std::optional<Scalar> scalar_of(const analysis::ConstantValue& value);
// The same, where the value is no larger than a reference to it: none for a text, which is stored
// once.
[[nodiscard]] std::optional<Scalar> small_scalar_of(const analysis::ConstantValue& value);

// Whether the callee is the built-in assert, which is a check in the IR and not a call.
[[nodiscard]] bool is_assert(const flow::Callee& callee) noexcept;
// Whether the callee is the replace of the prelude, which is two moves in the IR.
[[nodiscard]] bool is_replace(const flow::Callee& callee) noexcept;
// The built-in of the IR that the callee is; none for a function of the package and for a built-in
// that has no IR yet.
[[nodiscard]] std::optional<ir::Builtin> builtin_of(const flow::Callee& callee) noexcept;

// NOLINTNEXTLINE(bugprone-exception-escape): an ir::Module holds a std::map
class Lowerer {
public:
    Lowerer(const SourceMap& map, const names::Package& package,
            const names::Resolution& resolution, const analysis::Analysis& analysis,
            const Options& options);

    // Every function in module and then source order, before any body, so that a call finds its
    // callee.
    void declare_functions();
    // Records each @export, or reports what is wrong with it or not built yet. After
    // declare_functions.
    void find_exports();
    // Makes the main of the package the entry, or reports what is wrong with it. After
    // declare_functions.
    void find_entry();
    void lower(const flow::Graph& graph);
    [[nodiscard]] std::expected<Lowered, std::string> finish(std::size_t max_diagnostics) &&;

private:
    // ----- The function table (lower.cpp) -----

    // The parts of a signature. A parameter of void has no slot, and a call gives it no argument.
    struct Signature {
        std::string name;
        bool test{};
        std::vector<ir::Slot> parameters;
        std::optional<ir::TypeId> result = std::nullopt;  // none: a type with no IR
        bool lowerable{true};  // whether each parameter has a type of the IR
    };

    void declare_item(names::ModuleId module, DeclId id);
    void declare_members(names::ModuleId module, const std::vector<MemberId>& members,
                         bool generic_owner);
    void declare_function(names::ModuleId module, FnId fn, std::optional<Receiver> receiver,
                          bool generic_owner, Span span);
    void declare_default(names::ModuleId module, MemberId member, bool generic_owner, Span span);
    // The struct then names the function of the block, where it has IR.
    void declare_drop(names::ModuleId module, MemberId block, bool generic_owner, Span span);
    void declare(names::ModuleId module, flow::GraphSite site,
                 std::optional<names::SymbolId> symbol, Declared declared, Signature signature,
                 Span span);
    void add_parameter(Signature& signature, names::SymbolId symbol, AccessMode mode);
    // Such as "main.Point.sum".
    [[nodiscard]] std::string qualified(names::ModuleId module, names::SymbolId symbol) const;

    // ----- The entry (entry.cpp) -----

    // A top-level function named main.
    struct MainFunction {
        names::ModuleId module;
        FnId fn;
        Span name{};
    };

    // Those of every module, in module and then source order.
    [[nodiscard]] std::vector<MainFunction> mains() const;
    // Whether its signature is one that a program starts with.
    [[nodiscard]] bool starts_program(const MainFunction& main) const;

    // ----- The exports (exports.cpp) -----

    // The @export attributes of a list.
    [[nodiscard]] std::vector<Attribute> export_marks(AttributeList attributes) const;
    // Checks a function with these, one at least. program: the package has a main. names: where
    // each C name was first exported.
    void export_function(names::ModuleId module, FnId fn, const std::vector<Attribute>& marks,
                         bool program, std::map<std::string, Span>& names);
    // Whether its one argument is C.
    [[nodiscard]] bool takes_c(names::ModuleId module, const Attribute& attribute) const;
    void check_marks(names::ModuleId module, const std::vector<Attribute>& marks);
    void check_export_types(names::ModuleId module, FnId fn);
    // An enum of the package that has no parameters and whose cases have no payload.
    [[nodiscard]] bool is_plain_enum(analysis::TypeRef type) const;
    // Whether it is a struct or an enum with @repr(C).
    [[nodiscard]] bool has_c_layout(analysis::TypeRef type) const;
    // Reports the type of a parameter or the result. later: C has a form for it.
    void unfit_export(Span at, std::string_view role, analysis::TypeRef type, bool later);
    // A kNotLowered of what is legal.
    void limit_export(Span at, std::string what);
    void invalid_export(Span at, std::string message, std::vector<RelatedLocation> related = {});

    // ----- Reports (lower.cpp) -----

    // Of the body that is visited, which has one report at most.
    void report(Unlowered found);
    // Takes the IR from each body that makes a constant with a default that leads back to the body,
    // which would never end, and reports it.
    void leave_out_cycles();
    // Something that the stages before do not let happen. The first one is kept.
    void fault(std::string message);

    // ----- What is lowered (scope.cpp) -----

    // The first construct of the body, by its place in the source, that has no IR yet.
    [[nodiscard]] std::optional<Unlowered> outside_scope(const flow::Graph& graph);
    // What a value of the type is called, where it has no IR yet.
    [[nodiscard]] std::optional<std::string> outside_scope(analysis::TypeRef type);
    [[nodiscard]] std::optional<std::string>
    outside_scope(const flow::Graph& graph, const flow::InstructionData& instruction);
    [[nodiscard]] std::optional<std::string> outside_scope(const flow::Graph& graph,
                                                           const flow::CallInstr& call);

    // Whether what a temporary is read for is a constant that is made where it is used, or it is a
    // loan of one, by TempId; and whether a binding is lent a payload of one, by LocalId.
    struct MadeConstants {
        std::vector<bool> temps;
        std::vector<bool> lent;
    };

    // A view of such a constant, which is not static data.
    [[nodiscard]] std::optional<std::string> view_of_made(const flow::Graph& graph,
                                                          const flow::InstructionData& instruction,
                                                          MadeConstants& made);
    // Whether the callee may store a view of such a constant: another argument is an `edit` ViewMut
    // of views (reference, Calls that can store a view). No other parameter can be stored in, as
    // NX0208 refuses it. An argument that can lend no view counts too.
    [[nodiscard]] bool may_store_made(const flow::Graph& graph, const flow::CallInstr& call,
                                      const MadeConstants& made) const;

    // ----- Types (types.cpp) -----

    // The structs and enums of the package that have IR, in module and then source order.
    void declare_types();
    // None for a type that has no IR yet, and for one that holds such a type.
    [[nodiscard]] std::optional<ir::TypeId> type_of(analysis::TypeRef type);
    // Finds these types and all that they lead to. A type may lead to itself, through a Vec.
    void find_types(const std::vector<analysis::TypeRef>& roots);
    // Whether the type has IR where all of its parts have.
    [[nodiscard]] bool may_have_ir(analysis::TypeRef type) const;
    // The types that the type is made of.
    [[nodiscard]] std::vector<analysis::TypeRef> parts_of(analysis::TypeRef type) const;
    // The type of a struct or an enum, with nothing in it yet.
    void name_type(analysis::TypeRef type);
    // Its fields or cases, once the types of them all are found.
    void fill_type(analysis::TypeRef type);
    void fill_struct(analysis::TypeRef type, ir::StructId id);
    [[nodiscard]] std::vector<ir::Case> cases_of(analysis::TypeRef type);
    // The types that have a value: those of void are left out.
    [[nodiscard]] std::vector<ir::TypeId> valued(const std::vector<analysis::TypeRef>& types) const;
    // Makes a type that is no struct or enum, and those that it is made of.
    void make_type(analysis::TypeRef type);
    // What a value of the type is lent as: a view as itself, and any other by a reference.
    [[nodiscard]] ir::TypeId lent(ir::TypeId type);
    // What a parameter holds. A read parameter of a scalar is the value.
    [[nodiscard]] ir::TypeId parameter_type(ir::TypeId type, AccessMode mode);
    [[nodiscard]] analysis::TypeKind kind_of(analysis::TypeRef type) const;

    // ----- The frame of a body (lower.cpp) -----

    void start_body(const flow::Graph& graph, const ir::Function& declared);
    // Its code has the span given instead of its own, where one is.
    void lower_block(const flow::Block& block, std::uint32_t at, std::optional<Span> instead);
    void terminate(const flow::Terminator& terminator, Span span);
    // A slot that no local or temporary of the graph has.
    [[nodiscard]] ir::SlotId new_slot(ir::TypeId type, std::string name = {});
    // A block that no block of the graph has.
    [[nodiscard]] ir::BlockId new_block();
    // Adds to the block that is being written.
    void emit(ir::InstructionData data);
    void end_block(ir::Terminator end);

    // ----- Values (values.cpp) -----

    void lower(const flow::InstructionData& instruction, Point point);
    void read(const flow::Read& read);
    void constant(const flow::Const& made);
    void literal(const flow::Const& made, Span span);
    void named_constant(flow::TempId result, names::SymbolId symbol);
    void static_view(const flow::Static& made);
    void unary(const flow::UnaryInstr& unary);
    void binary(const flow::BinaryInstr& binary, Point point);
    void convert(const flow::Convert& convert);
    void length(const flow::Len& len);
    void subview(const flow::Subview& cut);
    void unpack(const flow::Unpack& unpack);
    void call(const flow::CallInstr& call, Point point);

    // Whether the temporary is of void, which has no slot and is never read or written.
    [[nodiscard]] bool is_void(flow::TempId temp) const { return !temps_[temp.index]; }

    // The slot that the temporary is made in.
    [[nodiscard]] ir::SlotId slot_of(flow::TempId temp);
    // The slot of the temporary, to be read as an operand. A constant is copied into it first.
    [[nodiscard]] ir::SlotId operand(flow::TempId temp);
    // Where the value of the temporary is: in its slot, behind the reference in it, or in a global.
    [[nodiscard]] ir::Place whole(flow::TempId temp);
    [[nodiscard]] ir::Place place(const flow::Place& place);
    // The value in the slot, or the one that the reference in it leads to.
    [[nodiscard]] ir::Place behind(ir::SlotId slot) const;
    [[nodiscard]] const ir::Type& type_in(ir::SlotId slot) const;
    // The slot that a parameter of the type takes the temporary from.
    [[nodiscard]] ir::SlotId argument_for(ir::TypeId parameter, flow::TempId value);
    // Moves the value of an owned temporary to the place, and copies any other.
    void put(ir::Place dst, flow::TempId value);
    // The trap of a bound from the end: of the check that follows the instruction.
    [[nodiscard]] ir::TrapKind bound_trap(Point point, flow::TempId length) const;

    // ----- Built-ins (builtins.cpp) -----

    void builtin(const flow::CallInstr& call, Point point);
    void replace(const flow::CallInstr& call, Point point);
    // The slot that the built-in takes the argument at this place from, the receiver being the
    // first: the value, a reference to it or a view of it.
    [[nodiscard]] ir::SlotId builtin_argument(ir::Builtin builtin, std::size_t at,
                                              flow::TempId value);
    // A reference to the value, which the temporary may be already. A Copy value is not lent.
    [[nodiscard]] ir::SlotId referred(flow::TempId value);
    // A View of the array or Vec, or the View that the temporary is.
    [[nodiscard]] ir::SlotId viewed(flow::TempId value);

    // ----- Drops and stores (cleanup.cpp) -----

    // Finds the drops of the body and gives each value that needs one a flag, which is false where
    // the body starts.
    void plan_drops(const flow::Graph& graph);
    // The drops before the scope end at the point.
    void emit_drops(Point point);
    // Each drop of the plan, in its order.
    void drop_all(std::span<const analysis::ownership::PlannedDrop> drops);
    // The drops of one value, whose place is given: of it as one, or of its fields. It is tested
    // first by its flag where it is held on some paths only, and then each such field.
    void drop(std::span<const analysis::ownership::PlannedDrop> drops, const ir::Place& whole);
    // Where the value is held on some paths only, goes on in a block that its flag leads to. The
    // block that join() then continues in is returned.
    [[nodiscard]] std::optional<ir::BlockId> guard(analysis::ownership::Held held,
                                                   const analysis::ownership::Flagged& of);
    void join(std::optional<ir::BlockId> after);
    // Drops what the place holds and then moves the new value there.
    void store(const flow::Store& store, Point point);
    // Nothing where the value or field has no flag.
    void set_flag(const analysis::ownership::Flagged& of, bool held);
    // What the instruction at the point does to the values that have a flag, after its IR.
    void update_flags(Point point);

    // ----- Values of parts (aggregates.cpp) -----

    void aggregate(const flow::Aggregate& made, Point point);
    void default_value(const flow::DefaultValue& made);
    void init(const flow::Init& init);
    void case_test(const flow::CaseTest& test);
    // Calls the function of the default of a field.
    void call_default(names::SymbolId field, std::optional<ir::Place> dst);

    // Where a call or an aggregate builds the temporary: in the result, or in the slot of it.
    [[nodiscard]] ir::Place destination(flow::TempId made, Point point);
    // The result, or its payload, where the instruction after the point gives it the temporary.
    [[nodiscard]] std::optional<ir::Place> return_destination(flow::TempId made, Point point);
    // The slot of the temporary, or a copy of what the reference in it leads to.
    [[nodiscard]] ir::SlotId loaded(flow::TempId temp);

    // The place of a field in its struct in the IR, which has no field of void.
    [[nodiscard]] std::uint32_t field_index(names::SymbolId field);
    // The place of a case in its enum, by its symbol or, without one, by the name of a built-in.
    [[nodiscard]] std::uint32_t case_index(std::optional<names::SymbolId> symbol,
                                           std::string_view name);
    [[nodiscard]] std::optional<std::uint32_t> find_case(std::optional<names::SymbolId> symbol,
                                                         std::string_view name) const;
    [[nodiscard]] ir::Step payload_step(const flow::Projection& step);

    // A constant and the type it is used at, which of a spread is that of its elements.
    struct TypedConstant {
        analysis::ConstantId value;
        ir::TypeId type;
        bool spread{};

        friend auto operator<=>(const TypedConstant&, const TypedConstant&) = default;
    };

    // A part that the constant has, or the field that it leaves out.
    using ConstantPart = std::variant<TypedConstant, names::SymbolId>;

    struct PlacedPart {
        ConstantPart part;
        std::optional<std::size_t> place;  // in the aggregate of the IR; none for a field of void
    };

    // The part of a constant that a temporary is read for.
    struct PartRead {
        std::vector<names::SymbolId> path;  // the constant, and the fields that lead to the part
        ConstantPart part;
        ir::TypeId type;
        bool made{};  // it takes a default, so it is made where it is used
    };

    // In the order of their evaluation: the fields as written, and then the defaults as declared.
    [[nodiscard]] std::vector<PlacedPart> parts_of(TypedConstant of) const;
    // Whether the constant, or a part of it, leaves out a field, whose default only runs.
    [[nodiscard]] bool takes_default(TypedConstant constant);
    // The constant that the instruction makes, where that takes a default.
    [[nodiscard]] std::optional<TypedConstant> defaulted(const flow::Graph& graph,
                                                         const flow::Const& made);
    // Finds what the body reads of each constant that takes a default.
    void find_parts_read(const flow::Graph& graph);
    // The part that the fields lead to, or the default on the way to it.
    [[nodiscard]] PartRead part_read(names::SymbolId symbol, TypedConstant constant,
                                     const std::vector<names::SymbolId>& fields);
    // Makes the part, or finds its global.
    void make_part(flow::TempId result, const PartRead& read);
    // Calls the default of a field that a constant leaves out. One of void has no destination.
    void call_omitted(names::SymbolId field, std::optional<ir::SlotId> dst);
    // Makes the constant of the name in the slot, with calls for the defaults.
    void build_constant(ir::SlotId dst, TypedConstant constant, names::SymbolId name);
    // A slot with a part of the constant that takes no default: a copy of the global of that part,
    // or a number or bool.
    [[nodiscard]] ir::SlotId given_part(TypedConstant part, names::SymbolId name);
    [[nodiscard]] ir::SlotId build_constant(TypedConstant constant,
                                            const std::vector<PlacedPart>& parts,
                                            const std::map<TypedConstant, ir::SlotId>& made,
                                            std::optional<ir::SlotId> dst);

    // ----- Constants (values.cpp) -----

    // The constant and all that it is made of, each once for the module.
    [[nodiscard]] ir::ConstantId constant_of(analysis::ConstantId id);
    [[nodiscard]] ir::ConstantId add_constant(ir::Constant constant);
    // The value, once all that it is made of is in constants_.
    [[nodiscard]] ir::ConstantId make_constant(const analysis::ConstantValue& value);
    // An array literal of literals. Iterative.
    [[nodiscard]] ir::ConstantId literal_constant(ExprId literal);
    [[nodiscard]] std::optional<Scalar> scalar_literal(ExprId literal) const;
    [[nodiscard]] ir::ConstantId add_scalar(Scalar scalar);
    // The global of a constant, or of the part of it that the path leads to. There is one for each
    // type that it is used at.
    [[nodiscard]] ir::GlobalId global_of(const std::vector<names::SymbolId>& path,
                                         TypedConstant constant);
    // The global of a part that no path of fields leads to, such as an element.
    [[nodiscard]] ir::GlobalId global_of_part(TypedConstant part, names::SymbolId constant);
    // What the global of a constant is called, such as "main.k", and "main.f.k" for one of a block.
    [[nodiscard]] std::string constant_name(names::SymbolId constant) const;
    [[nodiscard]] ir::GlobalId add_global(std::string name, ir::TypeId type, ir::ConstantId value);

    [[nodiscard]] const SyntaxTree& tree(names::ModuleId module) const;
    [[nodiscard]] std::string_view spelled(Span span) const;

    std::reference_wrapper<const SourceMap> map_;
    std::reference_wrapper<const names::Package> package_;
    std::reference_wrapper<const names::Resolution> resolution_;
    std::reference_wrapper<const analysis::Analysis> analysis_;
    names::Queries queries_;
    analysis::ownership::CleanupTypes cleanup_types_;
    bool for_build_;
    bool drop_blocks_;  // Options::drop_blocks

    ir::Module module_;
    std::map<std::pair<names::ModuleId, flow::GraphSite>, Declared> declared_;
    std::map<names::SymbolId, Declared> callees_;  // the functions, methods and field defaults
    std::map<analysis::TypeRef, std::optional<ir::TypeId>> types_;
    std::map<analysis::ConstantId, ir::ConstantId> constants_;
    std::map<std::pair<std::vector<names::SymbolId>, ir::TypeId>, ir::GlobalId> globals_;
    std::map<TypedConstant, ir::GlobalId> part_globals_;
    std::map<std::string, std::size_t> global_names_;  // how many globals have each
    std::map<std::string, std::size_t> type_names_;    // how many built-in enums have each
    // By struct and enum: the fields or cases, as declared.
    std::map<names::SymbolId, std::vector<names::SymbolId>> members_;
    // By ir::StructId: the fields as declared, those of void too, which have no place in fields_.
    std::vector<std::vector<names::SymbolId>> struct_fields_;
    std::map<names::SymbolId, std::uint32_t> fields_;  // the place of each in its struct
    // By case, the place in the IR of each payload. One of void has that of the next.
    std::map<names::SymbolId, std::vector<std::uint32_t>> payloads_;
    std::map<TypedConstant, bool> takes_default_;

    // A call of a default that makes a constant.
    struct OmittedCall {
        std::size_t body{};  // the number of its graph
        ir::FunctionId caller{};
        ir::FunctionId callee{};
        Span at{};
    };

    std::vector<OmittedCall> omitted_calls_;
    std::size_t visited_{};                     // how many graphs
    std::map<std::size_t, Unlowered> reports_;  // by the number of the graph
    std::vector<Diagnostic> build_reports_;
    std::optional<std::string> fault_;

    // Of the body that is being lowered.
    const flow::Graph* graph_{};
    ir::FunctionId function_{};
    ir::Function body_;
    ir::BlockId block_{};                            // the block that is being written
    Span span_{};                                    // of the instruction that is being lowered
    std::vector<std::optional<ir::SlotId>> locals_;  // by LocalId; none for one of void
    std::vector<std::optional<ir::SlotId>> temps_;   // by TempId; none for one of void
    // By TempId: the global that a temporary stands for, whose slot is filled only by operand.
    std::vector<std::optional<ir::GlobalId>> aliases_;
    std::map<flow::TempId, PartRead> parts_read_;   // of the constants that take a default
    std::map<flow::TempId, ir::Place> made_parts_;  // where such a part is, unless it is the whole
    std::vector<std::optional<Span>> lengths_;      // by TempId: the span of a len
    std::optional<flow::TempId> returned_;          // the last one that was built in the result
    analysis::ownership::CleanupPlan plan_;
    std::map<analysis::ownership::Flagged, ir::SlotId> flags_;
    // By block and place in it: what is held after the instruction, or no longer.
    std::map<std::pair<std::uint32_t, std::uint32_t>,
             std::vector<std::pair<analysis::ownership::Flagged, bool>>>
        flag_changes_;
};

}  // namespace nex::lower::detail
