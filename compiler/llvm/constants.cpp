// The constants of a module as read-only data. LLVM gets the bytes of one, laid out by ir::Layouts,
// with an address in place of eight of them where it holds a str.
#include "ir/ir.hpp"
#include "ir/layout.hpp"
#include "llvm/function.hpp"

#include <llvm/ADT/SmallVector.h>
#include <llvm/ADT/StringRef.h>
#include <llvm/IR/Constant.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/GlobalValue.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/Alignment.h>

#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::native {
namespace {

// Writes one constant after the other. Nothing here calls itself, as constants may nest deeply.
class ConstantWriter {
public:
    explicit ConstantWriter(Program& program) : program_{&program}, module_{program.module} {
        count_elements();
    }

    // The initializer of a global, whose size has been found to be within the limit.
    [[nodiscard]] llvm::Constant* write(const ir::Global& global) {
        bytes_.assign(static_cast<std::size_t>(program_->layouts.of(global.type).size), '\0');
        addresses_.clear();
        left_.assign({{.value = global.value, .type = global.type}});
        while (!left_.empty()) {
            const Item item = left_.back();
            left_.pop_back();
            put(item);
        }
        return joined();
    }

private:
    // A constant that belongs at an offset, or the elements of one that is spread there.
    struct Item {
        ir::ConstantId value{};
        ir::TypeId type{};  // of each element for a spread
        std::uint64_t offset{};
        bool spread{};
    };

    // How many elements each array constant has, with its spreads; 0 for any other. A part comes
    // before its constant. A few spreads can stand for more than there are numbers.
    void count_elements() {
        lengths_.reserve(module_->constants.size());
        for (const ir::Constant& constant : module_->constants) {
            std::uint64_t length = 0;
            if (const auto* array = std::get_if<ir::ArrayConstant>(&constant.value)) {
                for (const ir::ArrayPart& part : array->parts) {
                    const std::uint64_t more = part.spread ? lengths_[part.value.index] : 1;
                    length = more > std::numeric_limits<std::uint64_t>::max() - length
                                 ? std::numeric_limits<std::uint64_t>::max()
                                 : length + more;
                }
            }
            lengths_.push_back(length);
        }
    }

    // What takes no space is not queued. A spread of an empty array inside a part that is
    // expanded often is still looked at each time.
    void add(const Item& item) {
        const bool has_elements = !item.spread || lengths_[item.value.index] != 0;
        if (has_elements && program_->layouts.of(item.type).size != 0) {
            left_.push_back(item);
        }
    }

    void put(const Item& item) {
        std::visit([&](const auto& value) { put(item, value); },
                   module_->constants[item.value.index].value);
    }

    void put(const Item& item, const ir::Integer& integer) {
        const std::uint64_t bytes = program_->layouts.of(item.type).size;
        // Unsigned arithmetic wraps, so this is the two's complement of a negative number.
        put_number(item.offset, bytes,
                   integer.negative ? 0 - integer.magnitude : integer.magnitude);
    }

    void put(const Item& item, bool flag) { put_number(item.offset, 1, flag ? 1 : 0); }

    void put(const Item& item, const std::string& text) {
        addresses_.emplace(item.offset, text_data(*program_, text));
        put_number(item.offset + kWordBytes, kWordBytes, text.size());
    }

    void put(const Item& item, const ir::ArrayConstant& array) {
        const ir::TypeId element = item.spread ? item.type : module_->types.get(item.type).element;
        const std::uint64_t stride = program_->layouts.of(element).size;
        std::uint64_t offset = item.offset;
        for (const auto& [value, spread] : array.parts) {
            add({.value = value, .type = element, .offset = offset, .spread = spread});
            offset += stride * (spread ? lengths_[value.index] : 1);
        }
    }

