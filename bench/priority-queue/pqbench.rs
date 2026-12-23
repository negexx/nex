// Should the proposed Nex PriorityQueue have handles? And: split or paired storage, arity 2, 4 or 8?
// Rust stand-ins; no Nex compiler takes part. Modes: check | memory [max_n] | time [max_n].
//
// DECISION RULE, fixed before any timing.
//   Cells: scenarios cancel50, cancel90, timeout90 x n in {4096, 262144, 2097152} x values of 8 and
//   64 bytes. Same storage on both sides: the one with the lower geometric mean of ns over the
//   arity 4 layout cases.
//   Handles are worth it only if, as the geometric mean over those cells, the handle queue is at
//   least 1.5x faster, or has at most 0.6x the peak requested bytes.
//   (1) against `lazy` (cancel = mark, skip when popped);
//   (2) against `purge`: the same plus a scan that removes dead entries once they outnumber live
//       ones, which a caller can write with the proposed members (remove_at).
//   Pass both: add handles. Pass (1) only: no handles, document the purge recipe. Fail (1): none.
//   Dijkstra and cancel0 are reported beside the rule and do not enter it.
//
// Peak requested bytes include the caller's side table, and count old + new block during growth.
use std::alloc::{GlobalAlloc, Layout, System, alloc, dealloc, handle_alloc_error};
use std::collections::{BTreeMap, BTreeSet, BinaryHeap};
use std::hint::black_box;
use std::marker::PhantomData;
use std::ptr;
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering::Relaxed};
use std::time::{Duration, Instant};

// ---------------------------------------------------------------- counting allocator
// The default `realloc` is alloc + copy + dealloc, so growth counts both blocks for every variant.
struct Counting;
static ON: AtomicBool = AtomicBool::new(false);
static LIVE: AtomicUsize = AtomicUsize::new(0);
static PEAK: AtomicUsize = AtomicUsize::new(0);
unsafe impl GlobalAlloc for Counting {
    unsafe fn alloc(&self, layout: Layout) -> *mut u8 {
        if ON.load(Relaxed) {
            let live = LIVE.load(Relaxed) + layout.size();
            LIVE.store(live, Relaxed);
            PEAK.store(PEAK.load(Relaxed).max(live), Relaxed);
        }
        unsafe { System.alloc(layout) }
    }
    unsafe fn dealloc(&self, p: *mut u8, layout: Layout) {
        if ON.load(Relaxed) {
            LIVE.store(LIVE.load(Relaxed) - layout.size(), Relaxed);
        }
        unsafe { System.dealloc(p, layout) }
    }
}
#[global_allocator]
static GLOBAL: Counting = Counting;

fn counted<R>(f: impl FnOnce() -> R) -> R {
    ON.store(true, Relaxed);
    let r = f();
    ON.store(false, Relaxed);
    r
}
fn reset_peak() {
    assert_eq!(LIVE.load(Relaxed), 0, "a counted block leaked or was freed uncounted");
    PEAK.store(0, Relaxed);
}

// ---------------------------------------------------------------- storage: one block, growth x2
struct Block {
    ptr: *mut u8,
    layout: Layout,
}
impl Block {
    fn new(bytes: usize) -> Block {
        let layout = Layout::from_size_align(bytes, 64).unwrap();
        if bytes == 0 {
            return Block { ptr: ptr::without_provenance_mut(64), layout };
        }
        let ptr = unsafe { alloc(layout) };
        if ptr.is_null() {
            handle_alloc_error(layout);
        }
        Block { ptr, layout }
    }
}
impl Drop for Block {
    fn drop(&mut self) {
        if self.layout.size() != 0 {
            unsafe { dealloc(self.ptr, self.layout) }
        }
    }
}

/// Safety: every index must be below `capacity`, and initialized where it is read.
/// Both layouts put element 1 on a cache line boundary, so a group of children straddles least.
trait Store<V: Copy> {
    fn with_capacity(cap: usize) -> Self;
    fn capacity(&self) -> usize;
    unsafe fn prio(&self, i: usize) -> u64;
    unsafe fn value(&self, i: usize) -> *mut V;
    unsafe fn put(&mut self, i: usize, p: u64, v: V);
    unsafe fn shift(&mut self, from: usize, to: usize);
    unsafe fn copy_from(&mut self, old: &Self, len: usize);
}

struct Split<V> {
    _block: Block,
    prios: *mut u64,
    values: *mut V,
    cap: usize,
}
impl<V: Copy> Store<V> for Split<V> {
    fn with_capacity(cap: usize) -> Self {
        if cap == 0 {
            let _block = Block::new(0);
            return Split { prios: _block.ptr.cast(), values: _block.ptr.cast(), _block, cap };
        }
        let at = (56 + 8 * cap).next_multiple_of(size_of::<V>().next_power_of_two().clamp(8, 64));
        let _block = Block::new(at + size_of::<V>() * cap);
        unsafe {
            Split { prios: _block.ptr.add(56).cast(), values: _block.ptr.add(at).cast(), _block, cap }
        }
    }
    fn capacity(&self) -> usize {
        self.cap
    }
    #[inline(always)]
    unsafe fn prio(&self, i: usize) -> u64 {
        debug_assert!(i < self.cap);
        unsafe { *self.prios.add(i) }
    }
    #[inline(always)]
    unsafe fn value(&self, i: usize) -> *mut V {
        debug_assert!(i < self.cap);
        unsafe { self.values.add(i) }
    }
    #[inline(always)]
    unsafe fn put(&mut self, i: usize, p: u64, v: V) {
        debug_assert!(i < self.cap);
        unsafe {
            self.prios.add(i).write(p);
            self.values.add(i).write(v);
        }
    }
    #[inline(always)]
    unsafe fn shift(&mut self, from: usize, to: usize) {
        debug_assert!(from < self.cap && to < self.cap && from != to);
        unsafe {
            *self.prios.add(to) = *self.prios.add(from);
            ptr::copy_nonoverlapping(self.values.add(from), self.values.add(to), 1);
        }
    }
    unsafe fn copy_from(&mut self, old: &Self, len: usize) {
        debug_assert!(len <= self.cap && len <= old.cap);
        unsafe {
            ptr::copy_nonoverlapping(old.prios, self.prios, len);
            ptr::copy_nonoverlapping(old.values, self.values, len);
        }
    }
}

