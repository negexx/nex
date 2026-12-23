// Accounting allocator, address-space regions, hashes, keys, values, and the interface of the two map files.
// A copy of bench/map/v2/base.rs with u32 keys, `()` and `bool` values, and key iteration added.
#![allow(dead_code)]
use std::alloc::{GlobalAlloc, Layout, System};
use std::arch::x86_64::*;
use std::collections::HashMap;
use std::hash::{BuildHasher, Hash, Hasher, RandomState};
use std::sync::atomic::{AtomicU64, AtomicUsize, Ordering::Relaxed};

/// An allocation failed. The map is unchanged.
#[derive(Debug)]
pub struct Oom;

// ================================================================ memory
pub mod mem {
    use super::*;
    static LIVE: AtomicUsize = AtomicUsize::new(0);
    static PEAK: AtomicUsize = AtomicUsize::new(0);
    /// Fails about one request in this many. 0 is never.
    pub static FAIL: AtomicU64 = AtomicU64::new(0);
    static DICE: AtomicU64 = AtomicU64::new(1);

    // Single-threaded, so plain loads and stores are enough and cost less than locked adds.
    #[inline]
    pub fn add(n: usize) {
        let live = LIVE.load(Relaxed) + n;
        LIVE.store(live, Relaxed);
        if live > PEAK.load(Relaxed) { PEAK.store(live, Relaxed); }
    }
    #[inline]
    pub fn sub(n: usize) { LIVE.store(LIVE.load(Relaxed) - n, Relaxed); }
    pub fn live() -> usize { LIVE.load(Relaxed) }
    pub fn peak() -> usize { PEAK.load(Relaxed) }
    pub fn reset_peak() { PEAK.store(live(), Relaxed); }

    pub struct Counting;
    unsafe impl GlobalAlloc for Counting {
        #[inline]
        unsafe fn alloc(&self, l: Layout) -> *mut u8 { add(l.size()); unsafe { System.alloc(l) } }
        #[inline]
        unsafe fn dealloc(&self, p: *mut u8, l: Layout) { sub(l.size()); unsafe { System.dealloc(p, l) } }
        unsafe fn alloc_zeroed(&self, l: Layout) -> *mut u8 { add(l.size()); unsafe { System.alloc_zeroed(l) } }
        unsafe fn realloc(&self, p: *mut u8, l: Layout, new: usize) -> *mut u8 {
            add(new);
            let q = unsafe { System.realloc(p, l, new) };
            sub(l.size());
            q
        }
    }

    #[cold]
    fn roll(one_in: u64) -> bool {
        let x = DICE.load(Relaxed).wrapping_mul(0x5851_F42D_4C95_7F2D).wrapping_add(1);
        DICE.store(x, Relaxed);
        (x >> 33) % one_in == 0
    }
    #[inline]
    fn fails() -> bool { let f = FAIL.load(Relaxed); f != 0 && roll(f) }

    pub fn get(bytes: usize, align: usize) -> Option<*mut u8> {
        if fails() { return None; }
        let p = unsafe { std::alloc::alloc(Layout::from_size_align(bytes, align).ok()?) };
        if p.is_null() { None } else { Some(p) }
    }
    pub fn put(p: *mut u8, bytes: usize, align: usize) {
        unsafe { std::alloc::dealloc(p, Layout::from_size_align_unchecked(bytes, align)) }
    }

