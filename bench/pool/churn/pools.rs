// Stand-ins for candidate layouts of the proposed Pool<T>, and imitations of what it is compared with.
// Elements are Copy, so nothing here runs an element's cleanup. No Nex compiler takes part.
use std::alloc::{Layout, alloc, dealloc, handle_alloc_error, realloc};
use std::arch::x86_64::*;
use std::collections::HashMap;
use std::hash::{BuildHasher, BuildHasherDefault, Hasher, RandomState};
use std::marker::PhantomData;
use std::mem::MaybeUninit;

pub const NONE: u32 = u32::MAX;

// ================================================================ elements
/// At least 4 bytes and 4-byte aligned, so that a free slot can hold a link.
pub trait Elem: Copy + PartialEq + std::fmt::Debug + 'static {
    const BYTES: usize = size_of::<Self>();
    fn make(seed: u64) -> Self;
    fn first(&self) -> u64;
    fn bump(&mut self, k: usize);
    fn set_link(&mut self, link: u64);
    fn link(&self) -> u64;
}
impl Elem for u32 {
    fn make(seed: u64) -> u32 { seed as u32 }
    #[inline(always)]
    fn first(&self) -> u64 { u64::from(*self) }
    #[inline(always)]
    fn bump(&mut self, _: usize) { *self = self.wrapping_add(1); }
    fn set_link(&mut self, _: u64) { unreachable!() }
    fn link(&self) -> u64 { unreachable!() }
}
impl<const N: usize> Elem for [u64; N] {
    fn make(seed: u64) -> Self { std::array::from_fn(|k| seed.wrapping_add(k as u64)) }
    #[inline(always)]
    fn first(&self) -> u64 { self[0] }
    #[inline(always)]
    fn bump(&mut self, k: usize) { self[k % N] = self[k % N].wrapping_add(1); }
    #[inline(always)]
    fn set_link(&mut self, link: u64) { self[0] = link; }
    #[inline(always)]
    fn link(&self) -> u64 { self[0] }
}
/// A list node { next, prev: Id, value: u32 } with 8-byte IDs, and the same with 4-byte IDs.
pub type Node8 = [u32; 5];
pub type Node4 = [u32; 3];
impl Elem for Node8 {
    fn make(seed: u64) -> Self { [seed as u32; 5] }
    #[inline(always)]
    fn first(&self) -> u64 { u64::from(self[4]) }
    #[inline(always)]
    fn bump(&mut self, _: usize) { self[4] = self[4].wrapping_add(1); }
    #[inline(always)]
    fn set_link(&mut self, link: u64) { (self[0], self[1]) = (link as u32, (link >> 32) as u32); }
    #[inline(always)]
    fn link(&self) -> u64 { u64::from(self[0]) | u64::from(self[1]) << 32 }
}
impl Elem for Node4 {
    fn make(seed: u64) -> Self { [seed as u32; 3] }
    #[inline(always)]
    fn first(&self) -> u64 { u64::from(self[2]) }
    #[inline(always)]
    fn bump(&mut self, _: usize) { self[2] = self[2].wrapping_add(1); }
    #[inline(always)]
    fn set_link(&mut self, link: u64) { self[0] = link as u32; }
    #[inline(always)]
    fn link(&self) -> u64 { u64::from(self[0]) }
}

// ================================================================ the interface that is measured
pub trait Pool<T: Elem>: Sized {
    type Id: Copy + PartialEq + std::fmt::Debug;
    /// False when a stale ID may name a newer entry or be undefined behaviour.
    const STALE: bool = true;
    /// Whether `next_id` exists.
    const IDS: bool = true;
    fn new() -> Self;
    fn reserve(&mut self, n: usize);
    fn insert(&mut self, value: T) -> Self::Id;
    fn remove(&mut self, id: Self::Id) -> Option<T>;
    fn find(&self, id: Self::Id) -> Option<&T>;
    fn find_mut(&mut self, id: Self::Id) -> Option<&mut T>;
    /// # Safety
    /// `id` must be live.
    unsafe fn unchecked_mut(&mut self, id: Self::Id) -> &mut T;
    fn each(&self, f: impl FnMut(&T));
    /// The next live ID at or after the cursor. Keeps no state in the pool, so the pool may change
    /// between calls.
    fn next_id(&self, _cursor: &mut usize) -> Option<Self::Id> { unreachable!() }
    fn len(&self) -> usize;
    /// Slots ever used, holes and retired slots included.
    fn slots(&self) -> usize;
    fn retired(&self) -> usize { 0 }
    fn bits(id: Self::Id) -> u64;
    fn from_bits(bits: u64) -> Self::Id;
}

#[cold]
#[inline(never)]
pub fn trap() -> ! { panic!("stale ID") }

// ================================================================ IDs
pub trait Width {
    type Id: Copy + PartialEq + std::fmt::Debug;
    /// The last generation; odd. A slot that dies with it is retired.
    const MAX: u32;
    const SLOTS: usize;
    fn make(slot: usize, stamp: u32) -> Self::Id;
    fn slot(id: Self::Id) -> usize;
    fn stamp(id: Self::Id) -> u32;
    fn bits(id: Self::Id) -> u64;
    fn from_bits(bits: u64) -> Self::Id;
}
#[repr(C)]
#[derive(Clone, Copy, PartialEq, Debug)]
pub struct Id8 { slot: u32, stamp: u32 }
/// 32-bit slot, 32-bit generation.
pub struct Wide<const MAX: u32>;
impl<const MAX_STAMP: u32> Width for Wide<MAX_STAMP> {
    type Id = Id8;
    const MAX: u32 = MAX_STAMP;
    const SLOTS: usize = NONE as usize;
    #[inline(always)]
    fn make(slot: usize, stamp: u32) -> Id8 { Id8 { slot: slot as u32, stamp } }
    #[inline(always)]
    fn slot(id: Id8) -> usize { id.slot as usize }
    #[inline(always)]
    fn stamp(id: Id8) -> u32 { id.stamp }
    #[inline(always)]
    fn bits(id: Id8) -> u64 { u64::from(id.slot) | u64::from(id.stamp) << 32 }
    #[inline(always)]
    fn from_bits(b: u64) -> Id8 { Id8 { slot: b as u32, stamp: (b >> 32) as u32 } }
}
/// 22-bit slot, 10-bit generation: 4,194,304 slots of 512 lives each.
pub struct Slim<const MAX: u32>;
impl<const MAX_STAMP: u32> Width for Slim<MAX_STAMP> {
    type Id = u32;
    const MAX: u32 = MAX_STAMP;
    const SLOTS: usize = 1 << 22;
    #[inline(always)]
    fn make(slot: usize, stamp: u32) -> u32 { (slot as u32) << 10 | stamp }
    #[inline(always)]
    fn slot(id: u32) -> usize { (id >> 10) as usize }
    #[inline(always)]
    fn stamp(id: u32) -> u32 { id & 1023 }
    #[inline(always)]
    fn bits(id: u32) -> u64 { u64::from(id) }
    #[inline(always)]
    fn from_bits(b: u64) -> u32 { b as u32 }
}

