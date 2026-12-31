// A value, and the memory of one, become text by the same walk: a node of the walk is some text, or
// a text with more nodes inside. Nothing here calls itself, as a value may nest as deep as it
// likes.
#include "native/image.hpp"

#include "ir/eval.hpp"
#include "ir/fakes.hpp"
#include "ir/ir.hpp"
#include "ir/layout.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::native {
namespace {

using ir::Layouts;
using ir::Module;
using ir::TypeId;
using ir::TypeKind;
using ir::eval::Value;

using Bytes = std::vector<std::byte>;
using View = std::span<const std::byte>;
template <typename T> using Expected = std::expected<T, std::string>;
using Fault = std::unexpected<std::string>;

constexpr std::uint64_t kPointerBytes = 8;

// Where the words of a Vec are, after its pointer (runtime/nex_rt.hpp).
constexpr std::uint64_t kVecLength = 8;
constexpr std::uint64_t kVecCapacity = 16;
constexpr std::uint64_t kVecProvider = 24;

// The most bytes of a block of an argument, and the most elements of size zero that are read.
constexpr std::uint64_t kMostBlock = 1ULL << 20U;
constexpr std::uint64_t kMostEmpty = 1ULL << 16U;

[[nodiscard]] constexpr std::size_t size(std::uint64_t number) noexcept {
    return static_cast<std::size_t>(number);
}

// Whether the bytes from begin on, this many, are inside a whole.
[[nodiscard]] constexpr bool is_within(std::uint64_t begin, std::uint64_t length,
                                       std::uint64_t whole) noexcept {
    return begin <= whole && length <= whole - begin;
}

// ----- Little-endian numbers -----

void write_number(std::span<std::byte> into, std::uint64_t number) noexcept {
    for (std::byte& byte : into) {
        byte = static_cast<std::byte>(number & 0xFFU);
        number >>= 8U;
    }
}

[[nodiscard]] std::uint64_t read_number(View from) noexcept {
    std::uint64_t number = 0;
    for (const std::byte byte : from | std::views::reverse) {
        number = (number << 8U) | std::to_integer<std::uint64_t>(byte);
    }
    return number;
}

// ----- The files -----

void add_number(Bytes& to, std::uint64_t number) {
    std::array<std::byte, 8> bytes{};
    write_number(bytes, number);
    to.append_range(bytes);
}

void add_bytes(Bytes& to, View bytes) {
    add_number(to, bytes.size());
    to.append_range(bytes);
}

// Reads what the functions above wrote. Once something is missing, everything after it is too.
class Input {
public:
    explicit Input(View bytes) : left_{bytes} {}

    [[nodiscard]] std::uint64_t number() { return read_number(take(8)); }

    [[nodiscard]] Bytes bytes() {
        const View taken = take(number());
        return {taken.begin(), taken.end()};
    }

    // A count of things that have at least this many bytes each, so that a wrong one is found
    // before anything is made of that size.
    [[nodiscard]] std::uint64_t count(std::uint64_t each) {
        const std::uint64_t count = number();
        whole_ = whole_ && count <= left_.size() / each;
        return whole_ ? count : 0;
    }

    [[nodiscard]] bool is_all_read() const noexcept { return whole_ && left_.empty(); }

private:
    [[nodiscard]] View take(std::uint64_t length) {
        whole_ = whole_ && length <= left_.size();
        if (!whole_) {
            return {};
        }
        const View taken = left_.first(size(length));
        left_ = left_.subspan(size(length));
        return taken;
    }

    View left_;
    bool whole_{true};
};

// ----- Places in a type -----

// The module of the values, with the layouts of its types.
class Types {
public:
    explicit Types(const Module& module) : module_{&module}, layouts_{module} {}

    [[nodiscard]] const Module& module() const noexcept { return *module_; }

    [[nodiscard]] const Layouts& layouts() const noexcept { return layouts_; }

    [[nodiscard]] const ir::Type& get(TypeId type) const { return module_->types.get(type); }

    [[nodiscard]] std::uint64_t size_of(TypeId type) const { return layouts_.of(type).size; }

private:
    const Module* module_;
    Layouts layouts_;
};

struct Part {
    TypeId type;
    std::uint64_t offset{};
};

[[nodiscard]] std::vector<Part> elements_of(const Types& types, TypeId element,
                                            std::uint64_t count) {
    std::vector<Part> parts;
    parts.reserve(size(count));
    const std::uint64_t stride = types.size_of(element);
    for (std::uint64_t at = 0; at < count; ++at) {
        parts.push_back({.type = element, .offset = at * stride});
    }
    return parts;
}

// The elements, the fields, or the payloads of one case; none of a type that has no parts.
[[nodiscard]] std::vector<Part> parts_of(const Types& types, TypeId id, std::uint32_t of_case) {
    const ir::Type& type = types.get(id);
    if (type.kind == TypeKind::array) {
        return elements_of(types, type.element, type.length);
    }
    std::vector<Part> parts;
    if (type.kind == TypeKind::structure) {
        const std::vector<ir::Field>& fields = types.module().structs[type.structure.index].fields;
        for (std::uint32_t at = 0; at < fields.size(); ++at) {
            parts.push_back({.type = fields[at].type,
                             .offset = types.layouts().field_offset(type.structure, at)});
        }
    } else if (type.kind == TypeKind::enumeration) {
        const ir::Enum& of = types.module().enums[type.enumeration.index];
        const std::vector<TypeId>& payloads = of.cases[of_case].payloads;
        for (std::uint32_t at = 0; at < payloads.size(); ++at) {
            parts.push_back(
                {.type = payloads[at],
                 .offset = types.layouts().payload_offset(type.enumeration, of_case, at)});
        }
    }
    return parts;
}

// ----- Values into memory -----

// The space around each object, so that a pointer just past one is not in the next, and a write
// past one is seen. It is filled with this byte, as is all that no value has written.
constexpr std::uint64_t kGap = 16;
constexpr std::byte kFiller{0xA5};

class Marshaller {
public:
    explicit Marshaller(const Module& module) : types_{module} {}

