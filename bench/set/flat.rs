// Flat inline tables: groups of 15 entries, each with 16 bytes of metadata (15 tags and one overflow byte), as
// boost::unordered_flat_map. A hit reads its group's metadata and one entry. No tombstones: a group that was
// full when a key passed it sets one of 8 overflow bits, chosen by the hash, and a miss stops where its bit is clear.
//
// Hash bits: 0..8 tag, 8..11 overflow bit, 11..17 shard, 17..25 slot hint, and the group from the top down.
//
// The group is `hash * groups >> 64`, or the top bits for powers of two. Both keep the order of hashes, so growth is a
// sweep in memory order, and it works IN PLACE: from the last group to the first, take each entry out and place it
// again. An entry that lands in a group not yet swept is simply swept again. Nothing is allocated for that but the
// new end of the table, so there is never an old and a new table, and a table that needs only its overflow bits
// cleaned allocates nothing at all.
//
// A copy of bench/map/v2/flat.rs with `retain`, `clear` and `each_key` added and room for u32 keys. With `()`
// values it is the flat set.
#![allow(dead_code)]
use crate::base::*;
use std::arch::x86_64::*;
use std::marker::PhantomData;
use std::mem::ManuallyDrop;
use std::ptr;

pub const SLOTS: usize = 15;
const FULL: u32 = 0x7FFF;

pub trait Policy {
    /// Powers of two, or any number of groups.
    const POW2: bool;
    /// New size over old size, in percent, for tables under REGION bytes and for the others.
    const SMALL: usize;
    const GROW: usize;
    /// Tables of this many bytes or more live in reserved address space and grow in place.
    const REGION: usize = usize::MAX;
    /// Address space reserved over the size at that moment.
    const AHEAD: usize = 1024;
    /// Metadata next to its entries, instead of in an array of its own.
    const NEAR: bool = false;
    /// Put a key in the cache line its hash names when there is room, and prefetch that line on lookup.
    const HINT: bool = false;
    type Keep: Keep;
}

#[repr(C)]
struct Slot<K, V, C> { k: K, v: V, c: C }

/// A table without its hasher. `groups == 0`: up to 8 entries in insertion order, found by a scan, never hashed;
/// then `meta` is the keys, `slots` the values and `reserved` the room.
#[repr(C)]
pub struct Core<K: Key, V: Val, P: Policy> {
    meta: *mut u8,
    slots: *mut u8,
    pub groups: usize,
    pub len: usize,
    /// Entries that may still be added before growing or cleaning.
    budget: usize,
    /// Groups the address space has room for. 0 when the table is on the heap.
    reserved: usize,
    _p: PhantomData<(K, V, P)>,
}

#[inline(always)] fn tag(h: u64) -> u8 { (h as u32).wrapping_add((h as u8 == 0) as u32) as u8 }
#[inline(always)] fn over(h: u64) -> u8 { 1 << (h >> 8 & 7) }
#[inline(always)] fn shard(h: u64) -> usize { (h >> 11 & 63) as usize }
#[inline(always)]
fn prefetch(p: *const u8) { unsafe { _mm_prefetch::<_MM_HINT_T0>(p.cast()) } }

fn limit(groups: usize) -> usize { if groups == 1 { SLOTS } else { groups * SLOTS * 7 / 8 } }

struct Window { base: usize, free: [u32; 3] }

impl<K: Key, V: Val, P: Policy> Core<K, V, P> {
    const S: usize = size_of::<Slot<K, V, P::Keep>>();
    const STRIDE: usize = (16 + SLOTS * Self::S).next_multiple_of(16);
    const ALIGN: usize = if P::NEAR { 64 } else { 16 };
    pub const EMPTY: Self = Self {
        meta: ptr::null_mut(), slots: ptr::null_mut(), groups: 0, len: 0, budget: 0, reserved: 0, _p: PhantomData,
    };