#[repr(C)]
#[derive(Clone, Copy)]
struct Pair<V> {
    p: u64,
    v: V,
}
struct Pairs<V> {
    _block: Block,
    items: *mut Pair<V>,
    cap: usize,
}
impl<V: Copy> Store<V> for Pairs<V> {
    fn with_capacity(cap: usize) -> Self {
        if cap == 0 {
            let _block = Block::new(0);
            return Pairs { items: _block.ptr.cast(), _block, cap };
        }
        let size = size_of::<Pair<V>>();
        let at = size.next_multiple_of(64) - size;
        let _block = Block::new(at + size * cap);
        Pairs { items: unsafe { _block.ptr.add(at).cast() }, _block, cap }
    }
    fn capacity(&self) -> usize {
        self.cap
    }
    #[inline(always)]
    unsafe fn prio(&self, i: usize) -> u64 {
        debug_assert!(i < self.cap);
        unsafe { (*self.items.add(i)).p }
    }
    #[inline(always)]
    unsafe fn value(&self, i: usize) -> *mut V {
        debug_assert!(i < self.cap);
        unsafe { &raw mut (*self.items.add(i)).v }
    }
    #[inline(always)]
    unsafe fn put(&mut self, i: usize, p: u64, v: V) {
        debug_assert!(i < self.cap);
        unsafe { self.items.add(i).write(Pair { p, v }) }
    }
    #[inline(always)]
    unsafe fn shift(&mut self, from: usize, to: usize) {
        debug_assert!(from < self.cap && to < self.cap && from != to);
        unsafe { ptr::copy_nonoverlapping(self.items.add(from), self.items.add(to), 1) }
    }
    unsafe fn copy_from(&mut self, old: &Self, len: usize) {
        debug_assert!(len <= self.cap && len <= old.cap);
        unsafe { ptr::copy_nonoverlapping(old.items, self.items, len) }
    }
}

// ---------------------------------------------------------------- plain D-ary heap
/// `moved(value, position)` runs whenever an entry is written to a position. Plain queues pass a
/// closure that does nothing; the handle queue records the position.
struct Heap<V: Copy, S: Store<V>, const D: usize> {
    store: S,
    len: usize,
    marker: PhantomData<V>,
}
impl<V: Copy, S: Store<V>, const D: usize> Heap<V, S, D> {
    fn new() -> Self {
        Heap { store: S::with_capacity(0), len: 0, marker: PhantomData }
    }
    #[inline(always)]
    fn priority(&self, i: usize) -> u64 {
        assert!(i < self.len);
        unsafe { self.store.prio(i) }
    }
    #[inline(always)]
    fn value(&self, i: usize) -> V {
        assert!(i < self.len);
        unsafe { *self.store.value(i) }
    }
    #[cold]
    #[inline(never)]
    fn grow(&mut self) {
        let mut new = S::with_capacity((self.store.capacity() * 2).max(8));
        unsafe { new.copy_from(&self.store, self.len) };
        self.store = new;
    }
    #[inline(always)]
    fn push(&mut self, p: u64, v: V, moved: impl FnMut(V, usize)) {
        if self.len == self.store.capacity() {
            self.grow();
        }
        self.len += 1;
        unsafe { self.sift_up(self.len - 1, p, v, moved) }
    }
    #[inline(always)]
    fn remove_at(&mut self, i: usize, moved: impl FnMut(V, usize)) -> (u64, V) {
        assert!(i < self.len);
        self.len -= 1;
        unsafe {
            let out = (self.store.prio(i), *self.store.value(i));
            if i != self.len {
                let (p, v) = (self.store.prio(self.len), *self.store.value(self.len));
                self.settle(i, p, v, moved);
            }
            out
        }
    }
    #[inline(always)]
    fn set_priority(&mut self, i: usize, p: u64, moved: impl FnMut(V, usize)) {
        assert!(i < self.len);
        unsafe {
            let v = *self.store.value(i);
            self.settle(i, p, v, moved);
        }
    }
    #[inline(always)]
    unsafe fn settle(&mut self, i: usize, p: u64, v: V, moved: impl FnMut(V, usize)) {
        unsafe {
            if i > 0 && p < self.store.prio((i - 1) / D) {
                self.sift_up(i, p, v, moved);
            } else {
                self.sift_down(i, p, v, moved);
            }
        }
    }
    #[inline(always)]
    unsafe fn sift_up(&mut self, mut i: usize, p: u64, v: V, mut moved: impl FnMut(V, usize)) {
        unsafe {
            while i > 0 {
                let parent = (i - 1) / D;
                if self.store.prio(parent) <= p {
                    break;
                }
                self.store.shift(parent, i);
                moved(*self.store.value(i), i);
                i = parent;
            }
            self.store.put(i, p, v);
            moved(v, i);
        }
    }
    #[inline(always)]
    unsafe fn sift_down(&mut self, mut i: usize, p: u64, v: V, mut moved: impl FnMut(V, usize)) {
        unsafe {
            loop {
                let first = D * i + 1;
                if first >= self.len {
                    break;
                }
                let (mut best, mut least) = (first, self.store.prio(first));
                let mut consider = |c: usize, q: u64| {
                    let less = q < least;
                    best = if less { c } else { best };
                    least = if less { q } else { least };
                };
                if first + D <= self.len {
                    for k in 1..D {
                        consider(first + k, self.store.prio(first + k));
                    }
                } else {
                    for c in first + 1..self.len {
                        consider(c, self.store.prio(c));
                    }
                }
                if p <= least {
                    break;
                }
                self.store.shift(best, i);
                moved(*self.store.value(i), i);
                i = best;
            }
            self.store.put(i, p, v);
            moved(v, i);
        }
    }
    fn verify(&self) {
        for i in 1..self.len {
            assert!(self.priority((i - 1) / D) <= self.priority(i), "heap order broken at {i}");
        }
    }
}