    void put(const Item& item, const ir::StructConstant& made) {
        const ir::StructId of = module_->types.get(item.type).structure;
        for (std::uint32_t at = 0; at < made.fields.size(); ++at) {
            add({.value = made.fields[at],
                 .type = module_->structs[of.index].fields[at].type,
                 .offset = item.offset + program_->layouts.field_offset(of, at)});
        }
    }

    void put(const Item& item, const ir::CaseConstant& chosen) {
        const ir::EnumId of = module_->types.get(item.type).enumeration;
        const std::uint32_t of_case = chosen.case_index;
        put_number(item.offset, program_->layouts.tag_bytes(of), of_case);
        for (std::uint32_t at = 0; at < chosen.payloads.size(); ++at) {
            add({.value = chosen.payloads[at],
                 .type = module_->enums[of.index].cases[of_case].payloads[at],
                 .offset = item.offset + program_->layouts.payload_offset(of, of_case, at)});
        }
    }

    // Little-endian.
    void put_number(std::uint64_t offset, std::uint64_t bytes, std::uint64_t number) {
        for (char& byte : std::span{bytes_}.subspan(static_cast<std::size_t>(offset),
                                                    static_cast<std::size_t>(bytes))) {
            byte = static_cast<char>(static_cast<unsigned char>(number & 0xFFU));
            number >>= 8U;
        }
    }

    // The bytes with the addresses in their places. The struct is packed, so LLVM adds no space.
    [[nodiscard]] llvm::Constant* joined() const {
        llvm::LLVMContext& context = program_->out->getContext();
        const std::string_view all{bytes_};
        const auto piece = [&](std::uint64_t begin, std::uint64_t end) {
            return llvm::ConstantDataArray::getString(
                context,
                all.substr(static_cast<std::size_t>(begin), static_cast<std::size_t>(end - begin)),
                false);
        };
        if (addresses_.empty()) {
            return piece(0, all.size());
        }
        llvm::SmallVector<llvm::Constant*> pieces;
        std::uint64_t from = 0;
        for (const auto& [offset, address] : addresses_) {
            pieces.push_back(piece(from, offset));
            pieces.push_back(address);
            from = offset + kWordBytes;
        }
        pieces.push_back(piece(from, all.size()));
        return llvm::ConstantStruct::getAnon(context, pieces, true);
    }

    Program* program_;
    const ir::Module* module_;
    std::vector<std::uint64_t> lengths_;  // by ConstantId
    std::string bytes_;
    std::map<std::uint64_t, llvm::Constant*> addresses_;  // by offset
    std::vector<Item> left_;
};

[[nodiscard]] llvm::Constant* add_data(const Program& program, llvm::Constant* value,
                                       const std::string& name, std::uint32_t align) {
    auto made = std::make_unique<llvm::GlobalVariable>(
        value->getType(), true, llvm::GlobalValue::PrivateLinkage, value, name);
    made->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
    made->setAlignment(llvm::Align{align});
    llvm::GlobalVariable* const placed = made.release();  // the module owns it from here
    program.out->insertGlobalVariable(placed);
    return placed;
}

}  // namespace

llvm::Constant* text_data(Program& program, std::string_view text) {
    const auto [found, is_new] = program.texts.try_emplace(text, nullptr);
    if (is_new) {
        found->second = add_data(
            program, llvm::ConstantDataArray::getString(program.out->getContext(), text, false),
            "text", 1);
    }
    return found->second;
}

Done define_globals(Program& program) {
    ConstantWriter writer{program};
    for (const ir::Global& global : program.module->globals) {
        const ir::TypeLayout layout = program.layouts.of(global.type);
        if (layout.too_large || layout.size > kMostConstantBytes) {
            // An error only where something reads it: locate reports that.
            program.globals.push_back(nullptr);
            continue;
        }
        program.globals.push_back(
            add_data(program, writer.write(global), "const$" + global.name, layout.align));
    }
    return {};
}

std::string too_large_constant(std::string_view name) {
    return std::format("{}: a constant is larger than {} bytes", name, kMostConstantBytes);
}

}  // namespace nex::native