    // ------------------------------------------------ addresses
    #[inline(always)]
    fn home(&self, h: u64) -> usize {
        if P::POW2 { ((h >> 1) >> self.groups.leading_zeros()) as usize }
        else { ((h as u128 * self.groups as u128) >> 64) as usize }
    }
    #[inline(always)]
    fn next(&self, g: usize, step: &mut usize) -> usize {
        if P::POW2 {
            *step += 1;
            (g + *step) & (self.groups - 1)
        } else if g + 1 == self.groups { 0 } else { g + 1 }
    }
    #[inline(always)]
    fn meta(&self, g: usize) -> *mut u8 {
        debug_assert!(g < self.groups);
        unsafe { self.meta.add(g * if P::NEAR { Self::STRIDE } else { 16 }) }
    }
    #[inline(always)]
    fn slot(&self, g: usize, i: usize) -> *mut Slot<K, V, P::Keep> {
        debug_assert!(g < self.groups && i < SLOTS);
        unsafe {
            if P::NEAR { self.meta.add(g * Self::STRIDE + 16 + i * Self::S).cast() }
            else { self.slots.add((g * SLOTS + i) * Self::S).cast() }
        }
    }
    #[inline(always)]
    fn matching(&self, g: usize, t: u8) -> u32 {
        unsafe {
            let m = _mm_load_si128(self.meta(g).cast());
            _mm_movemask_epi8(_mm_cmpeq_epi8(m, _mm_set1_epi8(t as i8))) as u32 & FULL
        }
    }
    #[inline(always)]
    fn passed(&self, g: usize, h: u64) -> bool { unsafe { *self.meta(g).add(SLOTS) & over(h) != 0 } }
    #[inline(always)]
    fn hint(h: u64) -> usize { ((h >> 17 & 0xFF) as usize * SLOTS) >> 8 }
    /// The slots that start in the same cache line as the hinted one.
    #[inline(always)]
    fn near_hint(&self, g: usize, h: u64) -> u32 {
        let first = self.slot(g, 0) as usize;
        let line = (first + Self::hint(h) * Self::S) & !63;
        let lo = line.saturating_sub(first).div_ceil(Self::S);
        let hi = (line + 64 - first).div_ceil(Self::S);
        (1u32 << hi.min(SLOTS)) - (1 << lo)
    }

    // ------------------------------------------------ memory
    fn bytes(groups: usize) -> usize { groups * if P::NEAR { Self::STRIDE } else { 16 + SLOTS * Self::S } }
    fn meta_room(reserved: usize) -> usize { mem::round(reserved * 16, mem::UNIT) }
    fn parts(&self, old: usize, new: usize) -> [(*mut u8, usize, usize); 2] {
        if P::NEAR { [(self.meta, old * Self::STRIDE, new * Self::STRIDE), (self.meta, 0, 0)] }
        else { [(self.meta, old * 16, new * 16), (self.slots, old * SLOTS * Self::S, new * SLOTS * Self::S)] }
    }
    /// An empty table of this many groups.
    fn create(groups: usize) -> Option<Self> {
        // Not dropped on the way out: a half-made table owns nothing.
        let mut t = ManuallyDrop::new(Self { groups, budget: limit(groups), ..Self::EMPTY });
        if Self::bytes(groups) >= P::REGION {
            t.reserved = groups * P::AHEAD;
            let entries = if P::NEAR { t.reserved * Self::STRIDE } else { t.reserved * SLOTS * Self::S };
            let room = if P::NEAR { 0 } else { Self::meta_room(t.reserved) };
            t.meta = mem::reserve(room + entries)?;
            t.slots = unsafe { t.meta.add(room) };
            if !mem::commit_all(&t.parts(0, groups)) {
                mem::release(t.meta, 0);
                return None;
            }
        } else {
            t.meta = mem::get(Self::bytes(groups), Self::ALIGN)?;
            t.slots = unsafe { t.meta.add(groups * 16) };
            if P::NEAR { for g in 0..groups { unsafe { t.meta(g).write_bytes(0, 16) } } }
            else { unsafe { t.meta.write_bytes(0, groups * 16) } }
        }
        Some(ManuallyDrop::into_inner(t))
    }
    const SMALL_ALIGN: usize = 16;
    fn small_bytes(room: usize) -> usize { room * (size_of::<K>() + size_of::<V>()) }
    fn create_small(room: usize) -> Option<Self> {
        const { assert!(align_of::<V>() <= 8 && align_of::<K>() <= 8 && K::LANES * size_of::<K>() % 8 == 0) };
        let meta = mem::get(Self::small_bytes(room), Self::SMALL_ALIGN)?;
        unsafe { meta.write_bytes(0, room * size_of::<K>()) }; // `Key::scan` may read past `len`
        Some(Self { meta, slots: unsafe { meta.add(room * size_of::<K>()) }, reserved: room, ..Self::EMPTY })
    }
    /// Frees the storage, not the entries.
    fn free(&mut self) {
        if self.meta.is_null() { return; }
        if self.groups == 0 { mem::put(self.meta, Self::small_bytes(self.reserved), Self::SMALL_ALIGN); }
        else if self.reserved == 0 { mem::put(self.meta, Self::bytes(self.groups), Self::ALIGN); }
        else { mem::release(self.meta, self.parts(0, self.groups).iter().map(|p| mem::round(p.2, 4096)).sum()); }
        self.meta = ptr::null_mut();
    }
    /// Takes over `t` and frees the old storage, whose entries were moved out.
    fn become_(&mut self, t: Self) {
        self.free();
        unsafe { ptr::write(self, t) };
    }

