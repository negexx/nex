// The arcs between what has to be typed: a walk of an initializer or of a length that follows the
// declared types of what it reads, with a stack of its own.
#include "analysis/needs.hpp"

#include "analysis/context.hpp"
#include "frontend/syntax.hpp"
#include "names/package.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::ModuleId;
using names::SymbolId;
using names::SymbolKind;

}  // namespace

void Needs::index_declarations() {
    if (declarations_indexed_) {
        return;
    }
    declarations_indexed_ = true;
    const Context& context = context_;
    const auto count = static_cast<std::uint32_t>(context.package.get().modules.size());
    for (std::uint32_t index = 0; index < count; ++index) {
        const ModuleId module{.index = index};
        const SyntaxTree& syntax = tree(context, module);
        const auto function = [&](FnId fn) {
            if (const auto signature = context.queries.function(module, fn)) {
                functions_.emplace(signature->symbol, std::pair{module, fn});
            }
        };
        const auto methods = [&](const auto& members) {
            for (const MemberId member : members) {
                if (const auto* method = std::get_if<MethodDecl>(&syntax.member(member).data)) {
                    function(method->fn);
                }
            }
        };
        for (const DeclId item : syntax.items()) {
            const DeclData& data = syntax.decl(syntax.declaration_of(item)).data;
            if (const auto* fn = std::get_if<FnId>(&data)) {
                function(*fn);
            } else if (const auto* structure = std::get_if<StructId>(&data)) {
                methods(syntax.list(syntax.struct_decl(*structure).members));
            } else if (const auto* impl = std::get_if<ImplId>(&data)) {
                methods(syntax.list(syntax.impl_decl(*impl).methods));
            } else if (const auto* enumeration = std::get_if<EnumId>(&data)) {
                index_payloads(module, *enumeration);
            }
        }
    }
}

void Needs::index_payloads(ModuleId module, EnumId enumeration) {
    const Context& context = context_;
    const SyntaxTree& syntax = tree(context, module);
    std::uint32_t at = 0;
    for (const EnumCase enum_case : syntax.list(syntax.enum_decl(enumeration).cases)) {
        const auto symbol =
            context.queries.declared(module, SymbolKind::enum_case, enumeration, at++);
        if (!symbol) {
            continue;
        }
        auto& payload = payloads_[*symbol];
        payload.first = module;
        std::ranges::copy(syntax.list(enum_case.payload), std::back_inserter(payload.second));
    }
}

void Needs::index_units() {
    const Context& context = context_;
    if (units_indexed_ || context.units.empty()) {
        return;
    }
    units_indexed_ = true;
    for (std::uint32_t at = 0; at < context.units.size(); ++at) {
        if (const auto owner = context.units[at].owner) {
            units_[*owner].push_back(at);
        }
    }
}

void Needs::arcs(NeedNode node, std::vector<NeedArc>& out) {
    index_declarations();
    index_units();
    const Context& context = context_;
    switch (node.kind) {
        case NeedKind::constant: {
            const auto site = constant_site(context, SymbolId{.index = node.id});
            if (!site) {
                return;
            }
            FormId expected = 0;
            if (site->annotation) {
                type_arcs(site->module, *site->annotation, out);
                expected = written_form(site->module, *site->annotation);
            }
            expression_arcs(site->module, site->init, expected, false, out);
            return;
        }
        case NeedKind::constant_type: {
            const auto site = constant_site(context, SymbolId{.index = node.id});
            if (site && site->annotation) {
                type_arcs(site->module, *site->annotation, out);
            }
            return;
        }
        case NeedKind::field_default: {
            const SymbolId symbol{.index = node.id};
            const auto site = default_site(context, symbol);
            if (!site) {
                return;
            }
            unit_arcs(symbol, out);
            expression_arcs(site->module, site->value, written_form(site->module, site->type),
                            false, out);
            return;
        }
        case NeedKind::length_unit: {
            const LengthUnit& unit = context.units[node.id];
            type_arcs(unit.module, unit.type, out);
            return;
        }
        case NeedKind::default_range: {
            const SymbolId structure{.index = node.id};
            const Defaults& defaults = defaults_of(structure);
            for (const std::uint32_t child : {2 * node.at, (2 * node.at) + 1}) {
                std::uint32_t first = child;
                while (first < defaults.size) {
                    first *= 2;
                }
                if (first - defaults.size < defaults.fields.size()) {
                    emit_default(structure, defaults, child, out);
                }
            }
            return;
        }
    }
}

