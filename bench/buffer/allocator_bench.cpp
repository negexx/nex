// What does an allocator interface cost, and what does the strategy behind it save?
// Three strategies, each reached in several ways, under six allocation patterns. C++ stand-ins: no
// Nex compiler takes part. Build and run with allocator_run.ps1.
//
// Strategies
//   heap    malloc, realloc and free
//   arena   bump pointer in chunks. Release and growth give space back only for the newest block
//   pool    free lists of powers of two from 16 to 4096 bytes, the heap above that
//
// How an owner reaches its provider
//   static   the provider is in the type, so calls can be inlined (design C)
//   handle   a pointer to a descriptor with three function pointers (design B)
//   bound    as handle, and each request checks that it runs on the provider's thread (design B)
//   counted  as handle, and each owner counts itself in the provider, without atomics (design A)
//   atomic   as counted, with an atomic count (design A)
//   bulk     as handle, but owners are never cleaned up one by one: only the arena is reset
#include "bench.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <print>
#include <ratio>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

// NOLINTBEGIN: this file is the set of allocators and owners being measured.
namespace {

constexpr std::size_t kFirstChunk = std::size_t{64} * 1024;

void* checked(void* p) {
    bench::require(p != nullptr);
    return p;
}

class Heap {
public:
    void* allocate(std::size_t bytes, std::size_t) noexcept { return checked(std::malloc(bytes)); }

    void* grow(void* p, std::size_t, std::size_t, std::size_t next, std::size_t) noexcept {
        return checked(std::realloc(p, next));
    }

    void release(void* p, std::size_t, std::size_t) noexcept { std::free(p); }

    void reset() {}
};

class Arena {
public:
    Arena() = default;
    Arena(const Arena&) = delete;
    Arena& operator=(const Arena&) = delete;

    ~Arena() {
        for (const Chunk& c : chunks_) {
            std::free(c.data);
        }
    }

    void* allocate(std::size_t bytes, std::size_t align) noexcept {
        const std::uintptr_t start = (next_ + align - 1) & ~(align - 1);
        if (start + bytes > end_ || next_ == 0) [[unlikely]] {
            add_chunk(bytes + align);
            return allocate(bytes, align);
        }
        next_ = start + bytes;
        return reinterpret_cast<void*>(start);
    }

    void* grow(void* p, std::size_t live, std::size_t old, std::size_t next,
               std::size_t align) noexcept {
        const auto start = reinterpret_cast<std::uintptr_t>(p);
        if (start + old == next_ && start + next <= end_) {
            next_ = start + next;
            return p;
        }
        void* fresh = allocate(next, align);
        std::memcpy(fresh, p, live);
        return fresh;
    }

    void release(void* p, std::size_t bytes, std::size_t) noexcept {
        const auto start = reinterpret_cast<std::uintptr_t>(p);
        if (start + bytes == next_) {
            next_ = start;
        }
    }

    // Keeps the newest chunk, which is the largest.
    void reset() {
        if (chunks_.size() > 1) [[unlikely]] {
            for (std::size_t i = 0; i + 1 < chunks_.size(); ++i) {
                std::free(chunks_[i].data);
            }
            chunks_.erase(chunks_.begin(), chunks_.end() - 1);
        }
        if (!chunks_.empty()) {
            next_ = reinterpret_cast<std::uintptr_t>(chunks_.back().data);
        }
        filled_ = 0;
    }

    // Bytes handed out or skipped since the last reset.
    [[nodiscard]] std::size_t used() const {
        return chunks_.empty()
                   ? 0
                   : filled_ + next_ - reinterpret_cast<std::uintptr_t>(chunks_.back().data);
    }

private:
    struct Chunk {
        void* data;
        std::size_t bytes;
    };

    [[gnu::noinline]] void add_chunk(std::size_t least) noexcept {
        std::size_t bytes = chunks_.empty() ? kFirstChunk : chunks_.back().bytes * 2;
        while (bytes < least) {
            bytes *= 2;
        }
        filled_ = used();
        chunks_.push_back({.data = checked(std::malloc(bytes)), .bytes = bytes});
        next_ = reinterpret_cast<std::uintptr_t>(chunks_.back().data);
        end_ = next_ + bytes;
    }

