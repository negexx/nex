// Runs a Nex function as native code, in a process of its own, and in the interpreter, and compares
// the two with each other and with what the case states.
#pragma once

#include "ir/eval.hpp"
#include "llvm/native.hpp"
#include "lower_fixture.hpp"
#include "temp_directory.hpp"

#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nex::native {

using lower_fixture::Made;

using Strings = std::vector<std::string>;
// As ir::eval::to_string writes them, such as "called main.f".
using Events = Strings;
// Makes the arguments anew for each run, as a run changes the storages that they lead to.
using Arguments = std::function<std::vector<ir::eval::Value>()>;

// One call of a function of the one module "main". What is expected is written by hand from the
// language reference, never taken from a run.
struct Case {
    std::string name;
    std::string source;
    std::string_view function;  // such as "main.f"
    Arguments arguments;
    ir::eval::Script script;
    std::string expected_end;  // the result as Left::result, or as "trap overflow at
                               // main.nex:2:12-2:17"
    Events expected_events;    // without the trap
    Strings expected_storage;  // as Left::storage; none after a trap
};

// What a run came to. Besides what a case can expect, the end is "timeout", "crashed with ..." or
// a fault of the test or of the code, in words.
struct NativeOutcome {
    std::string end;
    Events events;
    Strings storage;

    friend bool operator==(const NativeOutcome&, const NativeOutcome&) = default;
};

inline constexpr std::chrono::milliseconds kRunLimit = std::chrono::seconds{30};

// A lowered package as a linked DLL, in a directory that lives as long as this does. A run uses
// files there, so one run at a time.
class NativeProgram {
public:
    // The package outlives the program.
    [[nodiscard]] static std::expected<NativeProgram, std::string> build(const Made& made,
                                                                         Profile profile);

    // No process is left when it returns, also after the limit.
    [[nodiscard]] NativeOutcome run(const Case& of,
                                    std::chrono::milliseconds limit = kRunLimit) const;

    [[nodiscard]] std::filesystem::path directory() const { return directory_->file(""); }

private:
    explicit NativeProgram(const Made& made)
        : made_{&made}, directory_{std::make_unique<nex_test::TempDirectory>()} {}

    const Made* made_;
    std::unique_ptr<nex_test::TempDirectory> directory_;
};

// Builds and runs, for a test that needs one run only.
[[nodiscard]] NativeOutcome run_native(const Made& made, const Case& of, Profile profile);

[[nodiscard]] NativeOutcome run_interpreted(const Made& made, const Case& of);

// A line for each thing in which the two differ from each other or from the case; none is a pass.
[[nodiscard]] Strings disagreements(const Case& of, const NativeOutcome& native,
                                    const NativeOutcome& interpreted);

// Lowers the source of a case.
using Lowering = std::function<Made(const std::string&)>;

// Runs every case in the interpreter and as native code of both profiles, and fails the test for
// each disagreement. Neighbours with one source share a program. The result is the number of cases
// that ran in both profiles.
[[nodiscard]] std::size_t expect_agreement(std::span<const Case> cases, const Lowering& lowering);

// The same for cases of one program that the test lowered by itself.
[[nodiscard]] std::size_t expect_agreement(const Made& made, std::span<const Case> cases);

}  // namespace nex::native
