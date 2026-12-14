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

#include <cstddef>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <ios>
#include <optional>
#include <print>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

namespace {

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
    const std::ifstream input{std::filesystem::path{path}, std::ios::binary};
    if (!input.is_open()) {
        return std::nullopt;
    }
    std::ostringstream text;
    text << input.rdbuf();
    nlohmann::json document = nlohmann::json::parse(text.view(), nullptr, false);
    if (document.is_discarded()) {
        return std::nullopt;
    }
    // Explicit in_place: GCC finds nlohmann::json convertible to optional in two ways when the
    // value is returned directly, and that is an error under -Werror.
    return std::optional<nlohmann::json>{std::in_place, std::move(document)};
}

}  // namespace

int main(int argc, char** argv) {
    try {
        const std::span<char*> arguments{argv, static_cast<std::size_t>(argc)};
        const bool expect_invalid =
            arguments.size() == 4U && std::string_view{arguments[1]} == "--expect-invalid";
        if (arguments.size() != 3U && !expect_invalid) {
            std::println(
                stderr,
                "usage: nex_json_validate [--expect-invalid] <schema.json> <document.json>");
            return 2;
        }
        const std::span<char*> files = arguments.last(2U);
        const std::optional<nlohmann::json> schema = read_json(files[0]);
        const std::optional<nlohmann::json> document = read_json(files[1]);
        if (!schema || !document) {
            std::println(stderr,
                         "nex_json_validate: cannot read or parse the schema or the document");
            return 1;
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
        return valid == expect_invalid ? 1 : 0;
    } catch (const std::exception& error) {
        std::println(stderr, "nex_json_validate: {}", error.what());
        return 1;
    }
}
