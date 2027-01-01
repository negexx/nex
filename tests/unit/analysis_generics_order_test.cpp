// The guard of the slice 6 refactor (docs/specs/2026-12-26-slice-6-refactor.md, The proof of the
// same result, item 7): the numbers of the types, the numbers of the list nodes and what each
// holds, and the order of the instances of one small generic program. These are library results
// that no output of nex shows, so a change that interns or lists in another order fails here. The
// expected text is what the checker gave before the refactor; it is not to be updated to make a
// change pass.
#include "analysis/analysis.hpp"
#include "analysis_fixture.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <format>
#include <iterator>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

namespace {

using analysis_fixture::type_check;
using analysis_fixture::Typed;
using nex::analysis::ListNode;
using nex::analysis::ListRef;
using nex::analysis::TypeRef;
using nex::analysis::TypeTable;

// Each type parameter has a name of its own, so that a type is told apart by its spelling. wide
// takes more arguments than one list node holds.
constexpr std::string_view kProgram{R"(
interface Shape { fn area() -> u32 }
enum E { bad }
const side: usize = 2 + 2
struct Sq<N>: Shape {
    fn area() -> u32 {
        return 1
    }
}
struct Disc {}
impl Shape for Disc {
    fn area() -> u32 {
        return 3
    }
}
struct Pair<A: Copy, B: Copy> {
    first: A
    second: B
}
enum Slot<C> { empty, full(C) }
struct Grid<V: Copy> {
    row: [V; side]
    v: V
    pub fn get() -> V {
        return self.v
    }
    fn with<W: Copy>(other: W) -> Pair<V, W> {
        return Pair { first: self.v, second: other }
    }
}
fn total<S: Shape>(take s: S) -> u32 {
    return s.area()
}
fn swap<L: Copy, R: Copy>(p: Pair<L, R>) -> Pair<R, L> {
    return Pair { first: p.second, second: p.first }
}
fn risky<X: Copy>(x: X) -> X throws(E) {
    return x
}
fn pick<Y: Copy>(o: Option<Y>, other: Y) -> Y {
    return other
}
fn twice<Z: Copy>(z: Z) -> Pair<Z, Option<Z>> {
    let p = swap(Pair { first: Option.some(z), second: z })
    return p
}
fn wide<G0: Copy, G1: Copy, G2: Copy, G3: Copy, G4: Copy, G5: Copy, G6: Copy, G7: Copy, G8: Copy,
        G9: Copy, G10: Copy, G11: Copy, G12: Copy, G13: Copy, G14: Copy, G15: Copy, G16: Copy,
        G17: Copy>(g0: G0, g1: G1, g2: G2, g3: G3, g4: G4, g5: G5, g6: G6, g7: G7, g8: G8, g9: G9,
                   g10: G10, g11: G11, g12: G12, g13: G13, g14: G14, g15: G15, g16: G16, g17: G17) {
    _ = risky(g17) catch g17
}
fn use_all(g: Grid<u8>, q: Sq<i16>, take d: Disc, s: Slot<Pair<u8, bool>>) -> u32 {
    let w = g.with(true)
    let t = twice(g.get())
    let u = swap(w)
    let n = pick(Option.none, g.get())
    let r = risky(n) catch 0
    let e = Slot.full(r)
    let x: u16 = 1
    wide(x, n, x, n, x, n, x, n, x, n, x, n, x, n, x, n, x, true)
    return total(take q) + total(take d)
}
)"};

[[nodiscard]] Typed checked() {
    Typed typed = type_check({{.path = "main", .text = std::string{kProgram}}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              std::vector<names_fixture::Reported>{});
    return typed;
}

[[nodiscard]] std::string spelled(const Typed& typed, ListRef list) {
    return typed.analysis.types.spell_arguments(list, typed.checked.resolution);
}

// "number type, list of its arguments", one line for each type.
[[nodiscard]] std::string types_of(const Typed& typed) {
    const TypeTable& types = typed.analysis.types;
    std::string out;
    for (std::uint32_t id = 0; id < types.size(); ++id) {
        const TypeRef type{.index = id};
        std::format_to(std::back_inserter(out), "{} {}, list {}\n", id,
                       types.spell(type, typed.checked.resolution),
                       types.get(type).arguments.index);
    }
    return out;
}

// "number <types>: what the node holds", one line for each list node. A node of height 0 holds
// numbers of types, one above it numbers of list nodes.
[[nodiscard]] std::string lists_of(const Typed& typed) {
    const TypeTable& types = typed.analysis.types;
    std::string out;
    for (std::uint32_t id = 0; id < types.lists(); ++id) {
        const ListNode node = types.list_node(ListRef{.index = id});
        std::format_to(std::back_inserter(out), "{} {}: {}", id,
                       spelled(typed, ListRef{.index = id}), node.height == 0 ? "types" : "lists");
        for (const std::uint32_t item : node.items | std::views::take(node.count)) {
            std::format_to(std::back_inserter(out), " {}", item);
        }
        out += '\n';
    }
    return out;
}

// "name<arguments>, lists owner own", one line for each instance, in the order reached.
[[nodiscard]] std::string instances_of(const Typed& typed) {
    std::string out;
    for (const nex::analysis::Instance& instance : typed.analysis.instances) {
        const nex::names::Symbol& named =
            nex::names::symbol(typed.checked.resolution, instance.declaration);
        const std::string owner = spelled(typed, instance.type_arguments);
        const std::string own = spelled(typed, instance.arguments);
        // A method is written after the struct that declares it.
        const std::string name =
            named.kind == nex::names::SymbolKind::method && named.parent
                ? std::format("{}{}.{}{}",
                              nex::names::symbol(typed.checked.resolution, *named.parent).name,
                              owner, named.name, own)
                : std::format("{}{}{}", named.name, owner, own);
        std::format_to(std::back_inserter(out), "{}, lists {} {}\n", name,
                       instance.type_arguments.index, instance.arguments.index);
    }
    return out;
}

TEST(AnalysisGenericsOrder, TypesKeepTheirNumbers) {
    EXPECT_EQ(types_of(checked()),
              R"(0 <handed off>, list 0
1 usize, list 0
2 bool, list 0
3 void, list 0
4 <error>, list 0
5 u32, list 0
6 E, list 0
7 N, list 0
8 Sq<N>, list 1
9 Disc, list 0
10 A, list 0
11 B, list 0
12 Pair<A, B>, list 2
13 C, list 0
14 Slot<C>, list 3
15 V, list 0
16 Grid<V>, list 4
17 W, list 0
18 Pair<V, W>, list 5
19 S, list 0
20 R, list 0
21 L, list 0
22 Pair<L, R>, list 6
23 Pair<R, L>, list 7
24 X, list 0
25 Result<X, E>, list 8
26 Y, list 0
27 Option<Y>, list 9
28 Z, list 0
29 Option<Z>, list 10
30 Pair<Z, Option<Z>>, list 11
31 G0, list 0
32 G1, list 0
33 G2, list 0
34 G3, list 0
35 G4, list 0
36 G5, list 0
37 G6, list 0
38 G7, list 0
39 G8, list 0
40 G9, list 0
41 G10, list 0
42 G11, list 0
43 G12, list 0
44 G13, list 0
45 G14, list 0
46 G15, list 0
47 G16, list 0
48 G17, list 0
49 u8, list 0
50 Grid<u8>, list 12
51 i16, list 0
52 Sq<i16>, list 13
53 Pair<u8, bool>, list 14
54 Slot<Pair<u8, bool>>, list 15
55 [V; 4], list 4
56 Pair<Option<Z>, Z>, list 20
57 Result<G17, E>, list 22
58 Pair<u8, W>, list 28
59 Option<<handed off>>, list 23
60 Option<u8>, list 12
61 Pair<u8, Option<u8>>, list 31
62 Pair<bool, u8>, list 32
63 Result<u8, E>, list 33
64 Slot<u8>, list 12
65 u16, list 0
)");
}

TEST(AnalysisGenericsOrder, ListsKeepTheirNumbersAndWhatTheyHold) {
    EXPECT_EQ(lists_of(checked()),
              R"(0 : types
1 <N>: types 7
2 <A, B>: types 10 11
3 <C>: types 13
4 <V>: types 15
5 <V, W>: types 15 17
6 <L, R>: types 21 20
7 <R, L>: types 20 21
8 <X, E>: types 24 6
9 <Y>: types 26
10 <Z>: types 28
11 <Z, Option<Z>>: types 28 29
12 <u8>: types 49
13 <i16>: types 51
14 <u8, bool>: types 49 2
15 <Pair<u8, bool>>: types 53
16 <<handed off>, <handed off>>: types 0 0
17 <W>: types 17
18 <S>: types 19
19 <X>: types 24
20 <Option<Z>, Z>: types 29 28
21 <<handed off>, E>: types 0 6
22 <G17, E>: types 48 6
23 <<handed off>>: types 0
24 <G17>: types 48
25 <G0, G1, G2, G3, G4, G5, G6, G7, G8, G9, G10, G11, G12, G13, G14, G15>: types 31 32 33 34 35 36 37 38 39 40 41 42 43 44 45 46
26 <G16, G17>: types 47 48
27 <G0, G1, G2, G3, G4, G5, G6, G7, G8, G9, G10, G11, G12, G13, G14, G15, G16, G17>: lists 25 26
28 <u8, W>: types 49 17
29 <bool>: types 2
30 <<handed off>, Option<<handed off>>>: types 0 59
31 <u8, Option<u8>>: types 49 60
32 <bool, u8>: types 2 49
33 <u8, E>: types 49 6
34 <<handed off>, <handed off>, <handed off>, <handed off>, <handed off>, <handed off>, <handed off>, <handed off>, <handed off>, <handed off>, <handed off>, <handed off>, <handed off>, <handed off>, ...: types 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0
35 <<handed off>, <handed off>, <handed off>, <handed off>, <handed off>, <handed off>, <handed off>, <handed off>, <handed off>, <handed off>, <handed off>, <handed off>, <handed off>, <handed off>, ...: lists 34 16
36 <u16, bool>: types 65 2
37 <u16, u8, u16, u8, u16, u8, u16, u8, u16, u8, u16, u8, u16, u8, u16, u8>: types 65 49 65 49 65 49 65 49 65 49 65 49 65 49 65 49
38 <u16, u8, u16, u8, u16, u8, u16, u8, u16, u8, u16, u8, u16, u8, u16, u8, u16, bool>: lists 37 36
39 <Sq<i16>>: types 52
40 <Disc>: types 9
41 <Option<<handed off>>, <handed off>>: types 59 0
42 <Option<u8>, u8>: types 60 49
)");
}

TEST(AnalysisGenericsOrder, InstancesKeepTheirOrder) {
    EXPECT_EQ(instances_of(checked()),
              R"(Grid<u8>, lists 12 0
Sq<i16>, lists 13 0
Slot<Pair<u8, bool>>, lists 15 0
Pair<u8, bool>, lists 14 0
Grid<u8>.with<bool>, lists 12 29
twice<u8>, lists 0 12
Grid<u8>.get, lists 12 0
swap<u8, bool>, lists 0 14
pick<u8>, lists 0 12
risky<u8>, lists 0 12
Slot<u8>, lists 12 0
wide<u16, u8, u16, u8, u16, u8, u16, u8, u16, u8, u16, u8, u16, u8, u16, u8, u16, bool>, lists 0 38
total<Sq<i16>>, lists 0 39
total<Disc>, lists 0 40
Pair<u8, Option<u8>>, lists 31 0
swap<Option<u8>, u8>, lists 0 42
Pair<Option<u8>, u8>, lists 42 0
Pair<bool, u8>, lists 32 0
risky<bool>, lists 0 29
Sq<i16>.area, lists 13 0
)");
}

}  // namespace
