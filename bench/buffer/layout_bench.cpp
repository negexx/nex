// Where can a growable owner keep its allocator? Six layouts of the same u32 vector, all using the
// same heap. Build and run with run_layout.ps1.
//   direct  pointer, length, capacity; the allocator is part of the type
//   handle  a provider pointer beside them
//   null    as handle, but a null provider means the default heap and is called directly
//   header  the provider lives 8 bytes before the elements, or in the pointer while there is no
//           block; header16 puts it 16 bytes before, which keeps malloc's 16-byte alignment
//   packed  an 8-bit provider id in the top byte of the capacity
#include "bench.hpp"

// clang-format off: psapi.h needs windows.h first
#include <windows.h>
#include <psapi.h>
// clang-format on

#include <array>
#include <cstdint>
#include <cstdio>
#include <string_view>

// NOLINTBEGIN: this file is the set of container layouts being measured.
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

// Read through volatile so the compiler cannot assume which provider it has.
const Provider* volatile gSelected = &kHeap;
std::array<const Provider*, 256> gTable{};

std::size_t doubled(std::size_t capacity) { return capacity == 0 ? 8 : capacity * 2; }

void* checked(void* p) {
    bench::require(p != nullptr);
    return p;
}

struct DirectCalls {
    explicit DirectCalls(const Provider*) {}

    void* resize(void* p, std::size_t n) const { return std::realloc(p, n); }

    void release(void* p) const { std::free(p); }
};

struct HandleCalls {
    const Provider* provider;

    explicit HandleCalls(const Provider* p) : provider(p) {}

    void* resize(void* p, std::size_t n) const { return provider->resize(provider->context, p, n); }

    void release(void* p) const { provider->release(provider->context, p); }
};

struct NullCalls {
    const Provider* provider;

    explicit NullCalls(const Provider* p) : provider(p == &kHeap ? nullptr : p) {}

    void* resize(void* p, std::size_t n) const {
        return provider == nullptr ? std::realloc(p, n) : provider->resize(provider->context, p, n);
    }

    void release(void* p) const {
        if (provider == nullptr) {
            std::free(p);
        } else {
            provider->release(provider->context, p);
        }
    }
};

// direct, handle and null: the fields of the allocator, then pointer, length and capacity.
template <class Calls> class Plain {
public:
    explicit Plain(const Provider* p) : calls_(p) {}

    Plain(Plain&& other) noexcept
        : calls_(other.calls_), data_(other.data_), len_(other.len_), cap_(other.cap_) {
        other.data_ = nullptr;
        other.len_ = 0;
        other.cap_ = 0;
    }

    ~Plain() {
        if (data_ != nullptr) {
            calls_.release(data_);
        }
    }

    void grow(std::size_t count) {
        data_ = static_cast<std::uint32_t*>(checked(calls_.resize(data_, count * 4)));
        cap_ = count;
    }

    void push(std::uint32_t v) {
        if (len_ == cap_) {
            grow(doubled(cap_));
        }
        data_[len_++] = v;
    }

    void push_reserved(std::uint32_t v) {
        bench::require(len_ < cap_);
        data_[len_++] = v;
    }

    const std::uint32_t* data() const { return data_; }

    std::size_t size() const { return len_; }

private:
    [[msvc::no_unique_address]] Calls calls_;
    std::uint32_t* data_ = nullptr;
    std::size_t len_ = 0;
    std::size_t cap_ = 0;
};

template <std::size_t kPrefix> class Header {
public:
    explicit Header(const Provider* p)
        : data_(reinterpret_cast<std::uint32_t*>(const_cast<Provider*>(p))) {}

    Header(Header&& other) noexcept : data_(other.data_), len_(other.len_), cap_(other.cap_) {
        other.data_ = nullptr;
        other.len_ = 0;
        other.cap_ = 0;
    }

    ~Header() {
        if (cap_ != 0) {
            const Provider* p = stored();
            p->release(p->context, block());
        }
    }

    void grow(std::size_t count) {
        const Provider* p = cap_ == 0 ? reinterpret_cast<const Provider*>(data_) : stored();
        void* old = cap_ == 0 ? nullptr : block();
        auto* fresh =
            static_cast<std::byte*>(checked(p->resize(p->context, old, kPrefix + count * 4)));
        *reinterpret_cast<const Provider**>(fresh) = p;
        data_ = reinterpret_cast<std::uint32_t*>(fresh + kPrefix);
        cap_ = count;
    }

    void push(std::uint32_t v) {
        if (len_ == cap_) {
            grow(doubled(cap_));
        }
        data_[len_++] = v;
    }

    void push_reserved(std::uint32_t v) {
        bench::require(len_ < cap_);
        data_[len_++] = v;
    }

    const std::uint32_t* data() const { return data_; }

    std::size_t size() const { return len_; }

private:
    void* block() const { return reinterpret_cast<std::byte*>(data_) - kPrefix; }

    const Provider* stored() const { return *static_cast<const Provider**>(block()); }

    std::uint32_t* data_;
    std::size_t len_ = 0;
    std::size_t cap_ = 0;
};

class Packed {
public:
    explicit Packed(const Provider*) : word_(std::uint64_t{1} << kShift) {}

    Packed(Packed&& other) noexcept : data_(other.data_), len_(other.len_), word_(other.word_) {
        other.data_ = nullptr;
        other.len_ = 0;
        other.word_ &= ~kMask;
    }

    ~Packed() {
        if (data_ != nullptr) {
            const Provider* p = gTable[word_ >> kShift];
            p->release(p->context, data_);
        }
    }

    void grow(std::size_t count) {
        const Provider* p = gTable[word_ >> kShift];
        data_ = static_cast<std::uint32_t*>(checked(p->resize(p->context, data_, count * 4)));
        word_ = (word_ & ~kMask) | count;
    }