    [[nodiscard]] Expected<Marshalled> run(const ir::Function& function,
                                           std::span<const Value> arguments) {
        if (arguments.size() != function.parameters.size()) {
            return Fault(std::format("the call has {} arguments for {} parameters",
                                     arguments.size(), function.parameters.size()));
        }
        for (const auto& [value, slot] : std::views::zip(arguments, function.parameters)) {
            const TypeId type = function.slots[slot.index].type;
            const std::uint64_t at = add_value(Role::argument, type);
            made_.image.arguments.push_back(at);
            left_.push_back({.value = &value, .type = type, .at = at});
        }
        std::ranges::reverse(left_);
        made_.image.result = add_value(Role::result, function.result_type);
        while (!left_.empty() && fault_.empty()) {
            const Item item = left_.back();
            left_.pop_back();
            put(item);
        }
        if (!fault_.empty()) {
            return Fault(fault_);
        }
        return std::move(made_);
    }

private:
    // A value that belongs at an offset.
    struct Item {
        const Value* value;
        TypeId type;
        std::uint64_t at{};
    };

    void refuse(std::string_view why) {
        if (fault_.empty()) {
            fault_ = why;
        }
    }

    void refuse_type() { refuse("an argument does not suit the type of its parameter"); }

    // ----- Objects -----

    // The offset of a new object. Every alignment that a type has divides the gap.
    std::uint64_t add(Object object) {
        Bytes& bytes = made_.image.bytes;
        object.begin = ((bytes.size() + kGap - 1) / kGap * kGap) + kGap;
        bytes.resize(size(object.begin + object.size + kGap), kFiller);
        made_.objects.push_back(object);
        return object.begin;
    }

    std::uint64_t add_value(Role role, TypeId type) {
        return add({.role = role, .size = types_.size_of(type), .type = type});
    }

    // The objects of this role are in the order of their numbers.
    [[nodiscard]] const Object& object(Role role, std::ptrdiff_t number) const {
        auto of_role = made_.objects |
                       std::views::filter([role](const Object& each) { return each.role == role; });
        return *std::ranges::next(of_role.begin(), number);
    }

    // The offset of the storage, which is given a place when it is first met. count: as in Object.
    std::uint64_t place(const std::shared_ptr<ir::eval::Storage>& storage, TypeId type,
                        std::optional<std::uint64_t> count) {
        const std::uint64_t bytes = types_.size_of(type) * count.value_or(1);
        const auto known = std::ranges::find(made_.storages, storage);
        if (known != made_.storages.end()) {
            const Object& found = object(Role::storage, known - made_.storages.begin());
            if (found.size != bytes) {
                refuse("two arguments name one storage by types of two sizes");
            }
            return found.begin;
        }
        const std::uint64_t begin =
            add({.role = Role::storage, .size = bytes, .type = type, .count = count});
        made_.storages.push_back(storage);
        if (!count) {
            left_.push_back({.value = &storage->value, .type = type, .at = begin});
            return begin;
        }
        put_parts(ir::eval::parts_of(storage->value), elements_of(types_, type, *count), begin);
        return begin;
    }

    std::uint64_t place(const std::shared_ptr<const std::string>& text) {
        const auto known = std::ranges::find(made_.texts, text);
        if (known != made_.texts.end()) {
            return object(Role::text, known - made_.texts.begin()).begin;
        }
        const std::uint64_t begin = add({.role = Role::text, .size = text->size()});
        std::ranges::copy(std::as_bytes(std::span{*text}),
                          std::span{made_.image.bytes}.subspan(size(begin)).begin());
        made_.texts.push_back(text);
        return begin;
    }

    // ----- Values -----

    void put_number(std::uint64_t at, std::uint64_t bytes, std::uint64_t number) {
        write_number(std::span{made_.image.bytes}.subspan(size(at), size(bytes)), number);
    }

    void put_address(std::uint64_t at, std::uint64_t target) {
        put_number(at, kPointerBytes, 0);
        made_.image.relocations.push_back({.at = at, .target = target});
    }

    void put_parts(std::span<const Value> values, std::span<const Part> parts, std::uint64_t at) {
        if (values.size() != parts.size()) {
            refuse_type();
            return;
        }
        for (const auto& [value, part] : std::views::zip(values, parts) | std::views::reverse) {
            left_.push_back({.value = &value, .type = part.type, .at = at + part.offset});
        }
    }

    void put(const Item& item) {
        using enum TypeKind;
        const TypeKind kind = types_.get(item.type).kind;
        if (kind == TypeKind::string) {
            refuse("native code has no String yet");
        } else if (!std::visit([&](const auto& data) { return put(item, kind, data); },
                               item.value->data)) {
            refuse_type();
        }
    }

    // Each of these is false for a value that is not of the kind.

    [[nodiscard]] static bool put(const Item& /*item*/, TypeKind kind, std::monostate /*none*/) {
        return kind == TypeKind::void_type;
    }