    // ------------------------------------------------ entries
    #[inline(always)]
    fn each(&self, mut f: impl FnMut(*mut Slot<K, V, P::Keep>)) {
        for g in 0..self.groups {
            let mut m = !self.matching(g, 0) & FULL;
            while m != 0 {
                f(self.slot(g, m.trailing_zeros() as usize));
                m &= m - 1;
            }
        }
    }
    #[inline(always)] fn small_key(&self, i: usize) -> *mut K { debug_assert!(i < self.reserved); unsafe { self.meta.cast::<K>().add(i) } }
    #[inline(always)] fn small_value(&self, i: usize) -> *mut V { debug_assert!(i < self.reserved); unsafe { self.slots.cast::<V>().add(i) } }
    #[inline(always)]
    fn scan(&self, q: &K::Q) -> Option<usize> { unsafe { K::scan(self.meta.cast(), self.len, q) } }
    /// Hands every entry to `f`, with its group, and leaves the table empty, its storage freed.
    fn take_all<H: Hash64>(&mut self, hs: &H, mut f: impl FnMut(usize, u64, K, V)) {
        unsafe {
            if self.groups == 0 {
                for i in 0..self.len {
                    let k = self.small_key(i).read();
                    f(0, K::hashed(k.borrow(), hs), k, self.small_value(i).read());
                }
            } else {
                for g in 0..self.groups {
                    let mut m = !self.matching(g, 0) & FULL;
                    while m != 0 {
                        let Slot { k, v, c } = self.slot(g, m.trailing_zeros() as usize).read();
                        f(g, c.hash(|| K::hashed(k.borrow(), hs)), k, v);
                        m &= m - 1;
                    }
                }
            }
        }
        self.become_(Self::EMPTY);
    }

