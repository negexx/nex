// Deque benchmark: a C++ stand-in for the proposed Nex Deque<T> against std::deque.
// No Nex compiler takes part. Prints CSV rows: impl,case,elem_bytes,n,value,samples
// value is nanoseconds per operation unless the case name says otherwise.
// Arguments: none runs everything, "check" only the model check, "std_deque" only std::deque.

#include "../buffer/bench.hpp"
#include "ring.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <numeric>
#include <optional>
#include <print>
#include <random>
#include <ranges>
#include <ratio>
#include <span>
#include <string_view>
#include <vector>

namespace {

using bench::keep;
using bench::require;
using deq::Ring;
using deq::Wrap;

constexpr int kSamples = 25;
constexpr std::size_t kSmall = 16;
constexpr std::size_t kMedium = 4096;
constexpr std::size_t kBig = std::size_t{1} << 20U;
constexpr std::size_t kOps = std::size_t{1} << 16U;
constexpr std::array kSizes{kSmall, kMedium, kBig};

#ifdef _MSVC_STL_VERSION
constexpr std::string_view kStdDeque = "std_deque_msvc";
#else
constexpr std::string_view kStdDeque = "std_deque_libstdcxx";
#endif

// A 64-byte element. Its words are 32 bits wide, so a store to it cannot alias a size.
using Wide = std::array<std::uint32_t, 16>;

static_assert(sizeof(Wide) == 64);

template <class T> [[nodiscard]] T make(std::size_t seed) {
    if constexpr (std::is_same_v<T, Wide>) {
        Wide value{};
        std::ranges::iota(value, static_cast<std::uint32_t>(seed));
        return value;
    } else {
        return static_cast<T>(seed);
    }
}

// Reads every byte of the element, so that no part of a copy can be dropped.
template <class T> [[nodiscard]] std::uint64_t fold(const T& value) {
    if constexpr (std::is_same_v<T, Wide>) {
        return std::ranges::fold_left(value, std::uint64_t{0}, std::plus{});
    } else {
        return value;
    }
}

template <class T> [[nodiscard]] std::uint64_t fold_all(std::span<const T> values) {
    std::uint64_t sum = 0;
    for (const T& value : values) {
        sum += fold(value);
    }
    return sum;
}

void consume(std::uint64_t value) {
    static volatile std::uint64_t sink = 0;
    sink = value;
    static_cast<void>(sink);
}

// Hides a count from the optimizer.
[[nodiscard]] std::size_t hide(std::size_t value) {
    static volatile std::size_t box = 0;
    box = value;
    return box;
}

struct Case {
    std::string_view impl;
    std::string_view name;
    std::size_t elem;
    std::size_t n;
    std::size_t units;
};

void report(const Case& info, std::vector<double>& results) {
    std::ranges::sort(results);
    std::println("{},{},{},{},{:.4f},{}", info.impl, info.name, info.elem, info.n,
                 results[results.size() / 2], results.size());
}

template <class Body> [[nodiscard]] double time_once(Body body) {
    const auto start = std::chrono::steady_clock::now();
    body();
    const std::chrono::duration<double, std::nano> spent = std::chrono::steady_clock::now() - start;
    return spent.count();
}

template <class Body> void measure(const Case& info, Body body) {
    const auto time = [&body](std::size_t times) {
        return time_once([&body, times] {
            for (std::size_t i = 0; i < times; ++i) {
                body();
            }
        });
    };
    std::size_t repeats = 1;
    while (time(repeats) < bench::kMinSampleNanoseconds && repeats < bench::kMaxRepeats) {
        repeats *= 2;
    }
    std::vector<double> results;
    results.reserve(kSamples);
    for (int sample = 0; sample < kSamples; ++sample) {
        results.push_back(time(repeats) / static_cast<double>(repeats * info.units));
    }
    report(info, results);
}

template <class T> [[nodiscard]] std::vector<T> source_of(std::size_t count) {
    std::vector<T> values;
    values.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        values.push_back(make<T>(i));
    }
    return values;
}

