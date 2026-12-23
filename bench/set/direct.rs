// A flat set for integers that keeps no tags: one lookup compares the items themselves, and reads one cache line.
//
//   u64: a 64-byte group is 7 items, 7 used bits and eight 4-bit counters
//   u32: a 64-byte group is 15 items, 15 used bits and four 4-bit counters
//
// A counter counts the items that passed the group because it was full, so there are no tombstones and nothing to
// clean. The group is `hash * groups >> 64`, which keeps the order of hashes: past REGION bytes the table grows in
// place by a sweep from the last group to the first, as flat.rs does. No `items`, no positions, no insertion order.
use crate::api::*;
use crate::base::*;
use std::arch::x86_64::*;
use std::marker::PhantomData;
use std::ptr;

pub trait Word: Key + Copy {
    const SLOTS: usize;
    /// Items per group before growing, on average.
    const LOAD: usize;
    /// The first counter bit, and the mask of the counter number.
    const COUNTERS: u32;
    const WHICH: u64;
    /// The used slots (among the low bits) that hold `k`.
    unsafe fn matching(g: *const u8, k: Self) -> u32;
    unsafe fn info(g: *const u8) -> u64;
    unsafe fn set_info(g: *mut u8, x: u64);
}
impl Word for u64 {
    const SLOTS: usize = 7;
    const LOAD: usize = 6;
    const COUNTERS: u32 = 32;
    const WHICH: u64 = 7;
    #[inline(always)]
    unsafe fn matching(g: *const u8, k: u64) -> u32 {
        unsafe {
            let want = _mm256_set1_epi64x(k as i64);
            let half = |i: usize| _mm256_movemask_pd(_mm256_castsi256_pd(_mm256_cmpeq_epi64(_mm256_load_si256(g.cast::<__m256i>().add(i)), want))) as u32;
            (half(0) | half(1) << 4) & Self::info(g) as u32 & 0x7F
        }
    }
    #[inline(always)] unsafe fn info(g: *const u8) -> u64 { unsafe { *g.cast::<u64>().add(7) } }
    #[inline(always)] unsafe fn set_info(g: *mut u8, x: u64) { unsafe { *g.cast::<u64>().add(7) = x } }
}
impl Word for u32 {
    const SLOTS: usize = 15;
    const LOAD: usize = 13;
    const COUNTERS: u32 = 16;
    const WHICH: u64 = 3;
    #[inline(always)]
    unsafe fn matching(g: *const u8, k: u32) -> u32 {
        unsafe {
            let want = _mm256_set1_epi32(k as i32);
            let half = |i: usize| _mm256_movemask_ps(_mm256_castsi256_ps(_mm256_cmpeq_epi32(_mm256_load_si256(g.cast::<__m256i>().add(i)), want))) as u32;
            (half(0) | half(1) << 8) & Self::info(g) as u32 & 0x7FFF
        }
    }
    #[inline(always)] unsafe fn info(g: *const u8) -> u64 { unsafe { *g.cast::<u32>().add(15) as u64 } }
    #[inline(always)] unsafe fn set_info(g: *mut u8, x: u64) { unsafe { *g.cast::<u32>().add(15) = x as u32 } }
}

const SCAN: usize = 8;
const REGION: usize = 256 << 10;

/// `GROW`: percent in place past REGION; under it a table grows by half. `LESS`: taken from the load.
/// The order of the fields matters: see split.rs.
#[repr(C)]
pub struct Direct<K: Word, H: Hash64, const GROW: usize, const LESS: usize, const LOW: bool = false> {
    hs: H,
    at: *mut u8,
    len: u32,
    room: u32,
    /// 0: up to SCAN items, found by a scan.
    groups: u32,
    /// Groups the address space has room for. 0 when the table is on the heap.
    reserved: u32,
    _p: PhantomData<K>,
}
impl<K: Word, H: Hash64, const GROW: usize, const LESS: usize, const LOW: bool> Direct<K, H, GROW, LESS, LOW> {
    const FULL: u32 = (1 << K::SLOTS) - 1;
    const LOAD: usize = K::LOAD - LESS;
    /// The checks grow in place almost at once.
    const REGION: usize = if LOW { 2048 } else { REGION };

