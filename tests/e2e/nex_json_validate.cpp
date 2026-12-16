// Validates a JSON document against a JSON Schema. The end-to-end tests run it on the output of
// nex check --json. Usage: nex_json_validate [--expect-invalid] <schema.json> <document.json>.
// Each schema error is printed to standard error.
// Exit status without --expect-invalid: 0 when the document conforms, 1 when it does not or a file
// cannot be read or parsed, 2 for a usage error.
// With --expect-invalid, for the negative controls: 0 only when both files were read and parsed and
// the schema reports at least one error, 1 when a file cannot be read or parsed or the document
// conforms, 2 for a usage error.
#include <nlohmann/json-schema.hpp>
#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <ios>
#include <optional>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace {

// The exit status, as the comment at the top of the file describes it.
enum class ExitStatus : int { pass = 0, fail = 1, usage = 2 };

// Prints each error that the validator reports, and counts them.
class PrintingErrors final : public nlohmann::json_schema::basic_error_handler {
public:
    void error(const nlohmann::json_pointer<std::string>& pointer,
               const nlohmann::json& /*instance*/, const std::string& message) override {
        std::println(stderr, "{}: {}", pointer.to_string(), message);
        ++count_;
    }

    [[nodiscard]] std::size_t count() const noexcept { return count_; }

private:
    std::size_t count_ = 0;
};

// The JSON in a file, or nullopt when the file cannot be read or is not JSON.
[[nodiscard]] std::optional<nlohmann::json> read_json(std::string_view path) {
    std::ifstream input{std::filesystem::path{path}, std::ios::binary};
    if (!input.is_open()) {
        return std::nullopt;
    }
    nlohmann::json document = nlohmann::json::parse(input, nullptr, false);
    if (document.is_discarded()) {
        return std::nullopt;
    }
    // Explicit in_place: GCC finds nlohmann::json convertible to optional in two ways when the
    // value is returned directly, and that is an error under -Werror.
    return std::optional<nlohmann::json>{std::in_place, std::move(document)};
}

// True for the --expect-invalid option.
constexpr bool is_expect_invalid(std::string_view argument) noexcept {
    return argument == "--expect-invalid";
}

}  // namespace

int main(int argc, char** argv) {
    try {
        const std::span<char*> arguments{argv, static_cast<std::size_t>(argc)};
        const bool expect_invalid = arguments.size() == 4U && is_expect_invalid(arguments[1]);
        // The arguments are "<schema> <document>", or the same after --expect-invalid. The files
        // are the last two, so the option is a usage error anywhere else, even as a file name.
        const bool form_ok = arguments.size() == 3U || expect_invalid;
        const bool option_as_file =
            form_ok && std::ranges::any_of(arguments.last(2U), is_expect_invalid);
        if (!form_ok || option_as_file) {
            std::println(
                stderr,
                "usage: nex_json_validate [--expect-invalid] <schema.json> <document.json>");
            return std::to_underlying(ExitStatus::usage);
        }
        const std::span<char*> files = arguments.last(2U);
        const std::optional<nlohmann::json> schema = read_json(files[0]);
        const std::optional<nlohmann::json> document = read_json(files[1]);
        if (!schema || !document) {
            std::println(stderr,
                         "nex_json_validate: cannot read or parse the schema or the document");
            return std::to_underlying(ExitStatus::fail);
        }
        nlohmann::json_schema::json_validator validator;
        validator.set_root_schema(*schema);
        PrintingErrors errors;
        static_cast<void>(validator.validate(*document, errors));
        const bool valid = errors.count() == 0;
        if (expect_invalid && valid) {
            std::println(stderr, "nex_json_validate: the document is valid, an invalid one was "
                                 "expected");
        }
        return std::to_underlying(valid == expect_invalid ? ExitStatus::fail : ExitStatus::pass);
    } catch (const std::exception& error) {
        // Written in pieces: formatting a message inside a handler could itself throw.
        std::fputs("nex_json_validate: ", stderr);
        std::fputs(error.what(), stderr);
        std::fputc('\n', stderr);
        return std::to_underlying(ExitStatus::fail);
    }
}
