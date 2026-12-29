// The line tables of a debug build, which LLVM writes as CodeView: each Nex function is a
// subprogram, and each of its instructions has the line and column of its source. There are no
// variables and no types. A source is named by its path as a trap shows it, from the folder ".",
// so that the folder of the package is in no object. Internal to nex_llvm.
#pragma once

#include "support/source_map.hpp"

#include <llvm/IR/DIBuilder.h>
#include <llvm/IR/DebugLoc.h>

#include <map>
#include <string_view>

namespace llvm {
class DIFile;
class DISubprogram;
class Function;
class Module;
}  // namespace llvm

namespace nex::native {

class LineTables {
public:
    // The sources and the prefix, which is cut from their paths, outlive this.
    LineTables(llvm::Module& out, const SourceMap& sources, std::string_view path_prefix);

    // Gives the function, which has this name and source in Nex, its subprogram. Null, and no
    // subprogram, where the span is of no source.
    [[nodiscard]] llvm::DISubprogram* describe(llvm::Function& function, std::string_view name,
                                               Span span);

    // The location of code that is in the subprogram and comes from the span: none where there is
    // no subprogram, and line 0 where the span is of no source.
    [[nodiscard]] llvm::DebugLoc at(llvm::DISubprogram* scope, Span span) const;

    // Comes after the last subprogram.
    void finish();

private:
    [[nodiscard]] llvm::DIFile* file(FileId id);

    const SourceMap* sources_;
    std::string_view path_prefix_;
    llvm::DIBuilder builder_;
    std::map<FileId, llvm::DIFile*> files_;
};

}  // namespace nex::native
