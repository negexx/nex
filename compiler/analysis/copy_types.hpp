// Whether a type is Copy, and whether an enum has no payload. Internal to nex_analysis.
#pragma once

#include "analysis/analysis.hpp"
#include "names/resolution.hpp"

#include <functional>
#include <map>
#include <optional>
#include <vector>

namespace nex::analysis::detail {

struct Context;

// It refers to the context, which must outlive it.
class CopyTypes {
public:
    explicit CopyTypes(Context& context);
    CopyTypes(const CopyTypes&) = delete;
    CopyTypes(CopyTypes&&) = delete;
    CopyTypes& operator=(const CopyTypes&) = delete;
    CopyTypes& operator=(CopyTypes&&) = delete;
    ~CopyTypes() = default;

    // Reference, Copy types. What is not known here counts as Copy. Iterative.
    [[nodiscard]] bool is_copy(TypeRef type);
    // Whether no case of the enum has a payload. Found once for each enum.
    [[nodiscard]] bool payload_free(names::SymbolId enumeration);

private:
    std::reference_wrapper<Context> context_;
    std::map<TypeRef, bool> copy_;                   // of is_copy
    std::vector<std::optional<bool>> payload_free_;  // by SymbolId, of an enum that was asked about
};

}  // namespace nex::analysis::detail