    [[nodiscard]] bool put(const Item& item, TypeKind kind, const ir::eval::Number& number) {
        const std::uint64_t bits = number.negative ? 0 - number.magnitude : number.magnitude;
        put_number(item.at, ir::bit_width(kind) / 8, bits);
        return ir::is_integer(kind);
    }

    [[nodiscard]] bool put(const Item& item, TypeKind kind, bool flag) {
        if (kind == TypeKind::boolean) {
            put_number(item.at, 1, flag ? 1 : 0);
        }
        return kind == TypeKind::boolean;
    }

    [[nodiscard]] bool put(const Item& item, TypeKind kind, const ir::eval::Text& text) {
        if (kind != TypeKind::str) {
            return false;
        }
        put_address(item.at, place(text.bytes) + text.offset);
        put_number(item.at + kPointerBytes, kPointerBytes, text.length);
        return true;
    }

    [[nodiscard]] bool put(const Item& item, TypeKind kind, const ir::eval::Reference& to) {
        if (kind != TypeKind::reference || !to.target.path.empty()) {
            return false;
        }
        const TypeId type = types_.get(item.type).element;
        put_address(item.at, place(to.target.storage, type, std::nullopt));
        return true;
    }

    [[nodiscard]] bool put(const Item& item, TypeKind kind, const ir::eval::Window& window) {
        if ((kind != TypeKind::view && kind != TypeKind::view_mut) || !window.base.path.empty()) {
            return false;
        }
        const TypeId element = types_.get(item.type).element;
        const std::uint64_t count = ir::eval::parts_of(window.base.storage->value).size();
        const std::uint64_t begin = place(window.base.storage, element, count);
        put_address(item.at, begin + (window.offset * types_.size_of(element)));
        put_number(item.at + kPointerBytes, kPointerBytes, window.length);
        return true;
    }

    [[nodiscard]] bool put(const Item& item, TypeKind kind, const ir::eval::Parts& parts) {
        if (kind != TypeKind::array && kind != TypeKind::structure) {
            return false;
        }
        put_parts(parts.values, parts_of(types_, item.type, 0), item.at);
        return true;
    }

    [[nodiscard]] bool put(const Item& item, TypeKind kind, const ir::eval::Chosen& chosen) {
        if (kind != TypeKind::enumeration || !chosen.set) {
            return false;
        }
        const ir::EnumId of = types_.get(item.type).enumeration;
        if (chosen.case_index >= types_.module().enums[of.index].cases.size()) {
            return false;
        }
        put_number(item.at, types_.layouts().tag_bytes(of), chosen.case_index);
        put_parts(chosen.payloads, parts_of(types_, item.type, chosen.case_index), item.at);
        return true;
    }

    [[nodiscard]] bool put(const Item& item, TypeKind kind, const ir::eval::FakeFile& file) {
        FileRecord record{.resource = file.resource,
                          .name_length = static_cast<std::uint32_t>(file.name.size())};
        if (kind != TypeKind::file || file.name.size() > record.name.size()) {
            return false;
        }
        std::ranges::copy(file.name, record.name.begin());
        const std::uint64_t begin = add({.role = Role::file, .size = sizeof record});
        std::ranges::copy(std::bit_cast<std::array<std::byte, sizeof record>>(record),
                          std::span{made_.image.bytes}.subspan(size(begin)).begin());
        put_address(item.at, begin);
        made_.first_file = std::max(made_.first_file, file.resource + 1);
        return true;
    }

    [[nodiscard]] static bool put(const Item& /*item*/, TypeKind /*kind*/,
                                  const ir::eval::FakeString& /*string*/) {
        return false;
    }

    // The header of the Vec, and the content of its block where it has one. A Vec comes before its
    // elements, as the interpreter numbers its blocks.
    [[nodiscard]] bool put(const Item& item, TypeKind kind, const ir::eval::FakeVec& vec) {
        if (kind != TypeKind::vec || vec.elements.size() > vec.capacity) {
            return false;
        }
        // The interpreter numbers its files past those of the Vecs in the arguments too.
        made_.first_file = std::max(made_.first_file, vec.resource + 1);
        const TypeId element = types_.get(item.type).element;
        const ir::TypeLayout layout = types_.layouts().of(element);
        put_number(item.at, kPointerBytes, 0);
        put_number(item.at + kVecLength, kPointerBytes, vec.elements.size());
        put_number(item.at + kVecCapacity, kPointerBytes, vec.capacity);
        if (!put_provider(item.at + kVecProvider, vec.provider)) {
            return false;
        }
        if (layout.size == 0 || vec.capacity == 0) {
            return true;
        }
        if (vec.capacity > kMostBlock / layout.size) {
            refuse("a Vec of an argument is too large");
            return true;
        }
        const std::uint64_t bytes = layout.size * vec.capacity;
        const std::uint64_t begin =
            add({.role = Role::block, .size = bytes, .type = element, .count = vec.capacity});
        made_.image.blocks.push_back(
            {.at = item.at,
             .begin = begin,
             .size = bytes,
             .number = static_cast<std::uint32_t>(made_.image.blocks.size()),
             .provider = vec.provider,
             .align = layout.align});
        put_parts(vec.elements, elements_of(types_, element, vec.elements.size()), begin);
        return true;
    }

    [[nodiscard]] bool put(const Item& item, TypeKind kind,
                           const ir::eval::FakeAllocator& allocator) {
        return kind == TypeKind::allocator && put_provider(item.at, allocator.provider);
    }

    [[nodiscard]] bool put_provider(std::uint64_t at, std::uint32_t number) {
        put_number(at, kPointerBytes, 0);
        made_.image.providers.push_back({.at = at, .number = number});
        return number < kProviders;
    }

