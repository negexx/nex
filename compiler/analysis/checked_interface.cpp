// The checked interface (ADR 0041): for each module, every fact that a rule lets a caller depend
// on, as text that two checks of the same source give alike. It is separate from the printed form
// of --emit=interface, and nothing reads it yet: it is what a cache of checked modules compares.
//
// Types and constant values are written once each as numbered definitions, so that the text stays
// linear in what the module holds, and aliases are expanded, so that a change behind one shows.
#include "analysis/analysis.hpp"
#include "analysis/boundary.hpp"
#include "analysis/constant_table.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "frontend/syntax.hpp"
#include "names/package.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::ModuleId;
using names::SymbolId;
using names::SymbolKind;

[[nodiscard]] std::string_view builtin_name(TypeKind kind) noexcept {
    const auto found = std::ranges::find(kBuiltinShapes, kind, &BuiltinShape::kind);
    return found != kBuiltinShapes.end() ? found->name : std::string_view{"?"};
}

[[nodiscard]] std::string_view mode_name(AccessMode mode) noexcept {
    switch (mode) {
        using enum AccessMode;
        case implicit_read:
        case read:
            return "read";
        case edit:
            return "edit";
        case take:
            return "take";
    }
    std::unreachable();
}

class Writer {
public:
    Writer(Context& context, const ConstantTable& constants, ModuleId module)
        : context_{context}, constants_{constants}, module_{module} {}

    [[nodiscard]] std::string run() {
        const SyntaxTree& syntax = tree(context_, module_);
        out_ = std::format("module {}\n", context_.get().package.get().modules[module_.index].path);
        for (const DeclId item : syntax.items()) {
            attributes_of(syntax.attributes_of(item));
            declaration(syntax.declaration_of(item));
        }
        // A default is listed as written, and may read a constant that is not pub.
        if (has_defaults_) {
            for (const DeclId item : syntax.items()) {
                private_constant(syntax.declaration_of(item));
            }
        }
        return std::move(out_);
    }

private:
    [[nodiscard]] const names::Symbol& symbol(SymbolId id) const {
        return names::symbol(context_.get().resolution, id);
    }

    [[nodiscard]] std::string qualified(SymbolId id) const {
        const names::Symbol& named = symbol(id);
        if (!named.module) {
            return named.name;
        }
        return std::format(
            "{}.{}", context_.get().resolution.get().modules[named.module->index].path, named.name);
    }

    [[nodiscard]] std::optional<SymbolId> declared(SymbolKind kind, names::SymbolSite site,
                                                   std::uint32_t index = 0) const {
        return context_.get().queries.declared(module_, kind, site, index);
    }

    [[nodiscard]] std::string_view text_of(Span span) const {
        const std::string_view file =
            context_.get().map.get().text(span.file).value_or(std::string_view{});
        return file.substr(span.begin, span.end - span.begin);
    }

    [[nodiscard]] std::string_view text_of(LocalSpan span) const {
        return text_of(tree(context_, module_).span(span));
    }

    void attributes_of(const auto& attributes) {
        for (const auto attribute : attributes) {
            std::format_to(std::back_inserter(out_), "{}\n", text_of(attribute.span));
        }
    }

    // The number of the type, after its definition and those of its arguments are written.
    [[nodiscard]] std::size_t number(TypeRef root) {
        const TypeTable& types = context_.get().result.types;
        std::vector<TypeRef> pending{root};
        while (!pending.empty()) {
            const TypeRef next = pending.back();
            if (types_.contains(next)) {
                pending.pop_back();
                continue;
            }
            bool ready = true;
            for (std::size_t at = types.arity(next); at-- > 0;) {
                const TypeRef argument = types.argument(next, at);
                if (!types_.contains(argument)) {
                    pending.push_back(argument);
                    ready = false;
                }
            }
            if (!ready) {
                continue;
            }
            pending.pop_back();
            const std::string line = type_line(next);
            const std::size_t given = types_.size();
            types_.emplace(next, given);
            std::format_to(std::back_inserter(out_), "t{} = {}\n", given, line);
        }
        return types_.at(root);
    }

