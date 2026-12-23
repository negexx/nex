// Stand-ins for candidate index layouts of the proposed dense Map<K, V>. No Nex compiler takes part.
// Every variant but `hashbrown` keeps entries contiguous, addressed by position. Same hasher for all.
// usage: layouts check | final | bench | sweep     CSV: impl,case,n,median,samples
#![allow(unused_unsafe)] // the unchecked-index macros are also used inside unsafe blocks
use std::arch::x86_64::*;
use std::collections::HashMap;
use std::hash::{BuildHasher, Hasher, RandomState};
use std::hint::black_box;
use std::time::Instant;

#[path = "dense_original.rs"]
mod dense_original;
use dense_original::Dense;

const NONE: u32 = u32::MAX;

/// An index from hash to position. Slot numbers are only valid until the next change.
trait Index: Sized {
    /// Smallest index for `n` entries. Capacities double.
    fn sized(n: usize) -> Self;
    fn limit(&self) -> usize;
    fn find(&self, hash: u32, key: u64, eq: impl Fn(usize) -> bool) -> Option<usize>;
    fn position(&self, slot: usize) -> usize;
    /// Adds an absent key. False, unchanged, when the index must be rebuilt first.
    fn insert(&mut self, hash: u32, key: u64, position: u32) -> bool;
    fn erase(&mut self, slot: usize, hash: u32);
    fn repoint(&mut self, hash: u32, from: u32, to: u32);
    fn bytes(&self) -> usize;
    fn occupied(&self) -> usize;
}

fn power(n: usize, per_unit_num: usize, per_unit_den: usize, min: usize) -> usize {
    let mut size = min;
    while size * per_unit_num / per_unit_den < n {
        size *= 2;
    }
    size
}

macro_rules! at { ($a:expr, $i:expr) => {{ let i = $i; debug_assert!(i < $a.len()); unsafe { $a.get_unchecked(i) } }}; }
macro_rules! at_mut { ($a:expr, $i:expr) => {{ let i = $i; debug_assert!(i < $a.len()); unsafe { $a.get_unchecked_mut(i) } }}; }

// ---------------------------------------------------------------- linear: the original index, unchecked
struct Linear { slots: Vec<(u32, u32)>, used: usize }
impl Index for Linear {
    fn sized(n: usize) -> Self { Self { slots: vec![(NONE, 0); power(n, 3, 4, 8)], used: 0 } }
    fn limit(&self) -> usize { self.slots.len() * 3 / 4 }
    #[inline]
    fn find(&self, hash: u32, _: u64, eq: impl Fn(usize) -> bool) -> Option<usize> {
        let mask = self.slots.len() - 1;
        let mut i = hash as usize & mask;
        loop {
            let (p, h) = *at!(self.slots, i);
            if p == NONE { return None; }
            if h == hash && eq(p as usize) { return Some(i); }
            i = (i + 1) & mask;
        }
    }
    #[inline]
    fn position(&self, s: usize) -> usize { at!(self.slots, s).0 as usize }
    #[inline]
    fn insert(&mut self, hash: u32, _: u64, position: u32) -> bool {
        if self.used >= self.limit() { return false; }
        let mask = self.slots.len() - 1;
        let mut i = hash as usize & mask;
        while at!(self.slots, i).0 != NONE { i = (i + 1) & mask; }
        *at_mut!(self.slots, i) = (position, hash);
        self.used += 1;
        true
    }
    #[inline]
    fn erase(&mut self, mut hole: usize, _: u32) {
        let mask = self.slots.len() - 1;
        let mut next = (hole + 1) & mask;
        while at!(self.slots, next).0 != NONE {
            let home = at!(self.slots, next).1 as usize & mask;
            if (next.wrapping_sub(home) & mask) >= (next.wrapping_sub(hole) & mask) {
                *at_mut!(self.slots, hole) = *at!(self.slots, next);
                hole = next;
            }
            next = (next + 1) & mask;
        }
        at_mut!(self.slots, hole).0 = NONE;
        self.used -= 1;
    }
    #[inline]
    fn repoint(&mut self, hash: u32, from: u32, to: u32) {
        let mask = self.slots.len() - 1;
        let mut i = hash as usize & mask;
        while at!(self.slots, i).0 != from { i = (i + 1) & mask; }
        at_mut!(self.slots, i).0 = to;
    }
    fn bytes(&self) -> usize { self.slots.len() * 8 }
    fn occupied(&self) -> usize { self.slots.iter().filter(|s| s.0 != NONE).count() }
}

