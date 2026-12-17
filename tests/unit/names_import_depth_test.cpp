// Long import cycles and long chains of re-exports (slice 4 spec, Constraints): the cycle search
// and the chain walk use no recursion. Slow.
#include "names/name_codes.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <format>
#include <string>
#include <utility>
#include <vector>

namespace {

using names_fixture::check;
using names_fixture::Checked;
using names_fixture::Module;
using names_fixture::Reported;
using names_fixture::reported;

constexpr std::uint32_t kModules = 100'000;

[[nodiscard]] std::string module_name(std::uint32_t index) { return std::format("m{:06}", index); }

}  // namespace

TEST(NamesImportDepth, RingOfOneHundredThousandModulesIsOneNx0304) {
    std::vector<Module> modules;
    modules.reserve(kModules);
    for (std::uint32_t index = 0; index < kModules; ++index) {
        modules.push_back(
            {.path = module_name(index),
             .text = std::format("import {}\n", module_name((index + 1) % kModules))});
    }
    const Checked checked = check(std::move(modules));
    EXPECT_EQ(reported(checked), (std::vector<Reported>{{.code = nex::names::kImportCycle.text(),
                                                         .module = module_name(kModules - 1),
                                                         .line = 1}}));
    ASSERT_EQ(checked.resolution.diagnostics.size(), 1U);
    EXPECT_EQ(checked.resolution.diagnostics.front().related.size(), kModules - 1);
}

TEST(NamesImportDepth, ReExportChainOfOneHundredThousandModulesResolves) {
    std::vector<Module> modules;
    modules.reserve(kModules + 1);
    for (std::uint32_t index = 0; index + 1 < kModules; ++index) {
        modules.push_back({.path = module_name(index),
                           .text = std::format("pub import {}.{{x}}\n", module_name(index + 1))});
    }
    modules.push_back({.path = module_name(kModules - 1), .text = "pub fn x() { }\n"});
    modules.push_back({.path = "main", .text = std::format("import {}.{{x}}\n", module_name(0))});
    const Checked checked = check(std::move(modules));
    EXPECT_EQ(reported(checked), std::vector<Reported>{});

    // "main" sorts after every "m0...".
    ASSERT_EQ(checked.resolution.modules.size(), kModules + 1);
    const nex::names::ModuleResolution& main = checked.resolution.modules.back();
    ASSERT_EQ(main.scope.size(), 1U);
    const auto& binding = nex::names::symbol(checked.resolution, main.scope.front());
    ASSERT_TRUE(binding.target);
    const auto& target = nex::names::symbol(checked.resolution, *binding.target);
    EXPECT_EQ(target.kind, nex::names::SymbolKind::function);
    EXPECT_EQ(target.module, nex::names::ModuleId{.index = kModules - 1});
}