    Types types_;
    Marshalled made_;
    std::vector<Item> left_;  // the next one last, so that objects are in the order of the values
    std::string fault_;       // empty: none
};

// ----- Text -----

// Some text or, between the opening and the closing one, the items inside.
template <typename Item> struct Node {
    std::string open;
    std::vector<Item> inside;
    std::string close;
};

// The text of an item, whose node expand gives, or the first error of expand.
template <typename Item, typename Expand>
[[nodiscard]] Expected<std::string> text_of(Item root, const Expand& expand) {
    std::string text;
    std::vector<std::variant<std::string, Item>> left{std::move(root)};
    while (!left.empty()) {
        const std::variant<std::string, Item> next = std::move(left.back());
        left.pop_back();
        if (const auto* words = std::get_if<std::string>(&next)) {
            text += *words;
            continue;
        }
        Expected<Node<Item>> node = expand(std::get<Item>(next));
        if (!node) {
            return Fault(node.error());
        }
        text += node->open;
        left.push_back(std::move(node->close));
        for (std::size_t at = node->inside.size(); at > 0; --at) {
            left.push_back(std::move(node->inside[at - 1]));
            if (at > 1) {
                left.push_back(std::string{", "});
            }
        }
    }
    return text;
}

[[nodiscard]] std::string quoted_in(std::string_view bytes, std::ptrdiff_t text,
                                    std::uint64_t offset) {
    return std::format("\"{}\" in text {} at {}", bytes, text, offset);
}

[[nodiscard]] std::string view_in(std::uint64_t length, std::ptrdiff_t storage,
                                  std::uint64_t offset) {
    return std::format("view {} in storage {} at {}", length, storage, offset);
}

[[nodiscard]] std::string ref_to(std::ptrdiff_t storage, std::uint64_t offset) {
    return std::format("ref storage {} at {}", storage, offset);
}

// ----- Memory to text -----

// Memory that is to hold a value of the type, or that many of them.
struct Held {
    TypeId type;
    std::uint64_t address{};
    std::optional<std::uint64_t> count = std::nullopt;
};

class Reader {
public:
    Reader(const Types& types, const Marshalled& call, const Dump& dump)
        : types_{&types}, call_{&call}, dump_{&dump} {}

    [[nodiscard]] Expected<std::string> read(const Object& object) const {
        return text_of(Held{.type = object.type,
                            .address = dump_->image_base + object.begin,
                            .count = object.count},
                       [this](const Held& held) { return expand(held); });
    }

private:
    using Made = Expected<Node<Held>>;

    [[nodiscard]] static Made leaf(std::string text) {
        return Node<Held>{.open = std::move(text), .inside = {}, .close = {}};
    }

    // ----- Memory -----

    [[nodiscard]] Expected<View> bytes_at(std::uint64_t address, std::uint64_t length) const {
        std::vector<std::pair<std::uint64_t, View>> all{{dump_->image_base, dump_->image},
                                                        {dump_->program_base, dump_->program}};
        for (const LiveBlock& block : dump_->blocks) {
            all.emplace_back(block.address, block.bytes);
        }
        for (const auto& [base, bytes] : all) {
            if (address >= base && is_within(address - base, length, bytes.size())) {
                return bytes.subspan(size(address - base), size(length));
            }
        }
        return Fault(std::format("0x{:x} leads to nothing", address));
    }

    [[nodiscard]] Expected<std::uint64_t> number_at(std::uint64_t address,
                                                    std::uint64_t length) const {
        return bytes_at(address, length).transform(read_number);
    }

    struct Found {
        std::ptrdiff_t number{};  // among the objects of the role
        std::uint64_t offset{};
    };

    // The storage or text that the address is in or just past.
    [[nodiscard]] std::optional<Found> find(Role role, std::uint64_t address) const {
        std::ptrdiff_t number = 0;
        for (const Object& object : call_->objects) {
            if (object.role != role) {
                continue;
            }
            const std::uint64_t begin = dump_->image_base + object.begin;
            if (address >= begin && address - begin <= object.size) {
                return Found{.number = number, .offset = address - begin};
            }
            ++number;
        }
        return std::nullopt;
    }

    // ----- Values -----

    [[nodiscard]] static Node<Held> node_of(std::string open, std::span<const Part> parts,
                                            std::uint64_t address, std::string close) {
        Node<Held> node{.open = std::move(open), .inside = {}, .close = std::move(close)};
        for (const auto& [type, offset] : parts) {
            node.inside.push_back({.type = type, .address = address + offset});
        }
        return node;
    }

    [[nodiscard]] Made expand(const Held& held) const {
        using enum TypeKind;
        if (held.count) {
            return expand_elements("[", held.type, held.address, *held.count);
        }
        const TypeKind kind = types_->get(held.type).kind;
        if (ir::is_integer(kind)) {
            return expand_integer(held, kind);
        }
        switch (kind) {
            case void_type:
                return leaf("nothing");
            case boolean:
                return expand_bool(held);
            case str:
                return expand_text(held);
            case reference:
                return expand_reference(held);
            case view:
            case view_mut:
                return expand_view(held);
            case file:
                return expand_file(held);
            case vec:
                return expand_vec(held);
            case allocator:
                return expand_allocator(held);
            case array:
            case structure:
                return node_of("[", parts_of(*types_, held.type, 0), held.address, "]");
            case enumeration:
                return expand_enum(held);
            default:
                return Fault("native code has no String yet");
        }
    }