    // The definition of a type whose arguments have their numbers.
    [[nodiscard]] std::string type_line(TypeRef type) const {
        const TypeTable& types = context_.get().result.types;
        const TypeData& data = types.get(type);
        std::string line;
        if (data.kind == TypeKind::generic_param && data.symbol) {
            const names::Symbol& named = symbol(*data.symbol);
            line = named.parent
                       ? std::format("param {} of {}", named.index, qualified(*named.parent))
                       : named.name;
        } else if (data.symbol) {
            line = qualified(*data.symbol);
        } else if (data.kind == TypeKind::array) {
            line = data.length ? std::format("array {}", *data.length) : "array";
        } else {
            line = builtin_name(data.kind);
        }
        for (std::size_t at = 0; at < types.arity(type); ++at) {
            std::format_to(std::back_inserter(line), " t{}", types_.at(types.argument(type, at)));
        }
        return line;
    }

    [[nodiscard]] std::string type(std::optional<TypeRef> found) {
        return found ? std::format("t{}", number(*found)) : std::string{"?"};
    }

    // The values that a value holds come before it in the table.
    [[nodiscard]] std::size_t value(ConstantId root) {
        std::vector<ConstantId> pending{root};
        while (!pending.empty()) {
            const ConstantId next = pending.back();
            if (values_.contains(next)) {
                pending.pop_back();
                continue;
            }
            const ConstantValue& held = constants_.get().values[next.index];
            const std::vector<ConstantId> parts = parts_of(held);
            bool ready = true;
            for (const ConstantId part : parts) {
                if (!values_.contains(part)) {
                    pending.push_back(part);
                    ready = false;
                }
            }
            if (!ready) {
                continue;
            }
            pending.pop_back();
            if (std::holds_alternative<ConstantUnsupported>(held) ||
                std::ranges::any_of(parts,
                                    [this](ConstantId id) { return unsupported_.contains(id); })) {
                unsupported_.insert(next);
            }
            const std::string line = value_line(held);
            const std::size_t given = values_.size();
            values_.emplace(next, given);
            std::format_to(std::back_inserter(out_), "v{} = {}\n", given, line);
        }
        return values_.at(root);
    }

    // The definition of a value whose parts have their numbers.
    [[nodiscard]] std::string value_line(const ConstantValue& held) const {
        std::string line;
        const auto part = [&](ConstantId id) {
            std::format_to(std::back_inserter(line), " v{}", values_.at(id));
        };
        if (const auto* integer = std::get_if<ConstantInteger>(&held)) {
            line = std::format("{}{}", integer->negative ? "-" : "", integer->magnitude);
        } else if (const auto* boolean = std::get_if<bool>(&held)) {
            line = *boolean ? "true" : "false";
        } else if (const auto* text = std::get_if<std::string>(&held)) {
            line = std::format("string {} {}", text->size(), *text);
        } else if (const auto* array = std::get_if<ConstantArray>(&held)) {
            line = "array";
            for (const ConstantPart& element : array->parts) {
                line += element.spread ? " spread" : "";
                part(element.value);
            }
        } else if (const auto* structure = std::get_if<ConstantStruct>(&held)) {
            line = "struct";
            for (const ConstantField& field : structure->given) {
                std::format_to(std::back_inserter(line), " {}", symbol(field.field).name);
                part(field.value);
            }
        } else if (const auto* enum_case = std::get_if<ConstantCase>(&held)) {
            line = std::format("case {}", symbol(enum_case->symbol).name);
            std::ranges::for_each(enum_case->payload, part);
        } else {
            line = "unsupported";
        }
        return line;
    }

    [[nodiscard]] static std::vector<ConstantId> parts_of(const ConstantValue& value) {
        std::vector<ConstantId> parts;
        if (const auto* array = std::get_if<ConstantArray>(&value)) {
            for (const ConstantPart& element : array->parts) {
                parts.push_back(element.value);
            }
        } else if (const auto* structure = std::get_if<ConstantStruct>(&value)) {
            for (const ConstantField& field : structure->given) {
                parts.push_back(field.value);
            }
        } else if (const auto* enum_case = std::get_if<ConstantCase>(&value)) {
            parts = enum_case->payload;
        }
        return parts;
    }