// ================================================================ layout of a run of slots
/// A run of slots in memory. `j` counts from the start of the run. Lengths are multiples of 8.
pub trait Region<T>: Copy {
    /// Whether `mask8` is one vector load.
    const VECTOR: bool;
    fn null() -> Self;
    /// # Safety
    /// `self` must hold `old` slots; `new > old`. The old value is dead afterwards.
    unsafe fn resize(self, old: usize, new: usize) -> Self;
    /// # Safety
    /// `self` must hold `cap` slots.
    unsafe fn free(self, cap: usize);
    /// # Safety
    /// `j` must be inside the run. The same holds for the methods below.
    unsafe fn stamp(self, j: usize) -> *mut u32;
    unsafe fn value(self, j: usize) -> *mut T;
    /// Bit k is set when slot `g * 8 + k` is live.
    unsafe fn mask8(self, g: usize) -> u32;
    /// Zeroes the generations of 8 slots, for layouts whose `mask8` reads all 8.
    unsafe fn clear8(self, g: usize);
}

unsafe fn resize_block<U>(p: *mut U, old: usize, new: usize) -> *mut U {
    let layout = Layout::array::<U>(new).unwrap();
    let q = if old == 0 { alloc(layout) } else { realloc(p.cast(), Layout::array::<U>(old).unwrap(), layout.size()) };
    if q.is_null() { handle_alloc_error(layout) }
    q.cast()
}
unsafe fn free_block<U>(p: *mut U, cap: usize) {
    if cap != 0 { dealloc(p.cast(), Layout::array::<U>(cap).unwrap()) }
}
#[inline(always)]
unsafe fn odd8(p: *const u32) -> u32 {
    let v = _mm256_loadu_si256(p.cast());
    _mm256_movemask_ps(_mm256_castsi256_ps(_mm256_slli_epi32::<31>(v))) as u32
}

/// The generation right after its value.
#[repr(C)]
pub struct Cell<T> { value: MaybeUninit<T>, stamp: u32 }
pub struct Beside<T>(*mut Cell<T>);
/// Two arrays.
pub struct Apart<T> { values: *mut T, stamps: *mut u32 }
/// Eight generations, then their eight values, and so on, in one allocation.
#[repr(C)]
pub struct Group<T> { stamps: [u32; 8], values: [MaybeUninit<T>; 8] }
pub struct Grouped<T>(*mut Group<T>);
macro_rules! copy { ($($t:ident)*) => { $(
    impl<T> Clone for $t<T> { fn clone(&self) -> Self { *self } }
    impl<T> Copy for $t<T> {}
)* }; }
copy!(Beside Apart Grouped);

impl<T> Region<T> for Beside<T> {
    const VECTOR: bool = false;
    fn null() -> Self { Self(std::ptr::null_mut()) }
    unsafe fn resize(self, old: usize, new: usize) -> Self { Self(resize_block(self.0, old, new)) }
    unsafe fn free(self, cap: usize) { free_block(self.0, cap) }
    #[inline(always)]
    unsafe fn stamp(self, j: usize) -> *mut u32 { &raw mut (*self.0.add(j)).stamp }
    #[inline(always)]
    unsafe fn value(self, j: usize) -> *mut T { (&raw mut (*self.0.add(j)).value).cast() }
    unsafe fn mask8(self, _: usize) -> u32 { unreachable!() }
    #[inline(always)]
    unsafe fn clear8(self, _: usize) {}
}
impl<T> Region<T> for Apart<T> {
    const VECTOR: bool = true;
    fn null() -> Self { Self { values: std::ptr::null_mut(), stamps: std::ptr::null_mut() } }
    // One array after the other, so that only one old copy exists at a time.
    unsafe fn resize(self, old: usize, new: usize) -> Self {
        let values = resize_block(self.values, old, new);
        Self { values, stamps: resize_block(self.stamps, old, new) }
    }
    unsafe fn free(self, cap: usize) { free_block(self.values, cap); free_block(self.stamps, cap); }
    #[inline(always)]
    unsafe fn stamp(self, j: usize) -> *mut u32 { self.stamps.add(j) }
    #[inline(always)]
    unsafe fn value(self, j: usize) -> *mut T { self.values.add(j) }
    #[inline(always)]
    unsafe fn mask8(self, g: usize) -> u32 { odd8(self.stamps.add(g * 8)) }
    #[inline(always)]
    unsafe fn clear8(self, g: usize) { self.stamps.add(g * 8).cast::<[u32; 8]>().write([0; 8]); }
}
impl<T> Region<T> for Grouped<T> {
    const VECTOR: bool = true;
    fn null() -> Self { Self(std::ptr::null_mut()) }
    unsafe fn resize(self, old: usize, new: usize) -> Self { Self(resize_block(self.0, old / 8, new / 8)) }
    unsafe fn free(self, cap: usize) { free_block(self.0, cap / 8) }
    #[inline(always)]
    unsafe fn stamp(self, j: usize) -> *mut u32 { (&raw mut (*self.0.add(j / 8)).stamps).cast::<u32>().add(j % 8) }
    #[inline(always)]
    unsafe fn value(self, j: usize) -> *mut T { (&raw mut (*self.0.add(j / 8)).values).cast::<T>().add(j % 8) }
    #[inline(always)]
    unsafe fn mask8(self, g: usize) -> u32 { odd8((&raw const (*self.0.add(g)).stamps).cast()) }
    #[inline(always)]
    unsafe fn clear8(self, g: usize) { (*self.0.add(g)).stamps = [0; 8]; }
}

