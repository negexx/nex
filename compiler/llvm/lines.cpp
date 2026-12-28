#include "llvm/lines.hpp"

#include "support/source_map.hpp"

#include <llvm/ADT/ArrayRef.h>
#include <llvm/BinaryFormat/Dwarf.h>
#include <llvm/IR/DIBuilder.h>
#include <llvm/IR/DebugInfoMetadata.h>
#include <llvm/IR/DebugLoc.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Metadata.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/JSON.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace nex::native {
namespace {

// CodeView has UTF-8. The name of a file on its own comes from an argument, which on Windows is in
// the active code page, and the filesystem library converts from that.
[[nodiscard]] std::string as_utf8(std::string_view path) {
    if (llvm::json::isUTF8(path)) {
        return std::string{path};
    }
    const std::u8string converted = std::filesystem::path{path}.u8string();
    return std::string{converted.begin(), converted.end()};
}

}  // namespace

LineTables::LineTables(llvm::Module& out, const SourceMap& sources, std::string_view path_prefix)
    : sources_{&sources}, path_prefix_{path_prefix}, builder_{out} {
    out.addModuleFlag(llvm::Module::Warning, "CodeView", 1);
    out.addModuleFlag(llvm::Module::Warning, "Debug Info Version", llvm::DEBUG_METADATA_VERSION);
    // CodeView has no code for Nex. The language only tells a debugger how to read expressions.
    builder_.createCompileUnit(llvm::DISourceLanguageName{llvm::dwarf::DW_LANG_C},
                               builder_.createFile("nex", "."), "nex", false, "", 0, "",
                               llvm::DICompileUnit::LineTablesOnly);
}

llvm::DIFile* LineTables::file(FileId id) {
    llvm::DIFile*& known = files_[id];
    if (known == nullptr) {
        std::string_view shown = sources_->path(id).value_or("");
        if (shown.starts_with(path_prefix_)) {
            shown.remove_prefix(path_prefix_.size());
        }
        known = builder_.createFile(as_utf8(shown), ".");
    }
    return known;
}

llvm::DISubprogram* LineTables::describe(llvm::Function& function, std::string_view name,
                                         Span span) {
    const auto begin = sources_->locate(span.file, span.begin);
    if (!begin) {
        return nullptr;
    }
    llvm::DIFile* const source = file(span.file);
    const auto line = static_cast<unsigned>(begin->line);
    llvm::DISubprogram* const made =
        builder_.createFunction(source, name, function.getName(), source, line,
                                builder_.createSubroutineType(builder_.getOrCreateTypeArray({})),
                                line, llvm::DINode::FlagZero, llvm::DISubprogram::SPFlagDefinition);
    function.setSubprogram(made);
    return made;
}

llvm::DebugLoc LineTables::at(llvm::DISubprogram* scope, Span span) const {
    if (scope == nullptr) {
        return {};
    }
    const auto begin = sources_->locate(span.file, span.begin);
    const std::uint64_t line = begin ? begin->line : 0;
    const std::uint64_t column = begin ? begin->column : 0;
    return llvm::DILocation::get(scope->getContext(), static_cast<unsigned>(line),
                                 static_cast<unsigned>(column), scope);
}

void LineTables::finish() { builder_.finalize(); }

}  // namespace nex::native