    // ------------------------------------------------ operations on groups
    #[inline(always)]
    fn find_in(&self, g: usize, h: u64, q: &K::Q) -> Option<(usize, usize)> {
        let mut m = self.matching(g, tag(h));
        while m != 0 {
            let i = m.trailing_zeros() as usize;
            let s = unsafe { &*self.slot(g, i) };
            if s.c.may_be(h) && s.k.borrow() == q { return Some((g, i)); }
            m &= m - 1;
        }
        None
    }
    #[inline(always)]
    fn find(&self, h: u64, q: &K::Q) -> Option<(usize, usize)> {
        let g = self.home(h);
        if P::HINT { prefetch(self.slot(g, Self::hint(h)).cast()); }
        let found = self.find_in(g, h, q);
        if found.is_some() || !self.passed(g, h) { return found; }
        self.find_past(g, h, q)
    }
    /// The groups after the first. About one lookup in 20 gets here, so its work is kept out of the others.
    #[cold]
    #[inline(never)]
    fn find_past(&self, mut g: usize, h: u64, q: &K::Q) -> Option<(usize, usize)> {
        let mut step = 0;
        for _ in 1..self.groups {
            g = self.next(g, &mut step);
            let found = self.find_in(g, h, q);
            if found.is_some() || !self.passed(g, h) { return found; }
        }
        None
    }
    #[inline(always)]
    fn get_h(&self, h: u64, q: &K::Q) -> Option<&V> { self.find(h, q).map(|(g, i)| unsafe { &(*self.slot(g, i)).v }) }
    /// Claims a slot for an absent key. There must be a free one.
    #[inline(always)]
    fn place(&self, h: u64) -> *mut Slot<K, V, P::Keep> {
        let (mut g, mut step) = (self.home(h), 0);
        loop {
            let mut free = self.matching(g, 0);
            if free != 0 {
                if P::HINT { let near = free & self.near_hint(g, h); if near != 0 { free = near; } }
                let i = free.trailing_zeros() as usize;
                unsafe { *self.meta(g).add(i) = tag(h) };
                return self.slot(g, i);
            }
            unsafe { *self.meta(g).add(SLOTS) |= over(h) };
            g = self.next(g, &mut step);
        }
    }
    /// The free slots of three groups from `base` on, for placing the entries of one old group.
    #[inline(always)]
    fn window(&self, base: usize) -> Window {
        Window { base, free: std::array::from_fn(|i| if base + i < self.groups { self.matching(base + i, 0) } else { 0 }) }
    }
    /// `place`, reading no metadata when the group is in the window: loading 16 bytes right after a write to one
    /// of them stalls, and a sweep would do that for every entry.
    #[inline(always)]
    fn place_in(&self, w: &mut Window, h: u64) -> *mut Slot<K, V, P::Keep> {
        let g = self.home(h);
        let at = g.wrapping_sub(w.base);
        if !P::HINT && at < 3 && w.free[at] != 0 {
            let i = w.free[at].trailing_zeros() as usize;
            w.free[at] &= w.free[at] - 1;
            unsafe { *self.meta(g).add(i) = tag(h) };
            return self.slot(g, i);
        }
        let s = self.place(h);
        *w = self.window(w.base); // it may have taken a slot of the window
        s
    }
    #[inline(always)]
    fn insert(&mut self, h: u64, k: K, v: V) -> *mut V {
        debug_assert!(self.budget > 0);
        self.budget -= 1;
        self.len += 1;
        let s = self.place(h);
        unsafe {
            s.write(Slot { k, v, c: P::Keep::of(h) });
            &raw mut (*s).v
        }
    }
    #[inline(always)]
    fn add_h<H: Hash64>(&mut self, hs: &H, h: u64, q: &K::Q, v: V) -> Result<*mut V, Oom> {
        if let Some((g, i)) = self.find(h, q) { return Ok(unsafe { &raw mut (*self.slot(g, i)).v }); }
        if self.budget == 0 { self.room(hs, 1)?; }
        Ok(self.insert(h, K::own(q), v))
    }
    #[inline(always)]
    fn remove_h(&mut self, h: u64, q: &K::Q) -> Option<V> {
        let (g, i) = self.find(h, q)?;
        unsafe {
            *self.meta(g).add(i) = 0;
            // A slot of an overflowed group comes back only when the table is cleaned, so bits cannot pile up.
            self.budget += !self.passed(g, h) as usize;
            self.len -= 1;
            Some(self.slot(g, i).read().v)
        }
    }

    // ------------------------------------------------ growth
    fn groups_for(n: usize) -> usize {
        if n <= SLOTS { return 1; }
        let g = (n * 8).div_ceil(SLOTS * 7);
        if P::POW2 { g.next_power_of_two() } else { g }
    }
    /// Room for `more` entries, or nothing changes.
    #[cold]
    #[inline(never)]
    fn room<H: Hash64>(&mut self, hs: &H, more: usize) -> Result<(), Oom> {
        let need = self.len + more;
        if self.groups == 0 && need <= 8 {
            if need <= self.reserved { return Ok(()); }
            let mut t = Self::create_small(need.next_multiple_of(K::LANES)).ok_or(Oom)?;
            if self.len > 0 {
                unsafe {
                    ptr::copy_nonoverlapping(self.small_key(0), t.small_key(0), self.len);
                    ptr::copy_nonoverlapping(self.small_value(0), t.small_value(0), self.len);
                }
            }
            t.len = self.len;
            self.become_(t);
            return Ok(());
        }
        if self.groups > 0 {
            if self.budget >= more { return Ok(()); }
            // Removals used up the budget, not entries: clean the overflow bits, in place.
            let most = limit(self.groups);
            if need <= most - most / 16 {
                self.sweep(hs, self.groups);
                return Ok(());
            }
        }
        let step = if Self::bytes(self.groups) < P::REGION { P::SMALL } else { P::GROW };
        let groups = Self::groups_for(need).max((self.groups * step).div_ceil(100));
        if groups <= self.reserved && self.groups > 0 {
            if !mem::commit_all(&self.parts(self.groups, groups)) { return Err(Oom); }
            self.sweep(hs, groups);
        } else {
            let mut t = Self::create(groups).ok_or(Oom)?;
            let (old, len) = (self.groups.max(1), self.len);
            let (mut now, mut w) = (0, t.window(0));
            self.take_all(hs, |g, h, k, v| {
                if g != now { now = g; w = t.window(g * groups / old); }
                unsafe { t.place_in(&mut w, h).write(Slot { k, v, c: P::Keep::of(h) }) };
            });
            t.len = len;
            t.budget -= len;
            self.become_(t);
        }
        Ok(())
    }
    /// Places every entry again among `groups` groups, in place. Cannot fail.
    fn sweep<H: Hash64>(&mut self, hs: &H, groups: usize) {
        let old = self.groups;
        for g in 0..old { unsafe { *self.meta(g).add(SLOTS) = 0 }; }
        self.groups = groups;
        for g in (0..old).rev() {
            let mut m = !self.matching(g, 0) & FULL;
            let mut w = self.window(g * groups / old);
            while m != 0 {
                let i = m.trailing_zeros() as usize;
                m &= m - 1;
                unsafe {
                    let e = self.slot(g, i).read();
                    *self.meta(g).add(i) = 0;
                    self.place_in(&mut w, e.c.hash(|| K::hashed(e.k.borrow(), hs))).write(e);
                }
            }
        }
        self.budget = limit(groups) - self.len;
    }