void Needs::typing(SymbolId symbol, std::vector<NeedNode>& out) {
    index_units();
    if (constant_site(context_, symbol)) {
        out.push_back(NeedNode{.kind = NeedKind::constant, .id = symbol.index});
    } else {
        std::vector<NeedArc> units;
        unit_arcs(symbol, units);
        std::ranges::transform(units, std::back_inserter(out), &NeedArc::to);
    }
}

Needs::FormId Needs::add(Form form) {
    forms_.push_back(form);
    return static_cast<FormId>(forms_.size() - 1);
}

Needs::FormId Needs::value_form(FormId id) {
    const Form found = form(id);
    if (found.kind != FormKind::constructor || !found.symbol) {
        return id;
    }
    const Context& context = context_;
    const names::Symbol& named = names::symbol(context.resolution, *found.symbol);
    return add(Form{.kind = FormKind::enumeration, .symbol = named.parent});
}

Needs::FormId Needs::element_of(FormId id) const noexcept {
    const Form& found = form(id);
    return found.kind == FormKind::sequence ? found.element : 0;
}

Needs::FormKind Needs::builtin_form(std::string_view name) noexcept {
    if (name == "Option") {
        return FormKind::option;
    }
    if (name == "Result") {
        return FormKind::result;
    }
    if (name == "View" || name == "ViewMut" || name == "Buffer") {
        return FormKind::sequence;
    }
    return FormKind::unknown;
}

std::optional<std::pair<ModuleId, TypeId>> Needs::aliased(const names::Symbol& alias) const {
    const auto* site = std::get_if<DeclId>(&alias.site);
    if (!alias.module || site == nullptr) {
        return std::nullopt;
    }
    const Context& context = context_;
    const auto* target = std::get_if<TypeAlias>(&tree(context, *alias.module).decl(*site).data);
    if (target == nullptr) {
        return std::nullopt;
    }
    return std::pair{*alias.module, target->type};
}

Needs::Written Needs::read_written(ModuleId module, TypeId type) const {
    const Context& context = context_;
    const SyntaxTree& syntax = tree(context, module);
    const auto& data = syntax.type(type).data;
    Written found;
    if (const auto* array = std::get_if<ArrayType>(&data)) {
        found.made.kind = FormKind::sequence;
        found.parts.emplace_back(module, array->element);
        return found;
    }
    const auto* path = std::get_if<NamedType>(&data);
    const std::optional<SymbolId> id =
        path != nullptr ? context.queries.written_type(module, type) : std::nullopt;
    if (!id) {
        return found;
    }
    const names::Symbol& named = names::symbol(context.resolution, *id);
    if (named.kind == SymbolKind::struct_type) {
        found.made = Form{.kind = FormKind::structure, .symbol = id};
    } else if (named.kind == SymbolKind::enum_type) {
        found.made = Form{.kind = FormKind::enumeration, .symbol = id};
    } else if (named.kind == SymbolKind::type_alias) {
        if (const auto target = aliased(named)) {
            found.alias = true;
            found.parts.push_back(*target);
        }
    } else if (named.kind == SymbolKind::builtin_type) {
        found.made.kind = builtin_form(named.name);
        if (found.made.kind != FormKind::unknown) {
            for (const TypeId argument : syntax.list(path->type_args)) {
                found.parts.emplace_back(module, argument);
            }
        }
    }
    return found;
}