    // "<0: A + B conditioned, 1>", which adds what a generic body requires of an argument to what
    // is written.
    [[nodiscard]] std::string generics(GenericListId list, names::SymbolSite site) {
        const SyntaxTree& syntax = tree(context_, module_);
        std::string out;
        std::uint32_t index = 0;
        for ([[maybe_unused]] const GenericParam parameter : syntax.list(list)) {
            std::format_to(std::back_inserter(out), "{}{}", index == 0 ? "<" : ", ", index);
            const auto id = declared(SymbolKind::generic_param, site, index++);
            if (!id) {
                continue;
            }
            std::string_view before{": "};
            for (const SymbolId constraint : context_.get().queries.constraints_of(*id)) {
                std::format_to(std::back_inserter(out), "{}{}", before, qualified(constraint));
                before = " + ";
            }
            if (std::ranges::contains(context_.get().conditioned, *id)) {
                out += " conditioned";
            }
        }
        if (!out.empty()) {
            out += '>';
        }
        return out;
    }

    void signature(std::string_view kind, const FnSignature& written, names::SymbolSite site,
                   std::optional<SymbolId> id, const FnTypes& typed, Receiver receiver) {
        std::string line =
            std::format("{} {}{} receiver {} (", kind, text_of(written.name),
                        generics(written.generics, site), std::to_underlying(receiver));
        std::size_t at = 0;
        std::vector<std::string_view> names;
        for (const Param parameter : tree(context_, module_).list(written.params)) {
            names.push_back(text_of(parameter.name));
            if (at < typed.params.size()) {
                std::format_to(std::back_inserter(line), "{} {}: {}, ", mode_name(typed.modes[at]),
                               names.back(), type(typed.params[at]));
            }
            ++at;
        }
        std::format_to(std::back_inserter(line), ") -> {}", type(typed.result));
        if (typed.throws) {
            std::format_to(std::back_inserter(line), " throws {}", type(typed.throws));
        }
        const auto& origins = context_.get().result.origins;
        if (const auto found = id ? origins.find(*id) : origins.end(); found != origins.end()) {
            std::format_to(std::back_inserter(line), " from {}",
                           found->second.self ? std::string_view{"self"}
                                              : names[found->second.parameter]);
        } else if (id && says_static(context_.get().result, *id)) {
            line += " from static";  // no origin, but an implementer has to say it too
        }
        out_ += line;
        out_ += '\n';
    }

    void function(FnId id) {
        const FnDecl& function = tree(context_, module_).fn(id);
        if (!function.pub) {
            return;
        }
        const auto found = context_.get().queries.function(module_, id);
        if (!found) {
            return;
        }
        if (const auto types = fn_types(context_, found->symbol)) {
            signature("fn", function.signature, id, found->symbol, types->get(),
                      types->get().receiver);
        }
    }

    void method(MemberId member) {
        const SyntaxTree& syntax = tree(context_, module_);
        const MemberNode& node = syntax.member(member);
        const auto* declaration = std::get_if<MethodDecl>(&node.data);
        if (declaration != nullptr && syntax.fn(declaration->fn).pub) {
            attributes_of(syntax.list(node.attributes));
            function(declaration->fn);
        }
    }

