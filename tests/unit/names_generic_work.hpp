// Packages of many generic parameters, and the work that the lookup of the generic parameters did
// for them (slice 4 corrective work). The counters of GenericScopes measure what the lookups did,
// so the tests that use these bound the work and not the time: a scan of the generic parameters for
// every name, which was quadratic, or a copy of the scope of a type for every method, would fail
// them whatever the speed of the machine.
#pragma once

#include "names/bodies.hpp"
#include "names/collect.hpp"
#include "names/context.hpp"
#include "names/generic_scope.hpp"
#include "names/imports.hpp"
#include "names/signatures.hpp"
#include "names_fixture.hpp"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace names_generic_work {

namespace detail = nex::names::detail;

using names_fixture::check_one;
using names_fixture::Checked;
using names_fixture::reported;
using Diagnostics = std::vector<names_fixture::Reported>;

// The context after stage 7.
[[nodiscard]] inline detail::Context through_bodies(const Checked& checked) {
    detail::Context context = detail::make_context(checked.map, checked.package);
    detail::collect_declarations(context);
    detail::resolve_imports(context);
    detail::resolve_signatures(context);
    detail::resolve_signature_lengths(context);
    detail::resolve_bodies(context);
    return context;
}

// "T1, T2, ..., Tn" or, with a different prefix and suffix, "a1: u8, ...".
[[nodiscard]] inline std::string list_of(std::size_t count, std::string_view prefix,
                                         std::string_view suffix) {
    std::string text;
    for (std::size_t index = 1; index <= count; ++index) {
        text += std::format("{}{}{}{}", index == 1 ? "" : ", ", prefix, index, suffix);
    }
    return text;
}

// The most names that the bisection of an index of that many names compares.
[[nodiscard]] constexpr std::uint64_t bisection(std::size_t names) noexcept {
    return static_cast<std::uint64_t>(std::bit_width(names));
}

struct Measured {
    detail::GenericWork work;
    std::size_t length_scopes{};
    Diagnostics diagnostics;
};

[[nodiscard]] inline Measured measure(std::string text) {
    const Checked checked = check_one(std::move(text));
    const detail::Context context = through_bodies(checked);
    return Measured{.work = context.tables->generic_scopes.work(),
                    .length_scopes = context.tables->length_scopes.size(),
                    .diagnostics = reported(checked)};
}

// The work of a function with n generic parameters and n parameters of an ordinary type.
[[nodiscard]] inline Measured wide_function(std::size_t count) {
    return measure(
        std::format("fn f<{}>({}) {{ }}\n", list_of(count, "T", ""), list_of(count, "a", ": u8")));
}

// n generic parameters, and 2n parameters of types of the module (a struct and an enum): names that
// no generic parameter has, which the lookup finds in the module after the generics.
[[nodiscard]] inline Measured module_types_in_wide_scope(std::size_t count) {
    std::string parameters;
    for (std::size_t index = 1; index <= count; ++index) {
        parameters += std::format("{}p{}: Point, k{}: Kind", index == 1 ? "" : ", ", index, index);
    }
    return measure(std::format("struct Point {{ }}\nenum Kind {{ a }}\nfn f<{}>({}) {{ }}\n",
                               list_of(count, "T", ""), parameters));
}

// The same inside a struct of n generic parameters with m methods, which have the same parameters.
[[nodiscard]] inline Measured module_types_in_wide_struct(std::size_t generics,
                                                          std::size_t methods) {
    std::string text = std::format("struct Point {{ }}\nenum Kind {{ a }}\nstruct S<{}> {{\n",
                                   list_of(generics, "T", ""));
    for (std::size_t index = 1; index <= methods; ++index) {
        text += std::format("    fn m{}(p: Point, k: Kind, v: View<u8>) {{ }}\n", index);
    }
    text += "}\n";
    return measure(std::move(text));
}

[[nodiscard]] inline Measured earliest_generic(std::size_t count) {
    return measure(std::format("fn f<{}>({}) {{ }}\n", list_of(count, "T", ""),
                               list_of(count, "a", ": Option<T1>")));
}

// n generic parameters in the signature, and n array lengths that name one in a signature.
[[nodiscard]] inline Measured wide_lengths(std::size_t count) {
    return measure(std::format("fn f<{}>({}) {{ }}\n", list_of(count, "T", ""),
                               list_of(count, "a", ": [u8; T1.size]")));
}

[[nodiscard]] inline Measured wide_body(std::size_t count) {
    std::string body;
    for (std::size_t index = 0; index < count; ++index) {
        body += std::format("    T{}.make()\n", count - index);
    }
    return measure(std::format("fn f<{}>() {{\n{}}}\n", list_of(count, "T", ""), body));
}

// A struct of n generic parameters with m methods that have an array type, each with k generic
// parameters of its own when k is not 0.
[[nodiscard]] inline Measured wide_struct(std::size_t generics, std::size_t methods,
                                          std::size_t own) {
    std::string text = std::format("struct S<{}> {{\n", list_of(generics, "T", ""));
    for (std::size_t index = 1; index <= methods; ++index) {
        const std::string method_generics =
            own == 0 ? "" : std::format("<{}>", list_of(own, "U", ""));
        text += std::format("    fn m{}{}(a: [T1; 4], b: [T{}; 4]) {{ }}\n", index, method_generics,
                            generics);
    }
    text += "}\n";
    return measure(std::move(text));
}

}  // namespace names_generic_work