    // Address space reserved once and committed as it is needed, so growth copies nothing. Fresh pages are zero.
    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn VirtualAlloc(at: *mut u8, bytes: usize, kind: u32, protect: u32) -> *mut u8;
        fn VirtualFree(at: *mut u8, bytes: usize, kind: u32) -> i32;
    }
    pub const UNIT: usize = 65536;
    pub const fn round(n: usize, to: usize) -> usize { n.div_ceil(to) * to }
    pub fn reserve(bytes: usize) -> Option<*mut u8> {
        if fails() { return None; }
        let p = unsafe { VirtualAlloc(std::ptr::null_mut(), bytes, 0x2000, 0x04) };
        if p.is_null() { None } else { Some(p) }
    }
    /// Makes bytes `old..new` at `p` usable, in whole pages.
    pub fn commit(p: *mut u8, old: usize, new: usize) -> bool {
        let (lo, hi) = (round(old, 4096), round(new, 4096));
        if hi <= lo { return true; }
        if fails() || unsafe { VirtualAlloc(p.add(lo), hi - lo, 0x1000, 0x04) }.is_null() { return false; }
        add(hi - lo);
        true
    }
    /// Commits every (start, old, new) part or none.
    pub fn commit_all(parts: &[(*mut u8, usize, usize)]) -> bool {
        for (i, &(p, old, new)) in parts.iter().enumerate() {
            if !commit(p, old, new) {
                // The pages stay committed and untouched. A later commit of them is harmless.
                for &(_, old, new) in &parts[..i] { sub(round(new, 4096).saturating_sub(round(old, 4096))); }
                return false;
            }
        }
        true
    }
    pub fn release(p: *mut u8, committed: usize) {
        sub(committed);
        assert!(unsafe { VirtualFree(p, 0, 0x8000) } != 0);
    }
}

// ================================================================ hashes: 64 bits, seeded per map
/// Every map has its own seed. With one seed per process, filling a map in another map's
/// iteration order visits its groups in order, and probes grow with the size of the map.
pub fn next_seed() -> u64 {
    static NEXT: AtomicU64 = AtomicU64::new(0x243F_6A88_85A3_08D3);
    let s = NEXT.load(Relaxed);
    NEXT.store(s.wrapping_add(0x9E37_79B9_7F4A_7C15), Relaxed);
    s
}

pub trait Hash64: Clone {
    /// The same function for `std::collections::HashMap`.
    type Std: BuildHasher;
    fn new() -> Self;
    fn std() -> Self::Std;
    fn int(&self, k: u64) -> u64;
    fn text(&self, s: &str) -> u64;
}

/// `std`'s SipHash-1-3, as `HashMap` uses it.
#[derive(Clone)]
pub struct Sip(RandomState);
impl Hash64 for Sip {
    type Std = RandomState;
    fn new() -> Self { Self(RandomState::new()) }
    fn std() -> RandomState { RandomState::new() }
    #[inline] fn int(&self, k: u64) -> u64 { self.0.hash_one(k) }
    #[inline] fn text(&self, s: &str) -> u64 { self.0.hash_one(s) }
}

/// SipHash-1-3 written out for one 8-byte key: the same function without the streaming state.
#[derive(Clone)]
pub struct Sip8(u64, u64);
#[inline(always)]
pub fn sip13(k0: u64, k1: u64, m: u64) -> u64 {
    let (mut a, mut b) = (k0 ^ 0x736f_6d65_7073_6575, k1 ^ 0x646f_7261_6e64_6f6d);
    let (mut c, mut d) = (k0 ^ 0x6c79_6765_6e65_7261, k1 ^ 0x7465_6462_7974_6573);
    macro_rules! round { () => {
        a = a.wrapping_add(b); c = c.wrapping_add(d);
        b = b.rotate_left(13) ^ a; d = d.rotate_left(16) ^ c;
        a = a.rotate_left(32);
        c = c.wrapping_add(b); a = a.wrapping_add(d);
        b = b.rotate_left(17) ^ c; d = d.rotate_left(21) ^ a;
        c = c.rotate_left(32);
    }; }
    d ^= m; round!(); a ^= m;
    let end = 8u64 << 56;
    d ^= end; round!(); a ^= end;
    c ^= 0xFF; round!(); round!(); round!();
    a ^ b ^ c ^ d
}
impl Hash64 for Sip8 {
    type Std = StdHash<Self>;
    fn new() -> Self { let s = next_seed(); Self(s ^ secrets()[0], s.rotate_left(32) ^ secrets()[1]) }
    fn std() -> StdHash<Self> { StdHash(Self::new()) }
    #[inline(always)] fn int(&self, k: u64) -> u64 { sip13(self.0, self.1, k) }
    fn text(&self, _: &str) -> u64 { unimplemented!("integers only") }
}