    fn empty(hs: H) -> Self { Self { at: ptr::null_mut(), hs, len: 0, room: 0, groups: 0, reserved: 0, _p: PhantomData } }
    #[inline(always)]
    fn home(&self, h: u64) -> usize { ((h as u128 * self.groups as u128) >> 64) as usize }
    #[inline(always)]
    fn next(&self, g: usize) -> usize { if g + 1 == self.groups as usize { 0 } else { g + 1 } }
    #[inline(always)]
    fn group(&self, g: usize) -> *mut u8 { debug_assert!(g < self.groups as usize); unsafe { self.at.add(g * 64) } }
    #[inline(always)]
    fn info(&self, g: usize) -> u64 { unsafe { K::info(self.group(g)) } }
    #[inline(always)]
    fn set_info(&self, g: usize, x: u64) { unsafe { K::set_info(self.group(g), x) } }
    #[inline(always)]
    fn item(&self, g: usize, i: usize) -> *mut K { debug_assert!(i < K::SLOTS); unsafe { self.group(g).cast::<K>().add(i) } }
    #[inline(always)]
    fn counter(h: u64) -> u32 { K::COUNTERS + (h & K::WHICH) as u32 * 4 }
    #[inline(always)]
    fn small(&self) -> *mut K { self.at.cast() }

