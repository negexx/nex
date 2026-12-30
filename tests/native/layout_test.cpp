// The layout of types that the backend, the test runner and later the C headers take from
// ir::Layouts, against two compilers that lay the same types out themselves: LLVM by the data
// layout of the target, and C (layout_host.c). What C cannot say is written out by hand.
#include "ir/ir.hpp"
#include "ir/layout.hpp"
#include "ir_fixture.hpp"
#include "llvm/native.hpp"
#include "llvm/target.hpp"

#include <gtest/gtest.h>
#include <llvm/ADT/ArrayRef.h>
#include <llvm/IR/DataLayout.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Type.h>
#include <llvm/Support/Alignment.h>
#include <llvm/Support/Casting.h>
#include <llvm/Target/TargetMachine.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

extern "C" const char* layout_fact_name(std::size_t number);
extern "C" std::uint64_t layout_fact_value(std::size_t number);

namespace nex::native {
namespace {

using ir::Layouts;
using ir::TypeId;
using ir::TypeKind;
using ir::fixture::Builder;

// Sizes, alignments, offsets of fields and payloads, and the sizes of tags, each by a name such as
// "tail size", "tail.1" and "several.1.0".
using Facts = std::map<std::string, std::uint64_t>;

struct Named {
    std::string name;
    TypeId type;
};

// The types of a module that are compared, each after the types that it is made of.
struct Types {
    Builder builder;
    std::vector<Named> named;
};

TypeId add(Types& to, std::string name, TypeId type) {
    to.named.push_back({.name = std::move(name), .type = type});
    return type;
}

TypeId add_struct(Types& to, std::string name, const std::vector<TypeId>& fields) {
    std::vector<ir::Field> made;
    made.reserve(fields.size());
    for (const TypeId field : fields) {
        made.push_back({.name = std::format("f{}", made.size()), .type = field});
    }
    const TypeId type = to.builder.structure("m." + name, std::move(made));
    return add(to, std::move(name), type);
}

TypeId add_enum(Types& to, std::string name, const std::vector<std::vector<TypeId>>& cases) {
    std::vector<ir::Case> made;
    made.reserve(cases.size());
    for (const std::vector<TypeId>& payloads : cases) {
        made.push_back({.name = std::format("c{}", made.size()), .payloads = payloads});
    }
    const TypeId type = to.builder.enumeration("m." + name, std::move(made));
    return add(to, std::move(name), type);
}

// This many cases, of which only the last has payloads.
[[nodiscard]] std::vector<std::vector<TypeId>> last_of(std::size_t cases,
                                                       const std::vector<TypeId>& payloads) {
    std::vector<std::vector<TypeId>> all(cases);
    all.back() = payloads;
    return all;
}

// The types of layout_host.c.
void add_types_of_c(Types& all) {
    using enum TypeKind;
    Builder& b = all.builder;
    const TypeId flag = add(all, "bool", b.type(boolean));
    const TypeId byte = b.type(u8);
    const TypeId half = b.type(u16);
    const TypeId word = b.type(u32);
    const TypeId wide = b.type(u64);
    const TypeId short_int = add(all, "i16", b.type(i16));
    const TypeId int_type = add(all, "i32", b.type(i32));
    const TypeId long_int = add(all, "i64", b.type(i64));
    add(all, "usize", b.type(usize));
    const TypeId pointer = add(all, "reference", b.reference(wide));
    const TypeId window = add(all, "view", b.view(half));
    const TypeId bytes = add(all, "vec", b.vec(byte));
    add(all, "string", b.type(TypeKind::string));
    add(all, "allocator", b.type(TypeKind::allocator));

    const TypeId tail = add_struct(all, "tail", {word, byte});
    const TypeId rows = add(all, "array", b.array(b.array(tail, 3), 5));
    add_struct(all, "mixed", {byte, word, byte, half, wide, byte});
    add_struct(all, "nested", {byte, tail, byte});
    add_struct(all, "grid", {byte, rows, byte});
    add_struct(all, "words", {flag, b.type(str), b.type(i8), window, short_int, b.view_mut(word)});
    add_struct(all, "handles", {int_type, pointer, flag, bytes, flag, b.type(TypeKind::string)});
    add_struct(all, "last", {flag, b.type(file), long_int});

    const TypeId bare = add_enum(all, "bare", {{}, {}});
    const TypeId option = add_enum(all, "option", {{word}, {}});
    const TypeId several = add_enum(all, "several", {{byte, wide}, {half, byte, half}, {}});
    add_enum(all, "longest", {{wide}, {b.array(byte, 17)}});
    add_enum(all, "outer", {{option}, {byte, window}});
    const TypeId many = add_enum(all, "many", last_of(257, {byte}));
    add_enum(all, "many_wide", last_of(257, {byte, word}));
    add_struct(all, "holder", {byte, several, bare, many, byte});
}

// Types that C has no word for: a struct of nothing, an array of nothing, and those among others.
// The last has a tag of four bytes.
void add_types_beyond_c(Types& all) {
    using enum TypeKind;
    Builder& b = all.builder;
    const TypeId byte = b.type(u8);
    const TypeId empty = add_struct(all, "empty", {});
    const TypeId empties =
        add(all, "empties", b.array(empty, std::numeric_limits<std::uint64_t>::max()));
    const TypeId none = add(all, "none", b.array(b.type(u64), 0));
    add_struct(all, "packed", {byte, empty, empties, byte});
    add_struct(all, "aligned", {byte, none, byte});
    add_enum(all, "only", {{empty}});
    add_enum(all, "of_none", {{none}, {byte}});
    add_enum(all, "most", last_of(65537, {byte, b.type(u16)}));
}

// ----- By Layouts -----

[[nodiscard]] Facts facts_of(Types& types) {
    const ir::Module& module = types.builder.module();
    for (const ir::Problem& problem : ir::verify(module)) {
        ADD_FAILURE() << problem.message;
    }
    const Layouts layouts{module};
    Facts facts;
    for (const auto& [name, id] : types.named) {
        const ir::TypeLayout layout = layouts.of(id);
        EXPECT_FALSE(layout.too_large) << name;
        facts[name + " size"] = layout.size;
        facts[name + " align"] = layout.align;
        const ir::Type& type = module.types.get(id);
        if (type.kind == TypeKind::structure) {
            const std::size_t fields = module.structs[type.structure.index].fields.size();
            for (std::uint32_t at = 0; at < fields; ++at) {
                facts[std::format("{}.{}", name, at)] = layouts.field_offset(type.structure, at);
            }
        } else if (type.kind == TypeKind::enumeration) {
            facts[name + " tag"] = layouts.tag_bytes(type.enumeration);
            const std::vector<ir::Case>& cases = module.enums[type.enumeration.index].cases;
            for (std::uint32_t of = 0; of < cases.size(); ++of) {
                for (std::uint32_t at = 0; at < cases[of].payloads.size(); ++at) {
                    facts[std::format("{}.{}.{}", name, of, at)] =
                        layouts.payload_offset(type.enumeration, of, at);
                }
            }
        }
    }
    return facts;
}

// ----- By LLVM -----

// The same types as LLVM types, whose offsets are those of its data layout. LLVM has no unions, so
// an enum is a struct of its tag and payloads for each case, and as a part of another type bytes of
// the size and alignment of the longest and most aligned one.
class LlvmFacts {
public:
    LlvmFacts(const ir::Module& module, const llvm::DataLayout& layout)
        : module_{&module}, layout_{&layout} {}