    /// Removes the entries `keep` rejects. Works in place and asks for no memory.
    #[inline]
    fn retain(&mut self, mut keep: impl FnMut(&K) -> bool) {
        unsafe {
            if self.groups == 0 {
                let mut kept = 0;
                for i in 0..self.len {
                    let k = self.small_key(i);
                    if !keep(&*k) { k.drop_in_place(); continue; }
                    if kept != i {
                        self.small_key(kept).write(k.read());
                        self.small_value(kept).write(self.small_value(i).read());
                    }
                    kept += 1;
                }
                self.len = kept;
                return;
            }
            for g in 0..self.groups {
                let mut m = !self.matching(g, 0) & FULL;
                // The slots of a group nothing passed come back at once. For the others a cleaning is needed.
                let clean = *self.meta(g).add(SLOTS) == 0;
                while m != 0 {
                    let i = m.trailing_zeros() as usize;
                    m &= m - 1;
                    let k = &raw mut (*self.slot(g, i)).k;
                    if keep(&*k) { continue; }
                    *self.meta(g).add(i) = 0;
                    self.budget += clean as usize;
                    self.len -= 1;
                    k.drop_in_place();
                }
            }
        }
    }
    fn sum(&self) -> u64 {
        let mut a = 0u64;
        if self.groups == 0 { for i in 0..self.len { a = a.wrapping_add(unsafe { (*self.small_value(i)).word() }); } }
        else { self.each(|s| a = a.wrapping_add(unsafe { (*s).v.word() })); }
        a
    }
    fn verify<H: Hash64>(&self, hs: &H) {
        if self.groups == 0 {
            assert!(self.len <= self.reserved && self.reserved <= 8);
            for i in 0..self.len { assert_eq!(self.scan(unsafe { (*self.small_key(i)).borrow() }), Some(i)); }
            return;
        }
        assert!(self.len + self.budget <= limit(self.groups));
        let mut count = 0;
        self.each(|s| {
            let s = unsafe { &*s };
            let h = K::hashed(s.k.borrow(), hs);
            assert_eq!(s.c.hash(|| h), P::Keep::of(h).hash(|| h));
            let (g, i) = self.find(h, s.k.borrow()).expect("reachable");
            assert!(ptr::eq(self.slot(g, i), s));
            count += 1;
        });
        assert_eq!(count, self.len);
    }
    /// Total groups read by one hit on every entry, and by 4096 misses.
    fn probes<H: Hash64>(&self, hs: &H) -> (usize, usize) {
        let path = |h: u64, end: Option<usize>| {
            let (mut g, mut step, mut n) = (self.home(h), 0, 1);
            while end.map_or(self.passed(g, h), |e| e != g) { g = self.next(g, &mut step); n += 1; }
            n
        };
        let mut hits = 0;
        self.each(|s| {
            let q: &K::Q = unsafe { (*s).k.borrow() };
            let h = K::hashed(q, hs);
            hits += path(h, Some(self.find(h, q).unwrap().0));
        });
        (hits, (0..4096).map(|i| path(mix(mix(i)), None)).sum())
    }

