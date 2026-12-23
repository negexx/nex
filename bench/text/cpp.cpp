// The same work in C++23 with the standard library, as a C++ programmer would write it.
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <iterator>
#include <malloc.h>
#include <new>
#include <string>
#include <string_view>
#include <unordered_map>
using std::string_view;
using u64 = std::uint64_t;
using u8 = unsigned char;

// Counted in the same counters as the Rust allocator; the same process heap is behind both.
extern "C" void tb_plus(size_t);
extern "C" void tb_minus(size_t);
void* operator new(size_t n) { void* p = std::malloc(n); if (!p) throw std::bad_alloc(); tb_plus(n); return p; }
void operator delete(void* p) noexcept { if (p) { tb_minus(_msize(p)); std::free(p); } }
void operator delete(void* p, size_t n) noexcept { if (p) { tb_minus(n); std::free(p); } }

struct Span { std::uint32_t off, len; string_view of(const char* t) const { return {t + off, len}; } };
struct Rec { Span path; u64 count; std::uint32_t mask; };
struct Point { std::int32_t x, y; };
template <> struct std::formatter<Point> {
    constexpr auto parse(std::format_parse_context& c) { return c.begin(); }
    auto format(const Point& p, std::format_context& c) const { return std::format_to(c.out(), "({}, {})", p.x, p.y); }
};
struct Hash { using is_transparent = void; size_t operator()(string_view s) const { return std::hash<string_view>{}(s); } };
struct Stats { u64 files, bytes; };
using Map = std::unordered_map<std::string, u64, Hash, std::equal_to<>>;

static void use_part(u64& a, string_view p) { a = a * 5 + p.size() * 256 + (p.empty() ? 0 : u8(p[0])); }
template <class T> static bool number(string_view s, T& v) {
    auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    return r.ec == std::errc() && r.ptr == s.data() + s.size();
}
static bool cut(string_view& s, string_view q, string_view& part) {
    size_t k = s.find(q);
    if (k == string_view::npos) return false;
    part = s.substr(0, k);
    s.remove_prefix(k + q.size());
    return true;
}