// The written types that a form is made of are typed innermost first. An alias that is on the way
// to itself has no form.
Needs::FormId Needs::written_form(ModuleId module, TypeId type) {
    using Key = std::pair<std::uint32_t, std::uint32_t>;
    const Key root{module.index, type.index};
    std::vector<std::pair<ModuleId, TypeId>> stack{{module, type}};
    std::set<Key> open;
    while (!stack.empty()) {
        const auto [at_module, at] = stack.back();
        const Key key{at_module.index, at.index};
        if (written_.contains(key)) {
            stack.pop_back();
            continue;
        }
        const auto [made, alias, parts] = read_written(at_module, at);
        const bool first_look = open.insert(key).second;
        bool waits = false;
        if (first_look) {
            for (const auto& [part_module, part] : parts) {
                const Key part_key{part_module.index, part.index};
                if (!written_.contains(part_key) && !open.contains(part_key)) {
                    stack.emplace_back(part_module, part);
                    waits = true;
                }
            }
        }
        if (waits) {
            continue;
        }
        const auto part_form = [&](std::size_t index) -> FormId {
            if (index >= parts.size()) {
                return 0;
            }
            const auto found =
                written_.find(Key{parts[index].first.index, parts[index].second.index});
            return found == written_.end() ? 0 : found->second;
        };
        FormId result = 0;
        if (alias) {
            result = part_form(0);
        } else if (made.kind != FormKind::unknown) {
            Form whole = made;
            whole.element = part_form(0);
            whole.error = part_form(1);
            result = add(whole);
        }
        written_.emplace(key, result);
        stack.pop_back();
    }
    return written_.at(root);
}

std::optional<SymbolId> Needs::resolved(ModuleId module, Span name) const {
    const Context& context = context_;
    const auto use = names::use_at(context.resolution.get().modules[module.index], name.begin);
    const auto* found = use ? std::get_if<names::Resolved>(&use->outcome) : nullptr;
    return found != nullptr ? std::optional{found->symbol} : std::nullopt;
}

// A constant has the form of its annotation, else that of its initializer, whose constants are
// looked at first.
void Needs::find_forms(ModuleId module, Span range) {
    const Context& context = context_;
    const auto named_in = [&](ModuleId in, Span at, std::vector<SymbolId>& stack) {
        for (const names::NameUse& use : uses_within(context, in, at)) {
            const auto* found = std::get_if<names::Resolved>(&use.outcome);
            if (found != nullptr &&
                names::symbol(context.resolution, found->symbol).kind == SymbolKind::constant &&
                !constants_.contains(found->symbol) && !open_.contains(found->symbol)) {
                stack.push_back(found->symbol);
            }
        }
    };
    std::vector<SymbolId> stack;
    named_in(module, range, stack);
    std::vector<NeedArc> unused;
    while (!stack.empty()) {
        const SymbolId constant = stack.back();
        if (constants_.contains(constant)) {
            stack.pop_back();
            continue;
        }
        const std::optional<ConstantSite> site = constant_site(context, constant);
        if (!site || site->annotation) {
            constants_.emplace(constant,
                               site ? written_form(site->module, *site->annotation) : FormId{0});
            stack.pop_back();
            continue;
        }
        const SyntaxTree& syntax = tree(context, site->module);
        if (open_.insert(constant).second) {
            named_in(site->module, syntax.span(syntax.expr(site->init).span), stack);
            continue;
        }
        unused.clear();
        constants_.emplace(constant, value_form(walk(site->module, site->init, 0, unused)));
        stack.pop_back();
    }
}