// ================================================================ placement of the runs
pub trait Store<T> {
    type Run: Region<T>;
    fn new() -> Self;
    fn capacity(&self) -> usize;
    fn grow(&mut self);
    fn reserve(&mut self, n: usize);
    /// # Safety
    /// `i < capacity`.
    unsafe fn locate(&self, i: usize) -> (Self::Run, usize);
    /// The run that starts at slot `i`, which must be the first of a run, and its length.
    unsafe fn run(&self, i: usize) -> (Self::Run, usize);
}
/// One block that doubles and may move.
pub struct Block<T, R: Region<T>> { run: R, cap: usize, of: PhantomData<T> }
impl<T, R: Region<T>> Block<T, R> {
    fn set(&mut self, cap: usize) {
        self.run = unsafe { self.run.resize(self.cap, cap) };
        self.cap = cap;
    }
}
impl<T, R: Region<T>> Store<T> for Block<T, R> {
    type Run = R;
    fn new() -> Self { Self { run: R::null(), cap: 0, of: PhantomData } }
    #[inline(always)]
    fn capacity(&self) -> usize { self.cap }
    fn grow(&mut self) { self.set((self.cap * 2).max(8)); }
    fn reserve(&mut self, n: usize) { if n > self.cap { self.set(n.next_multiple_of(8)); } }
    #[inline(always)]
    unsafe fn locate(&self, i: usize) -> (R, usize) { debug_assert!(i < self.cap); (self.run, i) }
    #[inline(always)]
    unsafe fn run(&self, i: usize) -> (R, usize) { debug_assert!(i == 0); (self.run, self.cap) }
}
impl<T, R: Region<T>> Drop for Block<T, R> { fn drop(&mut self) { unsafe { self.run.free(self.cap) } } }

/// Chunks of 2^SHIFT slots that never move, found through a directory.
pub struct Chunks<T, R: Region<T>, const SHIFT: usize> { runs: Vec<R>, of: PhantomData<T> }
impl<T, R: Region<T>, const SHIFT: usize> Store<T> for Chunks<T, R, SHIFT> {
    type Run = R;
    fn new() -> Self { Self { runs: Vec::new(), of: PhantomData } }
    #[inline(always)]
    fn capacity(&self) -> usize { self.runs.len() << SHIFT }
    fn grow(&mut self) { self.runs.push(unsafe { R::null().resize(0, 1 << SHIFT) }); }
    fn reserve(&mut self, n: usize) { while self.capacity() < n { self.grow(); } }
    #[inline(always)]
    unsafe fn locate(&self, i: usize) -> (R, usize) {
        debug_assert!(i < self.capacity());
        (*self.runs.get_unchecked(i >> SHIFT), i & ((1 << SHIFT) - 1))
    }
    #[inline(always)]
    unsafe fn run(&self, i: usize) -> (R, usize) { (self.locate(i).0, 1 << SHIFT) }
}
impl<T, R: Region<T>, const SHIFT: usize> Drop for Chunks<T, R, SHIFT> {
    fn drop(&mut self) { for r in &self.runs { unsafe { r.free(1 << SHIFT) } } }
}

/// Chunks of 8, 16, 32, ... slots that never move. Doubles capacity without copying.
pub struct Doubling<T, R: Region<T>> { runs: Vec<R>, of: PhantomData<T> }
impl<T, R: Region<T>> Store<T> for Doubling<T, R> {
    type Run = R;
    fn new() -> Self { Self { runs: Vec::new(), of: PhantomData } }
    #[inline(always)]
    fn capacity(&self) -> usize { (8 << self.runs.len()) - 8 }
    fn grow(&mut self) { let cap = 8 << self.runs.len(); self.runs.push(unsafe { R::null().resize(0, cap) }); }
    fn reserve(&mut self, n: usize) { while self.capacity() < n { self.grow(); } }
    #[inline(always)]
    unsafe fn locate(&self, i: usize) -> (R, usize) {
        debug_assert!(i < self.capacity());
        let j = i + 8;
        let top = 63 - (j as u64).leading_zeros() as usize;
        (*self.runs.get_unchecked(top - 3), j ^ (1 << top))
    }
    #[inline(always)]
    unsafe fn run(&self, i: usize) -> (R, usize) { (self.locate(i).0, i + 8) }
}
impl<T, R: Region<T>> Drop for Doubling<T, R> {
    fn drop(&mut self) { for (k, r) in self.runs.iter().enumerate() { unsafe { r.free(8 << k) } } }
}

// ================================================================ occupancy bitmap
pub trait Bits {
    const ON: bool;
    fn new() -> Self;
    fn set(&mut self, i: usize);
    fn clear(&mut self, i: usize);
    fn word(&self, w: usize) -> u64;
}
pub struct NoBits;
impl Bits for NoBits {
    const ON: bool = false;
    fn new() -> Self { Self }
    #[inline(always)]
    fn set(&mut self, _: usize) {}
    #[inline(always)]
    fn clear(&mut self, _: usize) {}
    fn word(&self, _: usize) -> u64 { unreachable!() }
}
pub struct Bitmap(Vec<u64>);
impl Bits for Bitmap {
    const ON: bool = true;
    fn new() -> Self { Self(Vec::new()) }
    #[inline(always)]
    fn set(&mut self, i: usize) {
        if i / 64 == self.0.len() { self.0.push(0); }
        debug_assert!(i / 64 < self.0.len());
        unsafe { *self.0.get_unchecked_mut(i / 64) |= 1 << (i % 64) }
    }
    #[inline(always)]
    fn clear(&mut self, i: usize) {
        debug_assert!(i / 64 < self.0.len());
        unsafe { *self.0.get_unchecked_mut(i / 64) &= !(1 << (i % 64)) }
    }
    #[inline(always)]
    fn word(&self, w: usize) -> u64 { debug_assert!(w < self.0.len()); unsafe { *self.0.get_unchecked(w) } }
}