// ---- model check ----

template <class T, Wrap How>
void require_same(const Ring<T, How>& ring, const std::deque<T>& model) {
    require(ring.size() == model.size());
    for (std::size_t i = 0; i < model.size(); ++i) {
        require(ring.at(i) == model[i]);
    }
    std::size_t at = 0;
    while (at < ring.size()) {
        const std::span<const T> part = ring.run(at);
        require(!part.empty());
        for (const T& value : part) {
            require(value == model[at]);
            ++at;
        }
    }
    require(ring.run(ring.size()).empty());
}

template <class T, Wrap How>
void model_push(Ring<T, How>& ring, std::deque<T>& model, std::size_t choice, const T& value) {
    if (choice == 0) {
        require(ring.push_back(value));
        model.push_back(value);
    } else if (choice == 1) {
        require(ring.push_front(value));
        model.push_front(value);
    } else if (choice == 2 && ring.size() < ring.capacity()) {
        ring.push_back_reserved(value);
        model.push_back(value);
    }
}

template <class T, Wrap How> void model_pop(Ring<T, How>& ring, std::deque<T>& model, bool front) {
    const std::optional<T> got = front ? ring.pop_front() : ring.pop_back();
    require(got.has_value() == !model.empty());
    if (got) {
        require(*got == (front ? model.front() : model.back()));
        if (front) {
            model.pop_front();
        } else {
            model.pop_back();
        }
    }
}

template <class T, Wrap How> void model_check(std::uint32_t seed) {
    // NOLINTNEXTLINE(bugprone-random-generator-seed): a failure must repeat.
    std::mt19937 random(seed);
    const auto below = [&random](std::size_t limit) {
        return std::uniform_int_distribution<std::size_t>(0, limit - 1)(random);
    };
    const std::vector<T> source = source_of<T>(40);
    auto ring = std::make_unique<Ring<T, How>>();
    std::deque<T> model;
    for (std::size_t step = 0; step < 200'000; ++step) {
        const std::size_t choice =
            below(model.size() > 200 ? 4 : 10) + (model.size() > 200 ? 3 : 0);
        if (choice < 3) {
            model_push(*ring, model, choice, make<T>(step));
        } else if (choice < 5) {
            model_pop(*ring, model, choice == 3);
        } else if (choice == 5) {
            const std::size_t count = below(model.size() + 1);
            ring->remove_front(count);
            model.erase(model.begin(), model.begin() + static_cast<std::ptrdiff_t>(count));
        } else if (choice == 6 && below(50) == 0) {
            // A fresh ring now and then, so that growth from small capacities repeats.
            ring = std::make_unique<Ring<T, How>>();
            model.clear();
        } else if (choice == 7) {
            const std::span<const T> part = std::span<const T>(source).first(below(source.size()));
            require(ring->append(part));
            model.insert(model.end(), part.begin(), part.end());
        } else if (choice == 8 && ring->capacity() < 512 && below(20) == 0) {
            require(ring->grow_by_copy(std::bit_ceil((2 * ring->capacity()) + 1)));
        } else {
            model_push(*ring, model, 0, make<T>(step));
        }
        require_same(*ring, model);
    }
}

void check_models() {
    for (const std::uint32_t seed : {1U, 2U, 3U}) {
        model_check<std::uint32_t, Wrap::subtract>(seed);
        model_check<std::uint32_t, Wrap::mask>(seed);
        model_check<Wide, Wrap::subtract>(seed);
        model_check<Wide, Wrap::mask>(seed);
    }
}

// ---- 1 and 4: indexing and iteration over a wrapped, full ring ----

// Fills a ring to exactly n of n and leaves its front two thirds of the way into the block.
template <class T, Wrap How> void fill_wrapped(Ring<T, How>& ring, std::size_t n) {
    require(ring.reserve(n));
    for (std::size_t i = 0; i < n; ++i) {
        require(ring.push_back(make<T>(i)));
    }
    ring.place(n - (n / 3) - 1, n);
}