extern "C" {
size_t cpp_find(const char* h, size_t n, const char* q, size_t m) { return m == 1 ? string_view(h, n).find(*q) : string_view(h, n).find(string_view(q, m)); }
size_t cpp_rfind(const char* h, size_t n, char b) { return string_view(h, n).rfind(b); }

u64 cpp_lines(const char* p, size_t n) {
    string_view s(p, n);
    u64 a = 0;
    while (!s.empty()) {
        size_t k = s.find('\n');
        string_view line = s.substr(0, k);
        if (k == string_view::npos) { use_part(a, line); break; }
        s.remove_prefix(k + 1);
        if (line.ends_with('\r')) line.remove_suffix(1);
        use_part(a, line);
    }
    return a;
}
u64 cpp_split_records(const char* t, const Span* r, size_t n) {
    u64 a = 0;
    for (size_t i = 0; i < n; ++i) {
        string_view s = r[i].of(t);
        while (true) {
            size_t k = s.find(',');
            use_part(a, s.substr(0, k));
            if (k == string_view::npos) break;
            s.remove_prefix(k + 1);
        }
    }
    return a;
}
u64 cpp_split2(const char* p, size_t n) {
    string_view s(p, n), part;
    u64 a = 0;
    while (cut(s, ", ", part)) use_part(a, part);
    use_part(a, s);
    return a;
}
u64 cpp_parse(const char* t, const Span* r, size_t n) {
    u64 a = 0;
    for (size_t i = 0; i < n; ++i) { u64 v; if (!number(r[i].of(t), v)) std::abort(); a += v; }
    return a;
}

u64 cpp_arms(const char* t, const Span* r, size_t n) {
    u64 a = 0;
    for (size_t i = 0; i < n; ++i) {
        string_view s = r[i].of(t), rest = s, url;
        u64 x = 4;
        std::uint16_t status;
        size_t k;
        if (s.starts_with("GET ") && (rest.remove_prefix(4), cut(rest, " ", url)) && number(rest, status)) x = 1 + url.size() * 8 + u64(status) * 4096;
        else if (s.starts_with('#')) x = 2;
        else if ((k = s.find('=')) != string_view::npos) x = 3 + k * 8 + (s.size() - k - 1) * 4096;
        a = a * 3 + x;
    }
    return a;
}
u64 cpp_access(const char* t, const Span* r, size_t n) {
    u64 a = 0;
    for (size_t i = 0; i < n; ++i) {
        string_view s = r[i].of(t), ip, time, method, path, ver, code;
        std::uint16_t status;
        u64 bytes, x = 1;
        if (cut(s, " - - [", ip) && cut(s, "] \"", time) && cut(s, " ", method) && cut(s, " HTTP/", path) && cut(s, "\" ", ver) && cut(s, " ", code)
            && number(code, status) && number(s, bytes))
            x = ip.size() + time.size() * 3 + method.size() * 5 + path.size() * 7 + ver.size() * 11 + u64(status) * 13 + bytes * 17;
        a = a * 3 + x;
    }
    return a;
}

u64 cpp_ints(const u64* v, size_t n) {
    char buf[4096 + 32];
    size_t at = 0;
    u64 sum = 0;
    for (size_t i = 0; i < n; ++i) {
        if (at > 4096) at = 0;
        size_t k = std::to_chars(buf + at, buf + sizeof buf, v[i]).ptr - (buf + at);
        at += k;
        sum += k;
    }
    volatile char keep = buf[0];
    (void)keep;
    return sum;
}
u64 cpp_line(int kind, const char* t, const Rec* r, size_t n) {
    constexpr size_t clear = 32768;
    u64 sum = 0;
    std::string o;
    if (kind != 2) o.reserve(clear + 256);
    for (size_t i = 0; i < n; ++i) {
        string_view path = r[i].path.of(t);
        if (kind == 2) { sum += std::format("{}: {:>6} files, {:08x}\n", path, r[i].count, r[i].mask).size(); continue; }
        if (o.size() > clear) { sum += o.size(); o.clear(); }
        if (kind == 0) { std::format_to(std::back_inserter(o), "{}: {:>6} files, {:08x}\n", path, r[i].count, r[i].mask); continue; }
        char b[20], h[8];
        size_t c = std::to_chars(b, b + 20, r[i].count).ptr - b, k = std::to_chars(h, h + 8, r[i].mask, 16).ptr - h;
        o += path;
        o += ": ";
        if (c < 6) o.append(6 - c, ' ');
        o.append(b, c);
        o += " files, ";
        o.append(8 - k, '0');
        o.append(h, k);
        o += '\n';
    }
    return sum + o.size();
}
u64 cpp_points(const Point* p, size_t n) {
    constexpr size_t clear = 32768;
    u64 sum = 0;
    std::string o;
    o.reserve(clear + 256);
    for (size_t i = 0; i < n; ++i) {
        if (o.size() > clear) { sum += o.size(); o.clear(); }
        std::format_to(std::back_inserter(o), "at {}\n", p[i]);
    }
    return sum + o.size();
}

u64 cpp_strings(const char* t, const Span* r, size_t n) {
    u64 a = 0;
    for (size_t i = 0; i < n; ++i) { std::string s(r[i].of(t)); const volatile char* keep = s.data(); (void)*keep; a += s.size(); }
    return a;
}
u64 cpp_append3(const char* t, const Span* r, size_t n) {
    u64 a = 0;
    for (size_t i = 0; i < n; ++i) {
        string_view v = r[i].of(t);
        size_t k = v.size() / 3;
        std::string s;
        s += v.substr(0, k);
        s += v.substr(k, k);
        s += v.substr(2 * k);
        const volatile char* keep = s.data();
        (void)*keep;
        a += s.size();
    }
    return a;
}
Map* cpp_map_build(const char* t, const Span* r, size_t n) {
    auto* m = new Map;
    for (size_t i = 0; i < n; ++i) { string_view q = r[i].of(t); if (m->find(q) == m->end()) m->emplace(q, i); }
    return m;
}
void cpp_map_free(Map* m) { delete m; }
u64 cpp_map_find(const Map* m, const char* t, const Span* r, size_t n) {
    u64 a = 0;
    for (size_t i = 0; i < n; ++i) { auto it = m->find(r[i].of(t)); a = a * 3 + (it == m->end() ? 7 : it->second + 8); }
    return a;
}
u64 cpp_map_walk(const Map* m) {
    u64 a = 0;
    for (const auto& [k, v] : *m) a += k.size() * 7 + u8(k[0]) * v;
    return a;
}

std::int64_t cpp_log(const char* p, size_t n, char* out, size_t room) {
    std::unordered_map<std::string, Stats, Hash, std::equal_to<>> totals;
    string_view log(p, n);
    while (!log.empty()) {
        size_t k = log.find('\n');
        string_view line = log.substr(0, k);
        if (k == string_view::npos) log = {};
        else { log.remove_prefix(k + 1); if (line.ends_with('\r')) line.remove_suffix(1); }
        size_t at = line.rfind(' ');
        if (at == string_view::npos) return -1;
        u64 size;
        if (!number(line.substr(at + 1), size)) return -2;
        string_view path = line.substr(0, at);
        auto it = totals.find(path);
        if (it == totals.end()) it = totals.emplace(path, Stats{}).first;
        ++it->second.files;
        it->second.bytes += size;
    }
    std::string o;
    for (const auto& [path, s] : totals) std::format_to(std::back_inserter(o), "{} {}\n", path, s.bytes);
    if (o.size() <= room) std::memcpy(out, o.data(), o.size());
    return std::int64_t(o.size());
}
}