/// Random per process, set by `start`. Aligned for AES round keys.
#[repr(align(64))]
struct Secrets([u64; 8]);
static mut SECRETS: Secrets = Secrets([0; 8]);
#[inline(always)]
fn secrets() -> &'static [u64; 8] { unsafe { &*(&raw const SECRETS.0) } }
pub fn start() {
    let r = RandomState::new();
    unsafe { SECRETS = Secrets(std::array::from_fn(|i| r.hash_one(i) | 1)); }
}

/// Three AES rounds with random round keys over (seed, key), as Go's memhash64.
#[derive(Clone)]
pub struct Aes(u64);
#[inline(always)]
fn rounds(x: __m128i) -> u64 {
    unsafe {
        let k = secrets().as_ptr().cast::<__m128i>();
        let x = _mm_aesenc_si128(x, _mm_load_si128(k));
        let x = _mm_aesenc_si128(x, _mm_load_si128(k.add(1)));
        let x = _mm_aesenc_si128(x, _mm_load_si128(k.add(2)));
        _mm_cvtsi128_si64(x) as u64
    }
}
/// The first and last bytes of at most 16, overlapping. Never reads outside.
#[inline(always)]
fn ends(b: &[u8]) -> (u64, u64) {
    let n = b.len();
    unsafe {
        let p = b.as_ptr();
        if n >= 8 { (p.cast::<u64>().read_unaligned(), p.add(n - 8).cast::<u64>().read_unaligned()) }
        else if n >= 4 { (p.cast::<u32>().read_unaligned() as u64, p.add(n - 4).cast::<u32>().read_unaligned() as u64) }
        else if n > 0 { ((*p as u64) << 16 | (*p.add(n / 2) as u64) << 8 | *p.add(n - 1) as u64, 0) }
        else { (0, 0) }
    }
}
impl Hash64 for Aes {
    type Std = StdHash<Self>;
    fn new() -> Self { Self(next_seed()) }
    fn std() -> StdHash<Self> { StdHash(Self::new()) }
    #[inline(always)]
    fn int(&self, k: u64) -> u64 { rounds(unsafe { _mm_set_epi64x(k as i64, self.0 as i64) }) }
    #[inline]
    fn text(&self, s: &str) -> u64 {
        let (b, n) = (s.as_bytes(), s.len());
        unsafe {
            let mut x = _mm_set_epi64x(n as i64, self.0 as i64);
            if n <= 16 {
                let (lo, hi) = ends(b);
                return rounds(_mm_aesenc_si128(x, _mm_set_epi64x(hi as i64, lo as i64)));
            }
            // Two rounds between blocks. Blocks overlap at the end.
            let k = _mm_load_si128(secrets().as_ptr().add(6).cast());
            let mut at = 0;
            while at < n {
                let block = _mm_loadu_si128(b.as_ptr().add(at.min(n - 16)).cast());
                x = _mm_aesenc_si128(_mm_aesenc_si128(x, block), k);
                at += 16;
            }
            rounds(x)
        }
    }
}

/// Seeded folded multiply, in the style of wyhash and foldhash. Fast; no proof against chosen keys.
#[derive(Clone)]
pub struct Fold(u64);
#[inline(always)]
fn fold(a: u64, b: u64) -> u64 { let p = a as u128 * b as u128; p as u64 ^ (p >> 64) as u64 }
impl Hash64 for Fold {
    type Std = StdHash<Self>;
    fn new() -> Self { Self(fold(next_seed() ^ secrets()[0], secrets()[1])) }
    fn std() -> StdHash<Self> { StdHash(Self::new()) }
    #[inline(always)] fn int(&self, k: u64) -> u64 { fold(k ^ self.0, secrets()[2]) }
    #[inline]
    fn text(&self, s: &str) -> u64 {
        let (b, n, k) = (s.as_bytes(), s.len(), secrets());
        let mut h = self.0 ^ n as u64;
        let mut at = 0;
        while at + 16 < n {
            let (lo, hi) = ends(&b[at..at + 16]);
            h = fold(lo ^ k[3], hi ^ h);
            at += 16;
        }
        let (lo, hi) = ends(&b[n.saturating_sub(16)..]);
        fold(fold(lo ^ k[4], hi ^ h), k[2])
    }
}