    std::uintptr_t next_ = 0;
    std::uintptr_t end_ = 0;
    std::size_t filled_ = 0;
    std::vector<Chunk> chunks_;
};

class Pool {
public:
    void* allocate(std::size_t bytes, std::size_t) noexcept {
        const std::size_t c = class_of(bytes);
        if (c >= kClasses) [[unlikely]] {
            return checked(std::malloc(bytes));
        }
        if (Free* head = free_[c]; head != nullptr) {
            free_[c] = head->next;
            return head;
        }
        return slabs_.allocate(kSmallest << c, 16);
    }

    void* grow(void* p, std::size_t live, std::size_t old, std::size_t next,
               std::size_t align) noexcept {
        const std::size_t c = class_of(old);
        if (c >= kClasses) [[unlikely]] {
            return checked(std::realloc(p, next));
        }
        if (class_of(next) == c) {
            return p;
        }
        void* fresh = allocate(next, align);
        std::memcpy(fresh, p, live);
        release(p, old, align);
        return fresh;
    }

    void release(void* p, std::size_t bytes, std::size_t) noexcept {
        const std::size_t c = class_of(bytes);
        if (c >= kClasses) [[unlikely]] {
            std::free(p);
            return;
        }
        auto* block = static_cast<Free*>(p);
        block->next = free_[c];
        free_[c] = block;
    }

    void reset() {}

    [[nodiscard]] std::size_t used() const { return slabs_.used(); }

private:
    struct Free {
        Free* next;
    };

    static constexpr std::size_t kSmallest = 16;
    static constexpr std::size_t kClasses = 9;

    static std::size_t class_of(std::size_t bytes) {
        return static_cast<std::size_t>(std::bit_width((bytes - 1) | (kSmallest - 1))) - 4;
    }

