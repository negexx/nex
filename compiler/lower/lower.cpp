#include "lower/lower.hpp"

#include "analysis/analysis.hpp"
#include "analysis/components.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "frontend/diagnostic_list.hpp"
#include "frontend/syntax.hpp"
#include "frontend/syntax_codes.hpp"
#include "ir/ir.hpp"
#include "lower/codes.hpp"
#include "lower/lowerer.hpp"
#include "names/package.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::lower {
namespace detail {
namespace {

[[nodiscard]] constexpr AccessMode mode_of(Receiver receiver) noexcept {
    switch (receiver) {
        case Receiver::none:
        case Receiver::static_fn:  // it has no receiver, and so no mode to ask for
            return AccessMode::implicit_read;
        case Receiver::read:
            return AccessMode::read;
        case Receiver::edit:
            return AccessMode::edit;
        case Receiver::take:
            return AccessMode::take;
    }
    std::unreachable();
}

[[nodiscard]] constexpr ir::BlockId to_ir(flow::BlockId block) noexcept {
    return {.index = block.index};
}

// The first fault of a module, for the message of a compiler fault.
[[nodiscard]] std::optional<std::string> problem_of(const ir::Module& module) {
    const std::vector<ir::Problem> problems = ir::verify(module);
    if (problems.empty()) {
        return std::nullopt;
    }
    const ir::Problem& first = problems.front();
    std::string where = "the module";
    if (first.function) {
        where = module.functions[first.function->index].name;
    }
    if (first.block) {
        where += std::format(", block {}", first.block->index);
    }
    return std::format("the IR of {} does not verify: {}", where, first.message);
}

// The type of the value that the instruction cleans up, or may clean up.
[[nodiscard]] std::optional<ir::TypeId> cleaned_by(const ir::Module& module,
                                                   const ir::Function& function,
                                                   const ir::InstructionData& instruction) {
    if (const auto* drop = std::get_if<ir::Drop>(&instruction)) {
        const auto type = ir::type_of(module, function, drop->place);
        return type ? std::optional{*type} : std::nullopt;
    }
    if (const auto* failed = std::get_if<ir::FailTest>(&instruction)) {
        return failed->error.transform(
            [&function](ir::SlotId error) { return function.slots[error.index].type; });
    }
    const auto* call = std::get_if<ir::CallBuiltin>(&instruction);
    if (call == nullptr ||
        (call->builtin != ir::Builtin::vec_clear && call->builtin != ir::Builtin::vec_push &&
         call->builtin != ir::Builtin::vec_insert)) {
        return std::nullopt;
    }
    const ir::TypeId lent = function.slots[call->arguments.front().index].type;
    return module.types.get(module.types.get(lent).element).element;
}

// What each function may run: a node for each function and then one for each type, which stands for
// the cleanup of a value of it.
[[nodiscard]] analysis::detail::Graph runs_of(const ir::Module& module) {
    const auto functions = static_cast<std::uint32_t>(module.functions.size());
    analysis::detail::Graph runs(functions + module.types.size());
    for (const auto& [function, run] : std::views::zip(module.functions, runs)) {
        for (const ir::Block& block : function.blocks) {
            for (const ir::Instruction& instruction : block.instructions) {
                if (const auto* call = std::get_if<ir::Call>(&instruction.data)) {
                    run.push_back(call->callee.index);
                } else if (const std::optional<ir::TypeId> cleaned =
                               cleaned_by(module, function, instruction.data)) {
                    run.push_back(functions + cleaned->index);
                }
            }
        }
    }
    for (std::uint32_t at = 0; at < module.types.size(); ++at) {
        const ir::Type& type = module.types.get({.index = at});
        std::vector<std::uint32_t>& run = runs[functions + at];
        for (const ir::TypeId part : ir::held_by(module, type)) {
            run.push_back(functions + part.index);
        }
        if (type.kind == ir::TypeKind::vec) {
            run.push_back(functions + type.element.index);
        }
        if (type.kind == ir::TypeKind::structure) {
            if (const auto block = module.structs[type.structure.index].drop) {
                run.push_back(block->index);
            }
        }
    }
    return runs;
}

// Whether each block is on the way out of more than one exit. An exit jumps into a chain of blocks
// that end the scopes it leaves, and a chain block jumps to one that was made before it.
[[nodiscard]] std::vector<bool> shared_exits(const flow::Graph& graph,
                                             const std::vector<bool>& reached) {
    std::vector<std::size_t> exits(graph.blocks.size());
    // Adds to the chain block that a block jumps to, where it jumps to one.
    const auto count = [&](std::size_t at, std::size_t of) {
        const auto* jump = std::get_if<flow::Jump>(&graph.blocks[at].terminator);
        if (reached[at] && jump != nullptr && graph.blocks[jump->target.index].chain) {
            exits[jump->target.index] += of;
        }
    };
    for (std::size_t at = 0; at < graph.blocks.size(); ++at) {
        if (!graph.blocks[at].chain) {
            count(at, 1);
        }
    }
    // Then from each chain block to the next, which was made before it.
    for (std::size_t at = graph.blocks.size(); at > 0; --at) {
        if (graph.blocks[at - 1].chain) {
            count(at - 1, exits[at - 1]);
        }
    }
    std::vector<bool> shared(graph.blocks.size());
    for (std::size_t at = 0; at < shared.size(); ++at) {
        shared[at] = graph.blocks[at].chain && exits[at] > 1;
    }
    return shared;
}

}  // namespace

Diagnostic not_lowered(const Unlowered& found) {
    return {.code = kNotLowered,
            .severity = Severity::error,
            .message = std::format("{} is not lowered yet: a limit of this compiler, not a rule "
                                   "of the language",
                                   found.what),
            .primary = found.at,
            .related = {},
            .help = std::nullopt};
}

Lowerer::Lowerer(const SourceMap& map, const names::Package& package,
                 const names::Resolution& resolution, const analysis::Analysis& analysis,
                 const Options& options)
    : map_{map}, package_{package}, resolution_{resolution}, analysis_{analysis},
      queries_{map, package, resolution}, cleanup_types_{resolution, analysis},
      for_build_{options.for_build} {
    for (std::uint32_t index = 0; index < resolution.symbols.size(); ++index) {
        const names::Symbol& symbol = resolution.symbols[index];
        if (symbol.parent && symbol.module &&
            (symbol.kind == names::SymbolKind::field ||
             symbol.kind == names::SymbolKind::enum_case)) {
            members_[*symbol.parent].push_back({.index = index});
        }
    }
}

const SyntaxTree& Lowerer::tree(names::ModuleId module) const {
    return package_.get().modules[module.index].tree;
}

std::string_view Lowerer::spelled(Span span) const {
    return map_.get()
        .text(span.file)
        .value_or(std::string_view{})
        .substr(span.begin, span.end - span.begin);
}

// ----- The function table -----

// The order is that of flow::visit_graphs.
void Lowerer::declare_functions() {
    declare_types();
    for (std::uint32_t at = 0; at < package_.get().modules.size(); ++at) {
        const names::ModuleId module{.index = at};
        for (const DeclId item : tree(module).items()) {
            const DeclId id = tree(module).declaration_of(item);
            if (for_build_ && std::holds_alternative<TestDecl>(tree(module).decl(id).data)) {
                continue;
            }
            declare_item(module, id);
        }
    }
}

void Lowerer::declare_item(names::ModuleId module, DeclId id) {
    const SyntaxTree& syntax = tree(module);
    const DeclNode& node = syntax.decl(id);
    if (const auto* fn = std::get_if<FnId>(&node.data)) {
        declare_function(module, *fn, std::nullopt, false, syntax.span(node.span));
    } else if (const auto* structure = std::get_if<StructId>(&node.data)) {
        const StructDecl& declared = syntax.struct_decl(*structure);
        declare_members(module, syntax.list(declared.members) | std::ranges::to<std::vector>(),
                        !syntax.list(declared.generics).empty());
    } else if (const auto* enumeration = std::get_if<EnumId>(&node.data)) {
        const EnumDecl& declared = syntax.enum_decl(*enumeration);
        declare_members(module, syntax.list(declared.methods) | std::ranges::to<std::vector>(),
                        !syntax.list(declared.generics).empty());
    } else if (const auto* implementation = std::get_if<ImplId>(&node.data)) {
        declare_members(module,
                        syntax.list(syntax.impl_decl(*implementation).methods) |
                            std::ranges::to<std::vector>(),
                        false);
    } else if (const auto* test = std::get_if<TestDecl>(&node.data)) {
        const Span name = syntax.span(test->name);
        const ir::TypeId nothing = module_.types.of(ir::TypeKind::void_type);
        declare(
            module, id, std::nullopt, {.name = name},
            {.name = std::string{spelled(name)}, .test = true, .parameters = {}, .result = nothing},
            syntax.span(node.span));
    }
}

void Lowerer::declare_members(names::ModuleId module, const std::vector<MemberId>& members,
                              bool generic_owner) {
    const SyntaxTree& syntax = tree(module);
    for (const MemberId id : members) {
        const MemberNode& member = syntax.member(id);
        const Span span = syntax.span(member.span);
        if (const auto* method = std::get_if<MethodDecl>(&member.data)) {
            declare_function(module, method->fn, method->receiver, generic_owner, span);
        } else if (const auto* field = std::get_if<Field>(&member.data)) {
            if (field->default_value) {
                declare_default(module, id, generic_owner, span);
            }
        } else {
            declare_drop(module, id, generic_owner, span);
        }
    }
}

void Lowerer::declare_function(names::ModuleId module, FnId fn, std::optional<Receiver> receiver,
                               bool generic_owner, Span span) {
    const SyntaxTree& syntax = tree(module);
    const FnSignature& written = syntax.fn(fn).signature;
    const std::optional<names::Signature> resolved = queries_.function(module, fn);
    if (!resolved) {
        fault(std::format("the function {} is not resolved", spelled(syntax.span(written.name))));
        return;
    }
    const auto returned = analysis_.get().returned.find(resolved->symbol);
    if (returned == analysis_.get().returned.end()) {
        fault(std::format("the function {} has no result", spelled(syntax.span(written.name))));
        return;
    }
    const Declared declared{.generic = generic_owner || !syntax.list(written.generics).empty(),
                            .name = syntax.span(written.name)};
    Signature signature{.name = qualified(module, resolved->symbol), .parameters = {}};
    if (!declared.generic) {
        if (receiver && resolved->self_value) {
            add_parameter(signature, *resolved->self_value, mode_of(*receiver));
        }
        for (const auto [symbol, parameter] :
             std::views::zip(resolved->params, syntax.list(written.params))) {
            add_parameter(signature, symbol, parameter.mode);
        }
        const auto [symbol, result] = *returned;
        signature.result = type_of(result);
    }
    declare(module, fn, resolved->symbol, declared, std::move(signature), span);
}

void Lowerer::declare_default(names::ModuleId module, MemberId member, bool generic_owner,
                              Span span) {
    const auto& field = std::get<Field>(tree(module).member(member).data);
    const Span name = tree(module).span(field.name);
    const std::optional<names::SymbolId> symbol =
        queries_.declared(module, names::SymbolKind::field, member);
    const std::optional<analysis::TypeRef> type =
        symbol ? analysis_.get().declared[symbol->index] : std::nullopt;
    if (!type) {
        fault(std::format("the field {} has no type", spelled(name)));
        return;
    }
    declare(module, member, symbol, {.generic = generic_owner, .name = name},
            {.name = qualified(module, *symbol),
             .parameters = {},
             .result = generic_owner ? std::nullopt : type_of(*type)},
            span);
}

void Lowerer::declare_drop(names::ModuleId module, MemberId block, bool generic_owner, Span span) {
    const Declared declared{.generic = generic_owner, .name = drop_word(tree(module), block)};
    if (generic_owner) {
        declare(module, block, std::nullopt, declared, {}, span);
        return;
    }
    const std::optional<names::SymbolId> self =
        queries_.declared(module, names::SymbolKind::self_value, block);
    const std::optional<names::SymbolId> owner =
        self ? names::symbol(resolution_.get(), *self).parent : std::nullopt;
    if (!self || !owner) {
        fault("a drop block has no struct");
        return;
    }
    // No source can write the name: a method or a field of the struct may be called drop.
    Signature signature{.name = std::format("{}.{{drop}}", qualified(module, *owner)),
                        .parameters = {},
                        .result = module_.types.of(ir::TypeKind::void_type)};
    add_parameter(signature, *self, AccessMode::edit);
    if (signature.lowerable && !signature.parameters.empty()) {
        const ir::Type& lent_self = module_.types.get(signature.parameters.front().type);
        module_.structs[module_.types.get(lent_self.element).structure.index].drop =
            ir::FunctionId{static_cast<std::uint32_t>(module_.functions.size())};
    }
    declare(module, block, std::nullopt, declared, std::move(signature), span);
}

void Lowerer::add_parameter(Signature& signature, names::SymbolId symbol, AccessMode mode) {
    const std::optional<analysis::TypeRef> declared = analysis_.get().declared[symbol.index];
    if (!declared) {
        fault(std::format("a parameter of {} has no type", signature.name));
        return;
    }
    if (kind_of(*declared) == analysis::TypeKind::void_type) {
        return;
    }
    const std::optional<ir::TypeId> type = type_of(*declared);
    if (!type) {
        signature.lowerable = false;
        return;
    }
    signature.parameters.push_back({.name = names::symbol(resolution_.get(), symbol).name,
                                    .type = parameter_type(*type, mode)});
}

void Lowerer::declare(names::ModuleId module, flow::GraphSite site,
                      std::optional<names::SymbolId> symbol, Declared declared, Signature signature,
                      Span span) {
    if (signature.lowerable && signature.result) {
        declared.function = ir::FunctionId{static_cast<std::uint32_t>(module_.functions.size())};
        std::vector<ir::SlotId> parameters;
        parameters.reserve(signature.parameters.size());
        for (std::uint32_t at = 0; at < signature.parameters.size(); ++at) {
            parameters.push_back({at});
        }
        module_.functions.push_back({.name = std::move(signature.name),
                                     .test = signature.test,
                                     .slots = std::move(signature.parameters),
                                     .parameters = std::move(parameters),
                                     .result_type = *signature.result,
                                     .blocks = {},
                                     .span = span});
    }
    declared_.emplace(std::pair{module, site}, declared);
    if (symbol) {
        callees_.emplace(*symbol, declared);
    }
}

std::string Lowerer::qualified(names::ModuleId module, names::SymbolId symbol) const {
    const names::Symbol& named = names::symbol(resolution_.get(), symbol);
    const std::string& path = package_.get().modules[module.index].path;
    if (!named.parent) {
        return std::format("{}.{}", path, named.name);
    }
    return std::format("{}.{}.{}", path, names::symbol(resolution_.get(), *named.parent).name,
                       named.name);
}

// ----- Reports -----

void Lowerer::report(Unlowered found) { reports_.emplace(visited_, std::move(found)); }

void Lowerer::leave_out_cycles() {
    if (omitted_calls_.empty()) {
        return;
    }
    const analysis::detail::Graph runs = runs_of(module_);
    // A default is called here, so two functions of one component are on a cycle.
    std::vector<std::size_t> component_of(runs.size());
    const analysis::detail::Components components = analysis::detail::strongly_connected(runs);
    for (std::size_t at = 0; at < components.size(); ++at) {
        for (const std::uint32_t node : components[at]) {
            component_of[node] = at;
        }
    }
    for (const OmittedCall& call : omitted_calls_) {
        if (component_of[call.caller.index] != component_of[call.callee.index]) {
            continue;
        }
        reports_.try_emplace(
            call.body,
            Unlowered{.at = call.at,
                      .what = "a constant whose omitted default uses the same constant"});
        // What is left is its declaration.
        ir::Function& caller = module_.functions[call.caller.index];
        caller.blocks.clear();
        caller.slots.resize(caller.parameters.size());
        caller.result.reset();
    }
}

void Lowerer::fault(std::string message) {
    if (!fault_) {
        fault_ = std::move(message);
    }
}

std::expected<Lowered, std::string> Lowerer::finish(std::size_t max_diagnostics) && {
    leave_out_cycles();
    if (!fault_) {
        fault_ = problem_of(module_);
    }
    if (fault_) {
        return std::unexpected{std::move(*fault_)};
    }
    std::vector<Diagnostic> found = std::move(build_reports_);
    for (const Unlowered& unlowered : reports_ | std::views::values) {
        found.push_back(not_lowered(unlowered));
    }
    if (max_diagnostics != kNoDiagnosticLimit && found.size() > max_diagnostics) {
        const std::size_t more = found.size() - max_diagnostics;
        const Location first_left_out = found[max_diagnostics].primary;
        found.erase(found.begin() + static_cast<std::ptrdiff_t>(max_diagnostics), found.end());
        found.push_back({.code = kErrorsNotReported,
                         .severity = Severity::note,
                         .message = more == 1
                                        ? std::string{"1 further error was not reported"}
                                        : std::format("{} further errors were not reported", more),
                         .primary = first_left_out,
                         .related = {},
                         .help = std::nullopt});
    }
    return Lowered{.module = std::move(module_), .diagnostics = std::move(found)};
}

// ----- The frame of a body -----

void Lowerer::lower(const flow::Graph& graph) {
    if (for_build_ && graph.kind == flow::GraphKind::test) {
        return;
    }
    ++visited_;
    const auto found = declared_.find({graph.module, graph.site});
    if (found == declared_.end()) {
        fault("a body has no declaration");
        return;
    }
    const auto& [site, declared] = *found;
    if (declared.generic) {
        std::string what = "a generic function";
        if (graph.kind == flow::GraphKind::field_default) {
            what = "the default of a field of a generic struct";
        } else if (graph.kind == flow::GraphKind::drop_block) {
            what = "the `drop` block of a generic struct";
        }
        report({.at = declared.name, .what = std::move(what)});
        return;
    }
    find_parts_read(graph);
    if (std::optional<Unlowered> outside = outside_scope(graph)) {
        report(*std::move(outside));
        return;
    }
    if (!declared.function) {
        fault(std::format("{} has no IR signature", spelled(declared.name)));
        return;
    }
    function_ = *declared.function;
    ir::Function& function = module_.functions[function_.index];
    start_body(graph, function);
    // What is on no path is accepted without a look at what it does, so it may have no IR that
    // verifies.
    const std::vector<bool> reached = flow::reachable(graph);
    // What several exits share is code of none of them, so it is at the closing brace: a debugger
    // then never shows the statement of another exit.
    const std::vector<bool> shared = shared_exits(graph, reached);
    const Span closing{.file = graph.span.file, .begin = graph.span.end - 1, .end = graph.span.end};
    for (std::uint32_t at = 0; at < graph.blocks.size(); ++at) {
        if (reached[at]) {
            lower_block(graph.blocks[at], at, shared[at] ? std::optional{closing} : std::nullopt);
        } else {
            block_ = {.index = at};
            span_ = graph.blocks[at].terminator_span;
            end_block(ir::Unreachable{});
        }
    }
    function = std::move(body_);
}

// The parameters have the slots of the declaration. After them come the other locals and then the
// temporaries, each in its order.
void Lowerer::start_body(const flow::Graph& graph, const ir::Function& declared) {
    graph_ = &graph;
    body_ = declared;
    body_.blocks.resize(graph.blocks.size());
    locals_.assign(graph.locals.size(), std::nullopt);
    temps_.clear();
    aliases_.assign(graph.temps.size(), std::nullopt);
    lengths_.assign(graph.temps.size(), std::nullopt);
    made_parts_.clear();
    returned_.reset();

    const auto slot_type = [this](analysis::TypeRef type) -> std::optional<ir::TypeId> {
        return kind_of(type) == analysis::TypeKind::void_type ? std::nullopt : type_of(type);
    };
    std::size_t next = 0;
    std::vector<bool> placed(graph.locals.size());
    for (const flow::LocalId parameter : graph.parameters) {
        placed[parameter.index] = true;
        if (slot_type(graph.locals[parameter.index].type)) {
            locals_[parameter.index] = body_.parameters[next++];
        }
    }
    for (std::size_t at = 0; at < graph.locals.size(); ++at) {
        const flow::Local& local = graph.locals[at];
        const std::optional<ir::TypeId> type = slot_type(local.type);
        if (type && !placed[at]) {
            locals_[at] = new_slot(local.kind == flow::LocalKind::lent ? lent(*type) : *type,
                                   std::string{local.name});
        }
    }
    for (const flow::Temp& temp : graph.temps) {
        const std::optional<ir::TypeId> type = slot_type(temp.type);
        temps_.push_back(
            type ? std::optional{new_slot(temp.kind == flow::TempKind::loan ? lent(*type) : *type)}
                 : std::nullopt);
    }
    if (graph.result) {
        body_.result = locals_[graph.result->index];
    }
    plan_drops(graph);
}

void Lowerer::lower_block(const flow::Block& block, std::uint32_t at, std::optional<Span> instead) {
    block_ = {.index = at};
    for (std::uint32_t next = 0; next < block.instructions.size(); ++next) {
        const flow::Instruction& instruction = block.instructions[next];
        span_ = instead.value_or(instruction.span);
        const Point point{.block = at, .at = next};
        lower(instruction.data, point);
        update_flags(point);
    }
    terminate(block.terminator, instead.value_or(block.terminator_span));
}

void Lowerer::terminate(const flow::Terminator& terminator, Span span) {
    span_ = span;
    if (const auto* jump = std::get_if<flow::Jump>(&terminator)) {
        end_block(ir::Jump{.target = to_ir(jump->target)});
    } else if (const auto* branch = std::get_if<flow::Branch>(&terminator)) {
        end_block(ir::Branch{.condition = operand(branch->condition),
                             .on_true = to_ir(branch->on_true),
                             .on_false = to_ir(branch->on_false)});
    } else if (const auto* test = std::get_if<flow::CaseTest>(&terminator)) {
        case_test(*test);
    } else if (std::holds_alternative<flow::ReturnTerminator>(terminator)) {
        end_block(ir::Return{});
    } else if (std::holds_alternative<flow::Unreachable>(terminator)) {
        end_block(ir::Unreachable{});
    } else {
        fault(std::format("a block of {} has no end", body_.name));
    }
}

void Lowerer::end_block(ir::Terminator end) {
    ir::Block& written = body_.blocks[block_.index];
    written.terminator = std::move(end);
    written.terminator_span = span_;
}

ir::BlockId Lowerer::new_block() {
    body_.blocks.emplace_back();
    return {.index = static_cast<std::uint32_t>(body_.blocks.size() - 1)};
}

ir::SlotId Lowerer::new_slot(ir::TypeId type, std::string name) {
    body_.slots.push_back({.name = std::move(name), .type = type});
    return {.index = static_cast<std::uint32_t>(body_.slots.size() - 1)};
}

void Lowerer::emit(ir::InstructionData data) {
    body_.blocks[block_.index].instructions.push_back({.data = std::move(data), .span = span_});
}

}  // namespace detail

std::expected<Lowered, std::string> lower(const SourceMap& map, const names::Package& package,
                                          const names::Resolution& resolution,
                                          const analysis::Analysis& analysis,
                                          const Options& options) {
    detail::Lowerer lowerer{map, package, resolution, analysis, options};
    lowerer.declare_functions();
    if (options.for_build) {
        lowerer.find_exports();
        lowerer.find_entry();
    }
    analysis::flow::visit_graphs(
        map, package, resolution, analysis,
        [&lowerer](const analysis::flow::Graph& graph) { lowerer.lower(graph); });
    return std::move(lowerer).finish(options.max_diagnostics);
}

std::expected<std::vector<Diagnostic>, std::string>
check_exports(const SourceMap& map, const names::Package& package,
              const names::Resolution& resolution, const analysis::Analysis& analysis,
              std::size_t max_diagnostics) {
    // Not for a build, so the exports give their rules alone and are not recorded.
    detail::Lowerer lowerer{map, package, resolution, analysis, Options{}};
    lowerer.find_exports();
    return std::move(lowerer).finish(max_diagnostics).transform([](Lowered&& lowered) {
        return std::move(lowered).diagnostics;
    });
}
}  // namespace nex::lower