// A constant needs every constant that its source names. Where the constant that is named has a
// type of its own, the naming one needs that type, and the value only if it reads it.
void Needs::constant_arcs(ModuleId module, Span range, bool length, std::vector<NeedArc>& out) {
    const Context& context = context_;
    for (const names::NameUse& use : uses_within(context, module, range)) {
        const auto* found = std::get_if<names::Resolved>(&use.outcome);
        if (found == nullptr ||
            names::symbol(context.resolution, found->symbol).kind != SymbolKind::constant) {
            continue;
        }
        const std::uint32_t id = found->symbol.index;
        const std::optional<ConstantSite> site =
            length ? std::nullopt : constant_site(context, found->symbol);
        const bool typed_apart = site && site->annotation &&
                                 !evaluates_length(found->symbol, site->module, *site->annotation);
        if (typed_apart) {
            out.push_back(NeedArc{.to = {.kind = NeedKind::constant_type, .id = id}});
        }
        out.push_back(NeedArc{.to = {.kind = NeedKind::constant, .id = id}, .soft = typed_apart});
    }
}

// Kept for each constant, which many may name.
bool Needs::evaluates_length(SymbolId constant, ModuleId module, TypeId type) {
    const auto [kept, added] = evaluated_annotations_.try_emplace(constant, false);
    if (!added) {
        return kept->second;
    }
    const SyntaxTree& syntax = tree(context_, module);
    std::vector<TypeId> work{type};
    while (!work.empty() && !kept->second) {
        const auto& data = syntax.type(work.back()).data;
        work.pop_back();
        if (const auto* array = std::get_if<ArrayType>(&data)) {
            kept->second = !is_literal_length(syntax, array->length);
            work.push_back(array->element);
        } else if (const auto* named = std::get_if<NamedType>(&data)) {
            std::ranges::copy(syntax.list(named->type_args), std::back_inserter(work));
        }
    }
    return kept->second;
}

void Needs::expression_arcs(ModuleId module, ExprId expr, FormId expected, bool length,
                            std::vector<NeedArc>& out) {
    const SyntaxTree& syntax = tree(context_, module);
    const Span range = syntax.span(syntax.expr(expr).span);
    constant_arcs(module, range, length, out);
    find_forms(module, range);
    static_cast<void>(walk(module, expr, expected, out));
}

void Needs::type_arcs(ModuleId module, TypeId type, std::vector<NeedArc>& out) {
    const Context& context = context_;
    const SyntaxTree& syntax = tree(context, module);
    std::vector<TypeId> work{type};
    while (!work.empty()) {
        const TypeId next = work.back();
        work.pop_back();
        const auto& data = syntax.type(next).data;
        if (const auto* array = std::get_if<ArrayType>(&data)) {
            if (!is_literal_length(syntax, array->length)) {
                expression_arcs(module, array->length, 0, true, out);
            }
            work.push_back(array->element);
        } else if (const auto* named = std::get_if<NamedType>(&data)) {
            const std::optional<SymbolId> id = context.queries.written_type(module, next);
            if (id && names::symbol(context.resolution, *id).kind == SymbolKind::type_alias) {
                unit_arcs(*id, out);
            }
            std::ranges::copy(syntax.list(named->type_args), std::back_inserter(work));
        }
    }
}

void Needs::unit_arcs(SymbolId owner, std::vector<NeedArc>& out) const {
    if (const auto found = units_.find(owner); found != units_.end()) {
        for (const std::uint32_t unit : found->second) {
            out.push_back(NeedArc{.to = {.kind = NeedKind::length_unit, .id = unit}});
        }
    }
}

Needs::FormId Needs::walk(ModuleId module, ExprId root, FormId expected,
                          std::vector<NeedArc>& out) {
    Walk walk{.module = module, .frames = {}, .forms = {}, .out = out};
    push(walk, root, expected);
    while (!walk.frames.empty()) {
        step(walk);
    }
    return walk.forms.back();
}

void Needs::push(Walk& walk, ExprId expr, FormId expected) {
    walk.frames.push_back(Frame{.expr = expr, .expected = expected});
}

void Needs::done(Walk& walk, FormId result, std::size_t children) {
    walk.forms.resize(walk.forms.size() - children);
    walk.forms.push_back(result);
    walk.frames.pop_back();
}

