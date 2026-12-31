// Programs of generic code for the slice 6 refactor: shapes that gen.mjs does not have, the three
// worst cases of the AnalysisScaling tests, and the list of the baseline programs.
//   node generics.mjs <folder> [shape:n ...]
// writes them into <folder>/w (the baseline and the worst cases when no shape is named) and prints
// their paths. A shape is one of this file or of gen.mjs. Nothing is written beside this script.
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const R = (n, f) => Array.from({ length: n }, (_, i) => f(i)).join('');
const C = (n, f) => Array.from({ length: n }, (_, i) => f(i)).join(', ');
const shapes = {
  // generic declarations of every kind, constraints, interface calls, literals, cases, methods
  gmix: n => R(n, k => `interface Shape${k} {
    fn area() -> u32
    fn name() -> u32
}
struct Sq${k}: Shape${k} {
    side: u32,
    fn area() -> u32 { return side * side }
    fn name() -> u32 { return ${k} }
}
struct Holder${k}<T> {
    value: T,
    count: usize = 0,
    fn size() -> usize { return count }
}
enum Tree${k}<T> {
    leaf(T),
    pair(T, T),
    none,
}
fn biggest${k}<T: Ordered + Copy>(a: T, b: T) -> T {
    if a < b {
        return b
    }
    return a
}
fn total${k}<T: Shape${k}>(a: T, b: T) -> u32 {
    return a.area() + b.area() + a.name()
}
fn hold${k}<T>(take x: T) -> Holder${k}<T> { return Holder${k} { value: x } }
fn pick${k}<T: Copy>(t: Tree${k}<T>, other: T) -> T {
    return match t {
        .leaf(v) => v,
        .pair(a, _) => a,
        .none => other,
    }
}
fn run${k}(a: u32, b: u64) -> u32 {
    let s = Sq${k} { side: a }
    let h = hold${k}(s)
    let m = biggest${k}(a, 3)
    let w = biggest${k}(b, 7)
    let t: Tree${k}<u32> = .pair(m, a)
    let p = pick${k}(t, h.value.side)
    let big: u64 = w + u64(p)
    return total${k}(h.value, Sq${k} { side: m }) + p + u32(h.value.side)
}
`),
  // long generic bodies: operators, comparisons and calls on type parameters
  gbodies: n => R(n, k => `fn b${k}<T: Ordered + Copy, U: Ordered + Copy>(a: T, b: T, c: U, d: U) -> T {
    var x = a
    var y = c
${R(10, i => `    if x < b {
        x = b
    }
    if y >= d {
        y = max${k}(y, d)
    }
`)}    return max${k}(x, b)
}
fn max${k}<V: Ordered + Copy>(a: V, b: V) -> V {
    if a < b {
        return b
    }
    return a
}
`),
  // generic types: fields, literals, receivers, methods
  gtypes: n => R(n, k => `struct G${k}<A, B> {
    a: A,
    b: B,
    c: Option<A> = .none,
    fn first(take other: A) -> Option<A> { return .some(other) }
}
struct W${k}<T> { inner: G${k}<T, u32>, list: [T; 4] }
fn use${k}(x: u8, y: u16) -> u32 {
    let g = G${k} { a: x, b: y }
    let h = G${k} { a: y, b: x }
    let n: u32 = 2
    let w = W${k} { inner: G${k} { a: x, b: n }, list: [x, x, x, x] }
    let i: G${k}<u64, bool> = G${k} { a: 4, b: true }
    return u32(h.b) + w.inner.b + u32(w.list[0]) + u32(g.a)
}
`),
  // Results through type parameters: conditions solved over the call graph
  gresults: n => `enum E { bad }\nfn may(a: u32) -> u32 throws(E) {\n    if a > 3 {\n        throw .bad\n    }\n    return a\n}\nfn p0<T>(take x: T) -> T { return x }\n` + R(n, i => `fn p${i + 1}<T>(take x: T) -> T {
    let y = p${i}(x)
    return p0(y)
}
fn q${i}<T>(take x: T, flag: bool) {
    if flag {
        q${(i + 1) % n}(x, false)
    } else {
        _ = x
    }
}
fn s${i}(a: u32) { q${i}(may(a), true) }
`),
  // conformance: interfaces with several methods, impls, generic callers
  gconform: n => R(n, k => `interface Iface${k} {
    fn a(x: u32) -> u32
    fn b(x: u32, y: u64) -> u64
    edit fn c()
    static fn d() -> u32
}
struct Imp${k}: Iface${k} {
    v: u32,
    fn a(x: u32) -> u32 { return x + v }
    fn b(x: u32, y: u64) -> u64 { return y }
    edit fn c() { v += 1 }
    static fn d() -> u32 { return 1 }
}
struct Ext${k} { v: u32 }
impl Iface${k} for Ext${k} {
    fn a(x: u32) -> u32 { return x }
    fn b(x: u32, y: u64) -> u64 { return y }
    edit fn c() { v += 1 }
    static fn d() -> u32 { return 2 }
}
fn call${k}<T: Iface${k}>(x: T) -> u32 { let y = x.b(1, 2)
    return x.a(1) + T.d() }
fn z${k}(x: Imp${k}, y: Ext${k}) -> u32 { return call${k}(x) + call${k}(y) }
`),
  // field defaults and evaluated array lengths of generic declarations: what needs.cpp orders
  gneeds: n => `const c0: usize = 1\nstruct D0<T> { v: T, n: usize = c0 }\n` + R(n, i => `const c${i + 1}: usize = c${i} + 1
struct D${i + 1}<T> {
    v: T,
    buf: [u8; c${i + 1}],
    prev: Option<D${i}<T>> = .none,
    n: usize = c${i + 1},
}
fn f${i}<T>(d: D${i + 1}<T>) -> usize { return d.n + d.buf.len }
comptime assert(c${i + 1} > 0)
`),
};