// ---------------------------------------------------------------- handle queue
// The heap holds priority + slot number. The value stays in its slot and never moves.
const NONE: u32 = u32::MAX;
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
struct Handle {
    slot: u32,
    generation: u32,
}
#[repr(C)]
struct Slot<V> {
    position: u32, // next free slot while free
    generation: u32,
    value: V,
}
struct HandleQueue<V: Copy, S: Store<u32>, const D: usize> {
    heap: Heap<u32, S, D>,
    slots: *mut Slot<V>,
    slot_block: Block,
    used: usize, // slots ever handed out; the rest are uninitialized
    free: u32,
}
impl<V: Copy, S: Store<u32>, const D: usize> HandleQueue<V, S, D> {
    fn new() -> Self {
        let slot_block = Block::new(0);
        HandleQueue { heap: Heap::new(), slots: slot_block.ptr.cast(), slot_block, used: 0, free: NONE }
    }
    // Two blocks here, one in Nex. Both old blocks live until both new ones exist, as with one.
    #[cold]
    #[inline(never)]
    fn grow(&mut self) {
        let cap = (self.heap.store.capacity() * 2).max(8);
        assert!(cap <= NONE as usize);
        let mut store = S::with_capacity(cap);
        let block = Block::new(cap * size_of::<Slot<V>>());
        let slots: *mut Slot<V> = block.ptr.cast();
        unsafe {
            store.copy_from(&self.heap.store, self.heap.len);
            ptr::copy_nonoverlapping(self.slots, slots, self.used);
        }
        self.heap.store = store;
        self.slots = slots;
        self.slot_block = block;
    }
    #[inline(always)]
    fn recorder(slots: *mut Slot<V>) -> impl FnMut(u32, usize) {
        move |slot, position| unsafe { (*slots.add(slot as usize)).position = position as u32 }
    }
    #[inline(always)]
    fn push(&mut self, p: u64, value: V) -> Handle {
        if self.free == NONE && self.used == self.heap.store.capacity() {
            self.grow();
        }
        let slot;
        let generation;
        unsafe {
            if self.free != NONE {
                slot = self.free;
                let s = self.slots.add(slot as usize);
                self.free = (*s).position;
                generation = (*s).generation;
                (*s).value = value;
            } else {
                slot = self.used as u32;
                generation = 0;
                self.used += 1;
                self.slots.add(slot as usize).write(Slot { position: 0, generation, value });
            }
        }
        self.heap.push(p, slot, Self::recorder(self.slots));
        Handle { slot, generation }
    }
    /// The entry's position now, or none when it has left the queue.
    #[inline(always)]
    fn find(&self, h: Handle) -> Option<usize> {
        if h.slot as usize >= self.used {
            return None;
        }
        let s = unsafe { &*self.slots.add(h.slot as usize) };
        (s.generation == h.generation).then_some(s.position as usize)
    }
    #[inline(always)]
    fn remove_at(&mut self, i: usize) -> (u64, V) {
        let (p, slot) = self.heap.remove_at(i, Self::recorder(self.slots));
        unsafe {
            let s = self.slots.add(slot as usize);
            // u32::MAX is never handed out: a slot that reaches it is retired, so no handle revives.
            (*s).generation += 1;
            if (*s).generation != u32::MAX {
                (*s).position = self.free;
                self.free = slot;
            }
            (p, (*s).value)
        }
    }
    #[inline(always)]
    fn set_priority(&mut self, i: usize, p: u64) {
        self.heap.set_priority(i, p, Self::recorder(self.slots));
    }
    fn verify(&self) {
        self.heap.verify();
        for i in 0..self.heap.len {
            let s = self.heap.value(i) as usize;
            assert!(s < self.used);
            assert_eq!(unsafe { (*self.slots.add(s)).position } as usize, i);
        }
    }
}

// ---------------------------------------------------------------- values and std control
trait Payload: Copy {
    fn make(token: u64) -> Self;
    fn token(&self) -> u64;
}
impl Payload for u64 {
    fn make(token: u64) -> u64 {
        token
    }
    #[inline(always)]
    fn token(&self) -> u64 {
        *self
    }
}
impl Payload for [u64; 8] {
    fn make(token: u64) -> [u64; 8] {
        [token; 8]
    }
    #[inline(always)]
    fn token(&self) -> u64 {
        debug_assert!(self[0] == self[7]);
        self[0]
    }
}
#[derive(Clone, Copy)]
struct Entry<V> {
    p: u64,
    v: V,
}
impl<V> PartialEq for Entry<V> {
    fn eq(&self, o: &Self) -> bool {
        self.p == o.p
    }
}
impl<V> Eq for Entry<V> {}
impl<V> PartialOrd for Entry<V> {
    fn partial_cmp(&self, o: &Self) -> Option<std::cmp::Ordering> {
        Some(self.cmp(o))
    }
}
impl<V> Ord for Entry<V> {
    fn cmp(&self, o: &Self) -> std::cmp::Ordering {
        o.p.cmp(&self.p)
    }
}

// ---------------------------------------------------------------- timers workload
struct Rng(u64);
impl Rng {
    fn next(&mut self) -> u64 {
        self.0 = self.0.wrapping_add(0x9E37_79B9_7F4A_7C15);
        let mut z = self.0;
        z = (z ^ (z >> 30)).wrapping_mul(0xBF58_476D_1CE4_E5B9);
        z = (z ^ (z >> 27)).wrapping_mul(0x94D0_49BB_1331_11EB);
        z ^ (z >> 31)
    }
    fn below(&mut self, n: u64) -> u64 {
        ((u128::from(self.next()) * u128::from(n)) >> 64) as u64
    }
}

#[derive(Clone, Copy)]
struct Scenario {
    name: &'static str,
    cancel_percent: u64,
    within: u64, // a cancellation comes in the first 1/within of the delay
}
const SCENARIOS: [Scenario; 5] = [
    Scenario { name: "cancel0", cancel_percent: 0, within: 1 },
    Scenario { name: "cancel10", cancel_percent: 10, within: 1 },
    Scenario { name: "cancel50", cancel_percent: 50, within: 1 },
    Scenario { name: "cancel90", cancel_percent: 90, within: 1 },
    // Request timeouts: nearly all are cancelled, long before they are due.
    Scenario { name: "timeout90", cancel_percent: 90, within: 10 },
];

#[derive(Clone, Copy)]
enum Op {
    Push { deadline: u64, id: u32 },
    Cancel { id: u32 },
    /// Time advances by one, everything due fires, then one timer starts.
    Step { deadline: u64, id: u32 },
}