// ---------------------------------------------------------------- swiss: control bytes apart from positions
// 16-byte aligned groups, triangular probing, tombstones, 7/8 load: as hashbrown/indexmap, u32 positions.
#[repr(align(16))]
#[derive(Clone, Copy)]
struct Ctrl([u8; 16]);
const EMPTY: u8 = 0xFF;
const DELETED: u8 = 0x80;
struct Swiss { ctrl: Vec<Ctrl>, positions: Vec<u32>, used: usize }
impl Swiss {
    #[inline]
    fn load(&self, g: usize) -> __m128i { unsafe { _mm_load_si128(at!(self.ctrl, g).0.as_ptr().cast()) } }
}
#[inline]
fn same(v: __m128i, b: u8) -> u32 { unsafe { _mm_movemask_epi8(_mm_cmpeq_epi8(v, _mm_set1_epi8(b as i8))) as u32 } }
impl Index for Swiss {
    fn sized(n: usize) -> Self {
        let groups = power(n, 14, 1, 1);
        Self { ctrl: vec![Ctrl([EMPTY; 16]); groups], positions: vec![0; groups * 16], used: 0 }
    }
    fn limit(&self) -> usize { self.ctrl.len() * 14 }
    #[inline]
    fn find(&self, hash: u32, _: u64, eq: impl Fn(usize) -> bool) -> Option<usize> {
        let mask = self.ctrl.len() - 1;
        let (mut g, mut step) = (hash as usize & mask, 0);
        loop {
            let v = self.load(g);
            let mut m = same(v, (hash >> 25) as u8);
            while m != 0 {
                let s = g * 16 + m.trailing_zeros() as usize;
                if eq(*at!(self.positions, s) as usize) { return Some(s); }
                m &= m - 1;
            }
            if same(v, EMPTY) != 0 { return None; }
            step += 1;
            g = (g + step) & mask;
        }
    }
    #[inline]
    fn position(&self, s: usize) -> usize { *at!(self.positions, s) as usize }
    #[inline]
    fn insert(&mut self, hash: u32, _: u64, position: u32) -> bool {
        let mask = self.ctrl.len() - 1;
        let (mut g, mut step) = (hash as usize & mask, 0);
        let s = loop {
            let m = unsafe { _mm_movemask_epi8(self.load(g)) as u32 };
            if m != 0 { break g * 16 + m.trailing_zeros() as usize; }
            step += 1;
            g = (g + step) & mask;
        };
        let c = &mut at_mut!(self.ctrl, s / 16).0[s % 16];
        if *c == EMPTY {
            if self.used >= mask.wrapping_add(1) * 14 { return false; }
            self.used += 1;
        }
        *c = (hash >> 25) as u8;
        *at_mut!(self.positions, s) = position;
        true
    }
    #[inline]
    fn erase(&mut self, s: usize, _: u32) {
        let open = same(self.load(s / 16), EMPTY) != 0;
        at_mut!(self.ctrl, s / 16).0[s % 16] = if open { EMPTY } else { DELETED };
        self.used -= open as usize;
    }
    #[inline]
    fn repoint(&mut self, hash: u32, from: u32, to: u32) {
        let s = self.find(hash, 0, |p| p == from as usize).unwrap();
        *at_mut!(self.positions, s) = to;
    }
    fn bytes(&self) -> usize { self.ctrl.len() * 80 }
    fn occupied(&self) -> usize { self.ctrl.iter().flat_map(|c| c.0).filter(|&c| c < 0x80).count() }
}

// ---------------------------------------------------------------- robin: ankerl::unordered_dense's buckets
// (distance << 8 | fingerprint, position), 0.8 load, backward shift.
struct Robin { slots: Vec<(u32, u32)>, used: usize }
impl Robin {
    #[inline]
    fn home(&self, hash: u32) -> usize { ((hash as u64 * self.slots.len() as u64) >> 32) as usize }
}
impl Index for Robin {
    fn sized(n: usize) -> Self { Self { slots: vec![(0, 0); power(n, 4, 5, 8)], used: 0 } }
    fn limit(&self) -> usize { self.slots.len() * 4 / 5 }
    #[inline]
    fn find(&self, hash: u32, _: u64, eq: impl Fn(usize) -> bool) -> Option<usize> {
        let mask = self.slots.len() - 1;
        let (mut i, mut d) = (self.home(hash), 0x100 | (hash & 0xFF));
        loop {
            let (sd, p) = *at!(self.slots, i);
            if sd == d { if eq(p as usize) { return Some(i); } } else if d > sd { return None; }
            d += 0x100;
            i = (i + 1) & mask;
        }
    }
    #[inline]
    fn position(&self, s: usize) -> usize { at!(self.slots, s).1 as usize }
    #[inline]
    fn insert(&mut self, hash: u32, _: u64, position: u32) -> bool {
        if self.used >= self.limit() { return false; }
        let mask = self.slots.len() - 1;
        let (mut i, mut d) = (self.home(hash), 0x100 | (hash & 0xFF));
        while d < at!(self.slots, i).0 { d += 0x100; i = (i + 1) & mask; }
        let mut item = (d, position);
        loop {
            std::mem::swap(&mut item, at_mut!(self.slots, i));
            if item.0 == 0 { break; }
            item.0 += 0x100;
            i = (i + 1) & mask;
        }
        self.used += 1;
        true
    }
    #[inline]
    fn erase(&mut self, mut hole: usize, _: u32) {
        let mask = self.slots.len() - 1;
        loop {
            let next = (hole + 1) & mask;
            let s = *at!(self.slots, next);
            if s.0 < 0x200 { break; }
            *at_mut!(self.slots, hole) = (s.0 - 0x100, s.1);
            hole = next;
        }
        *at_mut!(self.slots, hole) = (0, 0);
        self.used -= 1;
    }
    #[inline]
    fn repoint(&mut self, hash: u32, from: u32, to: u32) {
        let mask = self.slots.len() - 1;
        let mut i = self.home(hash);
        while at!(self.slots, i).1 != from || at!(self.slots, i).0 == 0 { i = (i + 1) & mask; }
        at_mut!(self.slots, i).1 = to;
    }
    fn bytes(&self) -> usize { self.slots.len() * 8 }
    fn occupied(&self) -> usize { self.slots.iter().filter(|s| s.0 != 0).count() }
}