/// Lets `HashMap` use a `Hash64`: one call per key, no streaming.
pub struct StdHash<H>(pub H);
pub struct StdState<H>(H, u64);
impl<H: Hash64> BuildHasher for StdHash<H> {
    type Hasher = StdState<H>;
    #[inline] fn build_hasher(&self) -> StdState<H> { StdState(self.0.clone(), 0) }
}
impl<H: Hash64> Hasher for StdState<H> {
    #[inline] fn finish(&self) -> u64 { self.1 }
    #[inline] fn write_u64(&mut self, k: u64) { self.1 = self.0.int(k); }
    #[inline] fn write_u32(&mut self, k: u32) { self.1 = self.0.int(k as u64); }
    #[inline] fn write(&mut self, b: &[u8]) { self.1 = self.0.text(unsafe { std::str::from_utf8_unchecked(b) }); }
    #[inline] fn write_u8(&mut self, _: u8) {} // the end mark of a string, covered by its length
}

/// Bad hashes for the checks: N distinct values, or all ones when N is 0.
#[derive(Clone)]
pub struct Bad<const N: u64>;
impl<const N: u64> Hash64 for Bad<N> {
    type Std = StdHash<Self>;
    fn new() -> Self { Self }
    fn std() -> StdHash<Self> { StdHash(Self) }
    fn int(&self, k: u64) -> u64 { if N == 0 { u64::MAX } else { (k % N).wrapping_mul(0x9E37_79B9_7F4A_7C15) } }
    fn text(&self, s: &str) -> u64 { self.int(s.len() as u64 + s.as_bytes()[s.len() - 1] as u64) }
}

/// The hash bits a map keeps for each entry, if any.
pub trait Keep: Copy {
    const ON: bool;
    fn of(h: u64) -> Self;
    fn hash(self, again: impl FnOnce() -> u64) -> u64;
    fn may_be(self, h: u64) -> bool;
}
impl Keep for () {
    const ON: bool = false;
    #[inline(always)] fn of(_: u64) {}
    #[inline(always)] fn hash(self, again: impl FnOnce() -> u64) -> u64 { again() }
    #[inline(always)] fn may_be(self, _: u64) -> bool { true }
}
impl Keep for u32 {
    const ON: bool = true;
    #[inline(always)] fn of(h: u64) -> u32 { h as u32 }
    #[inline(always)] fn hash(self, _: impl FnOnce() -> u64) -> u64 { self as u64 }
    #[inline(always)] fn may_be(self, h: u64) -> bool { self == h as u32 }
}
impl Keep for u64 {
    const ON: bool = true;
    #[inline(always)] fn of(h: u64) -> u64 { h }
    #[inline(always)] fn hash(self, _: impl FnOnce() -> u64) -> u64 { self }
    #[inline(always)] fn may_be(self, h: u64) -> bool { self == h }
}

