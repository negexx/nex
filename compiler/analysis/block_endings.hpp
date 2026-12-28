// Whether a path reaches the end of a block, which asks nothing of the types. Internal to
// nex_analysis.
#pragma once

#include "frontend/syntax.hpp"
#include "names/resolution.hpp"

#include <functional>
#include <optional>
#include <vector>

namespace nex::analysis::detail {

struct Context;

// It refers to the context, which must outlive it.
class BlockEndings {
public:
    explicit BlockEndings(const Context& context);

    // False where every way through the block ends in return or throw: a block with such a
    // statement, an if with an else or a match statement whose branches all do. A for can be
    // passed. Found once for each statement. The patterns of the matches in the block are typed by
    // then, as an arm that no value reaches does not count (Context::unreached_arms).
    [[nodiscard]] bool completes(names::ModuleId module, StmtId block);

private:
    std::reference_wrapper<const Context> context_;
    std::vector<std::vector<std::optional<bool>>> known_;  // by module and StmtId
};

}  // namespace nex::analysis::detail