    /// Hash and prefetch 16 groups, match tags and prefetch 16 entries, then compare.
    #[inline(always)]
    fn many<'a, H: Hash64>(core: impl Fn(u64) -> &'a Self, hs: &H, qs: &[&K::Q; 16]) -> [Option<&'a V>; 16]
    where Self: 'a {
        let hashes: [u64; 16] = std::array::from_fn(|j| K::hashed(qs[j], hs));
        let at: [(&Self, usize); 16] = std::array::from_fn(|j| {
            let t = core(hashes[j]);
            let g = t.home(hashes[j]);
            prefetch(t.meta(g));
            (t, g)
        });
        let first: [u32; 16] = std::array::from_fn(|j| {
            let (t, g) = at[j];
            // Bit 15 stands for no match; it is never a slot.
            let i = (t.matching(g, tag(hashes[j])) | 1 << SLOTS).trailing_zeros();
            prefetch(t.slot(g, 0).wrapping_add(i as usize).cast());
            i
        });
        std::array::from_fn(|j| {
            let ((t, g), i, h) = (at[j], first[j] as usize, hashes[j]);
            if i < SLOTS {
                let s = unsafe { &*t.slot(g, i) };
                if s.c.may_be(h) && s.k.borrow() == qs[j] { return Some(&s.v); }
            } else if !t.passed(g, h) { return None; }
            t.get_h(h, qs[j])
        })
    }
}
impl<K: Key, V: Val, P: Policy> Drop for Core<K, V, P> {
    fn drop(&mut self) {
        if std::mem::needs_drop::<K>() {
            if self.groups == 0 { for i in 0..self.len { unsafe { self.small_key(i).drop_in_place() } } }
            else { self.each(|s| unsafe { (&raw mut (*s).k).drop_in_place() }); }
        }
        self.free();
    }
}

// ================================================================ one table
/// The order of the fields matters: see split.rs.
#[repr(C)]
pub struct Flat<K: Key, V: Val, H, P: Policy> { hs: H, t: Core<K, V, P> }
impl<K: Key, V: Val, H: Hash64, P: Policy> Flat<K, V, H, P> {
    #[inline]
    pub fn retain(&mut self, keep: impl FnMut(&K) -> bool) { self.t.retain(keep) }
    pub fn clear(&mut self) {
        self.t.retain(|_| false);
        self.t.sweep(&self.hs, self.t.groups);
    }
}
impl<K: Key, V: Val, H: Hash64, P: Policy> Table<K, V> for Flat<K, V, H, P> {
    const BATCH: bool = true;
    fn new() -> Self { Self { hs: H::new(), t: Core::EMPTY } }
    #[inline]
    fn get(&self, q: &K::Q) -> Option<&V> {
        if self.t.groups == 0 { return self.t.scan(q).map(|i| unsafe { &*self.t.small_value(i) }); }
        self.t.get_h(K::hashed(q, &self.hs), q)
    }
    #[inline]
    fn add(&mut self, q: &K::Q, v: V) -> Result<&mut V, Oom> {
        let t = &mut self.t;
        if t.groups == 0 {
            if let Some(i) = t.scan(q) { return Ok(unsafe { &mut *t.small_value(i) }); }
            if t.len == t.reserved { t.room(&self.hs, 1)?; }
            if t.groups == 0 {
                let i = t.len;
                t.len += 1;
                unsafe {
                    t.small_key(i).write(K::own(q));
                    t.small_value(i).write(v);
                    return Ok(&mut *t.small_value(i));
                }
            }
        }
        t.add_h(&self.hs, K::hashed(q, &self.hs), q, v).map(|p| unsafe { &mut *p })
    }
    #[inline]
    fn remove(&mut self, q: &K::Q) -> Option<V> {
        let t = &mut self.t;
        if t.groups == 0 {
            let i = t.scan(q)?;
            t.len -= 1;
            unsafe {
                let v = t.small_value(i).read();
                drop(t.small_key(i).read());
                t.small_key(i).write(t.small_key(t.len).read());
                t.small_value(i).write(t.small_value(t.len).read());
                return Some(v);
            }
        }
        t.remove_h(K::hashed(q, &self.hs), q)
    }
    fn reserve(&mut self, more: usize) -> Result<(), Oom> { self.t.room(&self.hs, more) }
    fn len(&self) -> usize { self.t.len }
    fn each_key(&self, mut f: impl FnMut(&K)) {
        if self.t.groups == 0 { for i in 0..self.t.len { f(unsafe { &*self.t.small_key(i) }) } }
        else { self.t.each(|s| f(unsafe { &(*s).k })) }
    }
    fn sum(&self) -> u64 { self.t.sum() }
    #[inline]
    fn get_many<'a>(&'a self, qs: &[&K::Q; 16]) -> [Option<&'a V>; 16] {
        if self.t.groups == 0 { return std::array::from_fn(|i| self.get(qs[i])); }
        Core::many(|_| &self.t, &self.hs, qs)
    }
    fn verify(&self) { self.t.verify(&self.hs); }
    fn probes(&self) -> Option<(f64, f64)> {
        if self.t.groups == 0 { return None; }
        let (h, m) = self.t.probes(&self.hs);
        Some((h as f64 / self.t.len as f64, m as f64 / 4096.0))
    }
}