    [[nodiscard]] Facts of(const std::vector<Named>& named) {
        for (std::uint32_t at = 0; at < module_->types.size(); ++at) {
            types_.push_back(make(module_->types.get({at})));
        }
        for (const auto& [name, id] : named) {
            llvm::Type* const type = types_[id.index];
            facts_[name + " size"] = layout_->getTypeAllocSize(type);
            facts_[name + " align"] = layout_->getABITypeAlign(type).value();
            const ir::Type& of = module_->types.get(id);
            if (of.kind == TypeKind::structure) {
                add_offsets(name + ".", llvm::cast<llvm::StructType>(type));
            } else if (of.kind == TypeKind::enumeration) {
                add_cases(name, module_->enums[of.enumeration.index]);
            }
        }
        return std::move(facts_);
    }

private:
    [[nodiscard]] llvm::Type* bits(unsigned width) {
        return llvm::Type::getIntNTy(context_, width);
    }

    [[nodiscard]] llvm::StructType* row(llvm::ArrayRef<llvm::Type*> parts) {
        return llvm::StructType::get(context_, parts);
    }

    // The types that it is made of have been made.
    [[nodiscard]] llvm::Type* make(const ir::Type& type) {
        using enum TypeKind;
        llvm::Type* const pointer = llvm::PointerType::getUnqual(context_);
        if (ir::is_integer(type.kind)) {
            return bits(ir::bit_width(type.kind));
        }
        switch (type.kind) {
            case boolean:
                return bits(8);
            case reference:
            case file:
            case allocator:
                return pointer;
            case view:
            case view_mut:
            case str:
                return row({pointer, bits(64)});
            case vec:
                return row({pointer, bits(64), bits(64), pointer});
            case TypeKind::string:
                return row({pointer, bits(64), bits(64)});
            case array:
                return llvm::ArrayType::get(types_[type.element.index], type.length);
            case structure: {
                std::vector<TypeId> fields;
                for (const ir::Field& field : module_->structs[type.structure.index].fields) {
                    fields.push_back(field.type);
                }
                return row_of(fields);
            }
            case enumeration:
                return stand_in(module_->enums[type.enumeration.index]);
            default:
                ADD_FAILURE() << "a type that LLVM has no word for";
                return bits(8);
        }
    }

    [[nodiscard]] llvm::StructType* row_of(const std::vector<TypeId>& parts) {
        std::vector<llvm::Type*> made;
        made.reserve(parts.size());
        for (const TypeId part : parts) {
            made.push_back(types_[part.index]);
        }
        return row(made);
    }

    [[nodiscard]] llvm::Type* tag_of(const ir::Enum& of) {
        const std::size_t cases = of.cases.size();
        if (cases <= 256) {
            return bits(8);
        }
        return bits(cases <= 65536 ? 16 : 32);
    }