    void push(std::uint32_t v) {
        if (len_ == capacity()) {
            grow(doubled(capacity()));
        }
        data_[len_++] = v;
    }

    void push_reserved(std::uint32_t v) {
        bench::require(len_ < capacity());
        data_[len_++] = v;
    }

    const std::uint32_t* data() const { return data_; }

    std::size_t size() const { return len_; }

private:
    static constexpr unsigned kShift = 56;
    static constexpr std::uint64_t kMask = (std::uint64_t{1} << kShift) - 1;

    std::size_t capacity() const { return word_ & kMask; }

    std::uint32_t* data_ = nullptr;
    std::size_t len_ = 0;
    std::uint64_t word_;
};

std::size_t private_bytes() {
    PROCESS_MEMORY_COUNTERS_EX counters{};
    bench::require(GetProcessMemoryInfo(GetCurrentProcess(),
                                        reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                                        sizeof(counters)) != 0);
    return counters.PrivateUsage;
}

template <class V> std::vector<V> build(std::size_t owners, std::size_t each, const Provider* p) {
    std::vector<V> all;
    all.reserve(owners);
    for (std::size_t i = 0; i < owners; ++i) {
        V& v = all.emplace_back(p);
        if (each != 0) {
            v.grow(each);
            for (std::size_t j = 0; j < each; ++j) {
                v.push_reserved(static_cast<std::uint32_t>(j));
            }
        }
    }
    return all;
}

template <class V> void timed(std::string_view name, const Provider* p) {
    for (std::size_t n : {std::size_t{16}, bench::kChunk}) {
        bench::measure({.impl = name, .name = "growing", .units = n}, [p, n] {
            V v(p);
            const std::size_t count = n;
            for (std::size_t i = 0; i < count; ++i) {
                v.push(static_cast<std::uint32_t>(i));
            }
            bench::keep(v.data());
        });
    }
    constexpr std::size_t kN = bench::kChunk;
    bench::measure({.impl = name, .name = "reserved_capture", .units = kN}, [p, n = kN + 0] {
        V v(p);
        v.grow(n);
        for (std::size_t i = 0; i < n; ++i) {
            v.push_reserved(static_cast<std::uint32_t>(i));
        }
        bench::keep(v.data());
    });
    bench::measure({.impl = name, .name = "reserved_local", .units = kN}, [p] {
        V v(p);
        const std::size_t count = kN;
        v.grow(count);
        for (std::size_t i = 0; i < count; ++i) {
            v.push_reserved(static_cast<std::uint32_t>(i));
        }
        bench::keep(v.data());
    });

    // Many small vectors: the case Nex.md names for revisiting the handle.
    for (std::size_t each : {std::size_t{0}, std::size_t{4}}) {
        constexpr std::size_t kBuilt = std::size_t{1} << 14U;
        const std::string_view label = each == 0 ? "create_empty" : "create_four";
        bench::measure({.impl = name, .name = label, .units = kBuilt}, [p, each] {
            const auto all = build<V>(kBuilt, each, p);
            bench::keep(all.data());
        });
    }
    for (std::size_t owners : {std::size_t{1} << 10U, bench::kOwners}) {
        const auto all = build<V>(owners, 4, p);
        bench::measure({.impl = name, .name = "sum_lengths", .units = owners}, [&all] {
            std::size_t total = 0;
            for (const V& v : all) {
                total += v.size();
            }
            bench::keep(reinterpret_cast<const void*>(total));
        });
        bench::measure({.impl = name, .name = "sum_elements", .units = owners}, [&all] {
            std::uint64_t total = 0;
            for (const V& v : all) {
                for (std::size_t i = 0; i < v.size(); ++i) {
                    total += v.data()[i];
                }
            }
            bench::keep(reinterpret_cast<const void*>(total));
        });
    }
}

// Private bytes per vector, from a fresh process so no earlier free block is reused.
template <class V> void memory(std::string_view name, std::size_t each, const Provider* p) {
    const std::size_t before = private_bytes();
    const auto all = build<V>(bench::kOwners, each, p);
    const std::size_t after = private_bytes();
    bench::keep(all.data());
    std::println("{},{},{},{:.2f},1", name, each == 0 ? "bytes_empty" : "bytes_four", sizeof(V),
                 static_cast<double>(after - before) / static_cast<double>(bench::kOwners));
}

template <class V> void run(std::string_view name, std::string_view mode, const Provider* p) {
    if (mode == "time") {
        timed<V>(name, p);
    } else {
        memory<V>(name, mode == "mem0" ? 0 : 4, p);
    }
}

}  // namespace

// Arguments: time, mem0 or mem4, then a layout number. For time the number rotates the order.
int main(int argc, char** argv) {
    if (argc != 3) {
        return 1;
    }
    const std::string_view mode = argv[1];
    const int first = argv[2][0] - '0';
    const Provider* heap = gSelected;
    gTable[1] = heap;
    constexpr int kLayouts = 6;
    const int count = mode == "time" ? kLayouts : 1;
    for (int i = 0; i < count; ++i) {
        switch ((first + i) % kLayouts) {
            case 0:
                run<Plain<DirectCalls>>("direct", mode, heap);
                break;
            case 1:
                run<Plain<HandleCalls>>("handle", mode, heap);
                break;
            case 2:
                run<Plain<NullCalls>>("null", mode, heap);
                break;
            case 3:
                run<Header<8>>("header", mode, heap);
                break;
            case 4:
                run<Packed>("packed", mode, heap);
                break;
            case 5:
                run<Header<16>>("header16", mode, heap);
                break;
        }
        std::fflush(stdout);
    }
}

// NOLINTEND
