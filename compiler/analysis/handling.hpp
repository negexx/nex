// Result handling: every Result is handled on every path that leaves its scope normally or by
// return (slice 5 spec, R10), and a Result has no members (R11). In the body of a generic
// declaration a value of a bare type parameter is handled as a Result would be, and what that
// would report is kept as a condition on the parameter (slice 6, plan decision S9). Internal to
// nex_analysis.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/context.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"

#include <memory>
#include <optional>
#include <span>

namespace nex::analysis::detail {

// A take parameter that holds a value to be handled.
struct Owned {
    names::SymbolId symbol;
    std::optional<TypeRef> condition;  // the bare type parameter it stands for; nullopt: a Result
};

class ResultReader;  // handling.cpp

// Checks the handling in one body after another. Its storage is emptied and kept between them, so a
// body that is no larger than one before it allocates nothing.
class HandlingChecker {
public:
    explicit HandlingChecker(Context& context);
    HandlingChecker(const HandlingChecker&) = delete;
    HandlingChecker(HandlingChecker&&) = delete;
    HandlingChecker& operator=(const HandlingChecker&) = delete;
    HandlingChecker& operator=(HandlingChecker&&) = delete;
    ~HandlingChecker();

    // Checks one body, whose parts are typed. owned: its take parameters that hold a Result, or a
    // value of a conditional parameter. conditional: the generic parameters, sorted, whose values
    // count as results here; where one is dropped, a Drop is added to context.drops and nothing is
    // reported.
    void check(names::ModuleId module, const FnBody& body, std::span<const Owned> owned = {},
               std::span<const TypeRef> conditional = {});

private:
    std::unique_ptr<ResultReader> reader_;
};

// The same for a body that is checked by itself.
void check_handling(Context& context, names::ModuleId module, const FnBody& body,
                    std::span<const Owned> owned = {}, std::span<const TypeRef> conditional = {});

}  // namespace nex::analysis::detail