// ================================================================ which free slot is reused
pub trait Free {
    fn new() -> Self;
    fn pop<T, S: Store<T>>(&mut self, store: &S) -> Option<usize>;
    fn push<T, S: Store<T>>(&mut self, store: &S, i: usize);
    /// Called after `pop` returned None and the new slot has been made.
    #[inline(always)]
    fn at_end(&mut self) {}
}
/// Same logic as Lifo, as a separate instantiation: a control for code placement.
pub struct Twin(Lifo);
impl Free for Twin {
    fn new() -> Self { Self(Lifo::new()) }
    #[inline(always)]
    fn pop<T, S: Store<T>>(&mut self, store: &S) -> Option<usize> { self.0.pop(store) }
    #[inline(always)]
    fn push<T, S: Store<T>>(&mut self, store: &S, i: usize) { self.0.push(store, i) }
}
/// Lifo that states, on the path that found no free slot, what the head is.
pub struct Known(Lifo);
impl Free for Known {
    fn new() -> Self { Self(Lifo::new()) }
    #[inline(always)]
    fn pop<T, S: Store<T>>(&mut self, store: &S) -> Option<usize> { self.0.pop(store) }
    #[inline(always)]
    fn push<T, S: Store<T>>(&mut self, store: &S, i: usize) { self.0.push(store, i) }
    #[inline(always)]
    fn at_end(&mut self) { (self.0).0 = NONE; }
}
/// Last freed first. The link lives in the free slot's value.
pub struct Lifo(u32);
impl Free for Lifo {
    fn new() -> Self { Self(NONE) }
    #[inline(always)]
    fn pop<T, S: Store<T>>(&mut self, store: &S) -> Option<usize> {
        if self.0 == NONE { return None; }
        let i = self.0 as usize;
        self.0 = unsafe { let (r, j) = store.locate(i); r.value(j).cast::<u32>().read() };
        Some(i)
    }
    #[inline(always)]
    fn push<T, S: Store<T>>(&mut self, store: &S, i: usize) {
        unsafe { let (r, j) = store.locate(i); r.value(j).cast::<u32>().write(self.0) }
        self.0 = i as u32;
    }
}
/// Lowest slot first: a bitmap of free slots, and above it bitmaps of the words that are not zero.
pub struct Lowest { levels: Vec<Vec<u64>>, count: usize }
impl Free for Lowest {
    fn new() -> Self { Self { levels: vec![vec![0]], count: 0 } }
    #[inline]
    fn pop<T, S: Store<T>>(&mut self, _: &S) -> Option<usize> {
        if self.count == 0 { return None; }
        self.count -= 1;
        let mut i = 0;
        for level in self.levels.iter().rev() { i = i * 64 + level[i].trailing_zeros() as usize; }
        let mut at = i;
        for level in &mut self.levels {
            let w = &mut level[at / 64];
            *w &= *w - 1;
            if *w != 0 { break; }
            at /= 64;
        }
        Some(i)
    }
    #[inline]
    fn push<T, S: Store<T>>(&mut self, _: &S, i: usize) {
        self.count += 1;
        let mut at = i;
        let mut k = 0;
        while k < self.levels.len() {
            let top = k + 1 == self.levels.len();
            let level = &mut self.levels[k];
            if at / 64 >= level.len() {
                let old = level[0];
                level.resize(at / 64 + 1, 0);
                if top { self.levels.push(vec![u64::from(old != 0)]); }
            }
            let w = &mut self.levels[k][at / 64];
            let known = *w != 0;
            *w |= 1 << (at % 64);
            if known { break; }
            at /= 64;
            k += 1;
        }
    }
}

// ================================================================ the candidate pool
pub const TEST: u8 = 0; // each slot's generation
pub const BITMAP: u8 = 1; // the occupancy bitmap
pub const VECTOR: u8 = 2; // eight generations at a time