// ---------------------------------------------------------------- line: tags and positions in one cache line
// 12 one-byte tags, 12 positions, and 4 bytes counting the keys that overflowed past this line, as in
// folly's F14Vector. CLASS splits the count into eight 4-bit counters picked by hash bits, so a miss only
// goes on when a key of its own class did. A full counter sticks until the next rebuild. No tombstones.
#[repr(C, align(64))]
#[derive(Clone, Copy)]
struct LineGroup { tags: [u8; 12], over: u32, positions: [u32; 12] }
struct Line<const LOAD: usize, const CLASS: bool> { groups: Vec<LineGroup>, used: usize }
impl<const LOAD: usize, const CLASS: bool> Line<LOAD, CLASS> {
    #[inline]
    fn put(&mut self, hash: u32, position: u32) -> Option<usize> {
        if self.used >= self.limit() { return None; }
        let mask = self.groups.len() - 1;
        let mut i = hash as usize & mask;
        loop {
            let g = at_mut!(self.groups, i);
            let m = tags(g, 0);
            if m != 0 {
                let s = m.trailing_zeros() as usize;
                *at_mut!(g.tags, s) = Self::tag(hash);
                *at_mut!(g.positions, s) = position;
                self.used += 1;
                return Some(i * 16 + s);
            }
            let c = Self::class(hash);
            if g.over >> c & Self::FULL != Self::FULL { g.over += 1 << c; }
            i = Self::next(i, mask);
        }
    }
    #[inline]
    fn tag(hash: u32) -> u8 { ((hash >> 24) as u8).max(1) }
    #[inline]
    fn class(hash: u32) -> u32 { if CLASS { (hash >> 21 & 7) * 4 } else { 0 } }
    const FULL: u32 = if CLASS { 15 } else { u32::MAX };
    #[inline]
    fn next(g: usize, mask: usize) -> usize { (g + 1) & mask }
}
#[inline]
fn tags(g: &LineGroup, b: u8) -> u32 {
    unsafe { same(_mm_load_si128((g as *const LineGroup).cast()), b) & 0xFFF }
}
impl<const LOAD: usize, const CLASS: bool> Index for Line<LOAD, CLASS> {
    fn sized(n: usize) -> Self {
        let empty = LineGroup { tags: [0; 12], over: 0, positions: [0; 12] };
        Self { groups: vec![empty; power(n, LOAD, 1, 1)], used: 0 }
    }
    fn limit(&self) -> usize { self.groups.len() * LOAD }
    #[inline]
    fn find(&self, hash: u32, _: u64, eq: impl Fn(usize) -> bool) -> Option<usize> {
        let mask = self.groups.len() - 1;
        let mut i = hash as usize & mask;
        for _ in 0..=mask {
            let g = at!(self.groups, i);
            let mut m = tags(g, Self::tag(hash));
            while m != 0 {
                let s = m.trailing_zeros() as usize;
                if eq(*at!(g.positions, s) as usize) { return Some(i * 16 + s); }
                m &= m - 1;
            }
            if g.over >> Self::class(hash) & Self::FULL == 0 { return None; }
            i = Self::next(i, mask);
        }
        None
    }
    #[inline]
    fn position(&self, s: usize) -> usize { *at!(at!(self.groups, s / 16).positions, s % 16) as usize }
    #[inline]
    fn insert(&mut self, hash: u32, _: u64, position: u32) -> bool { self.put(hash, position).is_some() }
    #[inline]
    fn erase(&mut self, s: usize, hash: u32) {
        *at_mut!(at_mut!(self.groups, s / 16).tags, s % 16) = 0;
        self.used -= 1;
        let mask = self.groups.len() - 1;
        let mut i = hash as usize & mask;
        while i != s / 16 {
            let g = at_mut!(self.groups, i);
            let c = Self::class(hash);
            if g.over >> c & Self::FULL != Self::FULL { g.over -= 1 << c; }
            i = Self::next(i, mask);
        }
    }
    #[inline]
    fn repoint(&mut self, hash: u32, from: u32, to: u32) {
        let s = self.find(hash, 0, |p| p == from as usize).unwrap();
        *at_mut!(at_mut!(self.groups, s / 16).positions, s % 16) = to;
    }
    fn bytes(&self) -> usize { self.groups.len() * 64 }
    fn occupied(&self) -> usize { self.groups.iter().map(|g| 12 - tags(g, 0).count_ones() as usize).sum() }
}

// ---------------------------------------------------------------- keyed: a copy of the key in a 16-byte slot
struct Keyed { slots: Vec<(u64, u32, u32)>, used: usize }
impl Index for Keyed {
    fn sized(n: usize) -> Self { Self { slots: vec![(0, NONE, 0); power(n, 3, 4, 8)], used: 0 } }
    fn limit(&self) -> usize { self.slots.len() * 3 / 4 }
    #[inline]
    fn find(&self, hash: u32, key: u64, _: impl Fn(usize) -> bool) -> Option<usize> {
        let mask = self.slots.len() - 1;
        let mut i = hash as usize & mask;
        loop {
            let s = at!(self.slots, i);
            if s.1 == NONE { return None; }
            if s.0 == key { return Some(i); }
            i = (i + 1) & mask;
        }
    }
    #[inline]
    fn position(&self, s: usize) -> usize { at!(self.slots, s).1 as usize }
    #[inline]
    fn insert(&mut self, hash: u32, key: u64, position: u32) -> bool {
        if self.used >= self.limit() { return false; }
        let mask = self.slots.len() - 1;
        let mut i = hash as usize & mask;
        while at!(self.slots, i).1 != NONE { i = (i + 1) & mask; }
        *at_mut!(self.slots, i) = (key, position, hash);
        self.used += 1;
        true
    }
    #[inline]
    fn erase(&mut self, mut hole: usize, _: u32) {
        let mask = self.slots.len() - 1;
        let mut next = (hole + 1) & mask;
        while at!(self.slots, next).1 != NONE {
            let home = at!(self.slots, next).2 as usize & mask;
            if (next.wrapping_sub(home) & mask) >= (next.wrapping_sub(hole) & mask) {
                *at_mut!(self.slots, hole) = *at!(self.slots, next);
                hole = next;
            }
            next = (next + 1) & mask;
        }
        at_mut!(self.slots, hole).1 = NONE;
        self.used -= 1;
    }
    #[inline]
    fn repoint(&mut self, hash: u32, from: u32, to: u32) {
        let mask = self.slots.len() - 1;
        let mut i = hash as usize & mask;
        while at!(self.slots, i).1 != from { i = (i + 1) & mask; }
        at_mut!(self.slots, i).1 = to;
    }
    fn bytes(&self) -> usize { self.slots.len() * 16 }
    fn occupied(&self) -> usize { self.slots.iter().filter(|s| s.1 != NONE).count() }
}

