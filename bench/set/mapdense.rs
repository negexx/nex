// Dense maps: entries contiguous and addressed by position, plus an index of 64-byte groups holding 12 tags, 12
// 32-bit positions and eight 4-bit overflow counters (`line_stored_scan` in bench/map/layouts_bench.rs).
//
// `WIDE = false` is that design: 32 hash bits kept per entry, powers of two, one block that is copied to grow.
// The others hash to 64 bits, take any number of groups, keep no hash, and past REGION bytes live in reserved address
// space: entries never move when the map grows, and the index is cleared and refilled where it is.
//
// A copy of bench/map/v2/dense.rs: only the alignment assertion, the room of an unindexed map (for u32 keys),
// `keys`, `each_key` and `remove_at` differ. It is the baseline Map<K, bool>.
#![allow(dead_code)]
use crate::base::*;
use std::arch::x86_64::*;
use std::marker::PhantomData;
use std::ptr;

const LOAD: usize = 10;

pub trait Policy {
    /// 64 hash bits and any number of groups, instead of 32 bits and a power of two.
    const WIDE: bool;
    /// One array of (key, value), giving up the separate `keys` and `values` views.
    const PAIRS: bool = false;
    /// New index size over old size, in percent.
    const GROW: usize;
    const REGION: usize = usize::MAX;
    const AHEAD: usize = 1024;
    type Keep: Keep;
}

#[repr(C, align(64))]
struct Group { tags: [u8; 12], over: u32, positions: [u32; 12] }
#[repr(C)]
struct Pair<K, V> { k: K, v: V }

pub struct Dense<K: Key, V: Val, H: Hash64, P: Policy> {
    hs: H,
    index: *mut Group,
    keys: *mut u8,
    values: *mut u8,
    keeps: *mut P::Keep,
    /// 0: up to 8 entries, found by a scan, never hashed.
    groups: usize,
    len: usize,
    room: usize,
    /// Entries the address space has room for. 0 when the block is on the heap.
    reserved: usize,
    _p: PhantomData<(K, V)>,
}

#[inline(always)]
fn matching(g: &Group, t: u8) -> u32 {
    unsafe {
        let m = _mm_load_si128((g as *const Group).cast());
        _mm_movemask_epi8(_mm_cmpeq_epi8(m, _mm_set1_epi8(t as i8))) as u32 & 0xFFF
    }
}

/// Byte offsets in one block or one region. The index comes first.
struct Plan { keys: usize, values: usize, keeps: usize, end: usize }

impl<K: Key, V: Val, H: Hash64, P: Policy> Dense<K, V, H, P> {
    const KS: usize = if P::PAIRS { size_of::<Pair<K, V>>() } else { size_of::<K>() };
    const VS: usize = if P::PAIRS { size_of::<Pair<K, V>>() } else { size_of::<V>() };
    const CS: usize = size_of::<P::Keep>();

    fn empty(hs: H) -> Self {
        let none = ptr::null_mut();
        Self { hs, index: ptr::null_mut(), keys: none, values: none, keeps: ptr::null_mut(), groups: 0, len: 0, room: 0, reserved: 0, _p: PhantomData }
    }

    // Hash bits. WIDE: 0..8 tag, 8..11 counter, the group from the top. Otherwise the old 32-bit scheme.
    #[inline(always)]
    fn hash(&self, q: &K::Q) -> u64 { let h = K::hashed(q, &self.hs); if P::WIDE { h } else { h >> 32 } }
    #[inline(always)]
    fn tag(h: u64) -> u8 { if P::WIDE { (h as u32).wrapping_add((h as u8 == 0) as u32) as u8 } else { ((h >> 24) as u8).max(1) } }
    #[inline(always)]
    fn counter(h: u64) -> u32 { (if P::WIDE { h >> 8 & 7 } else { h >> 21 & 7 }) as u32 * 4 }
    #[inline(always)]
    fn home(&self, h: u64) -> usize {
        if P::WIDE { ((h as u128 * self.groups as u128) >> 64) as usize } else { h as usize & (self.groups - 1) }
    }
    #[inline(always)]
    fn next(&self, g: usize) -> usize { if g + 1 == self.groups { 0 } else { g + 1 } }
    #[inline(always)]
    fn group(&self, g: usize) -> *mut Group { debug_assert!(g < self.groups); unsafe { self.index.add(g) } }
    #[inline(always)]
    fn key(&self, p: usize) -> *mut K { debug_assert!(p < self.room); unsafe { self.keys.add(p * Self::KS).cast() } }
    #[inline(always)]
    fn value(&self, p: usize) -> *mut V { debug_assert!(p < self.room); unsafe { self.values.add(p * Self::VS).cast() } }
    #[inline(always)]
    fn keep(&self, p: usize) -> *mut P::Keep { debug_assert!(p < self.room); unsafe { self.keeps.add(p) } }
    #[inline(always)]
    fn rehash(&self, p: usize) -> u64 { unsafe { (*self.keep(p)).hash(|| self.hash((*self.key(p)).borrow())) } }