    void structure(StructId id, const StructDecl& declaration) {
        const auto own = declared(SymbolKind::struct_type, id);
        if (!own) {
            return;
        }
        const SyntaxTree& syntax = tree(context_, module_);
        std::format_to(std::back_inserter(out_), "{}struct {}{}{}{}\n",
                       declaration.pub ? "pub " : "", text_of(declaration.name),
                       generics(declaration.generics, id), conformances(declaration.conformances),
                       storage(*own));
        bool hidden_required = false;
        for (const MemberId member : syntax.list(declaration.members)) {
            const MemberNode& node = syntax.member(member);
            if (std::holds_alternative<DropBlock>(node.data)) {
                // What is in it is not for a caller, but that there is one decides what may move.
                out_ += "drop\n";
                continue;
            }
            const auto* field = std::get_if<Field>(&node.data);
            if (field == nullptr) {
                method(member);
                continue;
            }
            has_defaults_ = has_defaults_ || field->default_value.has_value();
            attributes_of(syntax.list(node.attributes));
            const auto found = declared(SymbolKind::field, member);
            const std::string of =
                type(found ? context_.get().declared.symbols[found->index] : std::nullopt);
            if (!field->pub) {
                // A caller cannot name it, but it is part of the layout of the struct.
                std::format_to(std::back_inserter(out_), "hidden field {}\n", of);
                hidden_required = hidden_required || !field->default_value;
                // A constant of this struct can take it.
                if (field->default_value) {
                    std::format_to(std::back_inserter(out_), "hidden default {} = {}\n",
                                   text_of(field->name),
                                   text_of(syntax.expr(*field->default_value).span));
                }
                continue;
            }
            std::format_to(std::back_inserter(out_), "field {}: {}", text_of(field->name), of);
            if (field->default_value) {
                std::format_to(std::back_inserter(out_), " = {}",
                               text_of(syntax.expr(*field->default_value).span));
            }
            out_ += '\n';
        }
        if (hidden_required) {
            out_ += "hidden required fields\n";
        }
    }

    // What the type contains, and the parameters that it holds by value.
    [[nodiscard]] std::string storage(SymbolId type) const {
        const StorageHolders& holders = context_.get().result.storage;
        std::string out{holders.borrowable.contains(type) ? " borrowable" : ""};
        for (const auto& [holder, position] : holders.parameters) {
            if (holder == type) {
                std::format_to(std::back_inserter(out), " holds {}", position);
            }
        }
        return out;
    }

    [[nodiscard]] std::string conformances(ConstraintListId list) const {
        std::string out;
        for (const Path& path : tree(context_, module_).list(list)) {
            std::format_to(std::back_inserter(out), "{}{}", out.empty() ? ": " : " + ",
                           interface_name(path));
        }
        return out;
    }

    // The interface by what the path resolved to, as an import can change what a name means.
    [[nodiscard]] std::string interface_name(const Path& path) const {
        const Span last = tree(context_, module_).list(path.segments).back();
        const auto use =
            names::use_at(context_.get().resolution.get().modules[module_.index], last.begin);
        const auto* resolved = use ? std::get_if<names::Resolved>(&use->outcome) : nullptr;
        return resolved != nullptr ? qualified(resolved->symbol) : std::string{"?"};
    }

    void enumeration(EnumId id, const EnumDecl& declaration) {
        const auto own = declared(SymbolKind::enum_type, id);
        if (!own) {
            return;
        }
        std::format_to(std::back_inserter(out_), "{}enum {}{}{}{}\n", declaration.pub ? "pub " : "",
                       text_of(declaration.name), generics(declaration.generics, id),
                       conformances(declaration.conformances), storage(*own));
        std::uint32_t index = 0;
        for (const EnumCase enum_case : tree(context_, module_).list(declaration.cases)) {
            std::string line =
                std::format("case {}{}", text_of(enum_case.name), enum_case.from ? " from" : "");
            const auto symbol = declared(SymbolKind::enum_case, id, index++);
            const auto& payloads = context_.get().declared.payloads;
            if (const auto found = symbol ? payloads.find(*symbol) : payloads.end();
                found != payloads.end()) {
                for (const TypeRef payload : found->second) {
                    std::format_to(std::back_inserter(line), " {}", type(payload));
                }
            }
            out_ += line;
            out_ += '\n';
        }
        for (const MemberId member : tree(context_, module_).list(declaration.methods)) {
            method(member);
        }
    }

    void interface(const InterfaceDecl& declaration) {
        if (!declaration.pub) {
            return;
        }
        std::format_to(std::back_inserter(out_), "interface {}\n", text_of(declaration.name));
        const SyntaxTree& syntax = tree(context_, module_);
        for (const SigId sig : syntax.list(declaration.sigs)) {
            const auto method = declared(SymbolKind::method, sig);
            const auto& signatures = context_.get().declared.interface_methods;
            if (const auto found = method ? signatures.find(*method) : signatures.end();
                found != signatures.end()) {
                const MethodSig& node = syntax.sig(sig).data;
                signature("method", node.signature, sig, method, found->second, node.receiver);
            }
        }
    }