[[nodiscard]] std::vector<std::uint32_t> random_indices(std::size_t n) {
    // NOLINTNEXTLINE(bugprone-random-generator-seed): every run and variant reads the same ones.
    std::mt19937 random(7);
    std::uniform_int_distribution<std::uint32_t> pick(0, static_cast<std::uint32_t>(n - 1));
    std::vector<std::uint32_t> indices(std::max(kOps, n));
    std::ranges::generate(indices, [&] { return pick(random); });
    return indices;
}

template <class T, Wrap How> void index_cases(std::string_view impl) {
    for (const std::size_t n : kSizes) {
        Ring<T, How> ring;
        fill_wrapped(ring, n);
        require(ring.capacity() == n);
        const std::vector<std::uint32_t> indices = random_indices(n);
        measure({.impl = impl, .name = "index_seq", .elem = sizeof(T), .n = n, .units = n},
                [&ring] {
                    keep(&ring);
                    std::uint64_t sum = 0;
                    for (std::size_t i = 0; i < ring.size(); ++i) {
                        sum += fold(ring.at(i));
                    }
                    consume(sum);
                });
        measure({.impl = impl,
                 .name = "index_random",
                 .elem = sizeof(T),
                 .n = n,
                 .units = indices.size()},
                [&ring, &indices] {
                    keep(&ring);
                    std::uint64_t sum = 0;
                    for (const std::uint32_t i : indices) {
                        sum += fold(ring.at(i));
                    }
                    consume(sum);
                });
        if constexpr (How == Wrap::subtract) {
            measure({.impl = impl, .name = "iter_runs", .elem = sizeof(T), .n = n, .units = n},
                    [&ring] {
                        keep(&ring);
                        const std::span<const T> first = ring.run(0);
                        consume(fold_all(first) + fold_all(ring.run(first.size())));
                    });
        }
    }
}

// ---- 2: steady push_back and pop_front ----

template <class T, Wrap How> void steady_ring(std::string_view impl) {
    for (const std::size_t n : kSizes) {
        Ring<T, How> ring;
        require(ring.reserve(2 * n));
        for (std::size_t i = 0; i < n; ++i) {
            require(ring.push_back(make<T>(i)));
        }
        measure({.impl = impl, .name = "steady", .elem = sizeof(T), .n = n, .units = kOps},
                [&ring] {
                    keep(&ring);
                    std::uint64_t sum = 0;
                    for (std::size_t i = 0; i < kOps; ++i) {
                        require(ring.push_back(make<T>(i)));
                        const std::optional<T> front = ring.pop_front();
                        require(front.has_value());
                        sum += fold(*front);
                    }
                    consume(sum);
                    keep(ring.storage());
                });
    }
}

template <class T> void steady_std_deque() {
    for (const std::size_t n : kSizes) {
        std::deque<T> queue;
        for (std::size_t i = 0; i < n; ++i) {
            queue.push_back(make<T>(i));
        }
        measure({.impl = kStdDeque, .name = "steady", .elem = sizeof(T), .n = n, .units = kOps},
                [&queue] {
                    keep(&queue);
                    std::uint64_t sum = 0;
                    for (std::size_t i = 0; i < kOps; ++i) {
                        queue.push_back(make<T>(i));
                        const T front = queue.front();
                        queue.pop_front();
                        sum += fold(front);
                    }
                    consume(sum);
                });
    }
}

// ---- 3: append against pushes, into capacity that already exists ----

template <class T, Wrap How, class Fill>
void bulk_case(const Case& info, std::size_t head, Fill fill) {
    Ring<T, How> ring;
    require(ring.reserve(info.n));
    require(ring.capacity() == info.n);
    const std::vector<T> source = source_of<T>(info.n);
    measure(info, [&ring, &source, &fill, head] {
        keep(&ring);
        ring.place(head, 0);
        fill(ring, std::span<const T>(source).first(hide(source.size())));
        keep(ring.storage());
    });
}