    // The memory of the elements is looked at first, so that a wrong count makes no nodes.
    [[nodiscard]] Made expand_elements(std::string open, TypeId type, std::uint64_t address,
                                       std::uint64_t count) const {
        const std::uint64_t each = types_->size_of(type);
        if (each != 0 && count > std::numeric_limits<std::uint64_t>::max() / each) {
            return Fault(std::format("a view has {} elements", count));
        }
        // Elements of no size take no memory, so nothing else limits their count.
        if (each == 0 && count > kMostEmpty) {
            return Fault(std::format("a view has {} elements", count));
        }
        return bytes_at(address, each * count).transform([&](View /*bytes*/) {
            return node_of(std::move(open), elements_of(*types_, type, count), address, "]");
        });
    }

    [[nodiscard]] Made expand_integer(const Held& held, TypeKind kind) const {
        const unsigned width = ir::bit_width(kind);
        return number_at(held.address, width / 8).and_then([&](std::uint64_t bits) {
            const bool negative = ir::is_signed(kind) && ((bits >> (width - 1)) & 1U) != 0;
            const std::uint64_t all = std::numeric_limits<std::uint64_t>::max() >> (64 - width);
            return leaf(negative ? std::format("-{}", (0 - bits) & all) : std::format("{}", bits));
        });
    }

    [[nodiscard]] Made expand_bool(const Held& held) const {
        return number_at(held.address, 1).and_then([](std::uint64_t byte) -> Made {
            if (byte > 1) {
                return Fault(std::format("a bool is {}", byte));
            }
            return leaf(byte == 1 ? "true" : "false");
        });
    }

    // The pointer and the length of a view or a str.
    struct Range {
        std::uint64_t address{};
        std::uint64_t length{};
    };

    [[nodiscard]] Expected<Range> range_at(std::uint64_t address) const {
        const auto from = number_at(address, kPointerBytes);
        const auto length = number_at(address + kPointerBytes, kPointerBytes);
        if (!from || !length) {
            return Fault(from ? length.error() : from.error());
        }
        return Range{.address = *from, .length = *length};
    }

    // What has no elements may point anywhere, so that is not followed.
    [[nodiscard]] Made expand_text(const Held& held) const {
        const auto range = range_at(held.address);
        if (!range) {
            return Fault(range.error());
        }
        const auto [address, length] = *range;
        const std::optional<Found> found = find(Role::text, address);
        if (length == 0 && !found) {
            return leaf("\"\"");
        }
        return bytes_at(address, length).and_then([&](View bytes) {
            const std::string text =
                bytes |
                std::views::transform([](std::byte byte) { return static_cast<char>(byte); }) |
                std::ranges::to<std::string>();
            return leaf(found ? quoted_in(text, found->number, found->offset)
                              : std::format("\"{}\"", text));
        });
    }

    [[nodiscard]] Made expand_view(const Held& held) const {
        const auto range = range_at(held.address);
        if (!range) {
            return Fault(range.error());
        }
        const auto [address, length] = *range;
        if (const std::optional<Found> found = find(Role::storage, address)) {
            return leaf(view_in(length, found->number, found->offset));
        }
        if (length == 0) {
            return leaf("view []");
        }
        return expand_elements("view [", types_->get(held.type).element, address, length);
    }

    [[nodiscard]] Made expand_reference(const Held& held) const {
        const auto address = number_at(held.address, kPointerBytes);
        if (!address) {
            return Fault(address.error());
        }
        if (const std::optional<Found> found = find(Role::storage, *address)) {
            return leaf(ref_to(found->number, found->offset));
        }
        const std::array to{Part{.type = types_->get(held.type).element, .offset = 0}};
        return node_of("ref ", to, *address, "");
    }

    [[nodiscard]] Made expand_file(const Held& held) const {
        const auto address = number_at(held.address, kPointerBytes);
        if (!address) {
            return Fault(address.error());
        }
        return bytes_at(*address, sizeof(FileRecord)).and_then([](View bytes) -> Made {
            std::array<std::byte, sizeof(FileRecord)> raw{};
            std::ranges::copy(bytes, raw.begin());
            const auto record = std::bit_cast<FileRecord>(raw);
            if (record.name_length > record.name.size()) {
                return Fault("a File leads to no file of the scripted runtime");
            }
            return leaf(std::format("file {} {}", record.resource,
                                    std::string_view{record.name}.substr(0, record.name_length)));
        });
    }

    [[nodiscard]] Expected<std::uint32_t> provider_at(std::uint64_t address) const {
        return number_at(address, kPointerBytes)
            .and_then([this](std::uint64_t to) -> Expected<std::uint32_t> {
                const auto found = std::ranges::find(dump_->providers, to);
                if (found == dump_->providers.end()) {
                    return Fault("an Allocator is no provider");
                }
                return static_cast<std::uint32_t>(found - dump_->providers.begin());
            });
    }

    [[nodiscard]] Made expand_allocator(const Held& held) const {
        return provider_at(held.address).and_then([](std::uint32_t provider) {
            return leaf(std::format("allocator {}", provider));
        });
    }

