// Packages that fail one lookup many times, and what the resolver kept of those failures before it
// ordered its diagnostics (slice 4 corrective work, A3). A repeated NX0301 can keep only one
// diagnostic, so the tests that use these measure what is retained, in reports and in bytes of
// message, and not the time or the memory of the process: a message built for every repeat, which
// was quadratic when the name in it is long, would fail them whatever the machine.
#pragma once

#include "names/bodies.hpp"
#include "names/collect.hpp"
#include "names/context.hpp"
#include "names/cycles.hpp"
#include "names/imports.hpp"
#include "names/report_list.hpp"
#include "names/signatures.hpp"
#include "names_fixture.hpp"
#include "support/diagnostic.hpp"

#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace names_diagnostic_work {

namespace detail = nex::names::detail;

using names_fixture::Checked;

// What the resolver holds when every stage is done and the diagnostics are not yet ordered. The
// stages are those of nex::names::resolve (resolve.cpp), in its order and up to finish: a change to
// the stages there is a change here.
struct Retained {
    std::size_t reports{};        // the diagnostics, formatted or not
    std::size_t message_bytes{};  // the text of the ones that are formatted
};

[[nodiscard]] inline Retained retained(const Checked& checked) {
    detail::Context context = detail::make_context(checked.map, checked.package);
    detail::collect_declarations(context);
    detail::resolve_imports(context);
    detail::report_cycles(context);
    detail::resolve_signatures(context);
    detail::resolve_signature_lengths(context);
    if (!detail::has_signature_error(context)) {
        detail::resolve_bodies(context);
    }
    Retained all{.reports = context.reports.size(), .message_bytes = 0};
    for (const detail::Report& report : context.reports) {
        if (const auto* formatted = std::get_if<nex::Diagnostic>(&report.what)) {
            all.message_bytes += formatted->message.size();
        }
    }
    return all;
}

// A struct whose name has `length` characters, and a function that uses a missing member of a value
// of it `repeats` times.
[[nodiscard]] inline std::string long_receiver(std::size_t length, std::size_t repeats,
                                               std::string_view member = "bad") {
    const std::string name(length, 'A');
    std::string text = std::format("struct {} {{ }}\nfn f(x: {}) {{\n", name, name);
    for (std::size_t index = 0; index < repeats; ++index) {
        text += std::format("    x.{}()\n", member);
    }
    text += "}\n";
    return text;
}

}  // namespace names_diagnostic_work