template <class T, Wrap How> void bulk_cases(std::string_view impl) {
    using R = Ring<T, How>;
    for (const std::size_t n : kSizes) {
        const auto run = [impl, n](std::string_view name, std::size_t head, auto fill) {
            bulk_case<T, How>({.impl = impl, .name = name, .elem = sizeof(T), .n = n, .units = n},
                              head, fill);
        };
        const auto push = [](R& ring, std::span<const T> source) {
            for (const T& value : source) {
                require(ring.push_back(value));
            }
        };
        const auto reserved = [](R& ring, std::span<const T> source) {
            for (const T& value : source) {
                ring.push_back_reserved(value);
            }
        };
        const auto unchecked = [](R& ring, std::span<const T> source) {
            for (const T& value : source) {
                ring.push_back_unchecked(value);
            }
        };
        const auto append = [](R& ring, std::span<const T> source) {
            require(ring.append(source));
        };
        run("push_loop", 0, push);
        run("push_reserved_loop", 0, reserved);
        run("push_unchecked_loop", 0, unchecked);
        run("append", 0, append);
        run("push_loop_wrapped", n / 2, push);
        run("append_wrapped", n / 2, append);
    }
}

// ---- 5: growth of a full, wrapped ring ----

enum class Growth : std::uint8_t { realloc_move, two_copies };

struct GrowthVariant {
    std::string_view name;
    Growth how;
    std::size_t wrapped;  // sixteenths of the elements that sit past the end of the block
};

constexpr std::array kGrowthVariants{
    GrowthVariant{.name = "grow_realloc_wrap_1_16", .how = Growth::realloc_move, .wrapped = 1},
    GrowthVariant{.name = "grow_copy_wrap_1_16", .how = Growth::two_copies, .wrapped = 1},
    GrowthVariant{.name = "grow_realloc_wrap_1_2", .how = Growth::realloc_move, .wrapped = 8},
    GrowthVariant{.name = "grow_copy_wrap_1_2", .how = Growth::two_copies, .wrapped = 8},
    GrowthVariant{.name = "grow_realloc_wrap_15_16", .how = Growth::realloc_move, .wrapped = 15},
    GrowthVariant{.name = "grow_copy_wrap_15_16", .how = Growth::two_copies, .wrapped = 15},
};

struct GrowthTally {
    std::vector<double> results;
    std::size_t in_place = 0;
};

// One sample: times only the growth of `rings` full rings; building and freeing them is outside
// the clock.
void grow_batch(const GrowthVariant& variant, std::span<const std::uint32_t> source,
                std::size_t rings, GrowthTally& tally) {
    using R = Ring<std::uint32_t, Wrap::subtract>;
    const std::size_t n = source.size();
    const std::size_t head = n / 16 * variant.wrapped;
    std::vector<std::unique_ptr<R>> batch;
    std::vector<std::uintptr_t> before;
    for (std::size_t r = 0; r < rings; ++r) {
        batch.push_back(std::make_unique<R>());
        R& ring = *batch.back();
        require(ring.reserve(n));
        require(ring.append(source));
        ring.place(head, n);
        before.push_back(std::bit_cast<std::uintptr_t>(ring.storage()));
    }
    const double spent = time_once([&batch, &variant, n] {
        for (const std::unique_ptr<R>& ring : batch) {
            require(variant.how == Growth::realloc_move ? ring->grow_by_realloc(2 * n)
                                                        : ring->grow_by_copy(2 * n));
            keep(ring->storage());
        }
    });
    tally.results.push_back(spent / static_cast<double>(rings));
    for (const auto& [ring, old] : std::views::zip(batch, before)) {
        // Element i was written at block position i, and the front is now `head` places on.
        for (std::size_t i = 0; i < n; i += std::max<std::size_t>(n / 64, 1)) {
            require(ring->at(i) == (head + i) % n);
        }
        tally.in_place += std::bit_cast<std::uintptr_t>(ring->storage()) == old ? 1U : 0U;
    }
}

