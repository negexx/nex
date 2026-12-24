// node gen.mjs <shape> <n> : writes w/<shape>_<n>.nex or a package folder, prints path
import fs from 'node:fs';
import path from 'node:path';
const here = path.dirname(process.argv[1]);
const R = (n, f) => Array.from({ length: n }, (_, i) => f(i)).join('');
const own = `fn consume(take packet: Buffer<u8>) { }
fn peek(packet: Buffer<u8>) { }
fn look(v: View<u8>) { }
fn fresh() -> Buffer<u8> => fresh()
`;
// A module of ordinary code, about 100 lines a unit (k names it).
const unit = k => `pub enum DecodeError${k} { missing_length, truncated }

struct Id${k} { value: u64 }

enum Lookup${k} {
    found(Id${k}),
    missing,
    unavailable,
}

interface Sink${k} {
    edit fn record(celsius: u8)
}

struct Report${k}: Sink${k} {
    peak: Option<u8> = .none,
    alerts: usize = 0,

    pub edit fn record(celsius: u8) {
        let next = match peak {
            .none => celsius,
            .some(previous) => largest${k}(previous, celsius),
        }
        peak = .some(next)
        if celsius >= limit${k} {
            alerts += 1
        }
    }

    fn is_quiet() -> bool {
        return alerts == 0
    }
}

const limit${k}: u8 = 80

fn largest${k}<T: Ordered + Copy>(a: T, b: T) -> T {
    if a < b {
        return b
    }
    return a
}

// One byte counts the readings.
pub fn payload${k}(input: View<u8>) -> View<u8> throws(DecodeError${k}) {
    if input.len == 0 {
        throw .missing_length
    }
    let count = usize(input[0])
    let body = input[1..]
    if count > body.len {
        throw .truncated
    }
    return body[..count]
}

fn scan${k}<T: Sink${k}>(packet: View<u8>, edit sink: T) throws(DecodeError${k}) {
    let readings = payload${k}(packet)?
    for i in 0..readings.len {
        sink.record(readings[i])
    }
}

fn code${k}(take result: Lookup${k}) -> u8 {
    return match result {
        .found(_)    => 0,
        .missing     => 1,
        .unavailable => 2,
    }
}

fn sum${k}(input: View<u8>, scale: usize) -> usize {
    var total: usize = 0
    for i in 0..input.len {
        if input[i] > 10 {
            total += usize(input[i]) * scale + 1
        } else {
            total += (scale + i) / 2
        }
    }
    return total
}

fn fill${k}(edit packet: Buffer<u8>) {
    let w: ViewMut<u8> = packet
    w[0] = 1
    w[1] = 2
}

fn run${k}(take spare: Buffer<u8>, flag: bool) -> usize throws(DecodeError${k}) {
    let packet: [u8; 6] = [3, 72, 81, 80, 1, 99]
    var report = Report${k} {}
    scan${k}(packet, report)?
    let size = sum${k}(spare[..], 3)
    if flag {
        let kept = spare
        return kept.len + size
    }
    return report.alerts + size + usize(code${k}(.found(Id${k} { value: ${k} })))
}

`;
const shapes = {
  mixed: n => R(n, unit),
  functions: n => `fn f0(a: u32, b: u32, flag: bool) -> u32 { return a }\n` + R(n, i => `fn f${i + 1}(a: u32, b: u32, flag: bool) -> u32 {
    let x = a / 3 + b
    var y = x
    if flag {
        y += f${i}(x, a, false)
    } else {
        y = y - b
    }
    for k in 0..4 {
        y += b / 2
    }
    return y
}
`),
  types: n => `struct S0 { a: u32, b: u64 }\nenum E0 { p(S0), q }\n` + R(n, i => `struct S${i + 1} {
    a: u32,
    b: Option<u64>,
    c: S${Math.floor(i / 2)},
    d: [u16; ${i % 50 + 1}],

    fn total() -> u32 {
        return a + c.a
    }
}
enum E${i + 1} {
    p(S${i}),
    q(u32),
    r,
}
fn m${i + 1}(take e: E${i + 1}) -> u32 {
    return match e {
        .p(_) => 1,
        .q(v) => v,
        .r    => 0,
    }
}
`),
  // 3 instances a unit: at most 10,000 in all
  instances: n => `struct Box<T> { value: T }
struct Pair<A, B> { a: A, b: B }
fn wrap<T>(take x: T) -> Box<T> { return Box { value: x } }
fn both<A, B>(take a: A, take b: B) -> Pair<A, B> { return Pair { a: a, b: b } }
` + R(n, i => `struct T${i} { v: u32 }
fn use${i}(take x: T${i}, take z: T${i}, y: u32) -> u32 {
    let w = wrap(x)
    let p = both(z, y)
    return w.value.v + p.a.v + p.b
}
`),
  // one concrete call starts a chain of generic functions
  generic_chain: n => `fn g0<T: Copy>(x: T) -> T { return x }\n` + R(n, i => `fn g${i + 1}<T: Copy>(x: T) -> T {
    let y = g${i}(x)
    return y
}
`) + `fn start(x: u32) -> u32 { return g${n}(x) }\n`,
  deep: n => `fn id(a: u32) -> u32 { return a }\n` + R(n, i => `fn d${i}(a: u32, b: u32) -> u32 {
    let x = ${'(a + '.repeat(100)}b${')'.repeat(100)}
    let y = ${'id('.repeat(100)}x${')'.repeat(100)}
    return y
}
`),
  long_sum: n => `fn s(a: u32, b: u32) -> u32 {\n    return a` + R(n, i => ` +\n        b`) + `\n}\n`,
  // one function, everything local ends soon
  locals_short: n => own + `fn g(flag: bool) {\n` + R(n, i => `    let b${i} = fresh()
    let v${i} = b${i}[..]
    look(v${i})
    if flag {
        peek(b${i})
    }
    consume(b${i})
`) + `}\n`,
  // the same units, many functions of 50 units
  locals_split: n => own + R(Math.ceil(n / 50), j => `fn g${j}(flag: bool) {\n` + R(50, i => `    let b${i} = fresh()
    let v${i} = b${i}[..]
    look(v${i})
    if flag {
        peek(b${i})
    }
    consume(b${i})
`) + `}\n`),
  // one function, all owners live to the end and moved there
  owners_live: n => own + `fn g(flag: bool) {\n` + R(n, i => `    let b${i} = fresh()\n    if flag {\n        peek(b${i})\n    }\n`) + R(n, i => `    consume(b${i})\n`) + `}\n`,
  // one function, all views live to the end, an owner each
  views_live: n => own + `fn g(flag: bool) {\n` + R(n, i => `    let b${i} = fresh()\n    let v${i} = b${i}[..]\n    if flag {\n        peek(b${i})\n    }\n`) + R(n, i => `    look(v${i})\n`) + `}\n`,
  // the same views, no branches
  views_flat: n => own + `fn g() {\n` + R(n, i => `    let b${i} = fresh()\n    let v${i} = b${i}[..]\n`) + R(n, i => `    look(v${i})\n`) + `}\n`,
  // one var view, given again on branches
  view_rebound: n => own + `fn g(flag: bool, take p: Buffer<u8>, take q: Buffer<u8>) {\n    var v = p[..]\n` + R(n, i => `    if flag {\n        v = ${i % 2 ? 'p' : 'q'}[..]\n    }\n    look(v)\n`) + `}\n`,
  // holder struct, field stores on branches
  // moves on the arms of a long match
  big_match: n => own + `enum K { ${Array.from({ length: n }, (_, i) => 'c' + i).join(', ')} }\nfn g(k: K, take p: Buffer<u8>) -> usize {\n    return match k {\n` + R(n, i => `        .c${i} => ${i},\n`) + `    }\n}\n`,
  constants: n => `const c0: usize = 1\n` + R(n, i => `const c${i + 1}: usize = c${i} + 1\ncomptime assert(c${i + 1} > 0)\n`),
  array_lengths: n => `const c0: usize = 1\n` + R(n, i => `const c${i + 1}: usize = c${i} + 1\nfn a${i}(x: [u8; c${i + 1}]) -> usize { return x.len }\n`),
  tests: n => R(n, i => `test "case ${i}" {\n    let a: [u8; 3] = [1, 2, ${i % 200}]\n    expect.equal(a.len, 3)\n    expect.equal(a[0], 1)\n}\n`),
  // more shapes that look for growth
  try_owners: n => own + 'enum E { bad }\nfn make(flag: bool) -> Buffer<u8> throws(E) {\n    if flag {\n        throw .bad\n    }\n    return fresh()\n}\nfn g(flag: bool) throws(E) {\n' + R(n, i => `    let b${i} = make(flag)?\n`) + R(n, i => `    consume(b${i})\n`) + '}\n',
  return_owners: n => own + 'fn g(flag: bool) {\n' + R(n, i => `    let b${i} = fresh()\n    if flag {\n        return\n    }\n`) + '}\n',
  view_chain: n => own + 'fn g(take p: Buffer<u8>, flag: bool) {\n    let v0 = p[..]\n' + R(n, i => `    let v${i + 1} = v${i}[..]\n    if flag {\n        look(v${i})\n    }\n`) + `    look(v${n})\n    consume(p)\n}\n`,
  views_one_owner: n => own + 'fn g(take p: Buffer<u8>, flag: bool) {\n' + R(n, i => `    let v${i} = p[..]\n    if flag {\n        look(v${i})\n    }\n`) + R(n, i => `    look(v${i})\n`) + '    consume(p)\n}\n',
  views_loop: n => own + 'fn g(take p: Buffer<u8>, m: usize) {\n' + R(n, i => `    var v${i} = p[..]\n`) + '    for _ in 0..m {\n' + R(n, i => `        look(v${i})\n        v${i} = v${(i + 1) % n}[..]\n`) + '    }\n    consume(p)\n}\n',
  vars_loop: n => 'fn g(m: usize) -> usize {\n' + R(n, i => `    var v${i}: usize = ${i}\n`) + '    for _ in 0..m {\n' + R(n, i => `        v${i} += v${(i + 1) % n}\n`) + '    }\n    return v0\n}\n',
  owner_loop: n => own + 'fn g(m: usize) {\n' + R(n, i => `    var v${i} = fresh()\n`) + '    for _ in 0..m {\n' + R(n, i => `        consume(v${i})\n        v${i} = fresh()\n`) + '    }\n}\n',
  results: n => 'enum E { bad }\nfn t(a: u32) -> u32 throws(E) {\n    if a > 3 {\n        throw .bad\n    }\n    return a\n}\nfn g(a: u32) -> u32 throws(E) {\n    var y = a\n' + R(n, i => `    let r${i} = t(y)\n    y += match r${i} {\n        .ok(v) => v,\n        .err(_) => 0,\n    }\n`) + '    return y\n}\n',
  else_if: n => 'fn g(a: u32) -> u32 {\n    if a == 0 {\n        return 0\n' + R(n, i => `    } else if a == ${i + 1} {\n        return ${i}\n`) + '    }\n    return 9\n}\n',
  struct_chain: n => own + 'struct C0 { a: u32 }\n' + R(n, i => `struct C${i + 1} { a: C${i}, b: u32 }\nfn h${i}(take c: C${i + 1}) -> u32 { return c.b }\n`),
  big_struct: n => `struct B {\n${R(n, i => `    f${i}: u32,\n`)}}\nfn mk() -> B {\n    return B {\n${R(n, i => `        f${i}: ${i},\n`)}    }\n}\nfn sum(b: B) -> u32 {\n    var t: u32 = 0\n${R(n, i => `    t += b.f${i}\n`)}    return t\n}\n`,
  methods: n => `struct M {\n    x: u32,\n\n${R(n, i => `    fn m${i}(a: u32) -> u32 {\n        return x + a\n    }\n`)}}\nfn all(m: M) -> u32 {\n    var t: u32 = 0\n${R(n, i => `    t += m.m${i}(${i})\n`)}    return t\n}\n`,
  impls: n => 'interface Area {\n    fn area() -> u32\n}\nfn twice<T: Area>(x: T) -> u32 { return x.area() + x.area() }\n' + R(n, i => `struct I${i}: Area {\n    v: u32,\n\n    fn area() -> u32 {\n        return v\n    }\n}\nfn z${i}(x: I${i}) -> u32 { return twice(x) }\n`),
  nested: n => R(n, j => `fn n${j}(a: u32) -> u32 {\n    var y = a\n` + R(60, i => `if y > ${i} {\nlet q${i} = y\nfor _ in 0..2 {\ny += q${i}\n`) + R(60, i => '}\n}\n') + '    return y\n}\n'),
  edit_calls: n => own + 'fn put(edit p: Buffer<u8>, n: usize) { }\nfn g(edit p: Buffer<u8>, flag: bool) {\n' + R(n, i => `    put(p, ${i})\n    if flag {\n        put(p, p.len)\n    }\n`) + '}\n',
  array_lit: n => 'fn g() -> usize {\n    let a: [usize; ' + n + '] = [' + R(n, i => (i ? ', ' : '') + (i % 200)) + ']\n    return a.len\n}\n',
  err_move_branch: n => own + 'fn e(flag: bool) {\n' + R(n, i => `    let p${i} = fresh()\n    if flag {\n        consume(p${i})\n    }\n    peek(p${i})\n`) + '}\n',
  err_loan_branch: n => own + 'fn e(flag: bool) {\n' + R(n, i => `    var p${i} = fresh()\n    let v${i} = p${i}[..]\n    if flag {\n        p${i}.clear()\n    }\n    look(v${i})\n`) + '}\n',
  err_late_branch: n => own + 'fn e(flag: bool, p: Buffer<u8>) -> View<u8> {\n' + R(n, i => `    let x${i} = fresh()\n    if flag {\n        return x${i}[..]\n    }\n`) + '    return p[..]\n}\n',
  one_binding: n => own + 'fn g(flag: bool' + R(n, i => `, take p${i}: Buffer<u8>`) + ') {\n    var v = p0[..]\n' + R(n - 1, i => `    if flag {\n        v = p${i + 1}[..]\n    }\n`) + '    look(v)\n' + R(n, i => `    consume(p${i})\n`) + '}\n',
  views_edit_loop: n => own + 'fn g(m: usize, flag: bool) {\n' + R(n, i => `    var b${i} = fresh()\n`) + '    for _ in 0..m {\n' + R(n, i => `        let v${i} = b${i}[..]\n        if flag {\n            look(v${i})\n        }\n        b${i}.clear()\n`) + '    }\n}\n',
  comments: n => R(n, i => `// comment line number ${i} with some ordinary words in it, long enough\n`),
  err_oneline: n => 'fn e(a: u32) -> u32 { return a' + R(n, i => ' + missing' + i) + ' }\n',
  err_type: n => R(n, i => `fn e${i}(a: u32) -> u32 {\n    let x: bool = a\n    return a\n}\n`),
  err_name: n => R(n, i => `fn e${i}(a: u32) -> u32 {\n    return missing${i}\n}\n`),
  err_syntax: n => R(n, i => `fn e${i}(a: u32) -> u32 {\n    let = a\n    return a\n}\n`),
  err_move: n => own + R(n, i => `fn e${i}(take p: Buffer<u8>) {\n    consume(p)\n    peek(p)\n}\n`),
  err_loan: n => own + R(n, i => `fn e${i}(take p: Buffer<u8>) {\n    let v = p[..]\n    p.clear()\n    look(v)\n}\n`),
  err_loan_one: n => own + `fn e() {\n` + R(n, i => `    var p${i} = fresh()\n    let v${i} = p${i}[..]\n    p${i}.clear()\n    look(v${i})\n`) + `}\n`,
  err_move_one: n => own + `fn e() {\n` + R(n, i => `    let p${i} = fresh()\n    consume(p${i})\n    peek(p${i})\n`) + `}\n`,
};
const pkg = {
  // one module that all import, by name
  hub: n => [['hub.nex', R(n, i => `pub fn h${i}(a: u32) -> u32 { return a }\n`)], ...Array.from({ length: n }, (_, k) => ['w' + k + '.nex', `import hub.{${Array.from({ length: 10 }, (_, j) => 'h' + ((k * 7 + j * 13) % n)).filter((x, i, a) => a.indexOf(x) === i).join(', ')}}\nfn c(a: u32) -> u32 { return h${(k * 7) % n}(a) }\n`])],

  modules: n => R2(n, k => `import m${(k + 1) % n === k ? 0 : (k + 1) % n}${k + 7 < n ? `\nimport m${k + 7}.{payload${k + 7}, DecodeError${k + 7}}` : ''}\n\n${unit(k)}${k + 1 < n ? `fn via${k}(input: View<u8>) -> usize throws(m${k + 1}.DecodeError${k + 1}) {\n    let d = m${k + 1}.payload${k + 1}(input)?\n    return d.len\n}\n` : ''}${k + 7 < n ? `fn far${k}(input: View<u8>) -> usize throws(DecodeError${k + 7}) {\n    let d = payload${k + 7}(input)?\n    return d.len\n}\n` : ''}`),
};
function R2(n, f) { return Array.from({ length: n }, (_, k) => [`m${k}.nex`, k + 1 < n ? f(k) : unit(k)]); }
export function make(shape, n) {
  if (pkg[shape]) {
    const dir = path.join(here, 'w', `${shape}_${n}`);
    fs.mkdirSync(path.join(dir, 'src'), { recursive: true });
    let lines = 0, bytes = 0;
    for (const [f, t] of pkg[shape](n)) { fs.writeFileSync(path.join(dir, 'src', f), t); lines += t.split('\n').length - 1; bytes += t.length; }
    return { path: dir, lines, bytes };
  }
  const t = shapes[shape](n);
  const p = path.join(here, 'w', `${shape}_${n}.nex`);
  fs.writeFileSync(p, t);
  return { path: p, lines: t.split('\n').length - 1, bytes: t.length };
}
export const names = [...Object.keys(shapes), ...Object.keys(pkg)];
if (process.argv[1].endsWith("gen.mjs") && process.argv[2]) console.log(make(process.argv[2], Number(process.argv[3])));