pub struct Nex<T, S: Store<T>, B, F, W, const SCAN: u8> {
    store: S, slots: usize, len: usize, retired: usize, bits: B, free: F, of: PhantomData<(T, W)>,
}
impl<T, S: Store<T>, B: Bits, F: Free, W: Width, const SCAN: u8> Nex<T, S, B, F, W, SCAN> {
    #[inline(always)]
    fn check(&self, id: W::Id) -> Option<*mut T> {
        let i = W::slot(id);
        if i >= self.slots { return None; }
        let (r, j) = unsafe { self.store.locate(i) };
        (unsafe { *r.stamp(j) } == W::stamp(id)).then(|| unsafe { r.value(j) })
    }
    #[cold]
    #[inline(never)]
    fn grow(&mut self) { self.store.grow(); }
    /// 64 slots' liveness. Slots at or past `slots` read as dead.
    #[inline(always)]
    unsafe fn word(&self, run: S::Run, w: usize, limit: usize) -> u64 {
        if SCAN == BITMAP { return self.bits.word(w); }
        let mut m = 0;
        if (w + 1) * 64 <= limit {
            for g in 0..8 { m |= u64::from(run.mask8(w * 8 + g)) << (g * 8); }
        } else {
            for g in w * 8..limit.div_ceil(8) { m |= u64::from(run.mask8(g)) << (g % 8 * 8); }
        }
        m
    }
}
impl<T: Elem, S: Store<T>, B: Bits, F: Free, W: Width, const SCAN: u8> Pool<T> for Nex<T, S, B, F, W, SCAN> {
    type Id = W::Id;
    fn new() -> Self {
        assert!(SCAN != BITMAP || B::ON);
        assert!(SCAN != VECTOR || S::Run::VECTOR);
        Self { store: S::new(), slots: 0, len: 0, retired: 0, bits: B::new(), free: F::new(), of: PhantomData }
    }
    fn reserve(&mut self, n: usize) { self.store.reserve(n); }
    #[inline]
    fn insert(&mut self, value: T) -> W::Id {
        self.len += 1;
        let (i, stamp) = match self.free.pop(&self.store) {
            Some(i) => {
                let (r, j) = unsafe { self.store.locate(i) };
                let stamp = unsafe { *r.stamp(j) } + 1;
                debug_assert!(stamp % 2 == 1 && stamp <= W::MAX);
                (i, stamp)
            }
            None => {
                let i = self.slots;
                if i == self.store.capacity() {
                    assert!(i < W::SLOTS, "pool is full");
                    self.grow();
                }
                self.slots += 1;
                let (r, j) = unsafe { self.store.locate(i) };
                if j % 8 == 0 { unsafe { r.clear8(j / 8) } }
                self.free.at_end();
                (i, 1)
            }
        };
        let (r, j) = unsafe { self.store.locate(i) };
        unsafe { *r.stamp(j) = stamp; r.value(j).write(value); }
        self.bits.set(i);
        W::make(i, stamp)
    }
    #[inline]
    fn remove(&mut self, id: W::Id) -> Option<T> {
        let value = unsafe { self.check(id)?.read() };
        let i = W::slot(id);
        let (r, j) = unsafe { self.store.locate(i) };
        self.len -= 1;
        self.bits.clear(i);
        if W::stamp(id) == W::MAX {
            unsafe { *r.stamp(j) = 0 }
            self.retired += 1;
        } else {
            unsafe { *r.stamp(j) += 1 }
            self.free.push(&self.store, i);
        }
        Some(value)
    }
    #[inline(always)]
    fn find(&self, id: W::Id) -> Option<&T> { self.check(id).map(|p| unsafe { &*p }) }
    #[inline(always)]
    fn find_mut(&mut self, id: W::Id) -> Option<&mut T> { self.check(id).map(|p| unsafe { &mut *p }) }
    #[inline(always)]
    unsafe fn unchecked_mut(&mut self, id: W::Id) -> &mut T {
        let (r, j) = self.store.locate(W::slot(id));
        &mut *r.value(j)
    }
    #[inline]
    fn each(&self, mut f: impl FnMut(&T)) {
        let mut from = 0;
        while from < self.slots {
            let (run, cap) = unsafe { self.store.run(from) };
            let limit = cap.min(self.slots - from);
            if SCAN == TEST {
                for j in 0..limit { unsafe { if *run.stamp(j) & 1 != 0 { f(&*run.value(j)) } } }
            } else {
                for w in 0..limit.div_ceil(64) {
                    let mut m = unsafe { self.word(run, w, limit) };
                    if m == !0 {
                        for k in 0..64 { unsafe { f(&*run.value(w * 64 + k)) } }
                        continue;
                    }
                    while m != 0 {
                        unsafe { f(&*run.value(w * 64 + m.trailing_zeros() as usize)) }
                        m &= m - 1;
                    }
                }
            }
            from += cap;
        }
    }
    #[inline]
    fn next_id(&self, cursor: &mut usize) -> Option<W::Id> {
        let mut i = *cursor;
        if SCAN == TEST {
            while i < self.slots {
                let (r, j) = unsafe { self.store.locate(i) };
                let stamp = unsafe { *r.stamp(j) };
                if stamp & 1 != 0 { *cursor = i + 1; return Some(W::make(i, stamp)); }
                i += 1;
            }
        } else {
            let unit = if SCAN == BITMAP { 64 } else { 8 };
            while i < self.slots {
                let m = if SCAN == BITMAP { self.bits.word(i / 64) } else {
                    let (r, j) = unsafe { self.store.locate(i) };
                    u64::from(unsafe { r.mask8(j / 8) })
                } >> (i % unit);
                if m != 0 {
                    i += m.trailing_zeros() as usize;
                    *cursor = i + 1;
                    let (r, j) = unsafe { self.store.locate(i) };
                    return Some(W::make(i, unsafe { *r.stamp(j) }));
                }
                i = (i / unit + 1) * unit;
            }
        }
        *cursor = self.slots;
        None
    }
    fn len(&self) -> usize { self.len }
    fn slots(&self) -> usize { self.slots }
    fn retired(&self) -> usize { self.retired }
    fn bits(id: W::Id) -> u64 { W::bits(id) }
    #[inline(always)]
    fn from_bits(b: u64) -> W::Id { W::from_bits(b) }
}

// ================================================================ dense: values contiguous, slots point at them
pub struct Dense<T, const MAX: u32> { values: Vec<T>, owners: Vec<u32>, slots: Vec<(u32, u32)>, free: u32, retired: usize }
impl<T: Elem, const MAX: u32> Dense<T, MAX> {
    #[inline(always)]
    fn position(&self, id: Id8) -> Option<usize> {
        let s = self.slots.get(id.slot as usize)?;
        (s.0 == id.stamp).then_some(s.1 as usize)
    }
}
impl<T: Elem, const MAX: u32> Pool<T> for Dense<T, MAX> {
    type Id = Id8;
    fn new() -> Self { Self { values: Vec::new(), owners: Vec::new(), slots: Vec::new(), free: NONE, retired: 0 } }
    fn reserve(&mut self, n: usize) {
        self.values.reserve_exact(n);
        self.owners.reserve_exact(n);
        self.slots.reserve_exact(n);
    }
    #[inline]
    fn insert(&mut self, value: T) -> Id8 {
        let p = self.values.len() as u32;
        self.values.push(value);
        let id = if self.free == NONE {
            self.slots.push((1, p));
            Id8 { slot: self.slots.len() as u32 - 1, stamp: 1 }
        } else {
            let slot = self.free;
            let s = &mut self.slots[slot as usize];
            self.free = s.1;
            *s = (s.0 + 1, p);
            Id8 { slot, stamp: s.0 }
        };
        self.owners.push(id.slot);
        id
    }
    #[inline]
    fn remove(&mut self, id: Id8) -> Option<T> {
        let p = self.position(id)?;
        let s = &mut self.slots[id.slot as usize];
        if s.0 == MAX {
            *s = (0, 0);
            self.retired += 1;
        } else {
            *s = (s.0 + 1, self.free);
            self.free = id.slot;
        }
        self.owners.swap_remove(p);
        if let Some(&moved) = self.owners.get(p) { self.slots[moved as usize].1 = p as u32; }
        Some(self.values.swap_remove(p))
    }
    #[inline(always)]
    fn find(&self, id: Id8) -> Option<&T> {
        self.position(id).map(|p| { debug_assert!(p < self.values.len()); unsafe { self.values.get_unchecked(p) } })
    }
    #[inline(always)]
    fn find_mut(&mut self, id: Id8) -> Option<&mut T> {
        self.position(id).map(|p| { debug_assert!(p < self.values.len()); unsafe { self.values.get_unchecked_mut(p) } })
    }
    #[inline(always)]
    unsafe fn unchecked_mut(&mut self, id: Id8) -> &mut T {
        let p = self.slots.get_unchecked(id.slot as usize).1;
        self.values.get_unchecked_mut(p as usize)
    }
    #[inline]
    fn each(&self, f: impl FnMut(&T)) { self.values.iter().for_each(f) }
    fn next_id(&self, cursor: &mut usize) -> Option<Id8> {
        while let Some(s) = self.slots.get(*cursor) {
            *cursor += 1;
            if s.0 & 1 != 0 { return Some(Id8 { slot: *cursor as u32 - 1, stamp: s.0 }); }
        }
        None
    }
    fn len(&self) -> usize { self.values.len() }
    fn slots(&self) -> usize { self.slots.len() }
    fn retired(&self) -> usize { self.retired }
    fn bits(id: Id8) -> u64 { u64::from(id.slot) | u64::from(id.stamp) << 32 }
    #[inline(always)]
    fn from_bits(b: u64) -> Id8 { Id8 { slot: b as u32, stamp: (b >> 32) as u32 } }
}