    #[inline(always)]
    fn find_h(&self, h: u64, k: K) -> Option<(usize, usize)> {
        let g = self.home(h);
        let m = unsafe { K::matching(self.group(g), k) };
        if m != 0 { return Some((g, m.trailing_zeros() as usize)); }
        if self.info(g) >> Self::counter(h) & 15 == 0 { return None; }
        self.find_past(g, h, k)
    }
    #[cold]
    #[inline(never)]
    fn find_past(&self, mut g: usize, h: u64, k: K) -> Option<(usize, usize)> {
        for _ in 1..self.groups {
            g = self.next(g);
            let m = unsafe { K::matching(self.group(g), k) };
            if m != 0 { return Some((g, m.trailing_zeros() as usize)); }
            if self.info(g) >> Self::counter(h) & 15 == 0 { return None; }
        }
        None
    }
    #[inline(always)]
    fn place(&self, h: u64, k: K) {
        let mut g = self.home(h);
        loop {
            let info = self.info(g);
            let free = !info as u32 & Self::FULL;
            if free != 0 {
                let i = free.trailing_zeros();
                unsafe { self.item(g, i as usize).write(k) };
                return self.set_info(g, info | 1 << i);
            }
            let c = Self::counter(h);
            // A full counter sticks until the table grows.
            if info >> c & 15 != 15 { self.set_info(g, info + (1 << c)); }
            g = self.next(g);
        }
    }
    #[inline(always)]
    fn erase(&mut self, h: u64, (at, i): (usize, usize)) {
        self.len -= 1;
        self.set_info(at, self.info(at) & !(1 << i));
        let mut g = self.home(h);
        while g != at {
            let (info, c) = (self.info(g), Self::counter(h));
            if info >> c & 15 != 15 { self.set_info(g, info - (1 << c)); }
            g = self.next(g);
        }
    }
    fn free(&mut self) {
        if self.room == 0 { return; }
        if self.groups == 0 { mem::put(self.at, self.room as usize * size_of::<K>(), 32); }
        else if self.reserved == 0 { mem::put(self.at, self.groups as usize * 64, 64); }
        else { mem::release(self.at, mem::round(self.groups as usize * 64, 4096)); }
        self.room = 0;
    }
    #[cold]
    #[inline(never)]
    fn grow(&mut self, more: usize) -> Result<(), Oom> {
        let (len, groups) = (self.len as usize, self.groups as usize);
        let need = len + more;
        if need <= self.room as usize { return Ok(()); }
        let mut t = Self::empty(self.hs.clone());
        if groups == 0 && need <= SCAN {
            let room = need.next_multiple_of(K::LANES);
            t.at = mem::get(room * size_of::<K>(), 32).ok_or(Oom)?;
            t.room = room as u32;
            t.len = self.len;
            unsafe {
                t.at.write_bytes(0, room * size_of::<K>());
                if len > 0 { ptr::copy_nonoverlapping(self.small(), t.small(), len); }
            }
            *self = t;
            return Ok(());
        }
        let percent = if self.reserved > 0 { GROW } else { 150 };
        let new = need.div_ceil(Self::LOAD).max((groups * percent).div_ceil(100));
        assert!(new * 15 < u32::MAX as usize);
        if new <= self.reserved as usize {
            if !mem::commit(self.at, groups * 64, new * 64) { return Err(Oom); }
            self.sweep(new);
            return Ok(());
        }
        if new * 64 >= Self::REGION {
            let reserved = (new * 1024).min(1 << 28);
            t.at = mem::reserve(reserved * 64).ok_or(Oom)?;
            if !mem::commit(t.at, 0, new * 64) {
                mem::release(t.at, 0);
                return Err(Oom);
            }
            t.reserved = reserved as u32;
        } else {
            t.at = mem::get(new * 64, 64).ok_or(Oom)?;
            unsafe { t.at.write_bytes(0, new * 64) };
        }
        t.groups = new as u32;
        t.room = (new * Self::LOAD) as u32;
        t.len = self.len;
        self.items_do(|k| t.place(K::hashed(k.borrow(), &t.hs), *k));
        *self = t;
        Ok(())
    }
    /// Places every item again among `new` groups, in place. An item that lands in a group not yet swept is swept
    /// again, and then counted twice where it passed: a counter may end too high, which costs time, never too low.
    fn sweep(&mut self, new: usize) {
        let old = self.groups as usize;
        for g in 0..old { self.set_info(g, self.info(g) & Self::FULL as u64); }
        self.groups = new as u32;
        self.room = (new * Self::LOAD) as u32;
        for g in (0..old).rev() {
            let info = self.info(g);
            let mut m = info as u32 & Self::FULL;
            let mut items = [std::mem::MaybeUninit::<K>::uninit(); 15];
            unsafe { ptr::copy_nonoverlapping(self.item(g, 0), items.as_mut_ptr().cast(), K::SLOTS) };
            self.set_info(g, info & !(Self::FULL as u64));
            while m != 0 {
                let k = unsafe { items[m.trailing_zeros() as usize].assume_init() };
                self.place(K::hashed(k.borrow(), &self.hs), k);
                m &= m - 1;
            }
        }
    }
    #[inline(always)]
    fn items_do(&self, mut f: impl FnMut(&K)) {
        if self.groups == 0 { for p in 0..self.len as usize { f(unsafe { &*self.small().add(p) }); } }
        for g in 0..self.groups as usize {
            let mut m = self.info(g) as u32 & Self::FULL;
            while m != 0 {
                f(unsafe { &*self.item(g, m.trailing_zeros() as usize) });
                m &= m - 1;
            }
        }
    }
    #[inline(always)]
    fn scan(&self, k: K) -> Option<usize> { unsafe { K::scan(self.small(), self.len as usize, k.borrow()) } }
    #[inline(always)]
    fn take_small(&mut self, p: usize) {
        self.len -= 1;
        unsafe { *self.small().add(p) = *self.small().add(self.len as usize) };
    }
    fn retain(&mut self, mut keep: impl FnMut(&K::Q) -> bool) {
        if self.groups == 0 {
            for p in (0..self.len as usize).rev() {
                let k = unsafe { *self.small().add(p) };
                if !keep(k.borrow()) { self.take_small(p); }
            }
        }
        for g in 0..self.groups as usize {
            let mut m = self.info(g) as u32 & Self::FULL;
            while m != 0 {
                let i = m.trailing_zeros() as usize;
                m &= m - 1;
                let k = unsafe { *self.item(g, i) };
                if !keep(k.borrow()) { self.erase(K::hashed(k.borrow(), &self.hs), (g, i)); }
            }
        }
    }
}
impl<K: Word, H: Hash64, const GROW: usize, const LESS: usize, const LOW: bool> Drop for Direct<K, H, GROW, LESS, LOW> {
    fn drop(&mut self) { self.free(); }
}