    // A Vec owns a block of exactly its capacity, or none where that takes no memory.
    [[nodiscard]] Made expand_vec(const Held& held) const {
        const auto data = number_at(held.address, kPointerBytes);
        const auto length = number_at(held.address + kVecLength, kPointerBytes);
        const auto capacity = number_at(held.address + kVecCapacity, kPointerBytes);
        const auto provider = provider_at(held.address + kVecProvider);
        if (!data || !length || !capacity) {
            return Fault("a Vec is cut off");
        }
        if (!provider) {
            return Fault(provider.error());
        }
        if (*length > *capacity) {
            return Fault(std::format("a Vec has {} elements and room for {}", *length, *capacity));
        }
        const TypeId element = types_->get(held.type).element;
        const std::uint64_t each = types_->size_of(element);
        const bool has_block = *data != 0;
        const bool is_right =
            has_block ? std::ranges::any_of(dump_->blocks,
                                            [&](const LiveBlock& block) {
                                                return block.address == *data && each != 0 &&
                                                       block.bytes.size() / each == *capacity &&
                                                       block.bytes.size() % each == 0;
                                            })
                      : each == 0 || *capacity == 0;
        if (!is_right) {
            return Fault("a Vec leads to no block of its size");
        }
        if (each == 0 && *length > kMostEmpty) {
            return Fault(std::format("a Vec has {} elements", *length));
        }
        return node_of("vec [", elements_of(*types_, element, *length), *data,
                       std::format("] capacity {} provider {}", *capacity, *provider));
    }

    [[nodiscard]] Made expand_enum(const Held& held) const {
        const ir::EnumId id = types_->get(held.type).enumeration;
        return number_at(held.address, types_->layouts().tag_bytes(id))
            .and_then([&](std::uint64_t tag) -> Made {
                const ir::Enum& of = types_->module().enums[id.index];
                if (tag >= of.cases.size()) {
                    return Fault(std::format("{} has no case {}", of.name, tag));
                }
                const auto parts = parts_of(*types_, held.type, static_cast<std::uint32_t>(tag));
                return parts.empty()
                           ? leaf(std::format("case {}", tag))
                           : node_of(std::format("case {}(", tag), parts, held.address, ")");
            });
    }

    const Types* types_;
    const Marshalled* call_;
    const Dump* dump_;
};

// The run may write to the result and the storages, and to nothing else of the image.
[[nodiscard]] std::optional<std::uint64_t> first_stray_write(const Marshalled& call,
                                                             const Dump& dump) {
    Image before = call.image;
    relocate(before, dump.image_base);
    write_pointers(before, dump.providers, dump.adopted);
    Bytes after = dump.image;
    for (const Object& object : call.objects) {
        if (object.role == Role::result || object.role == Role::storage) {
            const View own = View{before.bytes}.subspan(size(object.begin), size(object.size));
            std::ranges::copy(own, std::span{after}.subspan(size(object.begin)).begin());
        }
    }
    const auto [was, is] = std::ranges::mismatch(before.bytes, after);
    if (was == before.bytes.end() && is == after.end()) {
        return std::nullopt;
    }
    return static_cast<std::uint64_t>(was - before.bytes.begin());
}

// ----- Values to text -----

class Describer {
public:
    Describer(const Types& types, const Marshalled& call) : types_{&types}, call_{&call} {}

    [[nodiscard]] std::string describe(const Value& value) const {
        return text_of(&value, [this](const Value* each) { return expand(*each); }).value();
    }

private:
    using Item = const Value*;
    using Made = Expected<Node<Item>>;

    [[nodiscard]] static Node<Item> leaf(std::string text) {
        return {.open = std::move(text), .inside = {}, .close = {}};
    }

    [[nodiscard]] static Node<Item> node_of(std::string open, std::span<const Value> values,
                                            std::string close) {
        Node<Item> node{.open = std::move(open), .inside = {}, .close = std::move(close)};
        for (const Value& value : values) {
            node.inside.push_back(&value);
        }
        return node;
    }

    // Of the storages of the caller; none for any other, such as a global.
    [[nodiscard]] std::optional<std::ptrdiff_t> number_of(const ir::eval::Location& at) const {
        const auto known = std::ranges::find(call_->storages, at.storage);
        return known != call_->storages.end() ? std::optional{known - call_->storages.begin()}
                                              : std::nullopt;
    }

    [[nodiscard]] const Object& object(std::ptrdiff_t storage) const {
        auto of_storages = call_->objects | std::views::filter([](const Object& each) {
                               return each.role == Role::storage;
                           });
        return *std::ranges::next(of_storages.begin(), storage);
    }

    // Whether what is at the location is, or is inside, a Vec, whose elements are in a block.
    [[nodiscard]] bool is_in_vec(const Object& object, const ir::eval::Location& at) const {
        TypeId type = object.type;
        std::span<const ir::eval::PathStep> path{at.path};
        if (object.count && !path.empty()) {
            path = path.subspan(1);
        }
        for (const ir::eval::PathStep& step : path) {
            if (types_->get(type).kind == TypeKind::vec) {
                return true;
            }
            const std::uint32_t of_case = step.payload ? step.payload->case_index : 0;
            type = parts_of(*types_, type, of_case)[size(step.index)].type;
        }
        return types_->get(type).kind == TypeKind::vec;
    }

    // The type at the location, and how far into its storage it is, in bytes.
    [[nodiscard]] Part part_at(const Object& object, const ir::eval::Location& at) const {
        Part part{.type = object.type, .offset = 0};
        std::span<const ir::eval::PathStep> path{at.path};
        if (object.count && !path.empty()) {
            part.offset = path.front().index * types_->size_of(object.type);
            path = path.subspan(1);
        }
        for (const ir::eval::PathStep& step : path) {
            const std::uint32_t of_case = step.payload ? step.payload->case_index : 0;
            const Part next = parts_of(*types_, part.type, of_case)[size(step.index)];
            part = {.type = next.type, .offset = part.offset + next.offset};
        }
        return part;
    }