// ---------------------------------------------------------------- keyed_line: 5 keys and positions per cache line
// `meta`: 5 occupied bits, then eight 3-bit overflow counters from bit 8. 4/5 load.
#[repr(C, align(64))]
#[derive(Clone, Copy)]
struct KeyGroup { keys: [u64; 5], positions: [u32; 5], meta: u32 }
struct KeyedLine { groups: Vec<KeyGroup>, used: usize }
#[inline]
fn class5(hash: u32) -> u32 { 8 + (hash >> 29) * 3 }
impl Index for KeyedLine {
    fn sized(n: usize) -> Self {
        Self { groups: vec![KeyGroup { keys: [0; 5], positions: [0; 5], meta: 0 }; power(n, 4, 1, 2)], used: 0 }
    }
    fn limit(&self) -> usize { self.groups.len() * 4 }
    #[inline]
    fn find(&self, hash: u32, key: u64, _: impl Fn(usize) -> bool) -> Option<usize> {
        let mask = self.groups.len() - 1;
        let mut i = hash as usize & mask;
        for _ in 0..=mask {
            let g = at!(self.groups, i);
            let four = unsafe {
                let v = _mm256_loadu_si256(g.keys.as_ptr().cast());
                _mm256_movemask_pd(_mm256_castsi256_pd(_mm256_cmpeq_epi64(v, _mm256_set1_epi64x(key as i64)))) as u32
            };
            let m = (four | ((g.keys[4] == key) as u32) << 4) & g.meta & 31;
            if m != 0 { return Some(i * 8 + m.trailing_zeros() as usize); }
            if g.meta >> class5(hash) & 7 == 0 { return None; }
            i = (i + 1) & mask;
        }
        None
    }
    #[inline]
    fn position(&self, s: usize) -> usize { *at!(at!(self.groups, s / 8).positions, s % 8) as usize }
    #[inline]
    fn insert(&mut self, hash: u32, key: u64, position: u32) -> bool {
        if self.used >= self.limit() { return false; }
        let mask = self.groups.len() - 1;
        let mut i = hash as usize & mask;
        loop {
            let g = at_mut!(self.groups, i);
            let free = !g.meta & 31;
            if free != 0 {
                let s = free.trailing_zeros() as usize;
                *at_mut!(g.keys, s) = key;
                *at_mut!(g.positions, s) = position;
                g.meta |= 1 << s;
                self.used += 1;
                return true;
            }
            let c = class5(hash);
            if g.meta >> c & 7 != 7 { g.meta += 1 << c; }
            i = (i + 1) & mask;
        }
    }
    #[inline]
    fn erase(&mut self, s: usize, hash: u32) {
        at_mut!(self.groups, s / 8).meta &= !(1 << (s % 8));
        self.used -= 1;
        let mask = self.groups.len() - 1;
        let mut i = hash as usize & mask;
        while i != s / 8 {
            let g = at_mut!(self.groups, i);
            let c = class5(hash);
            if g.meta >> c & 7 != 7 { g.meta -= 1 << c; }
            i = (i + 1) & mask;
        }
    }
    #[inline]
    fn repoint(&mut self, hash: u32, from: u32, to: u32) {
        let mask = self.groups.len() - 1;
        let mut i = hash as usize & mask;
        loop {
            let g = at_mut!(self.groups, i);
            for s in 0..5 {
                if g.positions[s] == from && g.meta >> s & 1 == 1 {
                    g.positions[s] = to;
                    return;
                }
            }
            i = (i + 1) & mask;
        }
    }
    fn bytes(&self) -> usize { self.groups.len() * 64 }
    fn occupied(&self) -> usize { self.groups.iter().map(|g| (g.meta & 31).count_ones() as usize).sum() }
}