// The programs of three tests of tests/unit/analysis_scaling_test.cpp, at their sizes there:
// ManyReceiversThatEachDifferInOneOfManyTypeArguments,
// ManyCallsThatEachGiveAnotherInstanceWithManyArguments and
// ManyCallsThatUseInstancesWithManyArguments.
const kArguments = 100000;
const kParameters = 20000;
const worstCases = {
  receivers: () => {
    const calls = R(kArguments / 4, i => `    let p${i + 1} = p${i}.with(p${i})\n`);
    return `struct P<${C(kArguments, i => `A${i}`)}> {
    fn with<V>(v: V) -> P<V, ${C(kArguments - 1, i => `A${i + 1}`)}> { return self.with(v) }
}
fn g(p0: P<${C(kArguments, () => 'u8')}>) {
${calls}}
`;
  },
  instances_each: () => {
    const a = C(kArguments, i => `A${i}`);
    return `struct Many<${a}> {}\nfn make<${a}>(x: A0) -> Many<${a}> { return Many { } }\n`
      + R(kArguments, i => `fn c${i}(x: [u8; ${i + 1}]) { _ = make(x) }\n`);
  },
  uses: () => {
    const a = C(kParameters, i => `A${i}`);
    const b = C(kParameters, i => `B${i}`);
    const nested = `Option<A1>, [A2; 3], ${C(kParameters - 2, i => `A${i + 2}`)}`;
    const any = `[u8; 1], ${C(kParameters - 1, () => 'u8')}`;
    const use = i => {
      const x = `x: [u8; ${i + 1}]`;
      const y = `y: [u16; ${i + 1}]`;
      return [
        `fn c${i}(${x}) { _ = middle(x) }\n`,
        `fn c${i}(${x}, ${y}) { _ = ends(x, y) }\n`,
        `fn c${i}(${x}) { _ = nested(x) }\n`,
        `fn c${i}(${x}) { _ = take(first(x)) }\n`,
        `fn c${i}(${x}, ${y}) {\n    var m = first(x)\n    m = first(y)\n}\n`,
        `fn c${i}(${x}) -> usize { return first(x).f.len }\n`,
        `fn c${i}(${x}) -> usize { return match pick(x) { .a(v) => v.len, .b => 0 } }\n`,
        `fn c${i}(${x}) {\n    var m = first(x)\n    m = take(m)\n}\n`,
        `fn c${i}(${x}) {\n    let v = first(x)\n    let w: W = v\n}\n`,
      ][i % 9];
    };
    return `struct Many<${a}> { f: A0 }
enum Pick<${a}> { a(A0), b }
fn first<${a}>(x: A0) -> Many<${a}> { return first(x) }
fn middle<${a}>(x: A${kParameters / 2}) -> Many<${a}> { return middle(x) }
fn ends<${a}>(x: A0, y: A${kParameters - 1}) -> Many<${a}> { return ends(x, y) }
fn nested<${a}>(x: A1) -> Many<${nested}> { return nested(x) }
fn take<${b}>(m: Many<${b}>) -> Many<${b}> { return m }
fn pick<${a}>(x: A0) -> Pick<${a}> { return pick(x) }
type W = Many<${any}>
${R(kArguments, use)}`;
  },
};

export const genericNames = Object.keys(shapes);
export const worstNames = Object.keys(worstCases);

// The baseline of docs/specs/2026-12-26-slice-6-refactor.md: shape and size.
export const baseline = [
  ['mixed', 800], ['gmix', 1000], ['gbodies', 1200], ['gtypes', 1600], ['gresults', 4000],
  ['gconform', 2500], ['gneeds', 3000], ['generic_chain', 9000], ['instances', 2500],
  ['impls', 4000], ['constants', 10000], ['array_lengths', 8000],
];

// Writes programs into <folder>/w. make(shape, n) gives the path; names are the shapes of gen.mjs.
export async function generator(folder) {
  const out = path.join(path.resolve(folder), 'w');
  fs.mkdirSync(out, { recursive: true });
  // gen.mjs writes into w/ beside the script that node runs and reads that when it is loaded, so it
  // is loaded, once for each folder, as if that script stood in the folder.
  const script = process.argv[1];
  process.argv[1] = path.join(path.dirname(out), 'programs');
  let gen;
  try {
    gen = await import(`./gen.mjs?folder=${encodeURIComponent(out)}`);
  } finally {
    process.argv[1] = script;
  }
  const write = (name, text) => {
    const file = path.join(out, `${name}.nex`);
    fs.writeFileSync(file, text);
    return file;
  };
  return {
    names: gen.names,
    make: (shape, n) => shapes[shape] ? write(`${shape}_${n}`, shapes[shape](n)) : gen.make(shape, n).path,
    worst: name => write(name, worstCases[name]()),
  };
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const [folder, ...specs] = process.argv.slice(2);
  if (!folder) {
    console.error('usage: node generics.mjs <folder> [shape:n ...]');
    process.exit(2);
  }
  const programs = await generator(folder);
  const chosen = specs.length ? specs.map(spec => spec.split(':')) : baseline;
  for (const [shape, n] of chosen) console.log(programs.make(shape, Number(n)));
  if (!specs.length) for (const name of worstNames) console.log(programs.worst(name));
}