    #[inline(always)]
    fn scan(&self, q: &K::Q) -> Option<usize> {
        if P::WIDE && !P::PAIRS { return unsafe { K::scan(self.keys.cast(), self.len, q) }; }
        (0..self.len).find(|&p| unsafe { (*self.key(p)).borrow() == q })
    }
    /// The slot (group, place) whose position `is` accepts, among those with this hash.
    #[inline(always)]
    fn slot(&self, h: u64, is: impl Fn(usize) -> bool) -> Option<(usize, usize)> {
        if !P::WIDE { return self.slot_from(self.home(h), self.groups, h, is); } // as it was
        let g = self.home(h);
        let found = self.slot_in(g, h, &is);
        if found.is_some() || !self.passed(g, h) { return found; }
        self.slot_past(g, h, is)
    }
    #[inline(always)]
    fn passed(&self, g: usize, h: u64) -> bool { unsafe { (*self.group(g)).over >> Self::counter(h) & 15 != 0 } }
    #[inline(always)]
    fn slot_in(&self, g: usize, h: u64, is: &impl Fn(usize) -> bool) -> Option<(usize, usize)> {
        let group = unsafe { &*self.group(g) };
        let mut m = matching(group, Self::tag(h));
        while m != 0 {
            let i = m.trailing_zeros() as usize;
            if is(unsafe { *group.positions.get_unchecked(i) } as usize) { return Some((g, i)); }
            m &= m - 1;
        }
        None
    }
    #[inline(always)]
    fn slot_from(&self, mut g: usize, most: usize, h: u64, is: impl Fn(usize) -> bool) -> Option<(usize, usize)> {
        for _ in 0..most {
            let found = self.slot_in(g, h, &is);
            if found.is_some() || !self.passed(g, h) { return found; }
            g = self.next(g);
        }
        None
    }
    #[cold]
    #[inline(never)]
    fn slot_past(&self, g: usize, h: u64, is: impl Fn(usize) -> bool) -> Option<(usize, usize)> {
        self.slot_from(self.next(g), self.groups - 1, h, is)
    }
    #[inline(always)]
    fn position(&self, (g, i): (usize, usize)) -> usize { unsafe { *(*self.group(g)).positions.get_unchecked(i) as usize } }
    #[inline(always)]
    fn find_h(&self, h: u64, q: &K::Q) -> Option<(usize, usize)> {
        self.slot(h, |p| unsafe { (*self.key(p)).borrow() == q })
    }
    #[inline(always)]
    fn find(&self, q: &K::Q) -> Option<usize> {
        if self.groups == 0 { return self.scan(q); }
        self.find_h(self.hash(q), q).map(|s| self.position(s))
    }
    #[inline(always)]
    fn place(&self, h: u64, p: usize) {
        let mut g = self.home(h);
        loop {
            let group = unsafe { &mut *self.group(g) };
            let free = matching(group, 0);
            if free != 0 {
                let i = free.trailing_zeros() as usize;
                unsafe {
                    *group.tags.get_unchecked_mut(i) = Self::tag(h);
                    *group.positions.get_unchecked_mut(i) = p as u32;
                }
                return;
            }
            // A full counter sticks until the index is built again.
            let c = Self::counter(h);
            if group.over >> c & 15 != 15 { group.over += 1 << c; }
            g = self.next(g);
        }
    }
    #[inline(always)]
    fn erase(&mut self, h: u64, (at, i): (usize, usize)) {
        unsafe { *(*self.group(at)).tags.get_unchecked_mut(i) = 0 };
        let mut g = self.home(h);
        while g != at {
            let group = unsafe { &mut *self.group(g) };
            let c = Self::counter(h);
            if group.over >> c & 15 != 15 { group.over -= 1 << c; }
            g = self.next(g);
        }
    }

