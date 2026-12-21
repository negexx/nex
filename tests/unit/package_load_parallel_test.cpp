// Reading the source files of a package one by one, or ahead of the loader by other threads
// (docs/decisions/0014-adaptive-source-loading.md). Whichever way the files are read, the package
// that comes out is the same: the same modules and texts, the same file ids, the same diagnostics
// in the same order, and the same exceptions. The tests set the policy to reach each path.
#include "nex/package_load.hpp"
#include "nex/source_input.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"
#include "temp_directory.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <limits>
#include <mutex>
#include <new>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <variant>
#include <vector>

namespace {

namespace fs = std::filesystem;

using nex_test::TempDirectory;
using nex_test::write_bytes;

constexpr std::size_t kNever = std::numeric_limits<std::size_t>::max();

// Reading by the caller alone, and reading ahead from the first file.
[[nodiscard]] nex::LoadPolicy from_file(std::size_t parallel_from) {
    nex::LoadPolicy policy;
    policy.parallel_from = parallel_from;
    return policy;
}

[[nodiscard]] nex::LoadPolicy by_the_caller() { return from_file(kNever); }

[[nodiscard]] nex::LoadPolicy ahead() { return from_file(0); }

// A package directory: src/ holds the sources, and the manifest is not needed.
class Tree {
public:
    Tree() { fs::create_directories(fs::path{root()} / "src"); }

    [[nodiscard]] std::string root() const { return directory_.file("pkg"); }

    void put(const std::string& name, const std::string& bytes) const {
        const fs::path file = fs::path{root()} / "src" / name;
        fs::create_directories(file.parent_path());
        write_bytes(file.string(), bytes);
    }

    [[nodiscard]] nex::LoadedPackage load(std::uintmax_t limit,
                                          const nex::LoadPolicy& policy) const {
        return nex::load_directory(root(), fs::path{root()}, limit, policy);
    }

private:
    TempDirectory directory_;
};

// Everything that a package says, as text, so that two packages compare in one assertion.
struct Seen {
    std::vector<std::string> diagnostics;
    std::vector<std::string> modules;  // path, file id, the path and the text of the file
    bool standalone{};