    // The value at the location; a null pointer where the storage no longer has it.
    [[nodiscard]] static const Value* value_at(const ir::eval::Location& at) {
        const Value* value = &at.storage->value;
        for (const ir::eval::PathStep& step : at.path) {
            const std::span<const Value> parts = ir::eval::parts_of(*value);
            if (step.index >= parts.size()) {
                return nullptr;
            }
            value = &parts[size(step.index)];
        }
        return value;
    }

    [[nodiscard]] Made expand(const Value& value) const {
        return std::visit([this](const auto& data) { return this->expand(data); }, value.data);
    }

    [[nodiscard]] static Node<Item> expand(std::monostate /*none*/) { return leaf("nothing"); }

    [[nodiscard]] static Node<Item> expand(const ir::eval::Number& number) {
        return leaf(std::format("{}{}", number.negative ? "-" : "", number.magnitude));
    }

    [[nodiscard]] static Node<Item> expand(bool flag) { return leaf(flag ? "true" : "false"); }

    [[nodiscard]] Node<Item> expand(const ir::eval::Text& text) const {
        const auto known = std::ranges::find(call_->texts, text.bytes);
        if (known == call_->texts.end()) {
            return leaf(std::format("\"{}\"", ir::eval::bytes_of(text)));
        }
        return leaf(quoted_in(ir::eval::bytes_of(text), known - call_->texts.begin(), text.offset));
    }

    [[nodiscard]] Node<Item> expand(const ir::eval::Reference& reference) const {
        // A Vec itself is found in the storage; what is inside one is not.
        if (const auto storage = number_of(reference.target);
            storage &&
            (reference.target.path.empty() || !is_in_vec(object(*storage), reference.target))) {
            return leaf(ref_to(*storage, part_at(object(*storage), reference.target).offset));
        }
        const Value* const to = value_at(reference.target);
        return to == nullptr ? leaf("ref to nothing") : node_of("ref ", std::span{to, 1}, "");
    }

    [[nodiscard]] Node<Item> expand(const ir::eval::Window& window) const {
        if (const auto storage = number_of(window.base);
            storage && !is_in_vec(object(*storage), window.base)) {
            const Object& from = object(*storage);
            const Part base = part_at(from, window.base);
            const bool is_elements = from.count.has_value() && window.base.path.empty();
            const TypeId element = is_elements ? base.type : types_->get(base.type).element;
            return leaf(view_in(window.length, *storage,
                                base.offset + (window.offset * types_->size_of(element))));
        }
        const Value* const base = value_at(window.base);
        const std::span<const Value> all =
            base == nullptr ? std::span<const Value>{} : ir::eval::parts_of(*base);
        if (!is_within(window.offset, window.length, all.size())) {
            return leaf("view of nothing");
        }
        return node_of("view [", all.subspan(size(window.offset), size(window.length)), "]");
    }

    [[nodiscard]] static Node<Item> expand(const ir::eval::Parts& parts) {
        return node_of("[", parts.values, "]");
    }

    [[nodiscard]] static Node<Item> expand(const ir::eval::Chosen& chosen) {
        if (!chosen.set) {
            return leaf("nothing");
        }
        std::string name = std::format("case {}", chosen.case_index);
        return chosen.payloads.empty() ? leaf(std::move(name))
                                       : node_of(std::move(name) + "(", chosen.payloads, ")");
    }

    [[nodiscard]] static Node<Item> expand(const ir::eval::FakeFile& file) {
        return leaf(std::format("file {} {}", file.resource, file.name));
    }

    [[nodiscard]] static Node<Item> expand(const ir::eval::FakeString& /*string*/) {
        return leaf("a String");
    }

    [[nodiscard]] static Node<Item> expand(const ir::eval::FakeVec& vec) {
        return node_of("vec [", vec.elements,
                       std::format("] capacity {} provider {}", vec.capacity, vec.provider));
    }

    [[nodiscard]] static Node<Item> expand(const ir::eval::FakeAllocator& allocator) {
        return leaf(std::format("allocator {}", allocator.provider));
    }

    const Types* types_;
    const Marshalled* call_;
};

}  // namespace

std::vector<std::byte> encode(const Image& image) {
    Bytes bytes;
    add_bytes(bytes, image.bytes);
    add_number(bytes, image.relocations.size());
    for (const auto& [at, target] : image.relocations) {
        add_number(bytes, at);
        add_number(bytes, target);
    }
    add_number(bytes, image.arguments.size());
    for (const std::uint64_t argument : image.arguments) {
        add_number(bytes, argument);
    }
    add_number(bytes, image.result);
    add_number(bytes, image.providers.size());
    for (const auto& [at, number] : image.providers) {
        add_number(bytes, at);
        add_number(bytes, number);
    }
    add_number(bytes, image.blocks.size());
    for (const BlockUse& block : image.blocks) {
        for (const std::uint64_t word :
             {block.at, block.begin, block.size, std::uint64_t{block.number},
              std::uint64_t{block.provider}, std::uint64_t{block.align}}) {
            add_number(bytes, word);
        }
    }
    return bytes;
}

std::vector<std::byte> encode(const Dump& dump) {
    Bytes bytes;
    add_number(bytes, dump.image_base);
    add_number(bytes, dump.program_base);
    add_bytes(bytes, dump.image);
    add_bytes(bytes, dump.program);
    for (const std::uint64_t provider : dump.providers) {
        add_number(bytes, provider);
    }
    add_number(bytes, dump.adopted.size());
    for (const std::uint64_t block : dump.adopted) {
        add_number(bytes, block);
    }
    add_number(bytes, dump.blocks.size());
    for (const LiveBlock& block : dump.blocks) {
        add_number(bytes, block.address);
        add_bytes(bytes, block.bytes);
    }
    return bytes;
}