// ================================================================ keys and values
pub trait Key: Sized + Eq + Hash + std::borrow::Borrow<Self::Q> {
    /// What a lookup takes.
    type Q: ?Sized + Eq + Hash;
    fn own(q: &Self::Q) -> Self;
    fn hashed<H: Hash64>(q: &Self::Q, h: &H) -> u64;
    /// Keys one step of `scan` reads. Unindexed room is a multiple of it, and unused room is zero.
    const LANES: usize = 4;
    /// Something to add up when a set is iterated: the integer, or the length of a string.
    fn word(&self) -> u64;
    /// The position of `q` in the first `len` of `keys`.
    #[inline]
    unsafe fn scan(keys: *const Self, len: usize, q: &Self::Q) -> Option<usize> {
        (0..len).find(|&i| unsafe { (*keys.add(i)).borrow() == q })
    }
    /// The benchmark's key number `i`. Different numbers give different keys.
    type Buf: Copy;
    fn make(i: u64) -> Self::Buf;
    fn view(b: &Self::Buf) -> &Self::Q;
}
/// A bijection on 64 bits (splitmix64's finalizer).
#[inline(always)]
pub fn mix(i: u64) -> u64 {
    let z = i.wrapping_add(0x9E37_79B9_7F4A_7C15);
    let z = (z ^ (z >> 30)).wrapping_mul(0xBF58_476D_1CE4_E5B9);
    let z = (z ^ (z >> 27)).wrapping_mul(0x94D0_49BB_1331_11EB);
    z ^ (z >> 31)
}
impl Key for u64 {
    type Q = u64;
    #[inline(always)] fn own(q: &u64) -> u64 { *q }
    #[inline(always)] fn hashed<H: Hash64>(q: &u64, h: &H) -> u64 { h.int(*q) }
    #[inline(always)]
    unsafe fn scan(keys: *const u64, len: usize, q: &u64) -> Option<usize> {
        unsafe {
            let want = _mm256_set1_epi64x(*q as i64);
            let mut at = 0;
            while at < len {
                let hit = _mm256_cmpeq_epi64(_mm256_loadu_si256(keys.add(at).cast()), want);
                let m = _mm256_movemask_pd(_mm256_castsi256_pd(hit)) as u32;
                if m != 0 {
                    // Live keys come first, so the lowest match is the live one if there is one.
                    let i = at + m.trailing_zeros() as usize;
                    return if i < len { Some(i) } else { None };
                }
                at += 4;
            }
            None
        }
    }
    #[inline(always)] fn word(&self) -> u64 { *self }
    type Buf = u64;
    #[inline(always)] fn make(i: u64) -> u64 { mix(i) }
    #[inline(always)] fn view(b: &u64) -> &u64 { b }
}
impl Key for u32 {
    type Q = u32;
    #[inline(always)] fn own(q: &u32) -> u32 { *q }
    #[inline(always)] fn hashed<H: Hash64>(q: &u32, h: &H) -> u64 { h.int(*q as u64) }
    const LANES: usize = 8;
    #[inline(always)]
    unsafe fn scan(keys: *const u32, len: usize, q: &u32) -> Option<usize> {
        unsafe {
            let want = _mm256_set1_epi32(*q as i32);
            let mut at = 0;
            while at < len {
                let hit = _mm256_cmpeq_epi32(_mm256_loadu_si256(keys.add(at).cast()), want);
                let m = _mm256_movemask_ps(_mm256_castsi256_ps(hit)) as u32;
                if m != 0 {
                    let i = at + m.trailing_zeros() as usize;
                    return if i < len { Some(i) } else { None };
                }
                at += 8;
            }
            None
        }
    }
    #[inline(always)] fn word(&self) -> u64 { *self as u64 }
    type Buf = u32;
    /// A bijection on 32 bits (murmur3's finalizer). `i` is below 2^32.
    #[inline(always)]
    fn make(i: u64) -> u32 {
        debug_assert!(i >> 32 == 0);
        let z = (i as u32).wrapping_add(0x9E37_79B9);
        let z = (z ^ (z >> 16)).wrapping_mul(0x85EB_CA6B);
        let z = (z ^ (z >> 13)).wrapping_mul(0xC2B2_AE35);
        z ^ (z >> 16)
    }
    #[inline(always)] fn view(b: &u32) -> &u32 { b }
}
impl Key for String {
    type Q = str;
    #[inline(always)] fn word(&self) -> u64 { self.len() as u64 }
    fn own(q: &str) -> String { q.to_owned() }
    #[inline(always)] fn hashed<H: Hash64>(q: &str, h: &H) -> u64 { h.text(q) }
    type Buf = [u8; 21];
    /// "user/" and 16 letters, one for each 4 bits.
    #[inline(always)]
    fn make(i: u64) -> [u8; 21] {
        #[inline(always)]
        fn letters(x: u64) -> [u8; 8] {
            let x = (x | x << 16) & 0x0000_FFFF_0000_FFFF;
            let x = (x | x << 8) & 0x00FF_00FF_00FF_00FF;
            let x = (x | x << 4) & 0x0F0F_0F0F_0F0F_0F0F;
            (x | 0x4040_4040_4040_4040).to_le_bytes()
        }
        let (k, mut b) = (mix(i), *b"user/................");
        b[5..13].copy_from_slice(&letters(k & 0xFFFF_FFFF));
        b[13..21].copy_from_slice(&letters(k >> 32));
        b
    }
    #[inline(always)] fn view(b: &[u8; 21]) -> &str { unsafe { std::str::from_utf8_unchecked(b) } }
}

