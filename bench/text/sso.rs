// String layouts as keys of a dense hash map (the layout recommended in maps.md, without removal and without the scan
// for up to 8 entries), and std's HashMap and C++'s unordered_map for comparison.
use crate::common::*;
use crate::fmt::Text;
use crate::simd::*;
use crate::variants;
use std::alloc::{alloc, dealloc, handle_alloc_error, Layout};
use std::arch::x86_64::*;
use std::collections::{HashMap, HashSet};
use std::hash::{BuildHasher, Hasher};
use std::hint::black_box;

extern "C" {
    fn cpp_map_build(t: *const u8, r: *const Span, n: usize) -> *mut u8;
    fn cpp_map_free(m: *mut u8);
    fn cpp_map_find(m: *const u8, t: *const u8, r: *const Span, n: usize) -> u64;
    fn cpp_map_walk(m: *const u8) -> u64;
    fn cpp_strings(t: *const u8, r: *const Span, n: usize) -> u64;
    fn cpp_append3(t: *const u8, r: *const Span, n: usize) -> u64;
}

// ================================================================ hashing
pub trait Hash64: Default { fn hash(&self, b: &[u8]) -> u64; }
/// SipHash-1-3 as std runs it, in pieces.
pub struct SipStd(std::hash::RandomState);
impl Default for SipStd { fn default() -> Self { SipStd(std::hash::RandomState::new()) } }
impl Hash64 for SipStd { #[inline] fn hash(&self, b: &[u8]) -> u64 { self.0.hash_one(text(b)) } }
/// The same function over one piece of memory, with nothing kept between calls.
pub struct SipOnce(u64, u64);
impl Default for SipOnce { fn default() -> Self { SipOnce(0x0123456789ABCDEF, 0xFEDCBA9876543210) } }
impl Hash64 for SipOnce { #[inline] fn hash(&self, b: &[u8]) -> u64 { sip13(self.0, self.1, b) } }
#[inline]
pub fn sip13(k0: u64, k1: u64, b: &[u8]) -> u64 {
    let (mut v0, mut v1, mut v2, mut v3) = (k0 ^ 0x736f6d6570736575, k1 ^ 0x646f72616e646f6d, k0 ^ 0x6c7967656e657261, k1 ^ 0x7465646279746573);
    macro_rules! round { () => {
        v0 = v0.wrapping_add(v1); v2 = v2.wrapping_add(v3); v1 = v1.rotate_left(13) ^ v0; v3 = v3.rotate_left(16) ^ v2; v0 = v0.rotate_left(32);
        v2 = v2.wrapping_add(v1); v0 = v0.wrapping_add(v3); v1 = v1.rotate_left(17) ^ v2; v3 = v3.rotate_left(21) ^ v0; v2 = v2.rotate_left(32);
    } }
    let (p, n) = (b.as_ptr(), b.len());
    let mut i = 0;
    while i + 8 <= n { let m = unsafe { r8(p.add(i)) }; v3 ^= m; round!(); v0 ^= m; i += 8; }
    let m = (n as u64) << 56 | unsafe { load_upto8(p.add(i), n - i) };
    v3 ^= m; round!(); v0 ^= m;
    v2 ^= 0xFF;
    round!(); round!(); round!();
    v0 ^ v1 ^ v2 ^ v3
}
/// Folded multiplication, seeded. Fast, but nobody has shown that it withstands chosen keys.
pub struct Fold(u64);
impl Default for Fold { fn default() -> Self { Fold(0x9E3779B97F4A7C15) } }
#[inline(always)] fn mul(a: u64, b: u64) -> u64 { let x = a as u128 * b as u128; x as u64 ^ (x >> 64) as u64 }
impl Hash64 for Fold {
    #[inline]
    fn hash(&self, b: &[u8]) -> u64 {
        const A: u64 = 0xA0761D6478BD642F; const B: u64 = 0xE7037ED1A0B428DB;
        let (p, n) = (b.as_ptr(), b.len());
        unsafe {
            let mut s = self.0;
            let (x, y);
            if n <= 8 { x = load_upto8(p, n); y = 0; }
            else {
                let mut i = 0;
                while i + 16 < n { s = mul(r8(p.add(i)) ^ A, r8(p.add(i + 8)) ^ s); i += 16; }
                if n >= 16 { x = r8(p.add(n - 16)); y = r8(p.add(n - 8)); } else { x = r8(p); y = r8(p.add(n - 8)); }
            }
            mul(mul(x ^ A, y ^ s) ^ n as u64, B)
        }
    }
}
/// std's HashMap with it.
#[derive(Default, Clone)] pub struct FoldState;
pub struct FoldHasher(u64);
impl BuildHasher for FoldState { type Hasher = FoldHasher; fn build_hasher(&self) -> FoldHasher { FoldHasher(0) } }
impl Hasher for FoldHasher { fn write(&mut self, b: &[u8]) { self.0 = Fold::default().hash(b) } fn write_u8(&mut self, _: u8) {} fn finish(&self) -> u64 { self.0 } }

// ================================================================ the strings
unsafe fn boxed(b: &[u8]) -> *mut u8 {
    if b.is_empty() { return std::ptr::null_mut(); }
    let l = Layout::from_size_align_unchecked(b.len(), 1);
    let p = alloc(l);
    if p.is_null() { handle_alloc_error(l) }
    std::ptr::copy_nonoverlapping(b.as_ptr(), p, b.len());
    p
}
pub trait Owned: Sized { fn of(b: &[u8]) -> Self; fn get(&self) -> &[u8]; }

/// 24 bytes, always on the heap: `Text`, with the exact capacity.
impl Owned for Text {
    #[inline] fn of(b: &[u8]) -> Self { let mut t = Text::new(); if !b.is_empty() { t.grow_to(b.len()); t.append(b).unwrap(); } t }
    #[inline] fn get(&self) -> &[u8] { self.bytes() }
}
/// 24 bytes, up to 22 of text inside. The last byte is the length, or 255 for pointer, length and a 56-bit capacity.
#[repr(C)]
pub struct Inline([u64; 3]);
const HEAP: u64 = 255 << 56;
impl Inline {
    #[inline(always)] fn on_heap(&self) -> bool { self.0[2] >= HEAP }
    /// The words an inline text of these bytes has.
    #[inline(always)]
    unsafe fn image(p: *const u8, n: usize) -> [u64; 3] {
        let tag = (n as u64) << 56;
        if n <= 8 { [load_upto8(p, n), 0, tag] }
        else if n <= 16 { [r8(p), load_upto8(p.add(8), n - 8), tag] }
        else { [r8(p), r8(p.add(8)), load_upto8(p.add(16), n - 16) | tag] }
    }
    fn cap(&self) -> usize { if self.on_heap() { (self.0[2] & !HEAP) as usize } else { 22 } }
    pub fn append(&mut self, s: &[u8]) {
        let (len, m) = (self.get().len(), s.len());
        if len + m > self.cap() { self.grow(len + m); }
        unsafe {
            if self.on_heap() { crate::fmt::put((self.0[0] as *mut u8).add(len), s.as_ptr(), m); self.0[1] = (len + m) as u64; }
            else { let p = self.0.as_mut_ptr().cast::<u8>(); crate::fmt::put(p.add(len), s.as_ptr(), m); *p.add(23) = (len + m) as u8; }
        }
    }
    #[cold]
    #[inline(never)]
    fn grow(&mut self, need: usize) {
        let mut t = Text::new();
        assert!(t.grow_to(need.max(self.cap() * 2)));
        t.append(self.get()).unwrap();
        let new = Inline([t.ptr() as u64, t.len() as u64, t.cap() as u64 | HEAP]);
        std::mem::forget(t);
        *self = new;
    }
}
impl Owned for Inline {
    #[inline]
    fn of(b: &[u8]) -> Self { unsafe { if b.len() <= 22 { Inline(Self::image(b.as_ptr(), b.len())) } else { Inline([boxed(b) as u64, b.len() as u64, b.len() as u64 | HEAP]) } } }
    #[inline]
    fn get(&self) -> &[u8] {
        let h = self.on_heap();
        let p = std::hint::select_unpredictable(h, self.0[0] as *const u8, self.0.as_ptr().cast());
        let n = std::hint::select_unpredictable(h, self.0[1] as usize, (self.0[2] >> 56) as usize);
        unsafe { std::slice::from_raw_parts(p, n) }
    }
}
impl Drop for Inline { #[inline] fn drop(&mut self) { if self.on_heap() { unsafe { dealloc(self.0[0] as *mut u8, Layout::from_size_align_unchecked(self.cap(), 1)) } } } }
/// 16 bytes, up to 12 of text inside, no capacity: for keys that are never edited. Length, 4 bytes, then 8 bytes or a pointer.
#[repr(C)]
pub struct Key16([u64; 2]);
impl Key16 {
    #[inline(always)]
    unsafe fn words(p: *const u8, n: usize) -> [u64; 2] {
        if n <= 4 { [n as u64 | load_upto8(p, n) << 32, 0] }
        else { [n as u64 | (r4(p) as u64) << 32, if n <= 12 { load_upto8(p.add(4), n - 4) } else { 0 }] }
    }
}
impl Owned for Key16 {
    #[inline]
    fn of(b: &[u8]) -> Self { unsafe { let mut w = Self::words(b.as_ptr(), b.len()); if b.len() > 12 { w[1] = boxed(b) as u64; } Key16(w) } }
    #[inline]
    fn get(&self) -> &[u8] {
        let n = self.0[0] as u32 as usize;
        let p = std::hint::select_unpredictable(n > 12, self.0[1] as *const u8, unsafe { self.0.as_ptr().cast::<u8>().add(4) });
        unsafe { std::slice::from_raw_parts(p, n) }
    }
}
impl Drop for Key16 { #[inline] fn drop(&mut self) { let n = self.0[0] as u32 as usize; if n > 12 { unsafe { dealloc(self.0[1] as *mut u8, Layout::from_size_align_unchecked(n, 1)) } } } }

// ================================================================ the keys of a map
pub trait Keys: Default {
    type Probe: Copy;
    fn probe(q: &[u8]) -> Self::Probe;
    fn is(&self, i: usize, p: Self::Probe, q: &[u8]) -> bool;
    fn push(&mut self, q: &[u8]);
    fn get(&self, i: usize) -> &[u8];
}
#[inline(always)] fn same(a: &[u8], b: &[u8]) -> bool { a.len() == b.len() && unsafe { eq(a.as_ptr(), b.as_ptr(), a.len()) } }
impl Keys for Vec<Text> {
    type Probe = ();
    #[inline(always)] fn probe(_: &[u8]) {}
    #[inline(always)] fn is(&self, i: usize, _: (), q: &[u8]) -> bool { same(unsafe { self.get_unchecked(i) }.bytes(), q) }
    #[inline(always)] fn push(&mut self, q: &[u8]) { Vec::push(self, Text::of(q)) }
    #[inline(always)] fn get(&self, i: usize) -> &[u8] { self[i].bytes() }
}
impl Keys for Vec<Inline> {
    type Probe = [u64; 3];
    #[inline(always)] fn probe(q: &[u8]) -> [u64; 3] { if q.len() <= 22 { unsafe { Inline::image(q.as_ptr(), q.len()) } } else { [0, 0, HEAP] } }
    #[inline(always)]
    fn is(&self, i: usize, p: [u64; 3], q: &[u8]) -> bool {
        let k = unsafe { &self.get_unchecked(i).0 };
        if p[2] < HEAP { return (k[0] ^ p[0]) | (k[1] ^ p[1]) | (k[2] ^ p[2]) == 0; }
        k[2] >= HEAP && k[1] == q.len() as u64 && unsafe { eq(k[0] as *const u8, q.as_ptr(), q.len()) }
    }
    #[inline(always)] fn push(&mut self, q: &[u8]) { Vec::push(self, Inline::of(q)) }
    #[inline(always)] fn get(&self, i: usize) -> &[u8] { Owned::get(&self[i]) }
}
impl Keys for Vec<Key16> {
    type Probe = [u64; 2];
    #[inline(always)] fn probe(q: &[u8]) -> [u64; 2] { unsafe { Key16::words(q.as_ptr(), q.len()) } }
    #[inline(always)]
    fn is(&self, i: usize, p: [u64; 2], q: &[u8]) -> bool {
        let k = unsafe { &self.get_unchecked(i).0 };
        k[0] == p[0] && if q.len() <= 12 { k[1] == p[1] } else { unsafe { eq(k[1] as *const u8, q.as_ptr(), q.len()) } }
    }
    #[inline(always)] fn push(&mut self, q: &[u8]) { Vec::push(self, Key16::of(q)) }
    #[inline(always)] fn get(&self, i: usize) -> &[u8] { Owned::get(&self[i]) }
}
/// All text in one block that the map owns: no allocation per key. Not a `Map<String, V>`; what a text-keyed map could do.
#[derive(Default)]
pub struct Arena { at: Vec<Span>, bytes: Vec<u8> }
impl Keys for Arena {
    type Probe = ();
    #[inline(always)] fn probe(_: &[u8]) {}
    #[inline(always)] fn is(&self, i: usize, _: (), q: &[u8]) -> bool { same(unsafe { self.at.get_unchecked(i) }.of(&self.bytes), q) }
    #[inline(always)]
    fn push(&mut self, q: &[u8]) { let off = u32::try_from(self.bytes.len()).unwrap(); self.bytes.extend_from_slice(q); self.at.push(Span { off, len: q.len() as u32 }); }
    #[inline(always)] fn get(&self, i: usize) -> &[u8] { self.at[i].of(&self.bytes) }
}

// ================================================================ the dense map
#[repr(C, align(64))]
#[derive(Clone)]
struct Group { tags: [u8; 12], over: u32, pos: [u32; 12] }
#[derive(Default)]
pub struct Map<K: Keys, V, H: Hash64> { pub keys: K, pub values: Vec<V>, hashes: Vec<u32>, groups: Vec<Group>, h: H }
#[inline(always)] fn tag(h: u32) -> u8 { h as u8 | 0x80 }
#[inline(always)] fn over(h: u32) -> u32 { 1 << (h >> 27) }
impl<K: Keys, V, H: Hash64> Map<K, V, H> {
    #[inline(always)] fn hash(&self, q: &[u8]) -> u32 { let h = self.h.hash(q); (h ^ h >> 32) as u32 }
    #[inline(always)] unsafe fn matching(g: &Group, t: u8) -> u32 { _mm_movemask_epi8(_mm_cmpeq_epi8(_mm_load_si128((g as *const Group).cast()), _mm_set1_epi8(t as i8))) as u32 & 0xFFF }
    #[inline(always)]
    fn find_h(&self, h: u32, q: &[u8]) -> Option<usize> {
        if self.groups.is_empty() { return None; }
        let mask = self.groups.len() - 1;
        let p = K::probe(q);
        let mut g = (h >> 8) as usize & mask;
        loop {
            let group = unsafe { self.groups.get_unchecked(g) };
            let mut m = unsafe { Self::matching(group, tag(h)) };
            while m != 0 {
                let i = unsafe { *group.pos.get_unchecked(m.trailing_zeros() as usize) } as usize;
                if self.keys.is(i, p, q) { return Some(i); }
                m &= m - 1;
            }
            if group.over & over(h) == 0 { return None; }
            g = (g + 1) & mask;
        }
    }
    #[inline] pub fn find(&self, q: &[u8]) -> Option<usize> { self.find_h(self.hash(q), q) }
    #[inline]
    pub fn find_or_add(&mut self, q: &[u8], v: impl FnOnce() -> V) -> usize {
        let h = self.hash(q);
        if let Some(i) = self.find_h(h, q) { return i; }
        let i = self.values.len();
        if i >= self.groups.len() * 10 { self.grow(); }
        self.place(h, i as u32);
        self.keys.push(q);
        self.values.push(v());
        self.hashes.push(h);
        i
    }
    #[inline(always)]
    fn place(&mut self, h: u32, i: u32) {
        let mask = self.groups.len() - 1;
        let mut g = (h >> 8) as usize & mask;
        loop {
            let group = &mut self.groups[g];
            let m = unsafe { Self::matching(group, 0) };
            if m != 0 { let k = m.trailing_zeros() as usize; group.tags[k] = tag(h); group.pos[k] = i; return; }
            group.over |= over(h);
            g = (g + 1) & mask;
        }
    }
    #[cold]
    #[inline(never)]
    fn grow(&mut self) {
        let n = (self.groups.len() * 2).max(1);
        self.groups = Vec::new();
        self.groups = vec![Group { tags: [0; 12], over: 0, pos: [0; 12] }; n];
        for i in 0..self.hashes.len() { self.place(self.hashes[i], i as u32); }
    }
    #[inline] pub fn len(&self) -> usize { self.values.len() }
}

// ================================================================ workloads
type Heap24 = Map<Vec<Text>, u64, SipOnce>;
type Inline22 = Map<Vec<Inline>, u64, SipOnce>;
type Packed16 = Map<Vec<Key16>, u64, SipOnce>;
type InArena = Map<Arena, u64, SipOnce>;
type Std = HashMap<String, u64>;
const DISTS: &[(&str, usize, usize)] = &[("len4to12", 4, 12), ("len8to22", 8, 22), ("len16to48", 16, 48), ("len48to96", 48, 96)];

/// n different texts for the map, then `extra` that are not in it.
fn make_keys(seed: u64, n: usize, extra: usize, lo: usize, hi: usize) -> (Vec<u8>, Vec<Span>) {
    let (mut r, mut t, mut v) = (Rng(seed), Vec::with_capacity((n + extra) * hi), Vec::with_capacity(n + extra));
    let mut seen = HashSet::with_capacity((n + extra) * 2);
    while v.len() < n + extra {
        let len = r.range(lo, hi);
        let off = t.len();
        for _ in 0..len { t.push(b"abcdefghijklmnopqrstuvwxyz012345"[r.next() as usize >> 40 & 31]); }
        if seen.insert(sip13(1, 2, &t[off..])) { v.push(Span { off: off as u32, len: len as u32 }); } else { t.truncate(off); }
    }
    (t, v)
}
fn build<K: Keys>(t: &[u8], v: &[Span]) -> Map<K, u64, SipOnce> {
    let mut m = Map::default();
    for (i, s) in v.iter().enumerate() { m.find_or_add(s.of(t), || i as u64); }
    m
}
fn build_std(t: &[u8], v: &[Span]) -> Std {
    let mut m = Std::new();
    for (i, s) in v.iter().enumerate() { let q = text(s.of(t)); if !m.contains_key(q) { m.insert(q.to_owned(), i as u64); } }
    m
}
#[inline(always)] fn found(a: u64, v: Option<u64>) -> u64 { a.wrapping_mul(3).wrapping_add(v.map_or(7, |v| v + 8)) }
fn look<K: Keys>(m: &Map<K, u64, SipOnce>, d: &(Vec<u8>, Vec<Span>)) -> u64 { d.1.iter().fold(0, |a, s| found(a, m.find(s.of(&d.0)).map(|i| m.values[i]))) }
fn look_std(m: &Std, d: &(Vec<u8>, Vec<Span>)) -> u64 { d.1.iter().fold(0, |a, s| found(a, m.get(text(s.of(&d.0))).copied())) }
#[inline(always)] fn visit(a: u64, k: &[u8], v: u64) -> u64 { a.wrapping_add(k.len() as u64 * 7 + k[0] as u64 * v) }
fn walk<K: Keys>(m: &Map<K, u64, SipOnce>) -> u64 { (0..m.len()).fold(0, |a, i| visit(a, m.keys.get(i), m.values[i])) }

const Q: usize = 65536;
/// Queries are copies, so a lookup never reads the text the map was built from.
fn queries(seed: u64, t: &[u8], from: &[Span]) -> ((Vec<u8>, Vec<Span>), usize) {
    let (mut r, mut o, mut v) = (Rng(seed), Vec::new(), Vec::with_capacity(Q));
    for _ in 0..Q { let s = r.pick(from).of(t); v.push(Span { off: o.len() as u32, len: s.len() as u32 }); o.extend_from_slice(s); }
    ((o, v), Q)
}
pub fn bench(b: &Bench) {
    const NAMES: &[&str] = &["heap24", "inline22", "packed16", "arena", "rust_hashmap", "cpp_unordered_map"];
    for &(dist, lo, hi) in DISTS {
        for n in [1000usize, 32_000, 500_000] {
            let n = if b.check { n.min(32_000) } else { n };
            let case = |op: &str| format!("{dist}/{n}/{op}");
            if !["build_drop", "hit", "miss", "walk"].iter().any(|op| b.wants_case("keys", &case(op), NAMES)) { continue; }
            let (t, v) = make_keys(7, n, n.min(Q), lo, hi);
            let (put, absent) = v.split_at(n);
            let rounds = if n > 100_000 { 5 } else { 9 };
            // Small maps are built many times over, so that one pass is long enough to time.
            let again = (32_000 / n).max(1);
            macro_rules! made { ($f:expr) => { |_: &()| (0..again).map(|_| black_box($f(&t, put)).len() as u64).sum::<u64>() } }
            b.run("keys", &case("build_drop"), rounds, |_| ((), n * again), variants! {
                "heap24" => made!(build::<Vec<Text>>), "inline22" => made!(build::<Vec<Inline>>), "packed16" => made!(build::<Vec<Key16>>), "arena" => made!(build::<Arena>),
                "rust_hashmap" => made!(build_std),
                "cpp_unordered_map" => |_: &()| (0..again).map(|_| unsafe { let m = cpp_map_build(t.as_ptr(), put.as_ptr(), n); cpp_map_free(m); n as u64 }).sum::<u64>(),
            });
            let (a, i, p, r, s): (Heap24, Inline22, Packed16, InArena, Std) = (build(&t, put), build(&t, put), build(&t, put), build(&t, put), build_std(&t, put));
            let c = unsafe { cpp_map_build(t.as_ptr(), put.as_ptr(), n) };
            for (op, from) in [("hit", put), ("miss", absent)] {
                b.run("keys", &case(op), 11, |seed| queries(seed, &t, from), variants! {
                    "heap24" => |d: &_| look(&a, d), "inline22" => |d: &_| look(&i, d), "packed16" => |d: &_| look(&p, d), "arena" => |d: &_| look(&r, d),
                    "rust_hashmap" => |d: &_| look_std(&s, d),
                    "cpp_unordered_map" => |d: &(Vec<u8>, Vec<Span>)| unsafe { cpp_map_find(c, d.0.as_ptr(), d.1.as_ptr(), d.1.len()) },
                });
            }
            macro_rules! many { ($e:expr) => { |_: &()| (0..again * 4).fold(0u64, |a, _| a.wrapping_add($e)) } }
            b.run("keys", &case("walk"), rounds, |_| ((), n * again * 4), variants! {
                "heap24" => many!(walk(black_box(&a))), "inline22" => many!(walk(black_box(&i))), "packed16" => many!(walk(black_box(&p))), "arena" => many!(walk(black_box(&r))),
                "rust_hashmap" => many!(black_box(&s).iter().fold(0, |a, (k, v)| visit(a, k.as_bytes(), *v))),
                "cpp_unordered_map" => many!(unsafe { cpp_map_walk(c) }),
            });
            unsafe { cpp_map_free(c) }
        }
        // One text alone.
        let data = |seed: u64| (make_keys(seed, 32768, 0, lo, hi), 32768);
        type D = (Vec<u8>, Vec<Span>);
        fn cut(s: &[u8]) -> (&[u8], &[u8], &[u8]) { let k = s.len() / 3; (&s[..k], &s[k..2 * k], &s[2 * k..]) }
        fn made<S: Owned>(d: &D) -> u64 { d.1.iter().map(|s| black_box(S::of(s.of(&d.0))).get().len() as u64).sum() }
        b.run("string", &format!("{dist}/copy_and_drop"), 11, data, variants! {
            "heap24" => made::<Text>, "inline22" => made::<Inline>, "packed16" => made::<Key16>,
            "rust_string" => |d: &D| d.1.iter().map(|s| black_box(text(s.of(&d.0)).to_owned()).len() as u64).sum::<u64>(),
            "cpp_string" => |d: &D| unsafe { cpp_strings(d.0.as_ptr(), d.1.as_ptr(), d.1.len()) },
        });
        b.run("string", &format!("{dist}/append_3_and_drop"), 11, data, variants! {
            "heap24" => |d: &D| d.1.iter().map(|s| { let (x, y, z) = cut(s.of(&d.0)); let mut t = Text::new(); t.append(x).unwrap(); t.append(y).unwrap(); t.append(z).unwrap(); black_box(&t).len() as u64 }).sum::<u64>(),
            "inline22" => |d: &D| d.1.iter().map(|s| { let (x, y, z) = cut(s.of(&d.0)); let mut t = Inline::of(b""); t.append(x); t.append(y); t.append(z); black_box(&t).get().len() as u64 }).sum::<u64>(),
            "rust_string" => |d: &D| d.1.iter().map(|s| { let (x, y, z) = cut(s.of(&d.0)); let mut t = String::new(); t += text(x); t += text(y); t += text(z); black_box(&t).len() as u64 }).sum::<u64>(),
            "cpp_string" => |d: &D| unsafe { cpp_append3(d.0.as_ptr(), d.1.as_ptr(), d.1.len()) },
        });
        // Memory: every cell in a process of its own, so that nothing freed earlier is used again.
        for name in NAMES {
            let n = 500_000;
            if b.check || !b.wants(&format!("keys/{dist}/{n}/memory/{name}")) { continue; }
            let o = std::process::Command::new(std::env::current_exe().unwrap()).args(["mem", dist, name, &n.to_string()]).output().unwrap();
            assert!(o.status.success());
            print!("{}", String::from_utf8(o.stdout).unwrap());
        }
    }
}
/// `mem <dist> <layout> <n>`: bytes per entry of one map, asked for and really taken from the system.
pub fn memory(dist: &str, name: &str, n: usize) {
    let &(_, lo, hi) = DISTS.iter().find(|d| d.0 == dist).unwrap();
    let (t, v) = make_keys(7, n, 0, lo, hi);
    let mean = v.iter().map(|s| s.len as usize).sum::<usize>() as f64 / n as f64;
    let b = Bench { filter: vec![], check: false, rounds: 1 };
    let (l0, c0, p0) = (live(), calls(), private_bytes());
    reset_peak();
    macro_rules! hold { ($e:expr) => {{
        let m = $e;
        let per = |x: usize| x as f64 / n as f64;
        let case = format!("{dist}/{n}/memory");
        for (unit, x) in [("requested bytes/entry", per(live() - l0)), ("peak requested bytes/entry", per(peak() - l0)), ("private bytes/entry", per(private_bytes().saturating_sub(p0))),
            ("allocations/entry", per(calls() - c0)), ("mean text bytes", mean)] { b.row("keys", &case, name, unit, x); }
        m
    }} }
    match name {
        "heap24" => drop(hold!(build::<Vec<Text>>(&t, &v))), "inline22" => drop(hold!(build::<Vec<Inline>>(&t, &v))), "packed16" => drop(hold!(build::<Vec<Key16>>(&t, &v))),
        "arena" => drop(hold!(build::<Arena>(&t, &v))), "rust_hashmap" => drop(hold!(build_std(&t, &v))),
        "cpp_unordered_map" => unsafe { cpp_map_free(hold!(cpp_map_build(t.as_ptr(), v.as_ptr(), n))) },
        _ => panic!("no layout {name}"),
    }
}

pub fn verify() {
    let g = Guard::new();
    let mut r = Rng(23);
    #[allow(deprecated)]
    for n in 0..300 {
        let b: Vec<u8> = (0..n).map(|_| r.next() as u8).collect();
        let mut h = std::hash::SipHasher::new(); // SipHash-2-4, only to be sure std's 1-3 below is another function
        h.write(&b);
        let mut d = std::collections::hash_map::DefaultHasher::new();
        d.write(&b);
        assert_ne!(h.finish(), d.finish());
        assert_eq!(sip13(0, 0, g.end(&b)), d.finish());
        assert_eq!(sip13(0, 0, g.start(&b)), d.finish());
        assert_eq!(Fold::default().hash(g.end(&b)), Fold::default().hash(g.start(&b)));
    }
    let before = live();
    fn strings<S: Owned>(g: &Guard, r: &mut Rng) {
        for n in 0..200 {
            let s = letters(r, n);
            for q in [g.end(s.as_bytes()), g.start(s.as_bytes())] { let a = S::of(q); let moved = Box::new(a); assert_eq!(moved.get(), s.as_bytes()); }
        }
    }
    strings::<Text>(&g, &mut r); strings::<Inline>(&g, &mut r); strings::<Key16>(&g, &mut r);
    for _ in 0..50_000 {
        let (mut want, mut t) = (String::new(), Inline::of(b""));
        for _ in 0..r.below(6) { let s = { let n = r.below(60); letters(&mut r, n) }; want += &s; t.append(s.as_bytes()); assert_eq!(t.get(), want.as_bytes()); }
    }
    fn against<K: Keys, H: Hash64>(r: &mut Rng) {
        for round in 0..40 {
            let (mut m, mut model, mut order) = (Map::<K, u64, H>::default(), HashMap::new(), Vec::new());
            for i in 0..r.below(6000) as u64 {
                // Few letters and all lengths, so that many keys share a prefix, a length, or differ in one byte.
                let n = r.below(if round % 2 == 0 { 7 } else { 40 });
                let k: String = if round % 4 == 1 { "x".repeat(n) + &letters(r, 2) } else { (0..n).map(|_| *r.pick(&['a', 'b', '\0'])).collect() };
                let at = m.find_or_add(k.as_bytes(), || i);
                if r.below(2) == 0 { m.values[at] += 1; }
                let e = model.entry(k.clone()).or_insert_with(|| { order.push(k.clone()); (order.len() - 1, i) });
                assert_eq!(at, e.0);
                e.1 = m.values[at];
                let other: String = (0..n).map(|_| *r.pick(&['a', 'b', 'c'])).collect();
                assert_eq!(m.find(other.as_bytes()), model.get(&other).map(|e| e.0));
            }
            assert_eq!(m.len(), order.len());
            for (i, k) in order.iter().enumerate() { assert_eq!(m.keys.get(i), k.as_bytes()); assert_eq!(m.values[i], model[k].1); assert_eq!(m.find(k.as_bytes()), Some(i)); }
        }
    }
    /// Every key in one group.
    #[derive(Default)] struct Same;
    impl Hash64 for Same { fn hash(&self, _: &[u8]) -> u64 { 0 } }
    against::<Vec<Text>, SipOnce>(&mut r); against::<Vec<Inline>, SipOnce>(&mut r); against::<Vec<Key16>, SipOnce>(&mut r); against::<Arena, SipOnce>(&mut r);
    against::<Vec<Inline>, Fold>(&mut r); against::<Vec<Text>, SipStd>(&mut r);
    against::<Vec<Inline>, Same>(&mut r); against::<Vec<Key16>, Same>(&mut r);
    assert_eq!(live(), before, "memory is given back");
    eprintln!("sso: strings, hashes and maps equal the reference, no leak");
}