std::expected<Image, std::string> decode_image(std::span<const std::byte> bytes) {
    Input input{bytes};
    Image image{.bytes = input.bytes(), .relocations = {}, .arguments = {}};
    for (std::uint64_t left = input.count(2 * kPointerBytes); left > 0; --left) {
        const std::uint64_t at = input.number();
        image.relocations.push_back({.at = at, .target = input.number()});
    }
    for (std::uint64_t left = input.count(kPointerBytes); left > 0; --left) {
        image.arguments.push_back(input.number());
    }
    image.result = input.number();
    for (std::uint64_t left = input.count(2 * kPointerBytes); left > 0; --left) {
        const std::uint64_t at = input.number();
        image.providers.push_back({.at = at, .number = static_cast<std::uint32_t>(input.number())});
    }
    for (std::uint64_t left = input.count(6 * kPointerBytes); left > 0; --left) {
        BlockUse block{.at = input.number()};
        block.begin = input.number();
        block.size = input.number();
        block.number = static_cast<std::uint32_t>(input.number());
        block.provider = static_cast<std::uint32_t>(input.number());
        block.align = static_cast<std::uint32_t>(input.number());
        image.blocks.push_back(block);
    }
    const std::uint64_t whole = image.bytes.size();
    const auto is_inside = [whole](std::uint64_t offset) { return offset <= whole; };
    if (!input.is_all_read() || !is_inside(image.result) ||
        !std::ranges::all_of(image.arguments, is_inside) ||
        !std::ranges::all_of(image.relocations,
                             [&](const Relocation& each) {
                                 return is_within(each.at, kPointerBytes, whole) &&
                                        is_inside(each.target);
                             }) ||
        !std::ranges::all_of(image.providers,
                             [&](const ProviderUse& each) {
                                 return is_within(each.at, kPointerBytes, whole) &&
                                        each.number < kProviders;
                             }) ||
        !std::ranges::all_of(image.blocks, [&](const BlockUse& each) {
            return is_within(each.at, kPointerBytes, whole) &&
                   is_within(each.begin, each.size, whole) && each.provider < kProviders;
        })) {
        return Fault("the file of the image is damaged");
    }
    return image;
}

std::expected<Dump, std::string> decode_dump(std::span<const std::byte> bytes) {
    Input input{bytes};
    const std::uint64_t image_base = input.number();
    const std::uint64_t program_base = input.number();
    Bytes image = input.bytes();
    Dump dump{.image_base = image_base,
              .program_base = program_base,
              .image = std::move(image),
              .program = input.bytes()};
    for (std::uint64_t& provider : dump.providers) {
        provider = input.number();
    }
    for (std::uint64_t left = input.count(kPointerBytes); left > 0; --left) {
        dump.adopted.push_back(input.number());
    }
    for (std::uint64_t left = input.count(2 * kPointerBytes); left > 0; --left) {
        const std::uint64_t address = input.number();
        dump.blocks.push_back({.address = address, .bytes = input.bytes()});
    }
    if (!input.is_all_read()) {
        return Fault("the file of the memory is damaged");
    }
    return dump;
}

void relocate(Image& image, std::uint64_t base) {
    for (const auto& [at, target] : image.relocations) {
        write_number(std::span{image.bytes}.subspan(size(at), size(kPointerBytes)), base + target);
    }
}

void write_pointers(Image& image, std::span<const std::uint64_t, kProviders> providers,
                    std::span<const std::uint64_t> blocks) {
    const auto put = [&image](std::uint64_t at, std::uint64_t address) {
        write_number(std::span{image.bytes}.subspan(size(at), size(kPointerBytes)), address);
    };
    for (const auto& [at, number] : image.providers) {
        put(at, providers[number]);
    }
    for (const auto& [block, address] : std::views::zip(image.blocks, blocks)) {
        put(block.at, address);
    }
}

std::expected<Marshalled, std::string> marshal(const ir::Module& module,
                                               const ir::Function& function,
                                               std::span<const ir::eval::Value> arguments) {
    return Marshaller{module}.run(function, arguments);
}

std::expected<Left, std::string> read_back(const ir::Module& module, const Marshalled& call,
                                           const Dump& dump) {
    if (dump.image.size() != call.image.bytes.size()) {
        return Fault("the image has another size after the run");
    }
    if (const std::optional<std::uint64_t> at = first_stray_write(call, dump)) {
        return Fault(std::format(
            "the run wrote outside the result and the storages, at byte {} of the image", *at));
    }
    const Types types{module};
    const Reader reader{types, call, dump};
    Left left;
    for (const Object& object : call.objects) {
        if (object.role != Role::result && object.role != Role::storage) {
            continue;
        }
        Expected<std::string> text = reader.read(object);
        if (!text) {
            return Fault(text.error());
        }
        if (object.role == Role::result) {
            left.result = *std::move(text);
        } else {
            left.storage.push_back(*std::move(text));
        }
    }
    return left;
}

Left describe(const ir::Module& module, const Marshalled& call, const ir::eval::Value& result) {
    const Types types{module};
    const Describer describer{types, call};
    Left left{.result = describer.describe(result), .storage = {}};
    for (const std::shared_ptr<ir::eval::Storage>& storage : call.storages) {
        left.storage.push_back(describer.describe(storage->value));
    }
    return left;
}

}  // namespace nex::native