// ================================================================ imitation of slotmap::SlotMap (not the crate)
// Written from its documented design: slot 0 is a sentinel, odd versions are live, versions wrap.
union Payload<T: Copy> { value: T, next: u32 }
struct VersionedSlot<T: Copy> { payload: Payload<T>, version: u32 }
pub struct SlotMapLike<T: Copy> { slots: Vec<VersionedSlot<T>>, free: u32, len: usize }
impl<T: Elem> Pool<T> for SlotMapLike<T> {
    type Id = Id8;
    fn new() -> Self {
        Self { slots: vec![VersionedSlot { payload: Payload { next: 0 }, version: 0 }], free: 1, len: 0 }
    }
    fn reserve(&mut self, n: usize) { self.slots.reserve_exact(n); }
    #[inline]
    fn insert(&mut self, value: T) -> Id8 {
        self.len += 1;
        let slot = self.free;
        if let Some(s) = self.slots.get_mut(slot as usize) {
            self.free = unsafe { s.payload.next };
            s.version |= 1;
            s.payload.value = value;
            return Id8 { slot, stamp: s.version };
        }
        self.slots.push(VersionedSlot { payload: Payload { value }, version: 1 });
        self.free = self.slots.len() as u32;
        Id8 { slot, stamp: 1 }
    }
    #[inline]
    fn remove(&mut self, id: Id8) -> Option<T> {
        let s = self.slots.get_mut(id.slot as usize).filter(|s| s.version == id.stamp)?;
        let value = unsafe { s.payload.value };
        s.payload.next = self.free;
        s.version = s.version.wrapping_add(1);
        self.free = id.slot;
        self.len -= 1;
        Some(value)
    }
    #[inline(always)]
    fn find(&self, id: Id8) -> Option<&T> {
        self.slots.get(id.slot as usize).filter(|s| s.version == id.stamp).map(|s| unsafe { &s.payload.value })
    }
    #[inline(always)]
    fn find_mut(&mut self, id: Id8) -> Option<&mut T> {
        self.slots.get_mut(id.slot as usize).filter(|s| s.version == id.stamp).map(|s| unsafe { &mut s.payload.value })
    }
    #[inline(always)]
    unsafe fn unchecked_mut(&mut self, id: Id8) -> &mut T { &mut self.slots.get_unchecked_mut(id.slot as usize).payload.value }
    #[inline]
    fn each(&self, mut f: impl FnMut(&T)) {
        for s in &self.slots { if s.version & 1 != 0 { f(unsafe { &s.payload.value }) } }
    }
    fn next_id(&self, cursor: &mut usize) -> Option<Id8> {
        while let Some(s) = self.slots.get(*cursor) {
            *cursor += 1;
            if s.version & 1 != 0 { return Some(Id8 { slot: *cursor as u32 - 1, stamp: s.version }); }
        }
        None
    }
    fn len(&self) -> usize { self.len }
    fn slots(&self) -> usize { self.slots.len() - 1 }
    fn bits(id: Id8) -> u64 { u64::from(id.slot) | u64::from(id.stamp) << 32 }
    #[inline(always)]
    fn from_bits(b: u64) -> Id8 { Id8 { slot: b as u32, stamp: (b >> 32) as u32 } }
}

pub struct SlotRetire<T: Copy, const MAX: u32> { slots: Vec<VersionedSlot<T>>, free: u32, len: usize, retired: usize }
impl<T: Elem, const MAX: u32> Pool<T> for SlotRetire<T, MAX> {
    type Id = Id8;
    fn new() -> Self {
        Self { slots: vec![VersionedSlot { payload: Payload { next: 0 }, version: 0 }], free: 1, len: 0, retired: 0 }
    }
    fn reserve(&mut self, n: usize) { self.slots.reserve_exact(n); }
    #[inline]
    fn insert(&mut self, value: T) -> Id8 {
        self.len += 1;
        let slot = self.free;
        if let Some(s) = self.slots.get_mut(slot as usize) {
            self.free = unsafe { s.payload.next };
            s.version |= 1;
            s.payload.value = value;
            return Id8 { slot, stamp: s.version };
        }
        self.slots.push(VersionedSlot { payload: Payload { value }, version: 1 });
        self.free = self.slots.len() as u32;
        Id8 { slot, stamp: 1 }
    }
    #[inline]
    fn remove(&mut self, id: Id8) -> Option<T> {
        let s = self.slots.get_mut(id.slot as usize).filter(|s| s.version == id.stamp)?;
        let value = unsafe { s.payload.value };
        s.payload.next = self.free;
        if s.version == MAX { s.version = 0; self.retired += 1; } else { s.version += 1; self.free = id.slot; }
        self.len -= 1;
        Some(value)
    }
    #[inline(always)]
    fn find(&self, id: Id8) -> Option<&T> {
        self.slots.get(id.slot as usize).filter(|s| s.version == id.stamp).map(|s| unsafe { &s.payload.value })
    }
    #[inline(always)]
    fn find_mut(&mut self, id: Id8) -> Option<&mut T> {
        self.slots.get_mut(id.slot as usize).filter(|s| s.version == id.stamp).map(|s| unsafe { &mut s.payload.value })
    }
    #[inline(always)]
    unsafe fn unchecked_mut(&mut self, id: Id8) -> &mut T { &mut self.slots.get_unchecked_mut(id.slot as usize).payload.value }
    #[inline]
    fn each(&self, mut f: impl FnMut(&T)) {
        for s in &self.slots { if s.version & 1 != 0 { f(unsafe { &s.payload.value }) } }
    }
    fn next_id(&self, cursor: &mut usize) -> Option<Id8> {
        while let Some(s) = self.slots.get(*cursor) {
            *cursor += 1;
            if s.version & 1 != 0 { return Some(Id8 { slot: *cursor as u32 - 1, stamp: s.version }); }
        }
        None
    }
    fn len(&self) -> usize { self.len }
    fn retired(&self) -> usize { self.retired }
    fn slots(&self) -> usize { self.slots.len() - 1 }
    fn bits(id: Id8) -> u64 { u64::from(id.slot) | u64::from(id.stamp) << 32 }
    #[inline(always)]
    fn from_bits(b: u64) -> Id8 { Id8 { slot: b as u32, stamp: (b >> 32) as u32 } }
}

