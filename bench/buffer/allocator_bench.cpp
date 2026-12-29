// Compare a stateless heap, an indirect provider and a handle with a direct heap branch.
// Build with clang++ -std=c++23 -O3 -march=x86-64-v3 -DNDEBUG allocator_bench.cpp
// Run with arguments 0 through 5 to balance all six measurement orders.
#include "bench.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <print>
#include <string_view>

namespace {

struct Provider {
    void* context;
    void* (*resize)(void*, void*, std::size_t);
    void (*release)(void*, void*);
};

const Provider kHeap{
    .context = nullptr,
    .resize = [](void*, void* p, std::size_t n) { return std::realloc(p, n); },
    .release = [](void*, void* p) { std::free(p); },
};

// Load once outside the timing loop so the compiler cannot assume a specific provider.
const Provider* volatile selected = &kHeap;

struct Direct {
    void* resize(void* p, std::size_t n) const { return std::realloc(p, n); }

    void release(void* p) const { std::free(p); }
};

struct Handle {
    const Provider* provider;

    void* resize(void* p, std::size_t n) const { return provider->resize(provider->context, p, n); }

    void release(void* p) const { provider->release(provider->context, p); }
};

struct HeapBranch {
    const Provider* provider;

    void* resize(void* p, std::size_t n) const {
        if (provider == &kHeap) {
            return std::realloc(p, n);
        }
        return provider->resize(provider->context, p, n);
    }

    void release(void* p) const {
        if (provider == &kHeap) {
            std::free(p);
        } else {
            provider->release(provider->context, p);
        }
    }
};

// The workloads below are bounded at 4096 u32s. Abort a failed measurement.
template <class Allocator> class Probe : private Allocator {
public:
    explicit Probe(Allocator alloc) : Allocator(alloc) {}

    Probe(const Probe&) = delete;
    Probe& operator=(const Probe&) = delete;
    Probe(Probe&&) = delete;
    Probe& operator=(Probe&&) = delete;

    ~Probe() {
        if (data_ != nullptr) {
            this->release(data_);
        }
    }

    void grow(std::size_t count) {
        void* next = this->resize(data_, count * sizeof(std::uint32_t));
        bench::require(next != nullptr);
        data_ = static_cast<std::uint32_t*>(next);
        capacity_ = count;
    }

    void push(std::uint32_t v) {
        if (len_ == capacity_) {
            grow(capacity_ == 0 ? 8 : capacity_ * 2);
        }
        data_[len_++] = v;
    }

    void push_reserved(std::uint32_t v) {
        bench::require(len_ < capacity_);
        data_[len_++] = v;
    }

    [[nodiscard]] const std::uint32_t* data() const { return data_; }

private:
    std::uint32_t* data_ = nullptr;
    std::size_t len_ = 0;
    std::size_t capacity_ = 0;
};

template <class Allocator> void run(std::string_view name, Allocator alloc) {
    using B = Probe<Allocator>;
    std::println(stderr, "{} header: {} bytes", name, sizeof(B));
    for (std::size_t n : {std::size_t{16}, bench::kChunk}) {
        bench::measure({.impl = name, .name = "growing", .units = n}, [alloc, n] {
            B b(alloc);
            const std::size_t count = n;
            for (std::size_t i = 0; i < count; ++i) {
                b.push(static_cast<std::uint32_t>(i));
            }
            bench::keep(b.data());
        });
        // An opaque allocator may hide that the array cannot alias the captured loop bound.
        // Compare reading it from the closure with saving it before the allocator call.
        bench::measure({.impl = name, .name = "reserved_capture", .units = n}, [alloc, n] {
            B b(alloc);
            b.grow(n);
            for (std::size_t i = 0; i < n; ++i) {
                b.push_reserved(static_cast<std::uint32_t>(i));
            }
            bench::keep(b.data());
        });
        bench::measure({.impl = name, .name = "reserved_local", .units = n}, [alloc, n] {
            B b(alloc);
            const std::size_t count = n;
            b.grow(count);
            for (std::size_t i = 0; i < count; ++i) {
                b.push_reserved(static_cast<std::uint32_t>(i));
            }
            bench::keep(b.data());
        });
    }
}

}  // namespace

int main(int argc, char** argv) {
    const std::string_view order = argc == 1 ? "0" : argv[1];
    if (argc > 2 || order.size() != 1 || order.front() < '0' || order.front() > '5') {
        return 1;
    }
    const Provider* heap = selected;
    std::array<int, 3> sequence{0, 1, 2};
    for (int i = 0; i < order.front() - '0'; ++i) {
        std::next_permutation(sequence.begin(), sequence.end());
    }
    for (const int which : sequence) {
        switch (which) {
            case 0:
                run("direct", Direct{});
                break;
            case 1:
                run("handle", Handle{.provider = heap});
                break;
            case 2:
                run("heap_branch", HeapBranch{.provider = heap});
                break;
        }
    }
}