// ================================================================ entries
trait Entries {
    fn new() -> Self;
    fn len(&self) -> usize;
    fn key(&self, i: usize) -> u64;
    fn value(&self, i: usize) -> u64;
    fn push(&mut self, k: u64, v: u64);
    fn swap_remove(&mut self, i: usize) -> u64;
    fn reserve_to(&mut self, n: usize);
    fn scan(&self, k: u64) -> Option<usize>;
    fn sum(&self) -> u64;
    fn bytes(&self) -> usize;
}
/// `keys` and `values` slices.
struct Split { keys: Vec<u64>, values: Vec<u64> }
impl Entries for Split {
    fn new() -> Self { Self { keys: Vec::new(), values: Vec::new() } }
    #[inline] fn len(&self) -> usize { self.keys.len() }
    #[inline] fn key(&self, i: usize) -> u64 { *at!(self.keys, i) }
    #[inline] fn value(&self, i: usize) -> u64 { *at!(self.values, i) }
    #[inline] fn push(&mut self, k: u64, v: u64) { self.keys.push(k); self.values.push(v); }
    #[inline] fn swap_remove(&mut self, i: usize) -> u64 { self.keys.swap_remove(i); self.values.swap_remove(i) }
    fn reserve_to(&mut self, n: usize) {
        self.keys.reserve_exact(n - self.keys.len());
        self.values.reserve_exact(n - self.values.len());
    }
    #[inline] fn scan(&self, k: u64) -> Option<usize> { self.keys.iter().position(|&x| x == k) }
    fn sum(&self) -> u64 { self.values.iter().fold(0, |a, &v| a.wrapping_add(v)) }
    fn bytes(&self) -> usize { (self.keys.capacity() + self.values.capacity()) * 8 }
}
/// GIVES UP the separate `keys` and `values` slices: one slice of (key, value).
struct Pairs(Vec<(u64, u64)>);
impl Entries for Pairs {
    fn new() -> Self { Self(Vec::new()) }
    #[inline] fn len(&self) -> usize { self.0.len() }
    #[inline] fn key(&self, i: usize) -> u64 { at!(self.0, i).0 }
    #[inline] fn value(&self, i: usize) -> u64 { at!(self.0, i).1 }
    #[inline] fn push(&mut self, k: u64, v: u64) { self.0.push((k, v)); }
    #[inline] fn swap_remove(&mut self, i: usize) -> u64 { self.0.swap_remove(i).1 }
    fn reserve_to(&mut self, n: usize) { self.0.reserve_exact(n - self.0.len()); }
    #[inline] fn scan(&self, k: u64) -> Option<usize> { self.0.iter().position(|x| x.0 == k) }
    fn sum(&self) -> u64 { self.0.iter().fold(0, |a, v| a.wrapping_add(v.1)) }
    fn bytes(&self) -> usize { self.0.capacity() * 16 }
}

// ================================================================ the map
trait Table<S> {
    fn new(s: S) -> Self;
    fn get(&self, k: u64) -> Option<u64>;
    fn add(&mut self, k: u64, v: u64) -> u64;
    fn remove(&mut self, k: u64) -> Option<u64>;
    fn len(&self) -> usize;
    fn sum(&self) -> u64;
    fn bytes(&self) -> usize;
    fn verify(&self) {}
}

/// STORE keeps 32 hash bits per entry, so growth and removal never hash a key again.
/// Up to SCAN entries there is no index and no hashing, only a scan of the keys.
struct Map<S, I, E, const STORE: bool, const SCAN: usize> { entries: E, hashes: Vec<u32>, index: Option<I>, hasher: S }
impl<S: BuildHasher, I: Index, E: Entries, const STORE: bool, const SCAN: usize> Map<S, I, E, STORE, SCAN> {
    #[inline]
    fn hash(&self, k: u64) -> u32 { (self.hasher.hash_one(k) >> 32) as u32 }
    #[inline]
    fn find(&self, k: u64) -> Option<usize> {
        match &self.index {
            Some(ix) => ix.find(self.hash(k), k, |p| self.entries.key(p) == k).map(|s| ix.position(s)),
            None if SCAN > 0 => self.entries.scan(k),
            None => None,
        }
    }
    #[cold]
    #[inline(never)]
    fn rebuild(&mut self) {
        let len = self.entries.len();
        let limit = self.index.as_ref().map_or(0, |ix| ix.limit());
        // Same size when tombstones, not entries, filled the index.
        let mut ix = I::sized(if len * 2 > limit { limit + 1 } else { limit });
        self.index = None;
        self.entries.reserve_to(ix.limit().max(len));
        if STORE { self.hashes.reserve_exact(ix.limit().max(len) - self.hashes.len()); }
        for p in 0..len {
            let k = self.entries.key(p);
            let h = if STORE && p < self.hashes.len() { self.hashes[p] } else { self.hash(k) };
            if STORE && p == self.hashes.len() { self.hashes.push(h); }
            assert!(ix.insert(h, k, p as u32));
        }
        self.index = Some(ix);
    }
}
impl<S: BuildHasher, I: Index, E: Entries, const STORE: bool, const SCAN: usize> Table<S> for Map<S, I, E, STORE, SCAN> {
    fn new(hasher: S) -> Self { Self { entries: E::new(), hashes: Vec::new(), index: None, hasher } }
    #[inline]
    fn get(&self, k: u64) -> Option<u64> { self.find(k).map(|p| self.entries.value(p)) }
    #[inline]
    fn add(&mut self, k: u64, v: u64) -> u64 {
        let p = self.entries.len();
        if self.index.is_none() {
            if SCAN > 0 {
                if let Some(p) = self.entries.scan(k) { return self.entries.value(p); }
                if p < SCAN {
                    if p == 0 { self.entries.reserve_to(SCAN); }
                    self.entries.push(k, v);
                    return v;
                }
            }
            self.rebuild();
        }
        let h = self.hash(k);
        let ix = self.index.as_mut().unwrap();
        if let Some(s) = ix.find(h, k, |p| self.entries.key(p) == k) { return self.entries.value(ix.position(s)); }
        if !ix.insert(h, k, p as u32) {
            self.rebuild();
            assert!(self.index.as_mut().unwrap().insert(h, k, p as u32));
        }
        if STORE { self.hashes.push(h); }
        self.entries.push(k, v);
        v
    }
    #[inline]
    fn remove(&mut self, k: u64) -> Option<u64> {
        if self.index.is_none() { return self.entries.scan(k).map(|p| self.entries.swap_remove(p)); }
        let h = self.hash(k);
        let ix = self.index.as_mut().unwrap();
        let s = ix.find(h, k, |p| self.entries.key(p) == k)?;
        let p = ix.position(s);
        ix.erase(s, h);
        let last = self.entries.len() - 1;
        if p != last {
            let moved = if STORE { *at!(self.hashes, last) } else { (self.hasher.hash_one(self.entries.key(last)) >> 32) as u32 };
            ix.repoint(moved, last as u32, p as u32);
        }
        if STORE { self.hashes.swap_remove(p); }
        Some(self.entries.swap_remove(p))
    }
    fn len(&self) -> usize { self.entries.len() }
    fn sum(&self) -> u64 { self.entries.sum() }
    fn bytes(&self) -> usize { self.entries.bytes() + self.hashes.capacity() * 4 + self.index.as_ref().map_or(0, |i| i.bytes()) }
    fn verify(&self) {
        if let Some(ix) = &self.index { assert_eq!(ix.occupied(), self.len()); }
        for p in 0..self.len() { assert_eq!(self.find(self.entries.key(p)), Some(p)); }
        if STORE && self.index.is_some() {
            assert_eq!(self.hashes.len(), self.len());
            for p in 0..self.len() { assert_eq!(self.hashes[p], self.hash(self.entries.key(p))); }
        }
    }
}