pub trait Val: Copy { fn new(x: u64) -> Self; fn word(&self) -> u64; }
impl Val for u64 {
    #[inline(always)] fn new(x: u64) -> u64 { x }
    #[inline(always)] fn word(&self) -> u64 { *self }
}
/// `Table<K, ()>` is a set.
impl Val for () {
    #[inline(always)] fn new(_: u64) {}
    #[inline(always)] fn word(&self) -> u64 { 0 }
}
impl Val for bool {
    #[inline(always)] fn new(_: u64) -> bool { true }
    #[inline(always)] fn word(&self) -> u64 { *self as u64 }
}

// ================================================================ the interface
pub trait Table<K: Key, V: Val>: Sized {
    const BATCH: bool = false;
    fn new() -> Self;
    fn get(&self, q: &K::Q) -> Option<&V>;
    /// The value of `q`, added with `v` when absent. On failure nothing changes.
    fn add(&mut self, q: &K::Q, v: V) -> Result<&mut V, Oom>;
    fn remove(&mut self, q: &K::Q) -> Option<V>;
    fn reserve(&mut self, more: usize) -> Result<(), Oom>;
    fn len(&self) -> usize;
    /// The sum of the first word of every value.
    fn sum(&self) -> u64;
    fn each_key(&self, f: impl FnMut(&K));
    #[inline(always)]
    fn get_many<'a>(&'a self, qs: &[&K::Q; 16]) -> [Option<&'a V>; 16] { std::array::from_fn(|i| self.get(qs[i])) }
    /// Checks everything the layout promises.
    fn verify(&self) {}
    /// Groups read per hit and per miss, when the layout has groups.
    fn probes(&self) -> Option<(f64, f64)> { None }
}

pub struct Std<K, V, H: Hash64>(HashMap<K, V, H::Std>);
impl<K: Key, V: Val, H: Hash64> Table<K, V> for Std<K, V, H> {
    fn new() -> Self { Self(HashMap::with_hasher(H::std())) }
    #[inline] fn get(&self, q: &K::Q) -> Option<&V> { self.0.get(q) }
    /// Integers take one `entry`. A string is looked up first, so a present one is not copied: stable std has no
    /// call that hashes once and copies only a new key.
    #[inline]
    fn add(&mut self, q: &K::Q, v: V) -> Result<&mut V, Oom> {
        if std::mem::needs_drop::<K>() && self.0.contains_key(q) { return Ok(self.0.get_mut(q).unwrap()); }
        Ok(self.0.entry(K::own(q)).or_insert(v))
    }
    #[inline] fn remove(&mut self, q: &K::Q) -> Option<V> { self.0.remove(q) }
    fn reserve(&mut self, more: usize) -> Result<(), Oom> { self.0.try_reserve(more).map_err(|_| Oom) }
    fn len(&self) -> usize { self.0.len() }
    fn sum(&self) -> u64 { self.0.values().fold(0, |a, v| a.wrapping_add(v.word())) }
    fn each_key(&self, f: impl FnMut(&K)) { self.0.keys().for_each(f) }
}