    // ------------------------------------------------ memory
    fn plan(room: usize, groups: usize, unit: usize) -> Plan {
        let keys = mem::round(groups * 64, unit);
        let after = mem::round(keys + room * Self::KS, unit);
        let (values, keeps) = if P::PAIRS { (keys + std::mem::offset_of!(Pair<K, V>, v), after) }
            else { (after, mem::round(after + room * Self::VS, unit)) };
        Plan { keys, values, keeps, end: keeps + room * Self::CS }
    }
    fn set(&mut self, base: *mut u8, plan: &Plan) {
        unsafe {
            self.index = base.cast();
            self.keys = base.add(plan.keys);
            self.values = base.add(plan.values);
            self.keeps = base.add(plan.keeps).cast();
        }
    }
    /// What a region commits to go from `old` to `new` (entries, groups).
    fn parts(&self, old: (usize, usize), new: (usize, usize)) -> [(*mut u8, usize, usize); 4] {
        let vs = if P::PAIRS { 0 } else { Self::VS };
        [(self.index.cast(), old.1 * 64, new.1 * 64), (self.keys, old.0 * Self::KS, new.0 * Self::KS),
         (self.values, old.0 * vs, new.0 * vs), (self.keeps.cast(), old.0 * Self::CS, new.0 * Self::CS)]
    }
    fn align(groups: usize) -> usize { if groups > 0 { 64 } else { 16 } }
    /// Frees the storage, not the entries.
    fn free(&mut self) {
        if self.room == 0 { return; }
        if self.reserved > 0 {
            let used = self.parts((0, 0), (self.room, self.groups)).iter().map(|p| mem::round(p.2, 4096)).sum();
            mem::release(self.index.cast(), used);
        } else { mem::put(self.index.cast(), Self::plan(self.room, self.groups, 8).end, Self::align(self.groups)); }
        self.room = 0;
    }