// The forms that are not constant are left alone: they are reported whatever they need. What is
// pushed last runs first, so children are pushed from the last.
void Needs::step(Walk& walk) {
    const Context& context = context_;
    const SyntaxTree& syntax = tree(context, walk.module);
    const Frame frame = walk.frames.back();
    const ExprData& data = syntax.expr(frame.expr).data;
    const auto next_step = [&walk] { ++walk.frames.back().step; };
    if (const auto* paren = std::get_if<Paren>(&data)) {
        if (frame.step == 0) {
            next_step();
            push(walk, paren->inner, frame.expected);
        } else {
            done(walk, walk.forms.back(), 1);
        }
    } else if (const auto* unary = std::get_if<Unary>(&data)) {
        if (frame.step == 0) {
            next_step();
            push(walk, unary->operand);
        } else {
            done(walk, 0, 1);
        }
    } else if (const auto* binary = std::get_if<Binary>(&data)) {
        if (frame.step == 0) {
            next_step();
            push(walk, binary->rhs);
            push(walk, binary->lhs);
        } else {
            done(walk, 0, 2);
        }
    } else if (const auto* path = std::get_if<PathExpr>(&data)) {
        done(walk, path_form(walk.module, path->path, walk.out));
    } else if (const auto* access = std::get_if<Member>(&data)) {
        if (frame.step == 0) {
            next_step();
            push(walk, access->base);
        } else {
            const FormId found = member_form(
                walk.forms.back(), spelling(context, syntax.span(access->name)), walk.out);
            done(walk, found, 1);
        }
    } else if (std::holds_alternative<ContextCase>(data)) {
        done(walk, frame.expected);
    } else if (const auto* literal = std::get_if<StructLiteral>(&data)) {
        step_literal(walk, *literal);
    } else if (const auto* array = std::get_if<ArrayLiteral>(&data)) {
        step_array(walk, *array);
    } else if (const auto* call = std::get_if<Call>(&data)) {
        step_call(walk, *call);
    } else if (const auto* index = std::get_if<Index>(&data)) {
        step_index(walk, *index);
    } else {
        done(walk, 0);
    }
}

void Needs::step_literal(Walk& walk, const StructLiteral& literal) {
    const Context& context = context_;
    const SyntaxTree& syntax = tree(context, walk.module);
    const Frame frame = walk.frames.back();
    const auto fields = syntax.list(literal.fields);
    const SegmentList segments = syntax.list(literal.path.segments);
    const std::optional<SymbolId> named = resolved(walk.module, segments.back());
    std::optional<SymbolId> structure = named ? context.queries.unaliased(*named) : std::nullopt;
    if (structure &&
        names::symbol(context.resolution, *structure).kind != SymbolKind::struct_type) {
        structure.reset();
    }
    if (frame.step != 0) {
        const FormId result =
            structure ? add(Form{.kind = FormKind::structure, .symbol = structure}) : 0;
        done(walk, result, fields.size());
        return;
    }
    ++walk.frames.back().step;
    std::vector<SymbolId> given;
    std::vector<std::pair<ExprId, FormId>> values;
    for (const FieldInit field : fields) {
        FormId expected = 0;
        const std::optional<SymbolId> member =
            structure ? context.queries.member_of(*structure, spelling(context, field.name))
                      : std::nullopt;
        if (member) {
            expected = member_form(add(Form{.kind = FormKind::structure, .symbol = structure}),
                                   spelling(context, field.name), walk.out);
            given.push_back(*member);
        }
        values.emplace_back(field.value, expected);
    }
    if (structure) {
        left_defaults(*structure, given, walk.out);
    }
    for (const auto& [value, expected] : values | std::views::reverse) {
        push(walk, value, expected);
    }
}