/// `line` with 4 bytes per entry naming its slot instead of its hash. Removal finds the moved entry's
/// slot directly: no hash, no probe. Growth hashes every key again.
struct Back<S, E, const SCAN: usize> { entries: E, slots: Vec<u32>, index: Option<Line<10, true>>, hasher: S }
impl<S: BuildHasher, E: Entries, const SCAN: usize> Back<S, E, SCAN> {
    #[inline]
    fn hash(&self, k: u64) -> u32 { (self.hasher.hash_one(k) >> 32) as u32 }
    #[cold]
    #[inline(never)]
    fn rebuild(&mut self) {
        let len = self.entries.len();
        let mut ix = Line::<10, true>::sized(self.index.as_ref().map_or(0, |ix| ix.limit()).max(len) + 1);
        self.index = None;
        self.entries.reserve_to(ix.limit());
        self.slots.clear();
        self.slots.reserve_exact(ix.limit());
        for p in 0..len {
            let slot = ix.put(self.hash(self.entries.key(p)), p as u32).unwrap();
            self.slots.push(slot as u32);
        }
        self.index = Some(ix);
    }
}
impl<S: BuildHasher, E: Entries, const SCAN: usize> Table<S> for Back<S, E, SCAN> {
    fn new(hasher: S) -> Self { Self { entries: E::new(), slots: Vec::new(), index: None, hasher } }
    #[inline]
    fn get(&self, k: u64) -> Option<u64> {
        match &self.index {
            Some(ix) => ix.find(self.hash(k), k, |p| self.entries.key(p) == k).map(|s| self.entries.value(ix.position(s))),
            None => self.entries.scan(k).map(|p| self.entries.value(p)),
        }
    }
    #[inline]
    fn add(&mut self, k: u64, v: u64) -> u64 {
        let p = self.entries.len();
        if self.index.is_none() {
            if let Some(p) = self.entries.scan(k) { return self.entries.value(p); }
            if p < SCAN {
                if p == 0 { self.entries.reserve_to(SCAN); }
                self.entries.push(k, v);
                return v;
            }
            self.rebuild();
        }
        let h = self.hash(k);
        let ix = self.index.as_mut().unwrap();
        if let Some(s) = ix.find(h, k, |p| self.entries.key(p) == k) { return self.entries.value(ix.position(s)); }
        let slot = match ix.put(h, p as u32) {
            Some(slot) => slot,
            None => {
                self.rebuild();
                self.index.as_mut().unwrap().put(h, p as u32).unwrap()
            }
        };
        self.slots.push(slot as u32);
        self.entries.push(k, v);
        v
    }
    #[inline]
    fn remove(&mut self, k: u64) -> Option<u64> {
        if self.index.is_none() { return self.entries.scan(k).map(|p| self.entries.swap_remove(p)); }
        let h = self.hash(k);
        let ix = self.index.as_mut().unwrap();
        let s = ix.find(h, k, |p| self.entries.key(p) == k)?;
        let p = ix.position(s);
        ix.erase(s, h);
        // When the removed entry is the last one, this writes to its freed slot, which is harmless.
        let moved = *at!(self.slots, self.slots.len() - 1) as usize;
        *at_mut!(at_mut!(ix.groups, moved / 16).positions, moved % 16) = p as u32;
        self.slots.swap_remove(p);
        Some(self.entries.swap_remove(p))
    }
    fn len(&self) -> usize { self.entries.len() }
    fn sum(&self) -> u64 { self.entries.sum() }
    fn bytes(&self) -> usize { self.entries.bytes() + self.slots.capacity() * 4 + self.index.as_ref().map_or(0, |i| i.bytes()) }
    fn verify(&self) {
        let Some(ix) = &self.index else { return };
        assert_eq!((ix.occupied(), self.slots.len()), (self.len(), self.len()));
        for p in 0..self.len() {
            let k = self.entries.key(p);
            assert_eq!(ix.find(self.hash(k), k, |p| self.entries.key(p) == k), Some(self.slots[p] as usize));
            assert_eq!(ix.position(self.slots[p] as usize), p);
        }
    }
}