    // The tag, and then the payloads as a struct of their own.
    [[nodiscard]] llvm::StructType* case_of(const ir::Enum& of, const ir::Case& one) {
        if (one.payloads.empty()) {
            return row({tag_of(of)});
        }
        return row({tag_of(of), row_of(one.payloads)});
    }

    [[nodiscard]] llvm::Type* stand_in(const ir::Enum& of) {
        std::uint64_t size = 0;
        llvm::Align align;
        for (const ir::Case& one : of.cases) {
            llvm::StructType* const made = case_of(of, one);
            size = std::max<std::uint64_t>(size, layout_->getTypeAllocSize(made));
            align = std::max(align, layout_->getABITypeAlign(made));
        }
        size = llvm::alignTo(size, align);
        return row({bits(static_cast<unsigned>(align.value()) * 8),
                    llvm::ArrayType::get(bits(8), size - align.value())});
    }

    void add_offsets(const std::string& prefix, llvm::StructType* type, std::uint64_t from = 0) {
        const llvm::StructLayout& parts = *layout_->getStructLayout(type);
        for (unsigned at = 0; at < type->getNumElements(); ++at) {
            facts_[std::format("{}{}", prefix, at)] =
                from + parts.getElementOffset(at).getFixedValue();
        }
    }

    void add_cases(const std::string& name, const ir::Enum& of) {
        facts_[name + " tag"] = layout_->getTypeAllocSize(tag_of(of));
        for (std::size_t at = 0; at < of.cases.size(); ++at) {
            if (!of.cases[at].payloads.empty()) {
                llvm::StructType* const made = case_of(of, of.cases[at]);
                add_offsets(std::format("{}.{}.", name, at),
                            llvm::cast<llvm::StructType>(made->getElementType(1)),
                            layout_->getStructLayout(made)->getElementOffset(1).getFixedValue());
            }
        }
    }

    const ir::Module* module_;
    const llvm::DataLayout* layout_;
    llvm::LLVMContext context_;
    std::vector<llvm::Type*> types_;  // by TypeId
    Facts facts_;
};

[[nodiscard]] Facts llvm_facts_of(Types& types) {
    const auto machine = make_target_machine(Profile::release);
    if (!machine) {
        ADD_FAILURE() << machine.error();
        return {};
    }
    const llvm::DataLayout layout = (*machine)->createDataLayout();
    return LlvmFacts{types.builder.module(), layout}.of(types.named);
}

// ----- By C -----

[[nodiscard]] Facts c_facts() {
    Facts facts;
    for (std::size_t at = 0; layout_fact_name(at) != nullptr; ++at) {
        const std::string name = layout_fact_name(at);
        EXPECT_TRUE(facts.emplace(name, layout_fact_value(at)).second) << name;
    }
    return facts;
}

// ----- The tests -----

// Both say the same facts, none left out on either side.
TEST(NativeLayout, IsThatOfACCompiler) {
    Types types;
    add_types_of_c(types);
    const Facts facts = facts_of(types);
    EXPECT_EQ(facts, c_facts());
    // A few by hand, so that three wrong sides cannot agree.
    EXPECT_EQ(facts.at("mixed.4"), 16U);
    EXPECT_EQ(facts.at("grid.2"), 124U);
    EXPECT_EQ(facts.at("several.0.0"), 8U);
    EXPECT_EQ(facts.at("many.256.0"), 2U);
    EXPECT_EQ(facts.at("many_wide size"), 12U);
}

TEST(NativeLayout, IsThatOfTheDataLayoutOfTheTarget) {
    Types common;
    add_types_of_c(common);
    EXPECT_EQ(facts_of(common), llvm_facts_of(common));
    Types rare;
    add_types_beyond_c(rare);
    EXPECT_EQ(facts_of(rare), llvm_facts_of(rare));
}

// Every number is worked out by hand from docs/decisions/0028-native-code.md.
TEST(NativeLayout, HasTheWrittenValuesWhereCHasNoSuchType) {
    Types types;
    add_types_beyond_c(types);
    EXPECT_EQ(
        facts_of(types),
        (Facts{
            {"empty size", 0},    {"empty align", 1},   {"empties size", 0},  {"empties align", 1},
            {"none size", 0},     {"none align", 8},    {"packed size", 2},   {"packed align", 1},
            {"packed.0", 0},      {"packed.1", 1},      {"packed.2", 1},      {"packed.3", 1},
            {"aligned size", 16}, {"aligned align", 8}, {"aligned.0", 0},     {"aligned.1", 8},
            {"aligned.2", 8},     {"only size", 1},     {"only align", 1},    {"only tag", 1},
            {"only.0.0", 1},      {"of_none size", 8},  {"of_none align", 8}, {"of_none tag", 1},
            {"of_none.0.0", 8},   {"of_none.1.0", 1},   {"most size", 8},     {"most align", 4},
            {"most tag", 4},      {"most.65536.0", 4},  {"most.65536.1", 6}}));
}

}  // namespace
}  // namespace nex::native