impl<K: Word, H: Hash64, const GROW: usize, const LESS: usize, const LOW: bool> SetOf<K> for Direct<K, H, GROW, LESS, LOW> {
    type Ids = StdIds<K, H>; // interning is measured with strings only
    fn new() -> Self { Self::empty(H::new()) }
    #[inline]
    fn has(&self, q: &K::Q) -> bool {
        if self.groups == 0 { return self.scan(K::own(q)).is_some(); }
        self.find_h(K::hashed(q, &self.hs), K::own(q)).is_some()
    }
    #[inline]
    fn add(&mut self, q: &K::Q) -> Result<bool, Oom> {
        let k = K::own(q);
        if self.groups == 0 {
            if self.scan(k).is_some() { return Ok(false); }
            if self.len == self.room { self.grow(1)?; }
            if self.groups == 0 {
                unsafe { self.small().add(self.len as usize).write(k) };
                self.len += 1;
                return Ok(true);
            }
        }
        let h = K::hashed(q, &self.hs);
        if self.find_h(h, k).is_some() { return Ok(false); }
        if self.len == self.room { self.grow(1)?; }
        self.place(h, k);
        self.len += 1;
        Ok(true)
    }
    #[inline]
    fn remove(&mut self, q: &K::Q) -> bool {
        let k = K::own(q);
        if self.groups == 0 { return self.scan(k).map(|p| self.take_small(p)).is_some(); }
        let h = K::hashed(q, &self.hs);
        let Some(s) = self.find_h(h, k) else { return false };
        self.erase(h, s);
        true
    }
    fn reserve(&mut self, more: usize) -> Result<(), Oom> { self.grow(more) }
    fn len(&self) -> usize { self.len as usize }
    fn clear(&mut self) {
        self.len = 0;
        if self.groups > 0 { unsafe { self.at.write_bytes(0, self.groups as usize * 64) }; }
    }
    #[inline]
    fn each(&self, f: impl FnMut(&K)) { self.items_do(f) }
    const ALL: &'static [&'static str] = &["each"];
    fn contains_all(&self, other: &Self, _: usize) -> bool {
        let mut all = true;
        other.items_do(|k| all &= self.has(k.borrow()));
        all
    }
    const KEEP: &'static [&'static str] = &["retain"];
    fn keep_only(&mut self, other: &Self, _: usize) { self.retain(|k| other.has(k)) }
    const REMOVE: &'static [&'static str] = &["each", "retain"];
    fn remove_all(&mut self, other: &Self, way: usize) {
        if way == 1 { return self.retain(|k| !other.has(k)); }
        other.items_do(|k| { self.remove(k.borrow()); });
    }
    const UNION: &'static [&'static str] = &["each"];
    fn add_all(&mut self, other: &Self, _: usize) -> Result<(), Oom> {
        let mut ok = Ok(());
        other.items_do(|k| if ok.is_ok() { ok = self.add(k.borrow()).map(|_| ()) });
        ok
    }
    fn verify(&self) {
        assert!(self.len <= self.room);
        let mut n = 0;
        if self.groups == 0 { self.items_do(|k| { assert_eq!(self.scan(*k), Some(n)); n += 1; }); return; }
        let counters = (K::WHICH + 1) as usize;
        let mut passed = vec![[0u64; 8]; self.groups as usize];
        for at in 0..self.groups as usize {
            for i in 0..K::SLOTS {
                if self.info(at) >> i & 1 == 0 { continue; }
                let k = unsafe { *self.item(at, i) };
                let h = K::hashed(k.borrow(), &self.hs);
                assert_eq!(self.find_h(h, k), Some((at, i)));
                let mut g = self.home(h);
                while g != at { passed[g][(h & K::WHICH) as usize] += 1; g = self.next(g); }
                n += 1;
            }
        }
        assert_eq!(n, self.len as usize);
        for g in 0..self.groups as usize {
            for c in 0..counters { assert!(self.info(g) >> (K::COUNTERS as usize + c * 4) & 15 >= passed[g][c].min(15)); }
        }
    }
    fn probes(&self) -> Option<(f64, f64)> {
        if self.groups == 0 { return None; }
        let path = |h: u64, end: Option<usize>| {
            let (mut g, mut n) = (self.home(h), 1);
            while end.map_or(self.info(g) >> Self::counter(h) & 15 != 0, |e| e != g) { g = self.next(g); n += 1; }
            n
        };
        let mut hits = 0;
        self.items_do(|k| {
            let h = K::hashed(k.borrow(), &self.hs);
            hits += path(h, Some(self.find_h(h, *k).unwrap().0));
        });
        let misses: usize = (0..4096).map(|i| path(mix(mix(i)), None)).sum();
        Some((hits as f64 / self.len as f64, misses as f64 / 4096.0))
    }
}