    /// Room for `more` entries, or nothing changes.
    #[cold]
    #[inline(never)]
    fn grow(&mut self, more: usize) -> Result<(), Oom> {
        const { assert!(align_of::<K>() <= 8 && align_of::<V>() <= 8) };
        let need = self.len + more;
        assert!(need < u32::MAX as usize);
        let small = self.groups == 0 && need <= 8;
        let index = !small && need > self.groups * LOAD;
        if !index && need <= self.room { return Ok(()); }
        let groups = if small { 0 } else if index {
            let g = need.div_ceil(LOAD).max((self.groups * P::GROW).div_ceil(100));
            if P::WIDE { g } else { g.next_power_of_two() }
        } else { self.groups };

        if self.reserved >= need.max(groups * LOAD) {
            // In place. Entries stay where they are, and get an eighth more room at a time.
            let room = if need <= self.room { self.room } else {
                need.max(self.room + (self.room / 8).max(mem::UNIT / Self::KS)).min(self.reserved)
            };
            if !mem::commit_all(&self.parts((self.room, self.groups), (room, groups))) { return Err(Oom); }
            self.room = room;
            if index {
                let old = std::mem::replace(&mut self.groups, groups);
                self.fill(old);
            }
            return Ok(());
        }

        let room = if small { if P::WIDE { need.next_multiple_of(K::LANES) } else { 8 } } else { groups * LOAD };
        let mut t = Self::empty(self.hs.clone());
        let plan = Self::plan(room, groups, 8);
        if plan.end >= P::REGION {
            let reserved = room * P::AHEAD;
            let plan = Self::plan(reserved, reserved / LOAD, mem::UNIT);
            t.set(mem::reserve(plan.end).ok_or(Oom)?, &plan);
            if !mem::commit_all(&t.parts((0, 0), (room, groups))) {
                mem::release(t.index.cast(), 0);
                return Err(Oom);
            }
            t.reserved = reserved;
        } else {
            t.set(mem::get(plan.end, Self::align(groups)).ok_or(Oom)?, &plan);
            if small { unsafe { t.keys.write_bytes(0, room * Self::KS) }; } // `Key::scan` may read past `len`
        }
        t.room = room;
        t.groups = groups;
        if self.len > 0 {
            unsafe {
                ptr::copy_nonoverlapping(self.keys, t.keys, self.len * Self::KS);
                if !P::PAIRS { ptr::copy_nonoverlapping(self.values, t.values, self.len * Self::VS); }
                if self.groups > 0 { ptr::copy_nonoverlapping(self.keeps, t.keeps, self.len); }
                else if groups > 0 { for p in 0..self.len { t.keep(p).write(P::Keep::of(self.hash((*self.key(p)).borrow()))); } }
            }
        }
        t.len = self.len;
        if groups > 0 { t.fill(groups); }
        self.len = 0; // the entries moved: dropping the old map frees only its storage
        *self = t;
        Ok(())
    }
    /// Builds the index again from the entries, in position order. The first `dirty` groups hold old data.
    fn fill(&mut self, dirty: usize) {
        unsafe { self.index.write_bytes(0, dirty) };
        let mut p = 0;
        if P::WIDE {
            while p + 16 <= self.len {
                let hashes: [u64; 16] = std::array::from_fn(|i| {
                    let h = self.rehash(p + i);
                    unsafe { _mm_prefetch::<_MM_HINT_T0>(self.group(self.home(h)).cast()) };
                    h
                });
                for h in hashes { self.place(h, p); p += 1; }
            }
        }
        while p < self.len { self.place(self.rehash(p), p); p += 1; }
    }
    pub fn keys(&self) -> &[K] {
        const { assert!(!P::PAIRS) };
        if self.len == 0 { &[] } else { unsafe { std::slice::from_raw_parts(self.keys.cast(), self.len) } }
    }
    #[inline]
    pub fn remove_at(&mut self, p: usize) -> V {
        assert!(p < self.len);
        if self.groups > 0 {
            let h = self.rehash(p);
            let s = self.slot(h, |x| x == p).unwrap();
            self.unlink(h, s, p);
        }
        self.take(p)
    }
    /// Frees the index slot of the entry at `p` and gives position `p` to the last entry.
    #[inline(always)]
    fn unlink(&mut self, h: u64, s: (usize, usize), p: usize) {
        self.erase(h, s);
        let last = self.len - 1;
        if p != last {
            let (g, i) = self.slot(self.rehash(last), |x| x == last).unwrap();
            unsafe { *(*self.group(g)).positions.get_unchecked_mut(i) = p as u32 };
        }
    }
    #[inline(always)]
    fn push(&mut self, h: impl FnOnce() -> u64, k: K, v: V) -> *mut V {
        let p = self.len;
        self.len += 1;
        unsafe {
            self.key(p).write(k);
            self.value(p).write(v);
            if P::Keep::ON && self.groups > 0 { self.keep(p).write(P::Keep::of(h())); }
        }
        self.value(p)
    }
    /// Takes the entry at `p` out and moves the last one there.
    #[inline(always)]
    fn take(&mut self, p: usize) -> V {
        self.len -= 1;
        let last = self.len;
        unsafe {
            let v = self.value(p).read();
            drop(self.key(p).read());
            if p != last {
                self.key(p).write(self.key(last).read());
                self.value(p).write(self.value(last).read());
                if P::Keep::ON && self.groups > 0 { self.keep(p).write(self.keep(last).read()); }
            }
            v
        }
    }
}
impl<K: Key, V: Val, H: Hash64, P: Policy> Drop for Dense<K, V, H, P> {
    fn drop(&mut self) {
        if std::mem::needs_drop::<K>() { for p in 0..self.len { unsafe { self.key(p).drop_in_place() } } }
        self.free();
    }
}