    // Every impl, as a caller may rely on one of a private interface for a public type.
    void implementation_block(const ImplDecl& declaration) {
        const auto& written = context_.get().declared.written[module_.index];
        const std::string target =
            type(declaration.type.index < written.size() ? written[declaration.type.index]
                                                         : std::nullopt);
        std::format_to(std::back_inserter(out_), "impl{} for {}\n",
                       std::format(": {}", interface_name(declaration.path)), target);
        for (const MemberId member : tree(context_, module_).list(declaration.methods)) {
            method(member);
        }
    }

    // The table keeps no float and no integer over 64 bits, so such a value is listed as written
    // too.
    void constant(SymbolId id, const ConstDecl& declaration) {
        const std::string of = type(context_.get().declared.symbols[id.index]);
        const auto found = constants_.get().constants.find(id);
        std::string held{"?"};
        bool written = true;
        if (found != constants_.get().constants.end()) {
            held = std::format("v{}", value(found->second));
            written = unsupported_.contains(found->second);
        }
        if (written) {
            has_defaults_ = true;  // what it reads may be private
            std::format_to(std::back_inserter(held), " {}",
                           text_of(tree(context_, module_).expr(declaration.init).span));
        }
        std::format_to(std::back_inserter(out_), "{}const {}: {} = {}\n",
                       declaration.pub ? "pub " : "", text_of(declaration.name), of, held);
    }

    void private_constant(DeclId id) {
        const auto* declaration = std::get_if<ConstDecl>(&tree(context_, module_).decl(id).data);
        if (declaration == nullptr || declaration->pub) {
            return;
        }
        if (const auto found = declared(SymbolKind::constant, id)) {
            constant(*found, *declaration);
        }
    }

    void declaration(DeclId id) {
        const SyntaxTree& syntax = tree(context_, module_);
        const DeclData& data = syntax.decl(id).data;
        if (const auto* import = std::get_if<ImportDecl>(&data)) {
            if (import->pub) {
                std::format_to(std::back_inserter(out_), "{}\n", text_of(syntax.decl(id).span));
            }
        } else if (const auto* alias = std::get_if<TypeAlias>(&data)) {
            if (const auto found = declared(SymbolKind::type_alias, id); found && alias->pub) {
                const std::string of = type(context_.get().declared.symbols[found->index]);
                std::format_to(std::back_inserter(out_), "type {} = {}\n", text_of(alias->name),
                               of);
            }
        } else if (const auto* const_decl = std::get_if<ConstDecl>(&data)) {
            if (const auto found = declared(SymbolKind::constant, id); found && const_decl->pub) {
                constant(*found, *const_decl);
            }
        } else if (const auto* fn = std::get_if<FnId>(&data)) {
            function(*fn);
        } else if (const auto* structure_id = std::get_if<StructId>(&data)) {
            // A private type is listed too: a pub alias or a pub signature may lead to it.
            structure(*structure_id, syntax.struct_decl(*structure_id));
        } else if (const auto* enum_id = std::get_if<EnumId>(&data)) {
            enumeration(*enum_id, syntax.enum_decl(*enum_id));
        } else if (const auto* interface_id = std::get_if<InterfaceId>(&data)) {
            interface(syntax.interface_decl(*interface_id));
        } else if (const auto* impl_id = std::get_if<ImplId>(&data)) {
            implementation_block(syntax.impl_decl(*impl_id));
        }
    }

    std::reference_wrapper<Context> context_;
    std::reference_wrapper<const ConstantTable> constants_;
    ModuleId module_;
    std::string out_;
    std::map<TypeRef, std::size_t> types_;
    std::map<ConstantId, std::size_t> values_;
    std::set<ConstantId> unsupported_;  // the values that the table does not hold whole
    bool has_defaults_{};
};

}  // namespace

void render_checked_interface(Context& context, const ConstantTable& constants) {
    const auto count = static_cast<std::uint32_t>(context.package.get().modules.size());
    for (std::uint32_t index = 0; index < count; ++index) {
        context.result.checked_interface.push_back(
            Writer{context, constants, ModuleId{.index = index}}.run());
    }
}

}  // namespace nex::analysis::detail