/// One timer starts per tick, with a uniform delay whose mean gives `n` live timers on average.
/// Ids are the caller's own dense numbers (a connection slot), reused as timers end.
struct Trace {
    rng: Rng,
    scenario: Scenario,
    span: u64, // delays are 1..=span
    age: u64,
    now: u64,
    ends: Vec<u32>, // ring by tick: first id whose timer ends then
    next: Vec<u32>,
    cancels: Vec<bool>,
    free: Vec<u32>,
    ops: Vec<Op>,
}
fn id_count(n: usize) -> usize {
    n + 6 * n.isqrt() + 8
}
impl Trace {
    fn new(scenario: Scenario, n: usize) -> Trace {
        let c = scenario.cancel_percent as f64 / 100.0;
        let mean_life = (1.0 - c) + c * 0.5 / scenario.within as f64;
        let span = (2.0 * n as f64 / mean_life) as u64;
        let ids = id_count(n);
        Trace {
            rng: Rng(n as u64 ^ (scenario.cancel_percent << 40) ^ (scenario.within << 50)),
            scenario,
            span,
            age: span,
            now: 0,
            ends: vec![NONE; span as usize + 1],
            next: vec![NONE; ids],
            cancels: vec![false; ids],
            free: (0..ids as u32).rev().collect(),
            ops: Vec::new(),
        }
    }
    /// (delay, ticks until it ends, whether it ends by cancellation)
    fn draw(&mut self) -> (u64, u64, bool) {
        let delay = 1 + self.rng.below(self.span);
        if delay > 1 && self.rng.below(100) < self.scenario.cancel_percent {
            let bound = if self.scenario.within == 1 { delay - 1 } else { delay / self.scenario.within };
            (delay, 1 + self.rng.below(bound.max(1)), true)
        } else {
            (delay, delay, false)
        }
    }
    fn end_at(&mut self, id: u32, tick: u64, cancel: bool) {
        let at = (tick % (self.span + 1)) as usize;
        self.next[id as usize] = self.ends[at];
        self.ends[at] = id;
        self.cancels[id as usize] = cancel;
    }
    /// The state at tick 0 of a program that has always run: timers started at -span..0 that are
    /// not yet due. Those already cancelled are pushed and cancelled at once. False when complete.
    fn populate(&mut self, chunk: usize) -> bool {
        self.ops.clear();
        while self.age > 0 && self.ops.len() < chunk {
            let (delay, end, cancel) = self.draw();
            if delay > self.age {
                let id = self.free.pop().expect("too many live timers");
                self.ops.push(Op::Push { deadline: delay - self.age, id });
                if end <= self.age {
                    self.ops.push(Op::Cancel { id });
                    self.free.push(id);
                } else {
                    self.end_at(id, end - self.age, cancel);
                }
            }
            self.age -= 1;
        }
        !self.ops.is_empty()
    }
    fn steps(&mut self, count: usize) {
        self.ops.clear();
        for _ in 0..count {
            self.now += 1;
            let at = (self.now % (self.span + 1)) as usize;
            let mut id = std::mem::replace(&mut self.ends[at], NONE);
            while id != NONE {
                if self.cancels[id as usize] {
                    self.ops.push(Op::Cancel { id });
                }
                self.free.push(id);
                id = self.next[id as usize];
            }
            let (delay, end, cancel) = self.draw();
            let id = self.free.pop().expect("too many live timers");
            self.ops.push(Op::Step { deadline: self.now + delay, id });
            self.end_at(id, self.now + end, cancel);
        }
    }
}

trait Timers {
    fn new(ids: usize) -> Self;
    fn push(&mut self, deadline: u64, id: u32);
    fn cancel(&mut self, id: u32);
    /// Removes one entry due by `now`. Outer none: nothing is due. Inner none: a dead entry.
    fn fire(&mut self, now: u64) -> Option<Option<u32>>;
    fn entries(&self) -> usize;
    fn verify(&self) {}
}

/// (A) Plain queue. The caller's table holds a generation per id; the value carries id + generation.
/// CANCEL = false is a program that never cancels: no table, no check.
struct Lazy<V: Payload, S: Store<V>, const PURGE: bool, const CANCEL: bool> {
    q: Heap<V, S, 4>,
    generations: Vec<u32>,
    dead: usize,
}
impl<V: Payload, S: Store<V>, const PURGE: bool, const CANCEL: bool> Lazy<V, S, PURGE, CANCEL> {
    #[inline(always)]
    fn is_live(&self, token: u64) -> bool {
        self.generations[token as u32 as usize] == (token >> 32) as u32
    }
    // Positions from the last down. A replacement that sifts up can move an unvisited entry behind
    // the scan, so a few dead entries may stay; they are still skipped when popped.
    #[inline(never)]
    fn purge(&mut self) {
        for i in (0..self.q.len).rev() {
            if i < self.q.len && !self.is_live(self.q.value(i).token()) {
                self.q.remove_at(i, |_, _| {});
                self.dead -= 1;
            }
        }
    }
}
impl<V: Payload, S: Store<V>, const PURGE: bool, const CANCEL: bool> Timers
    for Lazy<V, S, PURGE, CANCEL>
{
    fn new(ids: usize) -> Self {
        Lazy { q: Heap::new(), generations: vec![0; if CANCEL { ids } else { 0 }], dead: 0 }
    }
    #[inline(always)]
    fn push(&mut self, deadline: u64, id: u32) {
        let generation = if CANCEL { self.generations[id as usize] } else { 0 };
        self.q.push(deadline, V::make(u64::from(generation) << 32 | u64::from(id)), |_, _| {});
    }
    #[inline(always)]
    fn cancel(&mut self, id: u32) {
        assert!(CANCEL);
        let g = &mut self.generations[id as usize];
        *g = g.wrapping_add(1);
        self.dead += 1;
        if PURGE && self.dead > 32 && self.dead > self.q.len / 2 {
            self.purge();
        }
    }
    #[inline(always)]
    fn fire(&mut self, now: u64) -> Option<Option<u32>> {
        if self.q.len == 0 || self.q.priority(0) > now {
            return None;
        }
        let token = self.q.remove_at(0, |_, _| {}).1.token();
        if CANCEL && !self.is_live(token) {
            self.dead -= 1;
            return Some(None);
        }
        Some(Some(token as u32))
    }
    fn entries(&self) -> usize {
        self.q.len
    }
    fn verify(&self) {
        self.q.verify();
        if CANCEL {
            let dead = (0..self.q.len).filter(|&i| !self.is_live(self.q.value(i).token())).count();
            assert_eq!(dead, self.dead);
        }
    }
}