    friend bool operator==(const Seen&, const Seen&) = default;
};

[[nodiscard]] Seen seen(const nex::LoadedPackage& package) {
    Seen all{.diagnostics = {}, .modules = {}, .standalone = package.standalone};
    for (const nex::Diagnostic& diagnostic : package.diagnostics) {
        const auto* only = std::get_if<nex::PathOnly>(&diagnostic.primary);
        all.diagnostics.push_back(std::format("{} {} {}", diagnostic.code.text(),
                                              only != nullptr ? only->path : "span",
                                              diagnostic.message));
    }
    for (const nex::LoadedModule& module : package.modules) {
        all.modules.push_back(std::format("{} {}.{} {} {}", module.path, module.file.index,
                                          module.file.revision,
                                          package.map.path(module.file).value_or("?"),
                                          package.map.text(module.file).value_or("?")));
    }
    return all;
}

// A text of about size bytes that differs from file to file.
[[nodiscard]] std::string text_of(std::size_t number, std::size_t size) {
    std::string text = std::format("const c{} = {}\n", number, number);
    while (text.size() < size) {
        text += std::format("// line {} of {}\n", text.size(), number);
    }
    return text;
}

// A package with a file of every kind that reading tells apart. The first file is the largest, so
// that a reader of it finishes after the readers of the files that follow.
void fill(const Tree& tree, std::size_t count) {
    tree.put("a_big.nex", text_of(0, 60'000));
    for (std::size_t number = 1; number < count; ++number) {
        tree.put(std::format("m{:04}.nex", number), text_of(number, (number % 7) * 300));
    }
    tree.put("b-bad-name.nex", "const x = 1\n");  // NX0306
    tree.put("c_empty.nex", "");
    tree.put("d_over_the_limit.nex", text_of(1, 70'000));  // NX0002 under the limit below
    fs::create_directories(fs::path{tree.root()} / "src" /
                           "e_folder.nex");  // no source file, so no diagnostic
    tree.put("sub/f_inner.nex", text_of(2, 500));
}

constexpr std::uintmax_t kLimit = 65'000;

// A link to nothing in the middle of the files, when the system lets this run make one.
[[nodiscard]] bool add_dangling_link(const Tree& tree) {
    std::error_code error;
    fs::create_symlink(fs::path{tree.root()} / "nowhere",
                       fs::path{tree.root()} / "src" / "g_gone.nex", error);
    return !error;
}

TEST(PackageLoadParallel, TheResultIsTheResultOfReadingOneByOneForEveryKindOfFile) {
    const Tree tree;
    fill(tree, 120);
    const bool linked = add_dangling_link(tree);

    const Seen expected = seen(tree.load(kLimit, by_the_caller()));
    ASSERT_FALSE(expected.diagnostics.empty());
    ASSERT_EQ(expected.diagnostics.size(), linked ? 3U : 2U);

    for (const std::size_t readers : {1U, 2U, 3U, 4U, 8U}) {
        nex::LoadPolicy policy = ahead();
        policy.readers = readers;
        EXPECT_EQ(seen(tree.load(kLimit, policy)), expected) << readers << " readers";
    }
}

TEST(PackageLoadParallel, MoreReadersAndSlotsThanFilesAndNoReadersAtAll) {
    const Tree tree;
    fill(tree, 3);
    const Seen expected = seen(tree.load(kLimit, by_the_caller()));

    for (const std::size_t readers : {0U, 1U, 64U}) {
        nex::LoadPolicy policy = ahead();
        policy.readers = readers;
        policy.files_in_flight = 1'000;
        EXPECT_EQ(seen(tree.load(kLimit, policy)), expected) << readers << " readers";
    }
}

TEST(PackageLoadParallel, FilesThatAreReadLateKeepTheirPlace) {
    const Tree tree;
    fill(tree, 40);
    const Seen expected = seen(tree.load(kLimit, by_the_caller()));

    // The first files take the longest, so the files after them are read first.
    nex::LoadPolicy policy = ahead();
    policy.readers = 3;
    policy.before_read = [](std::size_t index, std::uintmax_t /*reserved*/) {
        if (index < 3) {
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
        }
    };
    EXPECT_EQ(seen(tree.load(kLimit, policy)), expected);
}

TEST(PackageLoadParallel, SmallBudgetsStillReadEveryFile) {
    const Tree tree;
    fill(tree, 60);
    const Seen expected = seen(tree.load(kLimit, by_the_caller()));

    for (const std::size_t files : {1U, 2U, 3U}) {
        for (const std::uintmax_t bytes : {0U, 1U, 1'000U}) {
            nex::LoadPolicy policy = ahead();
            policy.readers = 4;
            policy.files_in_flight = files;
            policy.bytes_in_flight = bytes;
            EXPECT_EQ(seen(tree.load(kLimit, policy)), expected) << files << " files, " << bytes;
        }
    }
}

TEST(PackageLoadParallel, TheBytesInFlightStayWithinTheBudgetAndTheFileThatIsWaitedFor) {
    constexpr std::size_t kSize = 1'000;
    constexpr std::uintmax_t kBudget = 3'500;
    const Tree tree;
    for (std::size_t number = 0; number < 50; ++number) {
        tree.put(std::format("m{:04}.nex", number), std::string(kSize, 'x'));
    }
    const Seen expected = seen(tree.load(kLimit, by_the_caller()));

    std::mutex mutex;
    std::uintmax_t most = 0;
    nex::LoadPolicy policy = ahead();
    policy.readers = 4;
    policy.bytes_in_flight = kBudget;
    policy.before_read = [&](std::size_t index, std::uintmax_t reserved) {
        {
            const std::scoped_lock lock{mutex};
            most = std::max(most, reserved);
        }
        // Some files are slow, so that the others wait for them with their bytes held.
        if (index % 5 == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    };
    EXPECT_EQ(seen(tree.load(kLimit, policy)), expected);
    EXPECT_GE(most, kSize);
    // A file is reserved when the others fit with it, or when it is the one that is waited for.
    EXPECT_LE(most, kBudget + kSize);
}

// A policy hook that throws, for the read of the file at a given index.
using Hook = std::function<void(std::size_t index, std::uintmax_t reserved)>;

[[nodiscard]] Hook bad_alloc_at(std::size_t at) {
    return [at](std::size_t index, std::uintmax_t /*reserved*/) {
        if (index == at) {
            throw std::bad_alloc{};
        }
    };
}

[[nodiscard]] Hook runtime_error_at(std::size_t at) {
    return [at](std::size_t index, std::uintmax_t /*reserved*/) {
        if (index == at) {
            throw std::runtime_error{"read"};
        }
    };
}

// Whether the load throws an Exception, and not another.
template <typename Exception>
[[nodiscard]] bool throws(const Tree& tree, const nex::LoadPolicy& policy) {
    try {
        static_cast<void>(tree.load(kLimit, policy));
    } catch (const Exception&) {
        return true;
    } catch (...) {
        return false;
    }
    return false;
}

TEST(PackageLoadParallel, AnExceptionOfAReadReachesTheCallerWhateverTheWayOfReading) {
    const Tree tree;
    fill(tree, 30);

    for (const std::size_t from : {kNever, std::size_t{0}}) {
        nex::LoadPolicy policy = from_file(from);
        policy.before_read = bad_alloc_at(6);
        EXPECT_TRUE(throws<std::bad_alloc>(tree, policy)) << from;

        policy.before_read = runtime_error_at(0);
        EXPECT_TRUE(throws<std::runtime_error>(tree, policy)) << from;
    }
}

// The error of the file at index 4 comes later in time than the one at index 20, which a quicker
// reader throws first.
void a_slow_error_before_a_quick_one(std::size_t index, std::uintmax_t /*reserved*/) {
    if (index == 20) {
        throw std::bad_alloc{};
    }
    if (index == 4) {
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        throw std::runtime_error{"index 4"};
    }
}

TEST(PackageLoadParallel, TheFirstExceptionInPathOrderIsTheOneThatIsThrown) {
    const Tree tree;
    fill(tree, 30);

    nex::LoadPolicy policy = ahead();
    policy.readers = 4;
    policy.before_read = a_slow_error_before_a_quick_one;
    EXPECT_TRUE(throws<std::runtime_error>(tree, policy));
}

// The load of a tree with small budgets and an exception at the fourth file, which the readers that
// wait for a slot or for bytes are told to stop and joined for.
[[nodiscard]] bool leaves_with_small_budgets(const Tree& tree, std::size_t files,
                                             std::uintmax_t bytes) {
    nex::LoadPolicy policy = ahead();
    policy.readers = 4;
    policy.files_in_flight = files;
    policy.bytes_in_flight = bytes;
    policy.before_read = bad_alloc_at(3);
    return throws<std::bad_alloc>(tree, policy);
}

TEST(PackageLoadParallel, AnExceptionWhileTheOtherReadersWaitForRoomStillLeaves) {
    const Tree tree;
    fill(tree, 30);

    for (const std::size_t files : {1U, 2U, 3U}) {
        for (const std::uintmax_t bytes : {0U, 1U, 1'000U}) {
            for (std::size_t round = 0; round < 5; ++round) {
                EXPECT_TRUE(leaves_with_small_budgets(tree, files, bytes))
                    << files << " files, " << bytes << " bytes";
            }
        }
    }
}

TEST(PackageLoadParallel, FilesThatHoldNothingAreReadWhileTheBudgetIsSpentByTheFileWaitedFor) {
    constexpr std::size_t kEmpty = 40;
    const Tree tree;
    tree.put("a_first.nex", text_of(0, 5'000));  // larger than the whole budget below
    for (std::size_t number = 1; number <= kEmpty; ++number) {
        tree.put(std::format("m{:04}.nex", number), "");
    }

    // The first file is read last on purpose: it waits until the empty files after it have been
    // reached by their readers, which they cannot be if they wait for bytes that they do not need.
    std::mutex mutex;
    std::condition_variable reached_more;
    std::size_t reached = 0;
    std::size_t seen_by_first = 0;
    nex::LoadPolicy policy = ahead();
    policy.readers = 4;
    policy.bytes_in_flight = 100;
    policy.before_read = [&](std::size_t index, std::uintmax_t /*reserved*/) {
        std::unique_lock lock{mutex};
        if (index != 0) {
            ++reached;
            reached_more.notify_all();
            return;
        }
        reached_more.wait_for(lock, std::chrono::seconds(3), [&] { return reached >= kEmpty; });
        seen_by_first = reached;
    };
    const nex::LoadedPackage package = tree.load(kLimit, policy);

    EXPECT_TRUE(package.diagnostics.empty());
    EXPECT_EQ(seen_by_first, kEmpty);
}

// The threads that read, one entry for each file.
class Readers {
public:
    [[nodiscard]] nex::LoadPolicy policy() {
        nex::LoadPolicy policy;
        policy.before_read = [this](std::size_t /*index*/, std::uintmax_t /*reserved*/) {
            const std::scoped_lock lock{mutex_};
            threads_.push_back(std::this_thread::get_id());
        };
        return policy;
    }

    [[nodiscard]] std::size_t reads() const { return threads_.size(); }

    [[nodiscard]] std::size_t reads_by(std::thread::id thread) const {
        return static_cast<std::size_t>(std::ranges::count(threads_, thread));
    }

private:
    std::mutex mutex_;
    std::vector<std::thread::id> threads_;
};

TEST(PackageLoadParallel, APackageBelowTheThresholdIsReadByTheCaller) {
    const Tree tree;
    for (std::size_t number = 0; number < nex::kParallelFromFiles - 1; ++number) {
        tree.put(std::format("m{:04}.nex", number), text_of(number, 100));
    }
    Readers readers;
    const nex::LoadedPackage package = tree.load(kLimit, readers.policy());

    EXPECT_TRUE(package.diagnostics.empty());
    EXPECT_EQ(readers.reads(), nex::kParallelFromFiles - 1);
    EXPECT_EQ(readers.reads_by(std::this_thread::get_id()), nex::kParallelFromFiles - 1);
}

TEST(PackageLoadParallel, APackageAtTheThresholdIsReadByOtherThreads) {
    const Tree tree;
    for (std::size_t number = 0; number < nex::kParallelFromFiles; ++number) {
        tree.put(std::format("m{:04}.nex", number), text_of(number, 100));
    }
    Readers readers;
    const nex::LoadedPackage package = tree.load(kLimit, readers.policy());

    EXPECT_TRUE(package.diagnostics.empty());
    EXPECT_EQ(readers.reads(), nex::kParallelFromFiles);
    EXPECT_EQ(readers.reads_by(std::this_thread::get_id()), 0U);
}

TEST(PackageLoadParallel, FilesThatAreNoModuleAreNotReadAndKeepTheirDiagnosticsInOrder) {
    const Tree tree;
    for (std::size_t number = 0; number < 30; ++number) {
        tree.put(std::format("{}{:03}.nex", number % 3 == 0 ? "bad-" : "m", number),
                 text_of(number, 50));
    }
    Readers readers;
    nex::LoadPolicy policy = readers.policy();
    policy.parallel_from = 0;
    const nex::LoadedPackage package = tree.load(kLimit, policy);

    EXPECT_EQ(readers.reads(), 20U);
    EXPECT_EQ(seen(package), seen(tree.load(kLimit, by_the_caller())));
}

TEST(PackageLoadParallel, TheSameResultComesOutEveryTime) {
    const Tree tree;
    fill(tree, 80);
    const Seen expected = seen(tree.load(kLimit, by_the_caller()));

    for (std::size_t round = 0; round < 40; ++round) {
        nex::LoadPolicy policy = ahead();
        policy.readers = 1 + (round % 5);
        policy.files_in_flight = 1 + (round % 7);
        policy.bytes_in_flight = (round % 4) * 20'000;
        ASSERT_EQ(seen(tree.load(kLimit, policy)), expected) << round;
    }
}

// The pieces of one read, which a thread runs without the source map.
TEST(SourceInputParts, AShortStreamIsTheSameDiagnosticAsWhenReadIntoTheMap) {
    std::istringstream stream{"abc"};
    const auto bytes = nex::read_text_bytes("p.nex", stream, 10, 100);
    ASSERT_FALSE(bytes.has_value());

    nex::SourceMap map;
    std::istringstream again{"abc"};
    const auto id = nex::read_text("p.nex", again, 10, 100, map);
    ASSERT_FALSE(id.has_value());
    EXPECT_EQ(bytes.error().message, id.error().message);
}

TEST(SourceInputParts, AFileOverTheLimitIsReportedWithoutBeingRead) {
    std::istringstream stream{"abc"};
    const auto bytes = nex::read_text_bytes("p.nex", stream, 101, 100);
    ASSERT_FALSE(bytes.has_value());
    EXPECT_NE(bytes.error().message.find("too large"), std::string::npos);
    EXPECT_EQ(stream.tellg(), 0);
}

TEST(SourceInputParts, ATextIsAddedToTheMapAsTheFileAtItsPath) {
    nex::SourceMap map;
    const auto id = nex::add_text("p.nex", "const a = 1\n", map);
    ASSERT_TRUE(id.has_value());
    EXPECT_EQ(map.path(*id).value_or(""), "p.nex");
    EXPECT_EQ(map.text(*id).value_or(""), "const a = 1\n");
}

}  // namespace