impl<K: Key, V: Val, H: Hash64, P: Policy> Table<K, V> for Dense<K, V, H, P> {
    const BATCH: bool = P::WIDE;
    fn new() -> Self { Self::empty(H::new()) }
    #[inline]
    fn get(&self, q: &K::Q) -> Option<&V> { self.find(q).map(|p| unsafe { &*self.value(p) }) }
    #[inline]
    fn add(&mut self, q: &K::Q, v: V) -> Result<&mut V, Oom> {
        if self.groups == 0 {
            if let Some(p) = self.scan(q) { return Ok(unsafe { &mut *self.value(p) }); }
            if self.len == self.room { self.grow(1)?; }
            if self.groups == 0 { return Ok(unsafe { &mut *self.push(|| 0, K::own(q), v) }); }
        }
        let h = self.hash(q);
        if let Some(s) = self.find_h(h, q) { return Ok(unsafe { &mut *self.value(self.position(s)) }); }
        if self.len == self.room || self.len == self.groups * LOAD { self.grow(1)?; }
        self.place(h, self.len);
        Ok(unsafe { &mut *self.push(|| h, K::own(q), v) })
    }
    #[inline]
    fn remove(&mut self, q: &K::Q) -> Option<V> {
        if self.groups == 0 { return self.scan(q).map(|p| self.take(p)); }
        let h = self.hash(q);
        let s = self.find_h(h, q)?;
        let p = self.position(s);
        self.unlink(h, s, p);
        Some(self.take(p))
    }
    fn reserve(&mut self, more: usize) -> Result<(), Oom> { self.grow(more) }
    fn len(&self) -> usize { self.len }
    fn each_key(&self, f: impl FnMut(&K)) {
        if self.len > 0 { unsafe { std::slice::from_raw_parts(self.keys.cast::<K>(), self.len) }.iter().for_each(f) }
    }
    fn sum(&self) -> u64 { (0..self.len).fold(0u64, |a, p| a.wrapping_add(unsafe { (*self.value(p)).word() })) }
    /// Hash and prefetch 16 groups, match tags and prefetch 16 keys and values, then compare.
    #[inline]
    fn get_many<'a>(&'a self, qs: &[&K::Q; 16]) -> [Option<&'a V>; 16] {
        if self.groups == 0 || !P::WIDE { return std::array::from_fn(|j| self.get(qs[j])); }
        let hashes: [u64; 16] = std::array::from_fn(|j| self.hash(qs[j]));
        let at: [*mut Group; 16] = std::array::from_fn(|j| {
            let g = self.group(self.home(hashes[j]));
            unsafe { _mm_prefetch::<_MM_HINT_T0>(g.cast()) };
            g
        });
        let first: [u32; 16] = std::array::from_fn(|j| unsafe {
            let m = matching(&*at[j], Self::tag(hashes[j]));
            if m == 0 { return u32::MAX; }
            let p = *(*at[j]).positions.get_unchecked(m.trailing_zeros() as usize);
            _mm_prefetch::<_MM_HINT_T0>(self.key(p as usize).cast());
            if !P::PAIRS { _mm_prefetch::<_MM_HINT_T0>(self.value(p as usize).cast()); }
            p
        });
        std::array::from_fn(|j| unsafe {
            if first[j] != u32::MAX {
                if (*self.key(first[j] as usize)).borrow() == qs[j] { return Some(&*self.value(first[j] as usize)); }
            } else if (*at[j]).over >> Self::counter(hashes[j]) & 15 == 0 { return None; }
            self.find_h(hashes[j], qs[j]).map(|s| &*self.value(self.position(s)))
        })
    }
    fn verify(&self) {
        assert!(self.len <= self.room);
        for p in 0..self.len {
            unsafe {
                let q: &K::Q = (*self.key(p)).borrow();
                assert_eq!(self.find(q), Some(p));
                if self.groups > 0 { let h = self.hash(q); assert_eq!(self.rehash(p), P::Keep::of(h).hash(|| h)); }
            }
        }
        if self.groups > 0 {
            assert!(self.len <= self.groups * LOAD);
            let used: u32 = (0..self.groups).map(|g| 12 - matching(unsafe { &*self.group(g) }, 0).count_ones()).sum();
            assert_eq!(used as usize, self.len);
        }
    }
    fn probes(&self) -> Option<(f64, f64)> {
        if self.groups == 0 { return None; }
        let path = |h: u64, end: Option<usize>| {
            let (mut g, mut n) = (self.home(h), 1);
            while end.map_or(unsafe { (*self.group(g)).over } >> Self::counter(h) & 15 != 0, |e| e != g) { g = self.next(g); n += 1; }
            n
        };
        let hits: usize = (0..self.len).map(|p| {
            let q: &K::Q = unsafe { (*self.key(p)).borrow() };
            let h = self.hash(q);
            path(h, Some(self.find_h(h, q).unwrap().0))
        }).sum();
        let misses: usize = (0..4096).map(|i| path(if P::WIDE { mix(mix(i)) } else { mix(mix(i)) >> 32 }, None)).sum();
        Some((hits as f64 / self.len as f64, misses as f64 / 4096.0))
    }
}