/// (B) Handle queue. The caller's table holds a handle per id.
struct Handled<V: Payload, S: Store<u32>, const CANCEL: bool> {
    q: HandleQueue<V, S, 4>,
    handles: Vec<Handle>,
}
impl<V: Payload, S: Store<u32>, const CANCEL: bool> Timers for Handled<V, S, CANCEL> {
    fn new(ids: usize) -> Self {
        let none = Handle { slot: NONE, generation: 0 };
        Handled { q: HandleQueue::new(), handles: vec![none; if CANCEL { ids } else { 0 }] }
    }
    #[inline(always)]
    fn push(&mut self, deadline: u64, id: u32) {
        let h = self.q.push(deadline, V::make(u64::from(id)));
        if CANCEL {
            self.handles[id as usize] = h;
        }
    }
    #[inline(always)]
    fn cancel(&mut self, id: u32) {
        let i = self.q.find(self.handles[id as usize]).expect("a live timer");
        black_box(self.q.remove_at(i).1.token());
    }
    #[inline(always)]
    fn fire(&mut self, now: u64) -> Option<Option<u32>> {
        if self.q.heap.len == 0 || self.q.heap.priority(0) > now {
            return None;
        }
        Some(Some(self.q.remove_at(0).1.token() as u32))
    }
    fn entries(&self) -> usize {
        self.q.heap.len
    }
    fn verify(&self) {
        self.q.verify();
    }
}

/// (C) std::collections::BinaryHeap with lazy deletion.
struct StdLazy<V, const CANCEL: bool> {
    q: BinaryHeap<Entry<V>>,
    generations: Vec<u32>,
}
impl<V: Payload, const CANCEL: bool> Timers for StdLazy<V, CANCEL> {
    fn new(ids: usize) -> Self {
        StdLazy { q: BinaryHeap::new(), generations: vec![0; if CANCEL { ids } else { 0 }] }
    }
    #[inline(always)]
    fn push(&mut self, deadline: u64, id: u32) {
        let generation = if CANCEL { self.generations[id as usize] } else { 0 };
        self.q.push(Entry { p: deadline, v: V::make(u64::from(generation) << 32 | u64::from(id)) });
    }
    #[inline(always)]
    fn cancel(&mut self, id: u32) {
        let g = &mut self.generations[id as usize];
        *g = g.wrapping_add(1);
    }
    #[inline(always)]
    fn fire(&mut self, now: u64) -> Option<Option<u32>> {
        if self.q.peek()?.p > now {
            return None;
        }
        let token = self.q.pop()?.v.token();
        if CANCEL && self.generations[token as u32 as usize] != (token >> 32) as u32 {
            return Some(None);
        }
        Some(Some(token as u32))
    }
    fn entries(&self) -> usize {
        self.q.len()
    }
}

/// The sorted model.
struct Model {
    order: BTreeSet<(u64, u32)>,
    due: BTreeMap<u32, u64>,
}
impl Timers for Model {
    fn new(_: usize) -> Self {
        Model { order: BTreeSet::new(), due: BTreeMap::new() }
    }
    fn push(&mut self, deadline: u64, id: u32) {
        assert!(self.order.insert((deadline, id)));
        assert!(self.due.insert(id, deadline).is_none());
    }
    fn cancel(&mut self, id: u32) {
        let deadline = self.due.remove(&id).expect("live");
        assert!(self.order.remove(&(deadline, id)));
    }
    fn fire(&mut self, now: u64) -> Option<Option<u32>> {
        let &(deadline, id) = self.order.first()?;
        if deadline > now {
            return None;
        }
        self.order.pop_first();
        self.due.remove(&id);
        Some(Some(id))
    }
    fn entries(&self) -> usize {
        self.order.len()
    }
}

/// Order within one tick is unspecified, so the sum mixes id and tick but not order.
#[inline(always)]
fn replay<T: Timers>(t: &mut T, ops: &[Op], now: &mut u64, sum: &mut u64) {
    for &op in ops {
        match op {
            Op::Push { deadline, id } => t.push(deadline, id),
            Op::Cancel { id } => t.cancel(id),
            Op::Step { deadline, id } => {
                *now += 1;
                while let Some(fired) = t.fire(*now) {
                    if let Some(id) = fired {
                        *sum = sum.wrapping_add((u64::from(id) + 1).wrapping_mul(*now | 1));
                    }
                }
                t.push(deadline, id);
            }
        }
    }
}

#[inline(never)]
fn timers<T: Timers>(scenario: Scenario, n: usize, steps: usize, verify: bool) -> (Duration, usize, usize, u64) {
    const CHUNK: usize = 1 << 14;
    let mut trace = Trace::new(scenario, n);
    reset_peak();
    let mut t = counted(|| T::new(id_count(n)));
    let (mut now, mut sum, mut most, mut spent) = (0, 0, 0, Duration::ZERO);
    while trace.populate(CHUNK) {
        counted(|| replay(&mut t, &trace.ops, &mut now, &mut sum));
        most = most.max(t.entries());
        if verify {
            t.verify();
        }
    }
    let mut left = steps;
    while left > 0 {
        let count = left.min(CHUNK);
        trace.steps(count);
        let start = Instant::now();
        counted(|| replay(&mut t, &trace.ops, &mut now, &mut sum));
        spent += start.elapsed();
        most = most.max(t.entries());
        if verify {
            t.verify();
        }
        left -= count;
    }
    let peak = PEAK.load(Relaxed);
    counted(|| drop(t));
    (spent, peak, most, sum)
}

// ---------------------------------------------------------------- shortest paths
#[derive(Clone, Copy)]
struct Edge {
    to: u32,
    weight: u32,
}
struct Graph {
    starts: Vec<usize>,
    edges: Vec<Edge>,
}
impl Graph {
    fn random(n: usize, degree: usize) -> Graph {
        let mut rng = Rng((n * degree) as u64);
        let mut edges = Vec::with_capacity(n * degree);
        for from in 0..n {
            for k in 0..degree {
                // The first edge makes a cycle through all nodes, so every node is reachable.
                let to = if k == 0 { (from + 1) % n } else { rng.below(n as u64) as usize };
                edges.push(Edge { to: to as u32, weight: 1 + rng.below(1_000_000) as u32 });
            }
        }
        Graph { starts: (0..=n).map(|i| i * degree).collect(), edges }
    }
    /// Close to the worst case: node i is settled i-th, and nearly every edge improves its target.
    fn improving(n: usize, degree: usize) -> Graph {
        let mut rng = Rng(n as u64);
        let mut edges = Vec::with_capacity(n * degree);
        for from in 0..n {
            for k in 0..degree {
                let ahead = (n - 1 - from) as u64;
                let hop = if k == 0 || ahead < 2 { 1 } else { 1 + rng.below(ahead) };
                let to = if ahead == 0 { from } else { from + hop as usize };
                edges.push(Edge { to: to as u32, weight: if hop == 1 { 1 } else { 2 * hop as u32 } });
            }
        }
        Graph { starts: (0..=n).map(|i| i * degree).collect(), edges }
    }
    #[inline(always)]
    fn from(&self, node: usize) -> &[Edge] {
        &self.edges[self.starts[node]..self.starts[node + 1]]
    }
}