// The variants take turns, in a rotating order, so that no one of them alone pays for the state the
// heap is in. The first rounds are thrown away.
void grow_size(std::size_t n, std::size_t rings) {
    constexpr std::size_t kWarmUps = 4;
    const std::vector<std::uint32_t> source = source_of<std::uint32_t>(n);
    std::array<GrowthTally, kGrowthVariants.size()> tallies;
    for (std::size_t round = 0; round < kWarmUps + kSamples; ++round) {
        for (std::size_t k = 0; k < kGrowthVariants.size(); ++k) {
            const std::size_t which = (round + k) % kGrowthVariants.size();
            grow_batch(std::span(kGrowthVariants)[which], source, rings, std::span(tallies)[which]);
        }
        if (round + 1 == kWarmUps) {
            tallies = {};
        }
    }
    for (auto&& [variant, tally] : std::views::zip(kGrowthVariants, tallies)) {
        report({.impl = "ring_cas", .name = variant.name, .elem = 4, .n = n, .units = 1},
               tally.results);
        if (variant.how == Growth::realloc_move) {
            std::println("ring_cas,{}_in_place_fraction,4,{},{:.4f},{}", variant.name, n,
                         static_cast<double>(tally.in_place) /
                             static_cast<double>(rings * kSamples),
                         kSamples);
        }
    }
}

void grow_cases() {
    // Enough rings of each size for one timed batch to be far above the clock step.
    constexpr std::array<std::size_t, kSizes.size()> kRings{4096, 64, 1};
    for (const auto& [n, rings] : std::views::zip(kSizes, kRings)) {
        grow_size(n, rings);
    }
}

// ---- 6: the slowest single push while growing from empty ----

// The median over kSamples fresh containers of the slowest of n pushes.
template <class Container, class Push>
void slowest_case(std::string_view impl, std::size_t n, Push push) {
    std::vector<double> results;
    for (int sample = 0; sample < kSamples; ++sample) {
        Container container;
        double worst = 0;
        for (std::size_t i = 0; i < n; ++i) {
            worst = std::max(worst, time_once([&container, &push, i] {
                                 push(container, static_cast<std::uint32_t>(i));
                             }));
        }
        keep(&container);
        results.push_back(worst);
    }
    report({.impl = impl, .name = "slowest_push", .elem = 4, .n = n, .units = 1}, results);
}

void slowest_std_deque() {
    for (const std::size_t n : kSizes) {
        slowest_case<std::deque<std::uint32_t>>(
            kStdDeque, n, [](auto& queue, std::uint32_t value) { queue.push_back(value); });
    }
}

void slowest_ring() {
    using R = Ring<std::uint32_t, Wrap::subtract>;
    for (const std::size_t n : kSizes) {
        slowest_case<R>("ring_cas", n,
                        [](R& ring, std::uint32_t value) { require(ring.push_back(value)); });
        slowest_case<std::uint32_t>("timer_only", n,
                                    [](std::uint32_t& last, std::uint32_t value) { last = value; });
    }
}

// ---- 7: remove_front against pops ----

template <class Body> void removal_case(std::string_view name, std::size_t n, Body body) {
    Ring<std::uint32_t, Wrap::subtract> ring;
    fill_wrapped(ring, n);
    measure({.impl = "ring_cas", .name = name, .elem = 4, .n = n, .units = 1}, [&ring, &body, n] {
        keep(&ring);
        ring.place(n / 2, n);
        body(ring, hide(n));
        keep(&ring);
    });
}