struct Std<S>
(HashMap<u64, u64, S>);
impl<S: BuildHasher> Table<S> for Std<S> {
    fn new(s: S) -> Self { Self(HashMap::with_hasher(s)) }
    #[inline] fn get(&self, k: u64) -> Option<u64> { self.0.get(&k).copied() }
    #[inline] fn add(&mut self, k: u64, v: u64) -> u64 { *self.0.entry(k).or_insert(v) }
    #[inline] fn remove(&mut self, k: u64) -> Option<u64> { self.0.remove(&k) }
    fn len(&self) -> usize { self.0.len() }
    fn sum(&self) -> u64 { self.0.values().fold(0, |a, &v| a.wrapping_add(v)) }
    // Buckets are a power of two, at most 7/8 full (4 and 8 are special). 16 + 1 bytes each, plus 16.
    fn bytes(&self) -> usize { let c = self.0.capacity(); if c == 0 { 0 } else { (c * 8 / 7).next_power_of_two() * 17 + 16 } }
}
impl<S: BuildHasher> Table<S> for Dense<S, 6, false> {
    fn new(s: S) -> Self { Dense::new(s) }
    #[inline] fn get(&self, k: u64) -> Option<u64> { self.find(k).map(|p| self.values[p]) }
    #[inline] fn add(&mut self, k: u64, v: u64) -> u64 { let p = self.find_or_add(k, v); self.values[p] }
    #[inline] fn remove(&mut self, k: u64) -> Option<u64> { Dense::remove(self, k) }
    fn len(&self) -> usize { self.keys.len() }
    fn sum(&self) -> u64 { self.values.iter().fold(0, |a, &v| a.wrapping_add(v)) }
    fn bytes(&self) -> usize { (self.keys.capacity() + self.values.capacity()) * 8 + self.slots.capacity() * 8 }
}

// ================================================================ checks
fn keys(count: usize, seed: u64) -> Vec<u64> {
    let mut state = seed;
    (0..count).map(|_| {
        state = state.wrapping_add(0x9E37_79B9_7F4A_7C15);
        let mut z = state;
        z = (z ^ (z >> 30)).wrapping_mul(0xBF58_476D_1CE4_E5B9);
        z = (z ^ (z >> 27)).wrapping_mul(0x94D0_49BB_1331_11EB);
        z ^ (z >> 31)
    }).collect()
}
/// Few distinct hashes, to force long probes, wraparound and stuck counters.
#[derive(Clone)]
struct Bad(u64);
struct BadState(u64, u64);
impl Hasher for BadState {
    fn finish(&self) -> u64 { (self.0 % self.1).wrapping_mul(0x9E37_79B9_7F4A_7C15) }
    fn write(&mut self, _: &[u8]) { unreachable!() }
    fn write_u64(&mut self, v: u64) { self.0 = v; }
}
impl BuildHasher for Bad { type Hasher = BadState; fn build_hasher(&self) -> BadState { BadState(0, self.0) } }

fn against_model<S: BuildHasher, T: Table<S>>(s: S, ops: usize, domain: u64) {
    let mut map = T::new(s);
    let mut model = HashMap::new();
    for (step, &raw) in keys(ops, domain).iter().enumerate() {
        let key = raw % domain;
        // Phases that mostly add, then mostly remove, so the size sweeps up and down.
        let grow = step / (domain as usize * 3) % 2 == 0;
        match (raw >> 61, grow) {
            (0..=3, true) | (0..=1, false) => {
                let want = *model.entry(key).or_insert(step as u64);
                assert_eq!(map.add(key, step as u64), want);
            }
            (4, true) | (2..=5, false) => assert_eq!(map.remove(key), model.remove(&key)),
            _ => assert_eq!(map.get(key), model.get(&key).copied()),
        }
        assert_eq!(map.len(), model.len());
        if step % (ops / 50) == 0 { map.verify(); }
    }
    map.verify();
    for k in 0..domain { assert_eq!(map.get(k), model.get(&k).copied()); }
    for k in 0..domain { assert_eq!(map.remove(k), model.remove(&k)); map.len(); }
    assert_eq!(map.len(), 0);
}

// ================================================================ timing
const SAMPLES: usize = 11;
fn report(name: &str, case: &str, n: usize, ops: usize, mut run: impl FnMut() -> f64) {
    let mut r: Vec<f64> = (0..SAMPLES).map(|_| run() / ops as f64).collect();
    r.sort_by(f64::total_cmp);
    println!("{name},{case},{n},{:.4},{SAMPLES}", r[SAMPLES / 2]);
}
fn measure(name: &str, case: &str, n: usize, ops: usize, mut body: impl FnMut()) {
    let mut time = |times: usize| {
        let start = Instant::now();
        for _ in 0..times { body(); }
        start.elapsed().as_nanos() as f64
    };
    let mut repeats = 1usize;
    while time(repeats) < 10e6 && repeats < 1 << 22 { repeats *= 2; }
    report(name, case, n, ops, || time(repeats) / repeats as f64);
}

