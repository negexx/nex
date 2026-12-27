// Emits a hand-built checked addition, which add_host.c calls:
//
//   emit_add object <file>        writes the object file
//   emit_add assembly | llvm-ir   prints that form
//   emit_add subtraction          tries an operator that is not lowered yet
//   emit_add fatal                meets a fatal error inside LLVM
#include "ir/ir.hpp"
#include "ir_fixture.hpp"
#include "llvm/native.hpp"
#include "support/source_map.hpp"

#include <llvm/Support/ErrorHandling.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <fstream>
#include <ios>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nex::native {
namespace {

// Line 2, columns 12 to 17 hold the addition.
constexpr std::string_view kSource = "fn add(a: i32, b: i32) -> i32 {\n"
                                     "    return a + b\n"
                                     "}\n";
constexpr std::string_view kSum = "a + b";

using Emitted = std::expected<std::vector<std::byte>, std::string>;

// fn demo.add(a: i32, b: i32) -> i32, with the operator in place of the addition.
[[nodiscard]] Emitted emit_binary(ir::BinaryOp op, Form form) {
    SourceMap sources;
    const auto file = sources.add("C:/work/demo/add.nex", std::string(kSource));
    if (!file) {
        return std::unexpected(std::string(to_string(file.error())));
    }
    ir::fixture::Builder b;
    const ir::TypeId i32 = b.type(ir::TypeKind::i32);
    const ir::FunctionId add = b.function("demo.add", i32);
    const ir::SlotId lhs = b.slot(add, i32, "a");
    const ir::SlotId rhs = b.slot(add, i32, "b");
    const ir::SlotId result = b.slot(add, i32);
    b.get(add).parameters = {lhs, rhs};
    b.get(add).result = result;
    const ir::BlockId body = b.block(add);
    b.emit(add, body, ir::Binary{.op = op, .dst = result, .lhs = lhs, .rhs = rhs});
    b.end(add, body, ir::Return{});
    const auto begin = static_cast<std::uint32_t>(kSource.find(kSum));
    b.get(add).blocks[body.index].instructions.back().span = {
        .file = *file, .begin = begin, .end = begin + static_cast<std::uint32_t>(kSum.size())};
    if (const std::vector<ir::Problem> problems = ir::verify(b.module()); !problems.empty()) {
        return std::unexpected("the test module does not verify: " + problems.front().message);
    }
    return emit(b.module(), sources,
                {.profile = Profile::debug, .form = form, .path_prefix = "C:/work/", .probes = {}});
}

[[nodiscard]] std::string text_of(std::span<const std::byte> bytes) {
    std::string text;
    text.reserve(bytes.size());
    for (const std::byte byte : bytes) {
        text.push_back(static_cast<char>(byte));
    }
    return text;
}

[[nodiscard]] Emitted emit_mode(std::string_view mode) {
    if (mode == "assembly") {
        return emit_binary(ir::BinaryOp::add, Form::assembly);
    }
    if (mode == "llvm-ir") {
        return emit_binary(ir::BinaryOp::add, Form::llvm_ir);
    }
    if (mode == "subtraction") {
        return emit_binary(ir::BinaryOp::sub, Form::object);
    }
    return emit_binary(ir::BinaryOp::add, Form::object);
}

[[nodiscard]] int run(std::span<char* const> arguments) {
    if (arguments.size() < 2) {
        std::println(stderr, "usage: emit_add <mode> [<file>]");
        return 2;
    }
    const std::string_view mode = arguments[1];
    const Emitted emitted = emit_mode(mode);
    if (!emitted) {
        std::println(stderr, "emit_add: {}", emitted.error());
        return 1;
    }
    if (mode == "fatal") {
        llvm::report_fatal_error("a fault made by the test");
    }
    if (arguments.size() == 2) {
        std::print("{}", text_of(*emitted));
        return 0;
    }
    std::ofstream file(arguments[2], std::ios::binary);
    file << text_of(*emitted);
    file.close();
    return file ? 0 : 1;
}

}  // namespace
}  // namespace nex::native

int main(int argc, char** argv) {
    return nex::native::run(std::span(argv, static_cast<std::size_t>(argc)));
}