// ================================================================ imitation of slab::Slab (not the crate)
enum Entry<T> { Vacant(usize), Occupied(T) }
pub struct SlabLike<T> { entries: Vec<Entry<T>>, next: usize, len: usize }
impl<T: Elem> Pool<T> for SlabLike<T> {
    type Id = usize;
    const STALE: bool = false;
    fn new() -> Self { Self { entries: Vec::new(), next: 0, len: 0 } }
    fn reserve(&mut self, n: usize) { self.entries.reserve_exact(n); }
    #[inline]
    fn insert(&mut self, value: T) -> usize {
        let key = self.next;
        self.len += 1;
        if key == self.entries.len() {
            self.entries.push(Entry::Occupied(value));
            self.next = key + 1;
        } else {
            let Entry::Vacant(next) = self.entries[key] else { unreachable!() };
            self.next = next;
            self.entries[key] = Entry::Occupied(value);
        }
        key
    }
    #[inline]
    fn remove(&mut self, key: usize) -> Option<T> {
        let entry = self.entries.get_mut(key)?;
        let Entry::Occupied(value) = *entry else { return None };
        *entry = Entry::Vacant(self.next);
        self.next = key;
        self.len -= 1;
        Some(value)
    }
    #[inline(always)]
    fn find(&self, key: usize) -> Option<&T> { if let Some(Entry::Occupied(v)) = self.entries.get(key) { Some(v) } else { None } }
    #[inline(always)]
    fn find_mut(&mut self, key: usize) -> Option<&mut T> {
        if let Some(Entry::Occupied(v)) = self.entries.get_mut(key) { Some(v) } else { None }
    }
    #[inline(always)]
    unsafe fn unchecked_mut(&mut self, key: usize) -> &mut T {
        let Entry::Occupied(v) = self.entries.get_unchecked_mut(key) else { std::hint::unreachable_unchecked() };
        v
    }
    #[inline]
    fn each(&self, mut f: impl FnMut(&T)) { for e in &self.entries { if let Entry::Occupied(v) = e { f(v) } } }
    fn next_id(&self, cursor: &mut usize) -> Option<usize> {
        while let Some(e) = self.entries.get(*cursor) {
            *cursor += 1;
            if let Entry::Occupied(_) = e { return Some(*cursor - 1); }
        }
        None
    }
    fn len(&self) -> usize { self.len }
    fn slots(&self) -> usize { self.entries.len() }
    fn bits(id: usize) -> u64 { id as u64 }
    #[inline(always)]
    fn from_bits(b: u64) -> usize { b as usize }
}

// ================================================================ one allocation per entry, named by its address
// Entries carry their place in the list of all entries, so that removal and iteration are possible.
pub struct Owned<T> { value: T, place: u32 }
pub struct Raw<T> { all: Vec<*mut Owned<T>> }
impl<T: Elem> Pool<T> for Raw<T> {
    type Id = *mut Owned<T>;
    const STALE: bool = false;
    const IDS: bool = false;
    fn new() -> Self { Self { all: Vec::new() } }
    fn reserve(&mut self, n: usize) { self.all.reserve_exact(n); }
    #[inline]
    fn insert(&mut self, value: T) -> *mut Owned<T> {
        let p = Box::into_raw(Box::new(Owned { value, place: self.all.len() as u32 }));
        self.all.push(p);
        p
    }
    #[inline]
    fn remove(&mut self, p: *mut Owned<T>) -> Option<T> {
        let owned = unsafe { *Box::from_raw(p) };
        let place = owned.place as usize;
        self.all.swap_remove(place);
        if let Some(&moved) = self.all.get(place) { unsafe { (*moved).place = place as u32 } }
        Some(owned.value)
    }
    #[inline(always)]
    fn find(&self, p: *mut Owned<T>) -> Option<&T> { Some(unsafe { &(*p).value }) }
    #[inline(always)]
    fn find_mut(&mut self, p: *mut Owned<T>) -> Option<&mut T> { Some(unsafe { &mut (*p).value }) }
    #[inline(always)]
    unsafe fn unchecked_mut(&mut self, p: *mut Owned<T>) -> &mut T { &mut (*p).value }
    #[inline]
    fn each(&self, mut f: impl FnMut(&T)) { for &p in &self.all { f(unsafe { &(*p).value }) } }
    fn len(&self) -> usize { self.all.len() }
    fn slots(&self) -> usize { self.all.len() }
    fn bits(p: *mut Owned<T>) -> u64 { p.expose_provenance() as u64 }
    #[inline(always)]
    fn from_bits(b: u64) -> *mut Owned<T> { std::ptr::with_exposed_provenance_mut(b as usize) }
}
impl<T> Drop for Raw<T> { fn drop(&mut self) { for &p in &self.all { drop(unsafe { Box::from_raw(p) }) } } }

// ================================================================ a hash map keyed by a counter
/// One 64 by 64 to 128-bit multiplication, folded.
#[derive(Default)]
pub struct Fold(u64);
impl Hasher for Fold {
    fn finish(&self) -> u64 { self.0 }
    fn write(&mut self, _: &[u8]) { unreachable!() }
    #[inline(always)]
    fn write_u64(&mut self, v: u64) {
        let m = u128::from(v ^ 0x9E37_79B9_7F4A_7C15) * 0xA076_1D64_78BD_642F;
        self.0 = m as u64 ^ (m >> 64) as u64;
    }
}
pub type FastState = BuildHasherDefault<Fold>;
pub type SipState = RandomState;
pub struct Mapped<T, H> { map: HashMap<u64, T, H>, next: u64 }
impl<T: Elem, H: BuildHasher + Default> Pool<T> for Mapped<T, H> {
    type Id = u64;
    const IDS: bool = false;
    fn new() -> Self { Self { map: HashMap::default(), next: 1 } }
    fn reserve(&mut self, n: usize) { self.map.reserve(n); }
    #[inline]
    fn insert(&mut self, value: T) -> u64 {
        let id = self.next;
        self.next += 1;
        self.map.insert(id, value);
        id
    }
    #[inline]
    fn remove(&mut self, id: u64) -> Option<T> { self.map.remove(&id) }
    #[inline(always)]
    fn find(&self, id: u64) -> Option<&T> { self.map.get(&id) }
    #[inline(always)]
    fn find_mut(&mut self, id: u64) -> Option<&mut T> { self.map.get_mut(&id) }
    #[inline(always)]
    unsafe fn unchecked_mut(&mut self, id: u64) -> &mut T { self.map.get_mut(&id).unwrap_unchecked() }
    #[inline]
    fn each(&self, f: impl FnMut(&T)) { self.map.values().for_each(f) }
    fn len(&self) -> usize { self.map.len() }
    fn slots(&self) -> usize { self.map.len() }
    fn bits(id: u64) -> u64 { id }
    #[inline(always)]
    fn from_bits(b: u64) -> u64 { b }
}