void Needs::step_array(Walk& walk, const ArrayLiteral& array) {
    const SyntaxTree& syntax = tree(context_, walk.module);
    const Frame frame = walk.frames.back();
    const auto elements = syntax.list(array.elements);
    const FormId element = element_of(frame.expected);
    if (frame.step == 0) {
        ++walk.frames.back().step;
        for (std::size_t at = elements.size(); at > 0; --at) {
            const ArrayElement each = elements[at - 1];
            push(walk, each.value, each.spread ? frame.expected : element);
        }
        return;
    }
    if (element != 0) {
        done(walk, frame.expected, elements.size());
        return;
    }
    FormId inferred = 0;
    if (!elements.empty()) {
        const FormId first = walk.forms[walk.forms.size() - elements.size()];
        inferred = elements[0].spread ? element_of(first) : value_form(first);
    }
    done(walk, add(Form{.kind = FormKind::sequence, .element = inferred}), elements.size());
}

void Needs::step_callee(Walk& walk, const Call& call, FormId asked) {
    const Context& context = context_;
    const SyntaxTree& syntax = tree(context, walk.module);
    if (const auto* leading = std::get_if<ContextCase>(&syntax.expr(call.callee).data)) {
        const std::string_view name = spelling(context, syntax.span(leading->name));
        const Form expected = form(asked);
        FormId callee = 0;
        if (expected.kind == FormKind::enumeration && expected.symbol) {
            if (const auto member = context.queries.member_of(*expected.symbol, name)) {
                callee = named_member(*member, walk.out);
            }
        } else if (expected.kind == FormKind::option && name == "some") {
            callee = add(Form{.kind = FormKind::some, .element = expected.element});
        } else if (expected.kind == FormKind::result) {
            callee = add(Form{.kind = FormKind::some,
                              .element = name == "err" ? expected.error : expected.element});
        }
        walk.forms.push_back(callee);
        return;
    }
    const auto* path = std::get_if<PathExpr>(&syntax.expr(call.callee).data);
    // Option.some takes what the Option that is asked for holds.
    if (path != nullptr && form(asked).kind == FormKind::option) {
        const FormId callee = path_form(walk.module, path->path, walk.out);
        walk.forms.push_back(form(callee).kind == FormKind::some
                                 ? add(Form{.kind = FormKind::some, .element = form(asked).element})
                                 : callee);
    } else {
        push(walk, call.callee);
    }
}

// The callee first, which says what the arguments are asked to be.
void Needs::step_call(Walk& walk, const Call& call) {
    const Context& context = context_;
    const SyntaxTree& syntax = tree(context, walk.module);
    const Frame frame = walk.frames.back();
    const auto arguments = syntax.list(call.args);
    const auto* leading = std::get_if<ContextCase>(&syntax.expr(call.callee).data);
    if (frame.step == 0) {
        ++walk.frames.back().step;
        step_callee(walk, call, frame.expected);
        return;
    }
    if (frame.step == 1) {
        ++walk.frames.back().step;
        const std::vector<FormId> wanted = parameters(walk.forms.back());
        for (std::size_t at = arguments.size(); at > 0; --at) {
            push(walk, arguments[at - 1], at <= wanted.size() ? wanted[at - 1] : 0);
        }
        return;
    }
    const auto given = std::span<const FormId>{walk.forms}.last(arguments.size());
    const FormId callee = walk.forms[walk.forms.size() - arguments.size() - 1];
    const FormId result = leading != nullptr && form(callee).kind != FormKind::function
                              ? frame.expected
                              : result_of(callee, given);
    done(walk, result, arguments.size() + 1);
}

void Needs::step_index(Walk& walk, const Index& index) {
    const Frame frame = walk.frames.back();
    const Subscript& subscript = index.subscript;
    const std::size_t bounds =
        (subscript.lower ? 1U : 0U) + (subscript.upper ? std::size_t{1} : std::size_t{0});
    if (frame.step == 0) {
        ++walk.frames.back().step;
        if (subscript.upper) {
            push(walk, *subscript.upper);
        }
        if (subscript.lower) {
            push(walk, *subscript.lower);
        }
        push(walk, index.base);
        return;
    }
    const FormId base = walk.forms[walk.forms.size() - bounds - 1];
    done(walk, subscript.is_range ? base : element_of(base), bounds + 1);
}