    std::array<Free*, kClasses> free_{};
    Arena slabs_;
};

// One instance per strategy for the whole process.
template <class S> S& instance() {
    static S s;
    return s;
}

// noexcept, because a Nex trap ends the process and never unwinds. Without it the compiler keeps an
// owner's fields in memory across every push, for a cleanup that Nex does not have.
struct Descriptor {
    void* context;
    void* (*allocate)(void*, std::size_t, std::size_t) noexcept;
    void* (*grow)(void*, void*, std::size_t, std::size_t, std::size_t, std::size_t) noexcept;
    void (*release)(void*, void*, std::size_t, std::size_t) noexcept;
};

// The address of this variable identifies the running thread without a system call.
thread_local char here = 0;
const char* volatile owner_thread = nullptr;

template <class S, bool kBound> Descriptor describe(S& s) {
    static const char* const home = owner_thread;
    return {
        .context = &s,
        .allocate =
            [](void* c, std::size_t bytes, std::size_t align) noexcept {
                if constexpr (kBound) {
                    bench::require(&here == home);
                }
                return static_cast<S*>(c)->allocate(bytes, align);
            },
        .grow =
            [](void* c, void* p, std::size_t live, std::size_t old, std::size_t next,
               std::size_t align) noexcept {
                if constexpr (kBound) {
                    bench::require(&here == home);
                }
                return static_cast<S*>(c)->grow(p, live, old, next, align);
            },
        .release =
            [](void* c, void* p, std::size_t bytes, std::size_t align) noexcept {
                if constexpr (kBound) {
                    bench::require(&here == home);
                }
                static_cast<S*>(c)->release(p, bytes, align);
            },
    };
}

// The provider in the type. The heap has no state, so its owners store nothing.
template <class S> struct Static {
    static constexpr bool kBulk = false;
    S* s;

    static Static make() { return {&instance<S>()}; }

    void* allocate(std::size_t b, std::size_t a) const { return s->allocate(b, a); }

    void* grow(void* p, std::size_t l, std::size_t o, std::size_t n, std::size_t a) const {
        return s->grow(p, l, o, n, a);
    }

    void release(void* p, std::size_t b, std::size_t a) const { s->release(p, b, a); }
};

template <> struct Static<Heap> {
    static constexpr bool kBulk = false;

    static Static make() { return {}; }

    void* allocate(std::size_t b, std::size_t a) const { return Heap{}.allocate(b, a); }

    void* grow(void* p, std::size_t l, std::size_t o, std::size_t n, std::size_t a) const {
        return Heap{}.grow(p, l, o, n, a);
    }

    void release(void* p, std::size_t b, std::size_t a) const { Heap{}.release(p, b, a); }
};

template <class S, bool kBound, bool kSkipCleanup> struct Handle {
    static constexpr bool kBulk = kSkipCleanup;
    const Descriptor* d;

    static Handle make() {
        static const Descriptor descriptor = describe<S, kBound>(instance<S>());
        // Read through volatile so the compiler cannot assume which provider it has.
        static const Descriptor* volatile selected = &descriptor;
        return {selected};
    }

    void* allocate(std::size_t b, std::size_t a) const { return d->allocate(d->context, b, a); }

    void* grow(void* p, std::size_t l, std::size_t o, std::size_t n, std::size_t a) const {
        return d->grow(d->context, p, l, o, n, a);
    }

    void release(void* p, std::size_t b, std::size_t a) const { d->release(d->context, p, b, a); }
};

template <class Count> struct Control {
    Descriptor d;
    bool counted;  // false for a provider that lives as long as the process
    Count owners{1};
};

[[gnu::noinline]] void close_provider() { std::abort(); }

// The first reference belongs to the static control block, so the count never reaches zero here.
template <class S, class Count> struct Counted {
    static constexpr bool kBulk = false;
    Control<Count>* c;

    static Counted make() {
        static Control<Count> control{.d = describe<S, false>(instance<S>()),
                                      .counted = !std::is_same_v<S, Heap>};
        static Control<Count>* volatile selected = &control;
        return Counted(selected);
    }

    Counted() : c(nullptr) {}

    explicit Counted(Control<Count>* control) : c(control) { add(); }

    Counted(const Counted& other) : c(other.c) { add(); }

    Counted(Counted&& other) noexcept : c(std::exchange(other.c, nullptr)) {}

    Counted& operator=(const Counted&) = delete;

    ~Counted() {
        if (c != nullptr && c->counted && --c->owners == 0) {
            close_provider();
        }
    }

    void add() const {
        if (c->counted) {
            ++c->owners;
        }
    }

    void* allocate(std::size_t b, std::size_t a) const { return c->d.allocate(c->d.context, b, a); }

    void* grow(void* p, std::size_t l, std::size_t o, std::size_t n, std::size_t a) const {
        return c->d.grow(c->d.context, p, l, o, n, a);
    }

    void release(void* p, std::size_t b, std::size_t a) const {
        c->d.release(c->d.context, p, b, a);
    }
};

template <class A> class Vec {
public:
    explicit Vec(const A& a) : a_(a) {}

    Vec(Vec&& other) noexcept
        : a_(std::move(other.a_)), data_(std::exchange(other.data_, nullptr)),
          len_(std::exchange(other.len_, 0)), cap_(std::exchange(other.cap_, 0)) {}

    Vec& operator=(Vec&& other) = delete;

    ~Vec() {
        if constexpr (!A::kBulk) {
            if (cap_ != 0) {
                a_.release(data_, cap_ * 4, 4);
            }
        }
    }

    void push(std::uint32_t v) {
        if (len_ == cap_) {
            const std::size_t next = cap_ == 0 ? 8 : cap_ * 2;
            data_ = static_cast<std::uint32_t*>(
                cap_ == 0 ? a_.allocate(next * 4, 4)
                          : a_.grow(data_, len_ * 4, cap_ * 4, next * 4, 4));
            cap_ = next;
        }
        data_[len_++] = v;
    }

    [[nodiscard]] const std::uint32_t* data() const { return data_; }

    [[nodiscard]] std::size_t size() const { return len_; }

private:
    [[msvc::no_unique_address]] A a_;
    std::uint32_t* data_ = nullptr;
    std::size_t len_ = 0;
    std::size_t cap_ = 0;
};

// One value on its own allocation, as Unique<T> would be: a pointer and the provider.
template <class A> struct Node;

template <class A> class Unique {
public:
    Unique(const A& a, std::uint64_t value, Unique left, Unique right);

    Unique() = default;  // Option.none: no node and no provider

    Unique(Unique&& other) noexcept
        : a_(std::move(other.a_)), node_(std::exchange(other.node_, nullptr)) {}

    Unique& operator=(Unique&&) = delete;
    ~Unique();

    [[nodiscard]] const Node<A>* get() const { return node_; }

private:
    [[msvc::no_unique_address]] A a_{};
    Node<A>* node_ = nullptr;
};

template <class A> struct Node {
    std::uint64_t value;
    Unique<A> left;
    Unique<A> right;
};

template <class A>
Unique<A>::Unique(const A& a, std::uint64_t value, Unique left, Unique right) : a_(a) {
    node_ = ::new (a_.allocate(sizeof(Node<A>), alignof(Node<A>)))
        Node<A>{.value = value, .left = std::move(left), .right = std::move(right)};
}

template <class A> Unique<A>::~Unique() {
    if constexpr (!A::kBulk) {
        if (node_ != nullptr) {
            node_->~Node<A>();
            a_.release(node_, sizeof(Node<A>), alignof(Node<A>));
        }
    }
}

template <class A> Unique<A> build_tree(const A& a, unsigned depth, std::uint64_t& next) {
    if (depth == 0) {
        return Unique<A>();
    }
    Unique<A> left = build_tree(a, depth - 1, next);
    const std::uint64_t value = next++;
    Unique<A> right = build_tree(a, depth - 1, next);
    return Unique<A>(a, value, std::move(left), std::move(right));
}

template <class A> std::uint64_t sum_tree(const Node<A>* node) {
    return node == nullptr ? 0
                           : node->value + sum_tree(node->left.get()) + sum_tree(node->right.get());
}

// A fixed sequence, so every row does the same work.
constexpr std::size_t kSequence = 8192;

std::array<std::uint32_t, kSequence> make_sequence() {
    std::array<std::uint32_t, kSequence> out{};
    std::uint32_t x = 2463534242U;
    for (std::uint32_t& v : out) {
        x ^= x << 13U;
        x ^= x >> 17U;
        x ^= x << 5U;
        v = x;
    }
    return out;
}

const std::array<std::uint32_t, kSequence> kRandom = make_sequence();

constexpr std::size_t kVecs = 64;
constexpr std::size_t kEmpty = 4096;
constexpr unsigned kDepth = 12;
constexpr std::size_t kNodes = (std::size_t{1} << kDepth) - 1;
constexpr std::size_t kPushes = 4096;
constexpr std::size_t kLive = 1024;

// 64 vectors of 1 to 64 numbers live together, then all end: one parsed request.
template <class A> void request(const A& a, std::vector<Vec<A>>& all, std::size_t& round) {
    for (std::size_t i = 0; i < kVecs; ++i) {
        const std::uint32_t count = 1 + (kRandom[(round + i) % kSequence] % 64);
        Vec<A>& v = all.emplace_back(a);
        for (std::uint32_t j = 0; j < count; ++j) {
            v.push(j);
        }
    }
    round += kVecs;
    bench::keep(all.data());
}

template <class A> void tree(const A& a) {
    std::uint64_t next = 0;
    const Unique<A> root = build_tree(a, kDepth, next);
    bench::keep(reinterpret_cast<const void*>(sum_tree(root.get())));
}

template <class A> void grow_two(const A& a) {
    Vec<A> x(a);
    Vec<A> y(a);
    for (std::uint32_t i = 0; i < kPushes; ++i) {
        x.push(i);
        y.push(i);
    }
    bench::keep(x.data());
    bench::keep(y.data());
}

template <class A> void grow_one(const A& a) {
    Vec<A> x(a);
    for (std::uint32_t i = 0; i < kPushes; ++i) {
        x.push(i);
    }
    bench::keep(x.data());
}

// Replaces a random one of 1,024 live blocks of 16 to 512 bytes.
template <class A> class Churn {
public:
    explicit Churn(const A& a) : a_(a) {
        for (std::size_t i = 0; i < kLive; ++i) {
            slots_[i] = fresh(kRandom[i]);
        }
    }

    Churn(const Churn&) = delete;
    Churn& operator=(const Churn&) = delete;

    ~Churn() {
        for (const Slot& s : slots_) {
            a_.release(s.data, s.bytes, 8);
        }
    }

    void step() {
        for (std::size_t i = 0; i < kLive; ++i) {
            const std::uint32_t r = kRandom[at_++ % kSequence];
            Slot& s = slots_[r % kLive];
            a_.release(s.data, s.bytes, 8);
            s = fresh(r >> 10U);
        }
        bench::keep(slots_.data());
    }

private:
    struct Slot {
        void* data;
        std::size_t bytes;
    };

    Slot fresh(std::uint32_t r) {
        const std::size_t bytes = 16 + (std::size_t{r % 63} * 8);
        void* p = a_.allocate(bytes, 8);
        std::memset(p, 1, 16);
        return {.data = p, .bytes = bytes};
    }

    A a_;
    std::size_t at_ = 0;
    std::array<Slot, kLive> slots_{};
};

constexpr int kSamples = 25;
constexpr double kSampleNanoseconds = 4e6;

double nanoseconds(auto&& body) {
    const auto start = std::chrono::steady_clock::now();
    body();
    const std::chrono::duration<double, std::nano> spent = std::chrono::steady_clock::now() - start;
    return spent.count();
}

// The time of one clock cycle now. Each multiplication waits for the one before it, and takes three
// cycles on this processor. The laptop changes its clock by a factor of two while a program runs.
double cycle_nanoseconds() {
    constexpr std::uint64_t kSteps = 40'000;
    static volatile std::uint64_t seed = 3;
    std::uint64_t x = seed;
    const double spent = nanoseconds([&x] {
        for (std::uint64_t i = 0; i < kSteps; ++i) {
            x *= x;
            std::atomic_signal_fence(std::memory_order_seq_cst);
        }
    });
    seed = x | 3U;
    return spent / static_cast<double>(3 * kSteps);
}

// Prints the median nanoseconds and the median cycles for one unit.
template <class Body> void measure(const bench::Case& info, Body body) {
    std::size_t repeats = 1;
    const auto time = [&] {
        return nanoseconds([&] {
            for (std::size_t i = 0; i < repeats; ++i) {
                body();
            }
        });
    };
    while (time() < kSampleNanoseconds && repeats < bench::kMaxRepeats) {
        repeats *= 2;
    }
    std::array<double, kSamples> ns{};
    std::array<double, kSamples> cycles{};
    double before = cycle_nanoseconds();
    for (std::size_t i = 0; i < ns.size(); ++i) {
        ns[i] = time() / static_cast<double>(repeats * info.units);
        const double after = cycle_nanoseconds();
        cycles[i] = ns[i] / ((before + after) / 2);
        before = after;
    }
    std::ranges::sort(ns);
    std::ranges::sort(cycles);
    std::println("{},{},{},{:.4f},{:.3f},{}", info.impl, info.name, info.units, ns[kSamples / 2],
                 cycles[kSamples / 2], kSamples);
}

template <class S, class A> void timed(std::string_view impl, std::string_view name) {
    const A a = A::make();
    S& s = instance<S>();
    if (name == "request") {
        std::vector<Vec<A>> all;
        all.reserve(kVecs);
        std::size_t round = 0;
        measure({.impl = impl, .name = name, .units = kVecs}, [&] {
            request(a, all, round);
            all.clear();
            s.reset();
        });
    } else if (name == "tree") {
        measure({.impl = impl, .name = name, .units = kNodes}, [&] {
            tree(a);
            s.reset();
        });
    } else if (name == "empty") {
        std::vector<Vec<A>> all;
        all.reserve(kEmpty);
        measure({.impl = impl, .name = name, .units = kEmpty}, [&] {
            for (std::size_t i = 0; i < kEmpty; ++i) {
                all.emplace_back(a);
            }
            bench::keep(all.data());
            all.clear();
        });
    } else if (name == "grow_one") {
        measure({.impl = impl, .name = name, .units = kPushes}, [&] {
            grow_one(a);
            s.reset();
        });
    } else if (name == "grow_two") {
        measure({.impl = impl, .name = name, .units = 2 * kPushes}, [&] {
            grow_two(a);
            s.reset();
        });
    } else if constexpr (!std::is_same_v<S, Arena>) {
        // An arena never reuses a block here, so it would only grow.
        Churn<A> churn(a);
        measure({.impl = impl, .name = name, .units = kLive}, [&] { churn.step(); });
    }
}

// Bytes taken from the strategy for each byte of live elements at the end of one pattern, before
// anything is released. These are counts, not times.
template <class S> void space(std::string_view impl) {
    using A = Handle<S, false, true>;
    const A a = A::make();
    const auto row = [impl](std::string_view name, std::size_t live, auto body) {
        auto& s = instance<S>();
        s.~S();
        ::new (&s) S;
        body();
        std::println("{},{},{},{:.3f},,1", impl, name, live,
                     static_cast<double>(s.used()) / static_cast<double>(live));
    };
    std::size_t elements = 0;
    for (std::size_t i = 0; i < kVecs; ++i) {
        elements += 1 + (kRandom[i] % 64);
    }
    row("space_request", elements * 4, [&a] {
        std::vector<Vec<A>> all;
        all.reserve(kVecs);
        std::size_t round = 0;
        request(a, all, round);
    });
    row("space_tree", kNodes * sizeof(Node<A>), [&a] { tree(a); });
    if constexpr (std::is_same_v<S, Pool>) {
        return;  // blocks above 4 KiB come from the heap, so used() would not count them
    }
    row("space_grow_one", kPushes * 4, [&a] { grow_one(a); });
    row("space_grow_two", kPushes * 8, [&a] { grow_two(a); });
}

using Plain = std::size_t;
using Atomic = std::atomic<std::size_t>;

struct Entry {
    void (*run)(std::string_view, std::string_view);
    std::string_view name;
    std::size_t vec;
    std::size_t unique;
};

template <class S, class A> constexpr Entry entry(std::string_view name) {
    return {.run = timed<S, A>, .name = name, .vec = sizeof(Vec<A>), .unique = sizeof(Unique<A>)};
}

constexpr std::array kEntries{
    entry<Heap, Static<Heap>>("heap_static"),
    entry<Heap, Handle<Heap, false, false>>("heap_handle"),
    entry<Heap, Counted<Heap, Atomic>>("heap_counted"),
    entry<Arena, Static<Arena>>("arena_static"),
    entry<Arena, Handle<Arena, false, false>>("arena_handle"),
    entry<Arena, Handle<Arena, true, false>>("arena_bound"),
    entry<Arena, Counted<Arena, Plain>>("arena_counted"),
    entry<Arena, Counted<Arena, Atomic>>("arena_atomic"),
    entry<Arena, Handle<Arena, false, true>>("arena_bulk"),
    entry<Pool, Static<Pool>>("pool_static"),
    entry<Pool, Handle<Pool, false, false>>("pool_handle"),
    entry<Pool, Counted<Pool, Atomic>>("pool_atomic"),
};

}  // namespace

// NOLINTEND

// allocator_bench time <rotation> | space
int main(int argc, char** argv) {
    owner_thread = &here;
    const std::string_view mode = argc > 1 ? argv[1] : "";
    if (mode == "space") {
        space<Arena>("arena");
        space<Pool>("pool");
        return 0;
    }
    if (mode != "time" || argc != 3) {
        return 1;
    }
    const std::size_t rotation = std::strtoul(argv[2], nullptr, 10);
    for (const Entry& e : kEntries) {
        std::println(stderr, "{}: Vec {} bytes, Unique {} bytes", e.name, e.vec, e.unique);
    }
    // All ways of one pattern run next to each other, so slow drift of the machine hits them alike.
    for (const std::string_view name :
         {"request", "tree", "churn", "empty", "grow_one", "grow_two"}) {
        for (std::size_t i = 0; i < kEntries.size(); ++i) {
            const Entry& e = kEntries[(i * 5 + rotation) % kEntries.size()];
            e.run(e.name, name);
        }
    }
}