fn dijkstra_lazy<S: Store<u64>>(g: &Graph, dist: &mut [u64]) -> usize {
    dist.fill(u64::MAX);
    dist[0] = 0;
    let mut q: Heap<u64, S, 4> = Heap::new();
    q.push(0, 0, |_, _| {});
    let mut most = 1;
    while q.len > 0 {
        let (d, node) = q.remove_at(0, |_, _| {});
        if d == dist[node as usize] {
            for e in g.from(node as usize) {
                let next = d + u64::from(e.weight);
                if next < dist[e.to as usize] {
                    dist[e.to as usize] = next;
                    q.push(next, u64::from(e.to), |_, _| {});
                }
            }
            most = most.max(q.len);
        }
    }
    most
}
fn dijkstra_handle<S: Store<u32>>(g: &Graph, dist: &mut [u64]) -> usize {
    dist.fill(u64::MAX);
    dist[0] = 0;
    let mut q: HandleQueue<u64, S, 4> = HandleQueue::new();
    let mut handles = vec![Handle { slot: NONE, generation: 0 }; dist.len()];
    handles[0] = q.push(0, 0);
    let mut most = 1;
    while q.heap.len > 0 {
        let (d, node) = q.remove_at(0);
        for e in g.from(node as usize) {
            let next = d + u64::from(e.weight);
            let to = e.to as usize;
            if next < dist[to] {
                dist[to] = next;
                match q.find(handles[to]) {
                    Some(i) => q.set_priority(i, next),
                    None => handles[to] = q.push(next, u64::from(e.to)),
                }
            }
        }
        most = most.max(q.heap.len);
    }
    most
}
fn dijkstra_std(g: &Graph, dist: &mut [u64]) -> usize {
    dist.fill(u64::MAX);
    dist[0] = 0;
    let mut q = BinaryHeap::new();
    q.push(Entry { p: 0, v: 0u64 });
    let mut most = 1;
    while let Some(Entry { p: d, v: node }) = q.pop() {
        if d == dist[node as usize] {
            for e in g.from(node as usize) {
                let next = d + u64::from(e.weight);
                if next < dist[e.to as usize] {
                    dist[e.to as usize] = next;
                    q.push(Entry { p: next, v: u64::from(e.to) });
                }
            }
            most = most.max(q.len());
        }
    }
    most
}
fn dijkstra_model(g: &Graph, dist: &mut [u64]) -> usize {
    dist.fill(u64::MAX);
    dist[0] = 0;
    let mut q = BTreeSet::from([(0u64, 0u32)]);
    while let Some((d, node)) = q.pop_first() {
        for e in g.from(node as usize) {
            let next = d + u64::from(e.weight);
            let old = dist[e.to as usize];
            if next < old {
                q.remove(&(old, e.to));
                dist[e.to as usize] = next;
                q.insert((next, e.to));
            }
        }
    }
    0
}
type Dijkstra = fn(&Graph, &mut [u64]) -> usize;
const DIJKSTRAS: [(&str, Dijkstra); 5] = [
    ("lazy_split", dijkstra_lazy::<Split<u64>>),
    ("lazy_pairs", dijkstra_lazy::<Pairs<u64>>),
    ("handle_split", dijkstra_handle::<Split<u32>>),
    ("handle_pairs", dijkstra_handle::<Pairs<u32>>),
    ("std_lazy", dijkstra_std),
];

fn graphs(max_n: usize) -> Vec<(&'static str, usize, Graph)> {
    let mut all = Vec::new();
    for n in SIZES.into_iter().filter(|&n| n <= max_n) {
        all.push(("sparse", n, Graph::random(n, 4)));
        let dense = match n {
            64 => 63,
            4096 => 1024,
            262_144 => 64,
            _ => 0, // 2M nodes cannot be dense in memory
        };
        if dense > 0 {
            all.push(("dense", n, Graph::random(n, dense)));
        }
        all.push(("improving", n, Graph::improving(n, 8)));
    }
    all
}

// ---------------------------------------------------------------- layout workloads
trait Plain<V> {
    fn new() -> Self;
    fn push(&mut self, p: u64, v: V);
    fn pop(&mut self) -> (u64, V);
}
impl<V: Payload, S: Store<V>, const D: usize> Plain<V> for Heap<V, S, D> {
    fn new() -> Self {
        Heap::new()
    }
    #[inline(always)]
    fn push(&mut self, p: u64, v: V) {
        Heap::push(self, p, v, |_, _| {});
    }
    #[inline(always)]
    fn pop(&mut self) -> (u64, V) {
        self.remove_at(0, |_, _| {})
    }
}
impl<V: Payload> Plain<V> for BinaryHeap<Entry<V>> {
    fn new() -> Self {
        BinaryHeap::new()
    }
    #[inline(always)]
    fn push(&mut self, p: u64, v: V) {
        BinaryHeap::push(self, Entry { p, v });
    }
    #[inline(always)]
    fn pop(&mut self) -> (u64, V) {
        let e = BinaryHeap::pop(self).unwrap();
        (e.p, e.v)
    }
}