// The segment that names a value, then a member of it for each segment. Before it are modules and
// types.
Needs::FormId Needs::path_form(ModuleId module, const Path& path, std::vector<NeedArc>& out) {
    const Context& context = context_;
    const SyntaxTree& syntax = tree(context, module);
    std::optional<SymbolId> type_head;
    bool option = false;
    bool found = false;
    FormId result = 0;
    for (const Span segment : syntax.list(path.segments)) {
        const std::string_view name = spelling(context, segment);
        if (found) {
            result = member_form(result, name, out);
            continue;
        }
        found = true;
        const std::optional<SymbolId> symbol = resolved(module, segment);
        if (!symbol) {
            if (type_head) {
                if (const auto member = context.queries.member_of(*type_head, name)) {
                    result = named_member(*member, out);
                }
            } else if (option && name == "some") {
                result = add(Form{.kind = FormKind::some});
            }
            continue;
        }
        const names::Symbol& named = names::symbol(context.resolution, *symbol);
        switch (named.kind) {
            case SymbolKind::module:
                found = false;
                break;
            case SymbolKind::struct_type:
            case SymbolKind::enum_type:
            case SymbolKind::type_alias:
                found = false;
                type_head = context.queries.unaliased(*symbol);
                break;
            case SymbolKind::builtin_type:
                found = false;
                option = named.name == "Option";
                break;
            case SymbolKind::constant: {
                const auto known = constants_.find(*symbol);
                result = known == constants_.end() ? 0 : known->second;
                break;
            }
            case SymbolKind::enum_case:
                result = option && named.name == "some" ? add(Form{.kind = FormKind::some})
                                                        : named_member(*symbol, out);
                break;
            case SymbolKind::function:
            case SymbolKind::method:
                result = named_member(*symbol, out);
                break;
            default:
                break;
        }
    }
    return result;
}

Needs::FormId Needs::named_member(SymbolId symbol, std::vector<NeedArc>& out) {
    const Context& context = context_;
    const SymbolKind kind = names::symbol(context.resolution, symbol).kind;
    if (kind == SymbolKind::enum_case) {
        unit_arcs(symbol, out);
        return add(Form{.kind = FormKind::constructor, .symbol = symbol});
    }
    if (kind == SymbolKind::function || kind == SymbolKind::method) {
        unit_arcs(symbol, out);
        return add(Form{.kind = FormKind::function, .symbol = symbol});
    }
    return 0;
}

Needs::FormId Needs::member_form(FormId base, std::string_view name, std::vector<NeedArc>& out) {
    const Context& context = context_;
    const Form owner = form(base);
    if ((owner.kind != FormKind::structure && owner.kind != FormKind::enumeration) ||
        !owner.symbol) {
        return 0;
    }
    const std::optional<SymbolId> member = context.queries.member_of(*owner.symbol, name);
    if (!member) {
        return 0;
    }
    const names::Symbol& named = names::symbol(context.resolution, *member);
    if (named.kind != SymbolKind::field) {
        return named_member(*member, out);
    }
    unit_arcs(*member, out);
    const auto* site = std::get_if<MemberId>(&named.site);
    if (!named.module || site == nullptr) {
        return 0;
    }
    const auto* field = std::get_if<Field>(&tree(context, *named.module).member(*site).data);
    return field != nullptr ? written_form(*named.module, field->type) : 0;
}