void removal_cases() {
    using R = Ring<std::uint32_t, Wrap::subtract>;
    for (const std::size_t n : kSizes) {
        removal_case("remove_front_call", n,
                     [](R& ring, std::size_t count) { ring.remove_front(count); });
        removal_case("pops_used_call", n, [](R& ring, std::size_t count) {
            std::uint64_t sum = 0;
            for (std::size_t i = 0; i < count; ++i) {
                sum += ring.pop_front().value_or(0);
            }
            consume(sum);
        });
        removal_case("pops_discarded_call", n, [](R& ring, std::size_t count) {
            for (std::size_t i = 0; i < count; ++i) {
                static_cast<void>(ring.pop_front());
            }
        });
    }
}

// ---- 8: a vector with remove(0) against a ring ----

void remove_zero_cases(std::size_t n) {
    const std::vector<std::uint32_t> source = source_of<std::uint32_t>(n);
    std::vector<std::uint32_t> values;
    values.reserve(2 * n);
    Ring<std::uint32_t, Wrap::subtract> ring;
    require(ring.reserve(2 * n));

    measure({.impl = "vector_remove0", .name = "drain", .elem = 4, .n = n, .units = n}, [&] {
        keep(&values);
        const std::size_t count = hide(n);
        values.insert(values.end(), source.begin(), source.end());
        std::uint64_t sum = 0;
        for (std::size_t i = 0; i < count; ++i) {
            sum += values.front();
            values.erase(values.begin());
        }
        consume(sum);
    });
    measure({.impl = "ring_cas", .name = "drain", .elem = 4, .n = n, .units = n}, [&] {
        keep(&ring);
        const std::size_t count = hide(n);
        require(ring.append(source));
        std::uint64_t sum = 0;
        for (std::size_t i = 0; i < count; ++i) {
            sum += ring.pop_front().value_or(0);
        }
        consume(sum);
    });

    values.assign(source.begin(), source.end());
    require(ring.append(source));
    measure({.impl = "vector_remove0", .name = "steady_queue", .elem = 4, .n = n, .units = kOps},
            [&values] {
                keep(&values);
                std::uint64_t sum = 0;
                for (std::size_t i = 0; i < kOps; ++i) {
                    values.push_back(static_cast<std::uint32_t>(i));
                    sum += values.front();
                    values.erase(values.begin());
                }
                consume(sum);
            });
    measure({.impl = "ring_cas", .name = "steady_queue", .elem = 4, .n = n, .units = kOps},
            [&ring] {
                keep(&ring);
                std::uint64_t sum = 0;
                for (std::size_t i = 0; i < kOps; ++i) {
                    require(ring.push_back(static_cast<std::uint32_t>(i)));
                    sum += ring.pop_front().value_or(0);
                }
                consume(sum);
            });
}

template <class T> void element_cases() {
    index_cases<T, Wrap::subtract>("ring_cas");
    index_cases<T, Wrap::mask>("ring_mask");
    steady_ring<T, Wrap::subtract>("ring_cas");
    steady_ring<T, Wrap::mask>("ring_mask");
    steady_std_deque<T>();
    bulk_cases<T, Wrap::subtract>("ring_cas");
    bulk_cases<T, Wrap::mask>("ring_mask");
}

}  // namespace

int main(int argc, char** argv) {
    const std::span<char*> arguments(argv, static_cast<std::size_t>(argc));
    const std::string_view mode = arguments.size() > 1 ? arguments[1] : "all";
    check_models();
    if (mode == "check") {
        std::println("model check passed");
        return 0;
    }
    if (mode == "std_deque") {
        steady_std_deque<std::uint32_t>();
        steady_std_deque<Wide>();
        slowest_std_deque();
        return 0;
    }
    element_cases<std::uint32_t>();
    element_cases<Wide>();
    grow_cases();
    slowest_ring();
    slowest_std_deque();
    removal_cases();
    constexpr std::array<std::size_t, 12> kQueueLengths{1,  2,   4,   8,   16,   32,
                                                        64, 128, 256, 512, 1024, 4096};
    for (const std::size_t n : kQueueLengths) {
        remove_zero_cases(n);
    }
}
