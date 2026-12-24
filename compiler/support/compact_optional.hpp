// An optional ID or index in the space of the value: the largest index stands for none. For the
// records that a check keeps many of, where std::optional doubles the size of an ID. It reads as a
// std::optional does, and converts from and to one. No list of a program is long enough to have the
// largest index.
#pragma once

#include <compare>
#include <cstdint>
#include <limits>
#include <optional>
#include <type_traits>

namespace nex {

// T: an unsigned 32-bit integer, or an ID that is an aggregate of one, its index.
template <typename T> class CompactOptional {
    static_assert(sizeof(T) == sizeof(std::uint32_t) && std::is_trivially_copyable_v<T>);

public:
    constexpr CompactOptional() noexcept = default;

    // NOLINTNEXTLINE(*-explicit-constructor): reads as std::optional does
    constexpr CompactOptional(std::nullopt_t /*none*/) noexcept {}

    // NOLINTNEXTLINE(*-explicit-constructor): reads as std::optional does
    constexpr CompactOptional(T value) noexcept : value_{value} {}

    // NOLINTNEXTLINE(*-explicit-constructor): reads as std::optional does
    constexpr CompactOptional(const std::optional<T>& value) noexcept
        : value_{value.value_or(none())} {}

    // NOLINTNEXTLINE(*-explicit-constructor): reads as std::optional does
    [[nodiscard]] constexpr operator std::optional<T>() const noexcept {
        return has_value() ? std::optional<T>{value_} : std::nullopt;
    }

    [[nodiscard]] constexpr bool has_value() const noexcept { return !same(value_, none()); }

    [[nodiscard]] constexpr explicit operator bool() const noexcept { return has_value(); }

    // Each of the three only where there is a value.
    [[nodiscard]] constexpr const T& operator*() const noexcept { return value_; }

    [[nodiscard]] constexpr const T* operator->() const noexcept { return &value_; }

    [[nodiscard]] constexpr const T& value() const {
        if (!has_value()) {
            throw std::bad_optional_access{};
        }
        return value_;
    }

    [[nodiscard]] constexpr T value_or(T other) const noexcept {
        return has_value() ? value_ : other;
    }

    constexpr void reset() noexcept { value_ = none(); }

    friend constexpr bool operator==(const CompactOptional& left,
                                     const CompactOptional& right) noexcept {
        return same(left.value_, right.value_);
    }

    friend constexpr bool operator==(const CompactOptional& left, const T& right) noexcept {
        return left.has_value() && same(left.value_, right);
    }

    friend constexpr bool operator==(const CompactOptional& left,
                                     const std::optional<T>& right) noexcept {
        return left == CompactOptional{right};
    }

    friend constexpr bool operator==(const CompactOptional& left,
                                     std::nullopt_t /*none*/) noexcept {
        return !left.has_value();
    }

    // As std::optional orders: none is below every value.
    friend constexpr std::strong_ordering operator<=>(const CompactOptional& left,
                                                      const CompactOptional& right) noexcept {
        return left.order() <=> right.order();
    }

private:
    [[nodiscard]] constexpr std::uint64_t order() const noexcept {
        if constexpr (std::is_integral_v<T>) {
            return has_value() ? std::uint64_t{value_} + 1 : 0;
        } else {
            return has_value() ? std::uint64_t{value_.index} + 1 : 0;
        }
    }

    [[nodiscard]] static constexpr T none() noexcept {
        return T{std::numeric_limits<std::uint32_t>::max()};
    }

    [[nodiscard]] static constexpr bool same(const T& left, const T& right) noexcept {
        if constexpr (std::is_integral_v<T>) {
            return left == right;
        } else {
            return left.index == right.index;
        }
    }

    T value_{none()};
};

}  // namespace nex