/// ns per entry to push n random priorities into a new queue and pop them all; then ns per
/// pop + push of a later priority at constant size n.
#[inline(never)]
fn layout_case<V: Payload, Q: Plain<V>>(name: &str, bytes: usize, n: usize) {
    let mut rng = Rng(n as u64);
    let keys: Vec<u64> = (0..n.max(1 << 16)).map(|_| rng.next() >> 20).collect();
    let rounds = (1 << 20) / n.min(1 << 20);
    let fill = median(5, || {
        let start = Instant::now();
        for r in 0..rounds {
            let mut q = Q::new();
            let base = r * n % (keys.len() - n + 1);
            for &k in &keys[base..base + n] {
                q.push(k, V::make(k));
            }
            let mut sum = 0u64;
            for _ in 0..n {
                sum = sum.wrapping_mul(3).wrapping_add(q.pop().1.token());
            }
            black_box(sum);
        }
        start.elapsed().as_nanos() as f64 / (rounds * n) as f64
    });
    println!("{name},fill_drain,{bytes},{n},{fill:.2},ns");

    let mut q = Q::new();
    for &k in &keys[..n] {
        q.push(k, V::make(k));
    }
    const OPS: usize = 1 << 20;
    let mut turn = || {
        let start = Instant::now();
        for i in 0..OPS {
            let (p, v) = q.pop();
            q.push(p + keys[i & 0xFFFF], V::make(v.token()));
        }
        start.elapsed().as_nanos() as f64 / OPS as f64
    };
    for _ in 0..n / OPS + 1 {
        turn();
    }
    let hold = median(5, turn);
    println!("{name},pop_push,{bytes},{n},{hold:.2},ns");
}

fn median(samples: usize, mut f: impl FnMut() -> f64) -> f64 {
    let mut all: Vec<f64> = (0..samples).map(|_| f()).collect();
    all.sort_by(f64::total_cmp);
    all[samples / 2]
}

fn layouts<V: Payload>(bytes: usize, max_n: usize) {
    for n in SIZES.into_iter().filter(|&n| n <= max_n) {
        layout_case::<V, Heap<V, Split<V>, 2>>("split2", bytes, n);
        layout_case::<V, Heap<V, Split<V>, 4>>("split4", bytes, n);
        layout_case::<V, Heap<V, Split<V>, 8>>("split8", bytes, n);
        layout_case::<V, Heap<V, Pairs<V>, 2>>("pairs2", bytes, n);
        layout_case::<V, Heap<V, Pairs<V>, 4>>("pairs4", bytes, n);
        layout_case::<V, Heap<V, Pairs<V>, 8>>("pairs8", bytes, n);
        layout_case::<V, BinaryHeap<Entry<V>>>("std", bytes, n);
    }
}

// ---------------------------------------------------------------- running
const SIZES: [usize; 4] = [64, 4096, 262_144, 2_097_152];

#[derive(Clone, Copy, PartialEq)]
enum Mode {
    Check,
    Memory,
    Time,
}

fn timer_row<T: Timers>(name: &str, s: Scenario, bytes: usize, n: usize, mode: Mode) -> u64 {
    let steps = match mode {
        Mode::Check => (4 * n).max(20_000),
        Mode::Memory => 4 * n,
        Mode::Time => (4 * n).max(1 << 21),
    };
    let (spent, peak, most, sum) = timers::<T>(s, n, steps, mode == Mode::Check);
    if mode == Mode::Time {
        println!("{name},{},{bytes},{n},{:.2},ns", s.name, spent.as_nanos() as f64 / steps as f64);
    }
    if mode != Mode::Check {
        println!("{name},{},{bytes},{n},{peak},peak_bytes", s.name);
        println!("{name},{},{bytes},{n},{most},peak_entries", s.name);
    }
    sum
}
fn timer_cell<V: Payload>(s: Scenario, bytes: usize, n: usize, mode: Mode) {
    let mut sums = Vec::new();
    if s.cancel_percent == 0 {
        sums.push(timer_row::<Lazy<V, Split<V>, false, false>>("lazy_split", s, bytes, n, mode));
        sums.push(timer_row::<Lazy<V, Pairs<V>, false, false>>("lazy_pairs", s, bytes, n, mode));
        sums.push(timer_row::<Handled<V, Split<u32>, false>>("handle_split", s, bytes, n, mode));
        sums.push(timer_row::<Handled<V, Pairs<u32>, false>>("handle_pairs", s, bytes, n, mode));
        sums.push(timer_row::<StdLazy<V, false>>("std_lazy", s, bytes, n, mode));
    } else {
        sums.push(timer_row::<Lazy<V, Split<V>, false, true>>("lazy_split", s, bytes, n, mode));
        sums.push(timer_row::<Lazy<V, Pairs<V>, false, true>>("lazy_pairs", s, bytes, n, mode));
        sums.push(timer_row::<Lazy<V, Split<V>, true, true>>("purge_split", s, bytes, n, mode));
        sums.push(timer_row::<Lazy<V, Pairs<V>, true, true>>("purge_pairs", s, bytes, n, mode));
        sums.push(timer_row::<Handled<V, Split<u32>, true>>("handle_split", s, bytes, n, mode));
        sums.push(timer_row::<Handled<V, Pairs<u32>, true>>("handle_pairs", s, bytes, n, mode));
        sums.push(timer_row::<StdLazy<V, true>>("std_lazy", s, bytes, n, mode));
    }
    if mode == Mode::Check {
        sums.push(timer_row::<Model>("model", s, bytes, n, mode));
    }
    assert!(sums.iter().all(|&x| x == sums[0]), "variants disagree: {} {n} {sums:?}", s.name);
}

fn run(mode: Mode, max_n: usize) {
    for n in SIZES.into_iter().filter(|&n| n <= max_n) {
        for s in SCENARIOS {
            timer_cell::<u64>(s, 8, n, mode);
            timer_cell::<[u64; 8]>(s, 64, n, mode);
        }
    }
    for (graph, n, g) in graphs(max_n) {
        let mut dist = vec![0; n];
        let mut expected = None;
        for (name, f) in DIJKSTRAS {
            reset_peak();
            let most = counted(|| f(&g, &mut dist));
            println!("{name},dijkstra_{graph},8,{n},{},peak_bytes", PEAK.load(Relaxed));
            println!("{name},dijkstra_{graph},8,{n},{most},peak_entries");
            assert_eq!(expected.get_or_insert_with(|| dist.clone()), &dist);
            if mode == Mode::Time {
                let rounds = (1usize << 20).div_ceil(g.edges.len());
                let ns = median(5, || {
                    let start = Instant::now();
                    for _ in 0..rounds {
                        black_box(f(black_box(&g), &mut dist));
                    }
                    start.elapsed().as_nanos() as f64 / (rounds * n) as f64
                });
                println!("{name},dijkstra_{graph},8,{n},{ns:.2},ns");
            }
        }
    }
    if mode == Mode::Time {
        layouts::<u64>(8, max_n);
        layouts::<[u64; 8]>(64, max_n);
    }
}