// ================================================================ 64 tables
/// One table up to SPLIT entries, then 64, chosen by the hash. Their sizes are spread evenly over one growth step, so
/// some shard is always about to grow and the whole never does: no doubled peak, and no insert pays for all entries.
pub struct Sharded<K: Key, V: Val, H, P: Policy, const SPLIT: usize> {
    hs: H,
    one: Core<K, V, P>,
    shards: *mut Core<K, V, P>,
    len: usize,
}
impl<K: Key, V: Val, H: Hash64, P: Policy, const SPLIT: usize> Sharded<K, V, H, P, SPLIT> {
    const BLOCK: usize = 64 * size_of::<Core<K, V, P>>();
    #[inline(always)]
    fn shard(&self, h: u64) -> *mut Core<K, V, P> { unsafe { self.shards.add(shard(h)) } }
    #[cold]
    #[inline(never)]
    fn split(&mut self, more: usize) -> Result<(), Oom> {
        let mut counts = [0usize; 64];
        if self.one.groups == 0 {
            for i in 0..self.one.len { counts[shard(K::hashed(unsafe { (*self.one.small_key(i)).borrow() }, &self.hs))] += 1; }
        } else {
            self.one.each(|s| unsafe { counts[shard((*s).c.hash(|| K::hashed((*s).k.borrow(), &self.hs)))] += 1 });
        }
        let mean = (self.one.len + more) as f64 / 64.0;
        // A reserve leaves room for four standard deviations over the mean. That is likely enough, not certain.
        let slack = if more > 1 { 4.0 * mean.sqrt() } else { 0.0 };
        let block = mem::get(Self::BLOCK, 64).ok_or(Oom)?.cast::<Core<K, V, P>>();
        for i in 0..64 {
            let spread = if more > 1 { 1.0 } else { (P::GROW as f64 / 100.0).powf(i as f64 / 64.0) };
            let need = ((mean * spread + slack) as usize).max(counts[i] + 1);
            let Some(t) = Core::create(Core::<K, V, P>::groups_for(need)) else {
                for j in 0..i { unsafe { block.add(j).drop_in_place() }; }
                mem::put(block.cast(), Self::BLOCK, 64);
                return Err(Oom);
            };
            unsafe { block.add(i).write(t) };
        }
        self.shards = block;
        self.one.take_all(&self.hs, |_, h, k, v| { unsafe { (*block.add(shard(h))).insert(h, k, v) }; });
        Ok(())
    }
}
impl<K: Key, V: Val, H, P: Policy, const SPLIT: usize> Drop for Sharded<K, V, H, P, SPLIT> {
    fn drop(&mut self) {
        if self.shards.is_null() { return; }
        for i in 0..64 { unsafe { self.shards.add(i).drop_in_place() }; }
        mem::put(self.shards.cast(), 64 * size_of::<Core<K, V, P>>(), 64);
    }
}
impl<K: Key, V: Val, H: Hash64, P: Policy, const SPLIT: usize> Table<K, V> for Sharded<K, V, H, P, SPLIT> {
    const BATCH: bool = true;
    fn new() -> Self { Self { hs: H::new(), one: Core::EMPTY, shards: ptr::null_mut(), len: 0 } }
    #[inline]
    fn get(&self, q: &K::Q) -> Option<&V> {
        if !self.shards.is_null() {
            let h = K::hashed(q, &self.hs);
            return unsafe { &*self.shard(h) }.get_h(h, q);
        }
        if self.one.groups == 0 { return self.one.scan(q).map(|i| unsafe { &*self.one.small_value(i) }); }
        self.one.get_h(K::hashed(q, &self.hs), q)
    }
    #[inline]
    fn add(&mut self, q: &K::Q, v: V) -> Result<&mut V, Oom> {
        if self.shards.is_null() {
            if self.one.groups == 0 {
                // The same few lines as in `Flat`, for a table that is still small.
                if let Some(i) = self.one.scan(q) { return Ok(unsafe { &mut *self.one.small_value(i) }); }
                if self.one.len == self.one.reserved { self.one.room(&self.hs, 1)?; }
                if self.one.groups == 0 {
                    let i = self.one.len;
                    self.one.len += 1;
                    self.len += 1;
                    unsafe {
                        self.one.small_key(i).write(K::own(q));
                        self.one.small_value(i).write(v);
                        return Ok(&mut *self.one.small_value(i));
                    }
                }
            }
            let h = K::hashed(q, &self.hs);
            if self.one.budget > 0 || self.one.len < SPLIT || self.one.find(h, q).is_some() {
                let p = self.one.add_h(&self.hs, h, q, v)?;
                self.len = self.one.len;
                return Ok(unsafe { &mut *p });
            }
            self.split(1)?;
        }
        let h = K::hashed(q, &self.hs);
        let t = unsafe { &mut *self.shard(h) };
        let before = t.len;
        let p = t.add_h(&self.hs, h, q, v)?;
        self.len += t.len - before;
        Ok(unsafe { &mut *p })
    }
    #[inline]
    fn remove(&mut self, q: &K::Q) -> Option<V> {
        let v = if !self.shards.is_null() {
            let h = K::hashed(q, &self.hs);
            unsafe { &mut *self.shard(h) }.remove_h(h, q)?
        } else if self.one.groups == 0 {
            let t = &mut self.one;
            let i = t.scan(q)?;
            t.len -= 1;
            unsafe {
                let v = t.small_value(i).read();
                drop(t.small_key(i).read());
                t.small_key(i).write(t.small_key(t.len).read());
                t.small_value(i).write(t.small_value(t.len).read());
                v
            }
        } else { self.one.remove_h(K::hashed(q, &self.hs), q)? };
        self.len -= 1;
        Some(v)
    }
    fn reserve(&mut self, more: usize) -> Result<(), Oom> {
        if self.shards.is_null() {
            if self.len + more <= SPLIT { return self.one.room(&self.hs, more); }
            return self.split(more);
        }
        let mean = more as f64 / 64.0;
        for i in 0..64 { unsafe { &mut *self.shards.add(i) }.room(&self.hs, (mean + 4.0 * mean.sqrt()) as usize + 1)?; }
        Ok(())
    }
    fn len(&self) -> usize { self.len }
    fn each_key(&self, _: impl FnMut(&K)) { unimplemented!("no set variant is sharded") }
    fn sum(&self) -> u64 {
        if self.shards.is_null() { return self.one.sum(); }
        (0..64).fold(0u64, |a, i| a.wrapping_add(unsafe { &*self.shards.add(i) }.sum()))
    }
    #[inline]
    fn get_many<'a>(&'a self, qs: &[&K::Q; 16]) -> [Option<&'a V>; 16] {
        if !self.shards.is_null() { return Core::many(|h| unsafe { &*self.shard(h) }, &self.hs, qs); }
        if self.one.groups == 0 { return std::array::from_fn(|i| self.get(qs[i])); }
        Core::many(|_| &self.one, &self.hs, qs)
    }
    fn verify(&self) {
        if self.shards.is_null() { assert_eq!(self.len, self.one.len); return self.one.verify(&self.hs); }
        let mut n = 0;
        for i in 0..64 {
            let t = unsafe { &*self.shards.add(i) };
            t.each(|s| assert_eq!(shard(K::hashed(unsafe { (*s).k.borrow() }, &self.hs)), i));
            t.verify(&self.hs);
            n += t.len;
        }
        assert_eq!(n, self.len);
    }
    fn probes(&self) -> Option<(f64, f64)> {
        if self.shards.is_null() { return None; }
        let (h, m) = (0..64).map(|i| unsafe { &*self.shards.add(i) }.probes(&self.hs)).fold((0, 0), |a, b| (a.0 + b.0, a.1 + b.1));
        Some((h as f64 / self.len as f64, m as f64 / 4096.0 / 64.0))
    }
}