std::vector<Needs::FormId> Needs::parameters(FormId callee) {
    const Context& context = context_;
    const Form found = form(callee);
    std::vector<FormId> wanted;
    if (found.kind == FormKind::some) {
        wanted.push_back(found.element);
    } else if (found.kind == FormKind::constructor && found.symbol) {
        if (const auto payload = payloads_.find(*found.symbol); payload != payloads_.end()) {
            for (const TypeId type : payload->second.second) {
                wanted.push_back(written_form(payload->second.first, type));
            }
        }
    } else if (found.kind == FormKind::function && found.symbol) {
        if (const auto function = functions_.find(*found.symbol); function != functions_.end()) {
            const auto [module, fn] = function->second;
            const SyntaxTree& syntax = tree(context, module);
            for (const Param param : syntax.list(syntax.fn(fn).signature.params)) {
                wanted.push_back(written_form(module, param.type));
            }
        }
    }
    return wanted;
}

Needs::FormId Needs::result_of(FormId callee, std::span<const FormId> arguments) {
    const Context& context = context_;
    const Form found = form(callee);
    if (found.kind == FormKind::constructor) {
        return value_form(callee);
    }
    if (found.kind == FormKind::some) {
        const FormId element =
            found.element != 0 || arguments.empty() ? found.element : arguments.front();
        return add(Form{.kind = FormKind::option, .element = element});
    }
    if (found.kind == FormKind::function && found.symbol) {
        if (const auto function = functions_.find(*found.symbol); function != functions_.end()) {
            const auto [module, fn] = function->second;
            const auto& result = tree(context, module).fn(fn).signature.result;
            return result ? written_form(module, *result) : 0;
        }
    }
    return 0;
}

const Needs::Defaults& Needs::defaults_of(SymbolId structure) {
    const auto [at, added] = defaults_.try_emplace(structure);
    if (!added) {
        return at->second;
    }
    const Context& context = context_;
    Defaults& defaults = at->second;
    const names::Symbol& named = names::symbol(context.resolution, structure);
    const auto* id = std::get_if<StructId>(&named.site);
    if (named.module && id != nullptr) {
        const SyntaxTree& syntax = tree(context, *named.module);
        for (const MemberId member : syntax.list(syntax.struct_decl(*id).members)) {
            const auto* field = std::get_if<Field>(&syntax.member(member).data);
            if (field == nullptr || !field->default_value) {
                continue;
            }
            const auto symbol = context.queries.declared(*named.module, SymbolKind::field, member);
            if (symbol) {
                defaults.places.emplace(*symbol,
                                        static_cast<std::uint32_t>(defaults.fields.size()));
                defaults.fields.push_back(*symbol);
            }
        }
    }
    defaults.size =
        std::bit_ceil(static_cast<std::uint32_t>(std::max<std::size_t>(defaults.fields.size(), 1)));
    return defaults;
}

void Needs::emit_default(SymbolId structure, const Defaults& defaults, std::uint32_t place,
                         std::vector<NeedArc>& out) {
    const NeedNode node =
        place >= defaults.size
            ? NeedNode{.kind = NeedKind::field_default,
                       .id = defaults.fields[place - defaults.size].index}
            : NeedNode{.kind = NeedKind::default_range, .id = structure.index, .at = place};
    out.push_back(NeedArc{.to = node, .soft = true});
}

// The runs of the defaulted fields between those that are given, each covered by nodes of the tree.
void Needs::left_defaults(SymbolId structure, std::span<const SymbolId> given,
                          std::vector<NeedArc>& out) {
    const Defaults& defaults = defaults_of(structure);
    std::vector<std::uint32_t> places;
    for (const SymbolId field : given) {
        if (const auto found = defaults.places.find(field); found != defaults.places.end()) {
            places.push_back(found->second);
        }
    }
    std::ranges::sort(places);
    places.push_back(static_cast<std::uint32_t>(defaults.fields.size()));
    std::uint32_t first = 0;
    for (const std::uint32_t end : places) {
        for (std::uint32_t low = first + defaults.size, high = end + defaults.size; low < high;
             low /= 2, high /= 2) {
            if (low % 2 == 1) {
                emit_default(structure, defaults, low++, out);
            }
            if (high % 2 == 1) {
                emit_default(structure, defaults, --high, out);
            }
        }
        first = end + 1;
    }
}

}  // namespace nex::analysis::detail