// ---------------------------------------------------------------- model checks
fn check_plain<V: Payload, S: Store<V>, const D: usize>(seed: u64) {
    let mut rng = Rng(seed);
    let mut q: Heap<V, S, D> = Heap::new();
    let mut prio: BTreeMap<u64, u64> = BTreeMap::new(); // token -> priority
    let mut order: BTreeSet<(u64, u64)> = BTreeSet::new();
    let mut token = 0;
    for step in 0..12_000 {
        let growing = (step / 1500) % 2 == 0;
        let r = rng.below(10);
        if q.len == 0 || r < if growing { 6 } else { 2 } {
            let p = rng.below(500); // many ties
            token += 1;
            q.push(p, V::make(token), |_, _| {});
            prio.insert(token, p);
            order.insert((p, token));
        } else {
            let i = if r < 8 { 0 } else { rng.below(q.len as u64) as usize };
            if r == 9 {
                let (t, new) = (q.value(i).token(), rng.below(500));
                q.set_priority(i, new, |_, _| {});
                let old = prio.insert(t, new).unwrap();
                assert!(order.remove(&(old, t)) && order.insert((new, t)));
            } else {
                let (p, v) = q.remove_at(i, |_, _| {});
                assert_eq!(prio.remove(&v.token()), Some(p));
                if i == 0 {
                    assert_eq!(p, order.first().unwrap().0);
                }
                assert!(order.remove(&(p, v.token())));
            }
        }
        assert_eq!(q.len, order.len());
        if q.len > 0 {
            assert_eq!(q.priority(0), order.first().unwrap().0);
        }
        q.verify();
    }
    while q.len > 0 {
        let (p, v) = q.remove_at(0, |_, _| {});
        assert_eq!(p, order.first().unwrap().0);
        assert!(order.remove(&(p, v.token())));
    }
    assert!(order.is_empty());
}

fn check_handles<V: Payload, S: Store<u32>, const D: usize>(seed: u64) {
    let mut rng = Rng(seed);
    let mut q: HandleQueue<V, S, D> = HandleQueue::new();
    let mut live: Vec<(Handle, u64, u64)> = Vec::new(); // handle, priority, token
    let mut stale: Vec<Handle> = vec![Handle { slot: NONE, generation: 0 }];
    let mut token = 0;
    for step in 0..12_000 {
        let growing = (step / 1500) % 2 == 0;
        let r = rng.below(10);
        if live.is_empty() || r < if growing { 6 } else { 2 } {
            let p = rng.below(500);
            token += 1;
            live.push((q.push(p, V::make(token)), p, token));
        } else if r < 7 {
            let (p, v) = q.remove_at(0);
            assert_eq!(p, live.iter().map(|e| e.1).min().unwrap());
            let at = live.iter().position(|e| e.2 == v.token()).unwrap();
            let e = live.swap_remove(at);
            assert_eq!(e.1, p);
            stale.push(e.0);
        } else {
            let at = rng.below(live.len() as u64) as usize;
            let i = q.find(live[at].0).expect("a live handle");
            assert_eq!(q.heap.priority(i), live[at].1);
            if r == 9 {
                live[at].1 = rng.below(500);
                q.set_priority(i, live[at].1);
            } else {
                let (p, v) = q.remove_at(i);
                let e = live.swap_remove(at);
                assert_eq!((p, v.token()), (e.1, e.2));
                stale.push(e.0);
            }
        }
        assert_eq!(q.heap.len, live.len());
        q.verify();
        for _ in 0..4 {
            assert_eq!(q.find(stale[rng.below(stale.len() as u64) as usize]), None);
        }
        if step % 500 == 0 {
            assert!(stale.iter().all(|&h| q.find(h).is_none()));
            assert!(live.iter().all(|e| q.heap.priority(q.find(e.0).unwrap()) == e.1));
        }
    }
    // A slot at its last generation is retired and never handed out again.
    let mut q: HandleQueue<V, S, D> = HandleQueue::new();
    let first = q.push(1, V::make(1));
    q.remove_at(0);
    unsafe { (*q.slots).generation = u32::MAX - 1 };
    let last = q.push(2, V::make(2));
    assert_eq!(last, Handle { slot: 0, generation: u32::MAX - 1 });
    q.remove_at(0);
    for i in 0..100 {
        assert_ne!(q.push(i, V::make(i)).slot, 0);
        q.verify();
    }
    assert!(q.find(first).is_none() && q.find(last).is_none());
}

fn check() {
    assert!(cfg!(debug_assertions), "build the checked binary with debug assertions");
    fn all<V: Payload, const D: usize>() {
        for seed in 1..=3 {
            check_plain::<V, Split<V>, D>(seed);
            check_plain::<V, Pairs<V>, D>(seed);
            check_handles::<V, Split<u32>, D>(seed);
            check_handles::<V, Pairs<u32>, D>(seed);
        }
    }
    all::<u64, 2>();
    all::<u64, 4>();
    all::<u64, 8>();
    all::<[u64; 8], 2>();
    all::<[u64; 8], 4>();
    all::<[u64; 8], 8>();
    println!("operations: plain and handle queues match the model");
    for n in [64, 4096] {
        for s in SCENARIOS {
            timer_cell::<u64>(s, 8, n, Mode::Check);
            timer_cell::<[u64; 8]>(s, 64, n, Mode::Check);
        }
    }
    println!("timers: every variant fires the same timers on the same ticks as the model");
    for (name, n, g) in graphs(4096) {
        let (mut want, mut got) = (vec![0; n], vec![0; n]);
        dijkstra_model(&g, &mut want);
        assert!(want.iter().all(|&d| d != u64::MAX));
        for (variant, f) in DIJKSTRAS {
            f(&g, &mut got);
            assert!(want == got, "{variant} differs on {name} {n}");
        }
    }
    println!("dijkstra: every variant matches the model");
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    let max_n = args.get(2).map_or(usize::MAX, |s| s.parse().expect("max_n"));
    match args.get(1).map(String::as_str) {
        Some("check") => check(),
        Some("memory") => run(Mode::Memory, max_n),
        Some("time") => run(Mode::Time, max_n),
        _ => panic!("usage: pqbench check | memory [max_n] | time [max_n]"),
    }
}