// ================================================================ the list of variants
pub const ITER: u32 = 1;
pub const IDS: u32 = 2;
pub const GET: u32 = 4; // get, get_stale, chase
pub const MODES: u32 = 8;
pub const FILL: u32 = 16; // fill, fill_reserved
pub const CHURN: u32 = 32;
pub const AGED: u32 = 64;
pub const SLOWEST: u32 = 128;
const BASIC: u32 = ITER | IDS | GET | FILL | CHURN;

pub trait Visitor { fn visit<T: Elem, P: Pool<T>>(&mut self, name: &'static str, cases: u32); }

type Fixed<T, R, const S: usize> = Chunks<T, R, S>;
/// Every variant for one element type. MAX8 and MAX4 are the last generations of the two ID widths:
/// real ones for timing, tiny ones to check retirement.
pub fn variants<T: Elem, const MAX8: u32, const MAX4: u32>(v: &mut impl Visitor) {
    type Plain<T, S, W, const SCAN: u8> = Nex<T, S, NoBits, Lifo, W, SCAN>;
    v.visit::<T, Plain<T, Block<T, Beside<T>>, Wide<MAX8>, TEST>>("beside", BASIC | MODES | AGED | SLOWEST);
    v.visit::<T, Nex<T, Block<T, Beside<T>>, Bitmap, Lifo, Wide<MAX8>, BITMAP>>("beside_bitmap", ITER | IDS | FILL | CHURN);
    v.visit::<T, Plain<T, Block<T, Apart<T>>, Wide<MAX8>, TEST>>("apart", ITER | IDS);
    v.visit::<T, Nex<T, Block<T, Apart<T>>, Bitmap, Lifo, Wide<MAX8>, BITMAP>>("apart_bitmap", ITER | IDS | FILL | CHURN);
    v.visit::<T, Plain<T, Block<T, Apart<T>>, Wide<MAX8>, VECTOR>>("apart_simd", BASIC | MODES | AGED | SLOWEST);
    v.visit::<T, Plain<T, Block<T, Grouped<T>>, Wide<MAX8>, VECTOR>>("group_simd", BASIC | MODES | SLOWEST);
    v.visit::<T, Plain<T, Fixed<T, Beside<T>, 8>, Wide<MAX8>, TEST>>("beside_chunk256", BASIC | SLOWEST);
    v.visit::<T, Plain<T, Fixed<T, Beside<T>, 12>, Wide<MAX8>, TEST>>("beside_chunk4k", BASIC | SLOWEST);
    v.visit::<T, Plain<T, Doubling<T, Beside<T>>, Wide<MAX8>, TEST>>("beside_double", BASIC | SLOWEST);
    v.visit::<T, Plain<T, Doubling<T, Apart<T>>, Wide<MAX8>, VECTOR>>("apart_double_simd", BASIC);
    v.visit::<T, Plain<T, Doubling<T, Grouped<T>>, Wide<MAX8>, VECTOR>>("group_double_simd", BASIC);
    v.visit::<T, Nex<T, Block<T, Beside<T>>, NoBits, Lowest, Wide<MAX8>, TEST>>("beside_lowest", BASIC | AGED);
    v.visit::<T, Nex<T, Block<T, Apart<T>>, NoBits, Lowest, Wide<MAX8>, VECTOR>>("apart_lowest_simd", BASIC | AGED);
    v.visit::<T, Plain<T, Block<T, Beside<T>>, Slim<MAX4>, TEST>>("beside_id4", BASIC);
    v.visit::<T, Dense<T, MAX8>>("dense", BASIC | MODES | AGED);
    v.visit::<T, SlotMapLike<T>>("slotmap_like", BASIC | MODES | SLOWEST);
    v.visit::<T, SlabLike<T>>("slab_like", BASIC);
    v.visit::<T, Nex<T, Block<T, Beside<T>>, NoBits, Twin, Wide<MAX8>, TEST>>("beside_twin", BASIC);
    v.visit::<T, Nex<T, Block<T, Beside<T>>, NoBits, Known, Wide<MAX8>, TEST>>("beside_known", BASIC);
    v.visit::<T, SlotRetire<T, MAX8>>("slotmap_retire", BASIC);
    v.visit::<T, Raw<T>>("raw_box", BASIC & !IDS);
    v.visit::<T, Mapped<T, SipState>>("hashmap_sip", BASIC & !IDS);
    v.visit::<T, Mapped<T, FastState>>("hashmap_fast", BASIC & !IDS);
}
/// Lists of nodes that store IDs, where the width of an ID changes the size of the node.
pub fn nodes(v: &mut impl Visitor) {
    v.visit::<Node8, Nex<Node8, Block<Node8, Beside<Node8>>, NoBits, Lifo, Wide<NONE>, TEST>>("beside", 0);
    v.visit::<Node4, Nex<Node4, Block<Node4, Beside<Node4>>, NoBits, Lifo, Slim<1023>, TEST>>("beside_id4", 0);
    v.visit::<Node8, Nex<Node8, Block<Node8, Grouped<Node8>>, NoBits, Lifo, Wide<NONE>, VECTOR>>("group_simd", 0);
    v.visit::<Node4, Nex<Node4, Block<Node4, Grouped<Node4>>, NoBits, Lifo, Slim<1023>, VECTOR>>("group_id4_simd", 0);
    v.visit::<[u64; 3], Raw<[u64; 3]>>("raw_box", 0);
}