fn bench<T: Table<RandomState>>(name: &str, s: &RandomState, n: usize, full: bool) {
    let present = keys(n, 1);
    let ops = n.clamp(4096, 1 << 20);
    let absent = keys(ops, 2);
    let order: Vec<u64> = keys(ops, 3).iter().map(|r| present[*r as usize % n]).collect();
    let mut map = T::new(s.clone());
    for &k in &present { map.add(k, k); }
    println!("{name},bytes_per_entry,{n},{:.2},1", map.bytes() as f64 / n as f64);
    let p = if full { "" } else { "load_" };
    measure(name, &format!("{p}hit"), n, ops, || {
        black_box(order.iter().filter_map(|&k| map.get(k)).fold(0u64, u64::wrapping_add));
    });
    // Each lookup waits for the previous value, so cache misses cannot overlap.
    let zero = black_box(0u64);
    measure(name, &format!("{p}hit_chained"), n, ops, || {
        black_box(order.iter().fold(0u64, |a, &k| map.get(k ^ (a & zero)).unwrap()));
    });
    measure(name, &format!("{p}miss"), n, ops, || {
        black_box(absent.iter().filter(|&&k| map.get(k).is_some()).count());
    });
    if full {
        measure(name, "iterate", n, n, || { black_box(black_box(&map).sum()); });
        measure(name, "build", n, n, || {
            let mut m = T::new(s.clone());
            for &k in &present { m.add(k, k); }
            black_box(m.len());
        });
        // Remove every entry in random order: the entry that moves is usually cold. Building is not timed.
        let mut shuffled = present.clone();
        for (i, r) in keys(n, 4).iter().enumerate().skip(1) { shuffled.swap(i, *r as usize % (i + 1)); }
        let rounds = (4096 / n).max(1);
        report(name, "drain", n, n * rounds, || {
            let mut ms: Vec<T> = (0..rounds).map(|_| {
                let mut m = T::new(s.clone());
                for &k in &present { m.add(k, k); }
                m
            }).collect();
            let start = Instant::now();
            for m in &mut ms { for &k in &shuffled { black_box(m.remove(k)); } }
            start.elapsed().as_nanos() as f64
        });
    }
    measure(name, &format!("{p}remove_add"), n, ops, || {
        for &k in &order { if let Some(v) = map.remove(k) { map.add(k, v); } }
    });
    assert_eq!(map.len(), n);
}

type R = RandomState;
type Line10 = Line<10, true>;
macro_rules! variants {
    ($do:ident, $s:ty) => {
        $do!("hashbrown", Std<$s>);
        $do!("dense", Dense<$s, 6, false>);
        $do!("linear", Map<$s, Linear, Split, false, 0>);
        $do!("swiss", Map<$s, Swiss, Split, false, 0>);
        $do!("robin", Map<$s, Robin, Split, false, 0>);
        $do!("line", Map<$s, Line10, Split, false, 0>);
        $do!("line_stored", Map<$s, Line10, Split, true, 0>);
        $do!("line_stored_scan", Map<$s, Line10, Split, true, 8>);
        $do!("keyed", Map<$s, Keyed, Split, false, 0>);
        $do!("keyed_line", Map<$s, KeyedLine, Split, false, 0>);
        $do!("keyed_line_stored", Map<$s, KeyedLine, Split, true, 0>);
        $do!("line_pairs", Map<$s, Line10, Pairs, false, 0>);
        $do!("line_pairs_stored", Map<$s, Line10, Pairs, true, 0>);
    };
}
macro_rules! finals {
    ($do:ident, $s:ty) => {
        $do!("hashbrown", Std<$s>);
        $do!("dense", Dense<$s, 6, false>);
        $do!("line_stored_scan", Map<$s, Line10, Split, true, 8>);
        $do!("line_back_scan", Back<$s, Split, 8>);
        $do!("line_back_pairs_scan", Back<$s, Pairs, 8>);
    };
}
macro_rules! sweeps {
    ($do:ident, $s:ty) => {
        $do!("line10_one", Map<$s, Line<10, false>, Split, true, 0>);
        $do!("line10_class", Map<$s, Line<10, true>, Split, true, 0>);
        $do!("line11_one", Map<$s, Line<11, false>, Split, true, 0>);
        $do!("line11_class", Map<$s, Line<11, true>, Split, true, 0>);
    };
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let s = RandomState::new();
    macro_rules! check {
        ($name:expr, $t:ty) => {{
            for domain in [6, 20, 512, 7000] { against_model::<R, $t>(RandomState::new(), 400_000, domain); }
            against_model::<R, $t>(RandomState::new(), 3_000_000, 200_000);
            eprintln!("ok {}", $name);
        }};
    }
    macro_rules! check_bad {
        ($name:expr, $t:ty) => {{
            for distinct in [1, 3, 40] { against_model::<Bad, $t>(Bad(distinct), 60_000, 600); }
            eprintln!("ok bad hash {}", $name);
        }};
    }
    match args.first().map(String::as_str) {
        Some("check") => {
            variants!(check, R);
            sweeps!(check, R);
            finals!(check, R);
            finals!(check_bad, Bad);
            variants!(check_bad, Bad);
            sweeps!(check_bad, Bad);
        }
        Some("sweep") => {
            for n in [65_536usize, 81_900, 90_000, 1_310_000, 1_440_000, 1 << 21] {
                macro_rules! go { ($name:expr, $t:ty) => { bench::<$t>($name, &s, n, false); }; }
                sweeps!(go, R);
            }
        }
        Some("bench") => {
            for n in [8usize, 1024, 65_536, 1 << 21] {
                macro_rules! go { ($name:expr, $t:ty) => { bench::<$t>($name, &s, n, true); }; }
                variants!(go, R);
            }
            // Just below the growth point of: line (5/6), dense (3/4), hashbrown and swiss (7/8), robin and keyed_line (4/5).
            for n in [81_900usize, 98_000, 104_800, 114_000, 1_310_000, 1_550_000, 1_677_000, 1_830_000] {
                macro_rules! go { ($name:expr, $t:ty) => { bench::<$t>($name, &s, n, false); }; }
                variants!(go, R);
            }
        }
        Some("final") => {
            for n in [8usize, 9, 32, 1024, 65_536, 1 << 21] {
                macro_rules! go { ($name:expr, $t:ty) => { bench::<$t>($name, &s, n, true); }; }
                finals!(go, R);
            }
            for n in [81_900usize, 114_000, 1_310_000, 1_830_000] {
                macro_rules! go { ($name:expr, $t:ty) => { bench::<$t>($name, &s, n, false); }; }
                finals!(go, R);
            }
        }
        _ => panic!("check | bench | sweep"),
    }
}
