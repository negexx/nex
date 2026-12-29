// Speed and memory of candidate layouts for the proposed Pool<T>. Stand-ins: no Nex compiler takes part.
// `*_like` variants imitate the slotmap and slab crates; they are not the crates.
// usage: pool_bench check | smoke | rules | bench [filter] | memory [filter] | decide <results.csv>
//   filter: comma-separated parts; a case runs when "impl/case/elem/n/holes" contains every part.
// CSV: impl,case,elem_bytes,n,holes,value,samples
//   n is the number of slots filled first; holes is the percentage removed again, at random.
//   value is nanoseconds per live entry or per operation. mem_* rows are bytes or counts per live entry.
// `memory` works only in the build with --cfg count, whose global allocator counts. That build is never timed.
#![allow(unsafe_op_in_unsafe_fn)]
mod pools;
use pools::*;
use std::collections::{BTreeMap, HashSet};
use std::hint::black_box;
use std::time::Instant;

// ================================================================ decision rules, fixed before any timing
const RULES: &str = "\
Decision rules, written before any timing.
 Cell: one (case, elem, n, holes). Its value is the median over launches of the launch medians.
 Noise: a cell whose launch medians differ by more than 30% (max/min) for either side is left out of
   the ratio and counted. If more than a quarter of a question's cells are left out, no decision.
 Ratio: geometric mean over cells of candidate / reference. Below 1 the candidate is better.
 Gain: ratio <= 0.95 in time, or <= 0.90 in bytes. Loss: ratio > 1.05, or any cell both 25% and 0.5 ns worse.
 A change to the design in docs/proposals/api/allocation/pool.md
   (`beside`: generation beside the value, one block, per-slot test,
   last freed first, 8-byte IDs) is adopted only with a gain on a target case and no loss on a guard case.
   A tie keeps the simpler design. Among several that pass, the lowest geometric mean of the ratios of
   all its target and guard cases wins; within 2% of it, the one with fewer bytes per live entry.
 Q1 layout      apart_simd, group_simd vs beside.      targets iter, mem_live. guards get, chase, churn, fill
 Q2 holes       beside_bitmap vs beside; apart_bitmap, apart_simd vs apart. targets iter. guard iter_ids;
                also churn and fill for beside_bitmap vs beside, and for apart_bitmap vs apart_simd
 Q3 chunks      beside_chunk256, beside_chunk4k, beside_double vs beside; apart_double_simd vs apart_simd;
                group_double_simd vs group_simd.       targets mem_peak, slowest_insert. guards get, chase, iter, churn
 Q4 reuse       beside_lowest vs beside; apart_lowest_simd vs apart_simd. targets aged_iter, aged_get. guards churn, get
 Q5 4-byte IDs  beside_id4 vs beside on lists of nodes. target node_chase, node_iter. Whatever the result, 512 lives
                per slot and 4 million slots rule it out as the default: a gain only justifies an optional type.
 Q6 dense       replaces stable slots only with a gain on iter and no loss on get or chase. Otherwise report the
                break-even: iterated entries per access above which dense is faster.
 Q7 match once  is justified by speed if rmw_once_opaque gains over rmw_repeat_opaque. rmw_once vs rmw_unchecked
                is the price of the check. Otherwise it is justified by safety alone.
 Baseline       the chosen design must have no loss against slotmap_like on get, chase, iter, churn or fill;
                if it has, the design is not approved until that is explained or fixed.
 Limits: hole patterns are random, one CPU, Copy elements. `iter` reads the first word of each entry.
";

// ================================================================ allocation counting, in its own build
#[cfg(count)]
mod count {
    use std::alloc::{GlobalAlloc, Layout, System};
    use std::sync::atomic::{AtomicUsize, Ordering::Relaxed};
    pub static NOW: AtomicUsize = AtomicUsize::new(0);
    pub static PEAK: AtomicUsize = AtomicUsize::new(0);
    pub static LIVE: AtomicUsize = AtomicUsize::new(0);
    struct Counting;
    fn add(bytes: usize) { PEAK.fetch_max(NOW.fetch_add(bytes, Relaxed) + bytes, Relaxed); }
    unsafe impl GlobalAlloc for Counting {
        unsafe fn alloc(&self, l: Layout) -> *mut u8 {
            add(l.size());
            LIVE.fetch_add(1, Relaxed);
            System.alloc(l)
        }
        unsafe fn dealloc(&self, p: *mut u8, l: Layout) {
            NOW.fetch_sub(l.size(), Relaxed);
            LIVE.fetch_sub(1, Relaxed);
            System.dealloc(p, l)
        }
        // A block that grew in place never existed twice; one that moved did.
        unsafe fn realloc(&self, p: *mut u8, l: Layout, size: usize) -> *mut u8 {
            let q = System.realloc(p, l, size);
            if q == p {
                if size > l.size() { add(size - l.size()) } else { NOW.fetch_sub(l.size() - size, Relaxed); }
            } else {
                add(size);
                NOW.fetch_sub(l.size(), Relaxed);
            }
            q
        }
    }
    #[global_allocator]
    static COUNTING: Counting = Counting;
}

// ================================================================ randomness
struct Random(u64);
impl Random {
    fn next(&mut self) -> u64 {
        self.0 = self.0.wrapping_add(0x9E37_79B9_7F4A_7C15);
        let mut z = self.0;
        z = (z ^ (z >> 30)).wrapping_mul(0xBF58_476D_1CE4_E5B9);
        z = (z ^ (z >> 27)).wrapping_mul(0x94D0_49BB_1331_11EB);
        z ^ (z >> 31)
    }
    fn below(&mut self, n: usize) -> usize { ((u128::from(self.next()) * n as u128) >> 64) as usize }
    fn shuffle<U>(&mut self, items: &mut [U]) {
        for i in (1..items.len()).rev() { items.swap(i, self.below(i + 1)); }
    }
}

// ================================================================ timing
const BIG: usize = 1 << 21;
const SIZES: [usize; 4] = [8, 1024, 32_768, BIG];
const HOLES: [usize; 3] = [0, 50, 95];
/// Accesses per call of a body. Successive calls continue through a longer list.
const SEGMENT: usize = 1 << 12;
/// Shortest list of random accesses, too long for a branch predictor to learn.
const STREAM: usize = 1 << 17;
/// Iteration walks at least this many slots of different pools before it meets the same holes again.
const WALK: usize = 1 << 16;
const SAMPLES: usize = 11;
const SAMPLE_NS: f64 = 3e6;
/// Samples stop early, after at least 5, when a case has used this much time.
const CASE_NS: f64 = 200e6;

struct Cell<'a> { name: &'a str, case: &'a str, elem: usize, n: usize, holes: usize }
struct Timer { filter: Vec<String>, smoke: bool }
impl Timer {
    fn sizes(&self) -> &'static [usize] { if self.smoke { &SIZES[..2] } else { &SIZES } }
    fn want(&self, c: &Cell) -> bool {
        let key = format!("{}/{}/{}/{}/{}", c.name, c.case, c.elem, c.n, c.holes);
        self.filter.iter().all(|part| part.split('|').any(|one| key.contains(one)))
    }
    fn report(&self, c: &Cell, mut results: Vec<f64>) {
        results.sort_by(f64::total_cmp);
        println!("{},{},{},{},{},{:.4},{}", c.name, c.case, c.elem, c.n, c.holes, results[results.len() / 2], results.len());
    }
    fn measure(&self, c: &Cell, units: usize, mut body: impl FnMut()) {
        if !self.want(c) { return; }
        let mut time = |times: usize| {
            let start = Instant::now();
            for _ in 0..times { body(); }
            start.elapsed().as_nanos() as f64
        };
        if self.smoke {
            let one = time(1) / units as f64;
            return self.report(c, vec![one]);
        }
        let mut repeats = 1;
        let mut last = time(1);
        while last < SAMPLE_NS && repeats < 1 << 24 {
            repeats *= 2;
            last = time(repeats);
        }
        let mut spent = 0.0;
        let mut results = Vec::with_capacity(SAMPLES);
        while results.len() < SAMPLES && (results.len() < 5 || spent < CASE_NS) {
            let t = time(repeats);
            spent += t;
            results.push(t / (repeats * units) as f64);
        }
        self.report(c, results);
    }
}

/// Fills a pool to exactly n slots. The IDs come back in random order.
fn build<T: Elem, P: Pool<T>>(n: usize, seed: u64) -> (P, Vec<P::Id>) {
    let mut p = P::new();
    p.reserve(n);
    let mut ids: Vec<P::Id> = (0..n).map(|i| p.insert(T::make(i as u64))).collect();
    Random(seed).shuffle(&mut ids);
    (p, ids)
}
fn keep_of(n: usize, holes: usize) -> usize { (n * (100 - holes) / 100).max(1) }

#[inline(always)]
fn sum_of<T: Elem, P: Pool<T>>(p: &P) -> u64 {
    let mut sum = 0u64;
    p.each(|v| sum = sum.wrapping_add(v.first()));
    sum
}
/// The next SEGMENT entries of a list, starting again at its end.
#[inline(always)]
fn segment<'a, U>(list: &'a [U], at: &mut usize) -> &'a [U] {
    let from = if *at + SEGMENT > list.len() { 0 } else { *at };
    *at = from + SEGMENT;
    &list[from..from + SEGMENT]
}
/// A long random list of `ids`: a permutation when there are many, so that no entry comes back soon.
fn stream<I: Copy>(ids: &[I], seed: u64) -> Vec<I> {
    let mut random = Random(seed);
    if ids.len() >= STREAM {
        let mut list = ids.to_vec();
        random.shuffle(&mut list);
        return list;
    }
    (0..STREAM).map(|_| ids[random.below(ids.len())]).collect()
}

fn iterate<T: Elem, P: Pool<T>>(t: &Timer, name: &str, case: &str, elem: usize, n: usize, holes: usize, sets: &[(P, Vec<P::Id>)]) {
    let live = sets.iter().map(|s| s.0.len()).sum();
    t.measure(&Cell { name, case, elem, n, holes }, live, || {
        let mut sum = 0u64;
        for (p, _) in black_box(sets) { sum = sum.wrapping_add(sum_of(p)); }
        black_box(sum);
    });
}
fn random_get<T: Elem, P: Pool<T>>(t: &Timer, c: &Cell, p: &P, list: &[P::Id]) {
    let mut at = 0;
    t.measure(c, SEGMENT, || {
        let p = black_box(p);
        let mut sum = 0u64;
        for &id in segment(list, &mut at) {
            let Some(v) = p.find(id) else { trap() };
            sum = sum.wrapping_add(v.first());
        }
        black_box(sum);
    });
}
/// Follows IDs stored in the entries, through one cycle over all of them: each access waits for the last.
fn chase<T: Elem, P: Pool<T>>(t: &Timer, c: &Cell, p: &mut P, ids: &[P::Id]) {
    if !t.want(c) { return; }
    for (k, &id) in ids.iter().enumerate() { p.find_mut(id).unwrap().set_link(P::bits(ids[(k + 1) % ids.len()])); }
    let mut at = P::bits(ids[0]);
    let p = &*p;
    t.measure(c, SEGMENT, || {
        let p = black_box(p);
        for _ in 0..SEGMENT {
            let Some(v) = p.find(P::from_bits(at)) else { trap() };
            at = v.link();
        }
        black_box(at);
    });
}

/// Three small writes to one entry. `opaque`: between them something runs that the optimizer cannot see
/// into, as a call would. With one borrow it may touch only the entry; otherwise the whole pool.
fn modes<T: Elem, P: Pool<T>>(t: &Timer, name: &str, n: usize, p: &mut P, list: &[P::Id]) {
    let cell = |case| Cell { name, case, elem: T::BYTES, n, holes: 0 };
    #[inline(always)]
    fn at<T: Elem, P: Pool<T>>(p: &mut P, id: P::Id) -> &mut T { match p.find_mut(id) { Some(v) => v, None => trap() } }
    let mut c = 0;
    t.measure(&cell("rmw_unchecked"), SEGMENT, || {
        let p = black_box(&mut *p);
        for &id in segment(list, &mut c) { let v = unsafe { p.unchecked_mut(id) }; for k in 0..3 { v.bump(k) } }
    });
    t.measure(&cell("rmw_once"), SEGMENT, || {
        let p = black_box(&mut *p);
        for &id in segment(list, &mut c) { let v = at(p, id); for k in 0..3 { v.bump(k) } }
    });
    t.measure(&cell("rmw_repeat"), SEGMENT, || {
        let p = black_box(&mut *p);
        for &id in segment(list, &mut c) {
            if p.find(id).is_none() { trap() }
            for k in 0..3 { at(p, id).bump(k) }
        }
    });
    t.measure(&cell("rmw_once_opaque"), SEGMENT, || {
        let p = black_box(&mut *p);
        for &id in segment(list, &mut c) { let mut v = at(p, id); for k in 0..3 { v.bump(k); v = black_box(v); } }
    });
    t.measure(&cell("rmw_repeat_opaque"), SEGMENT, || {
        let mut p = black_box(&mut *p);
        for &id in segment(list, &mut c) {
            if p.find(id).is_none() { trap() }
            for k in 0..3 { at(p, id).bump(k); p = black_box(p); }
        }
    });
}

/// Entries leave and arrive in batches of up to 64; the number of live entries stays. One unit is one
/// removal and one insertion. IDs are visited in random order.
fn churn<T: Elem, P: Pool<T>>(p: &mut P, ids: &mut [P::Id], at: &mut usize) -> usize {
    let batch = (ids.len() / 2).clamp(1, 64);
    let mut done = 0;
    while done < SEGMENT {
        if *at + batch > ids.len() { *at = 0; }
        let part = &mut ids[*at..*at + batch];
        for &mut id in &mut *part { if p.remove(id).is_none() { trap() } }
        for id in part { *id = p.insert(T::make(*at as u64)); }
        *at += batch;
        done += batch;
    }
    done
}

fn read_cases<T: Elem, P: Pool<T>>(t: &Timer, name: &'static str, cases: u32, n: usize) {
    let elem = T::BYTES;
    let cell = |case, holes| Cell { name, case, elem, n, holes };
    let any = |bit: u32, list: &[&'static str]| {
        cases & bit != 0 && list.iter().any(|&c| HOLES.iter().any(|&h| t.want(&cell(c, h))))
    };
    let iter = any(ITER, &["iter"]);
    let ids_loop = P::IDS && (n == 1024 || n == BIG) && matches!(elem, 4 | 64) && any(IDS, &["iter_ids"]);
    let get = any(GET, &["get", "get_stale", "chase"]);
    let mode = n > 8 && matches!(elem, 16 | 64)
        && any(MODES, &["rmw_once", "rmw_repeat", "rmw_unchecked", "rmw_once_opaque", "rmw_repeat_opaque"]);
    if !(iter || ids_loop || get || mode) { return; }
    let count = if iter || ids_loop { WALK.div_ceil(n) } else { 1 };
    let mut sets: Vec<(P, Vec<P::Id>)> = (0..count).map(|k| build(n, k as u64)).collect();
    if iter { iterate(t, name, "iter", elem, n, 0, &sets); }
    let stale = get && P::STALE && elem == 16 && t.want(&cell("get_stale", 50));
    let mut mixed = Vec::new();
    if get || mode {
        let (p, ids) = &mut sets[0];
        let list = stream(ids, 77);
        if get { random_get(t, &cell("get", 0), p, &list); }
        if mode { modes(t, name, n, p, &list); }
        if get && elem >= 16 { chase(t, &cell("chase", 0), p, ids); }
        if stale { mixed = list; }
    }
    if !(iter || ids_loop || stale) { return; }
    for holes in HOLES {
        let keep = keep_of(n, holes);
        for (p, ids) in &mut sets { for id in ids.drain(keep..) { assert!(p.remove(id).is_some()); } }
        if iter && holes != 0 { iterate(t, name, "iter", elem, n, holes, &sets); }
        if ids_loop {
            let live = sets.iter().map(|s| s.0.len()).sum();
            t.measure(&cell("iter_ids", holes), live, || {
                for (p, _) in black_box(&mut sets) {
                    let mut cursor = 0;
                    while let Some(id) = p.next_id(&mut cursor) {
                        let Some(v) = p.find_mut(id) else { trap() };
                        v.bump(0);
                    }
                }
            });
        }
        if stale && holes == 50 {
            let p = &sets[0].0;
            let mut at = 0;
            t.measure(&cell("get_stale", 50), SEGMENT, || {
                let p = black_box(p);
                let mut sum = 0u64;
                for &id in segment(&mixed, &mut at) { match p.find(id) { Some(v) => sum = sum.wrapping_add(v.first()), None => sum ^= 1 } }
                black_box(sum);
            });
        }
    }
}

fn write_cases<T: Elem, P: Pool<T>>(t: &Timer, name: &'static str, cases: u32, n: usize) {
    let cell = |case, holes| Cell { name, case, elem: T::BYTES, n, holes };
    if cases & CHURN != 0 && matches!(T::BYTES, 4 | 64) {
        for holes in [0, 50] {
            if !t.want(&cell("churn", holes)) { continue; }
            let (mut p, mut ids) = build::<T, P>(n, 5);
            for id in ids.drain(keep_of(n, holes)..) { p.remove(id); }
            // Every batch size here divides SEGMENT, so one call is exactly SEGMENT units.
            let mut at = 0;
            t.measure(&cell("churn", holes), SEGMENT, || { churn(black_box(&mut p), &mut ids, &mut at); });
        }
    }
    // After a peak of n entries only 5% remain, and those are then replaced many times over.
    if cases & AGED != 0 && matches!(T::BYTES, 16 | 64) && (n >= 32_768 || t.smoke && n > 8)
        && (t.want(&cell("aged_iter", 95)) || t.want(&cell("aged_get", 95)))
    {
        let sets: Vec<(P, Vec<P::Id>)> = (0..WALK.div_ceil(n)).map(|k| {
            let (mut p, mut ids) = build::<T, P>(n, k as u64);
            for id in ids.drain(keep_of(n, 95)..) { p.remove(id); }
            let (mut random, mut at, mut done) = (Random(k as u64), 0, 0);
            while done < ids.len() * 8 {
                if done % (ids.len() / 2).max(1) < SEGMENT { random.shuffle(&mut ids); at = 0; }
                done += churn(&mut p, &mut ids, &mut at);
            }
            (p, ids)
        }).collect();
        iterate(t, name, "aged_iter", T::BYTES, n, 95, &sets);
        let list = stream(&sets[0].1, 3);
        random_get(t, &cell("aged_get", 95), &sets[0].0, &list);
    }
    if cases & FILL != 0 {
        for (case, reserved) in [("fill", false), ("fill_reserved", true)] {
            let c = cell(case, 0);
            if n * T::BYTES > 1 << 25 || reserved && (n == 8 || n == BIG || !matches!(T::BYTES, 4 | 64)) || !t.want(&c) { continue; }
            let count = WALK.div_ceil(n);
            let samples = if t.smoke { 1 } else if n == BIG { 5 } else { 11 };
            let mut results = Vec::new();
            for k in 0..samples + 1 {
                let mut made: Vec<P> = (0..count).map(|_| P::new()).collect();
                if reserved { for p in &mut made { p.reserve(n) } }
                let start = Instant::now();
                for p in black_box(&mut made) { for i in 0..n { black_box(p.insert(T::make(i as u64))); } }
                let spent = start.elapsed().as_nanos() as f64;
                if k != 0 { results.push(spent / (count * n) as f64); } // the first is a warm-up
            }
            t.report(&c, results);
        }
    }
    if cases & SLOWEST != 0 && T::BYTES == 16 && (n == BIG || t.smoke) && t.want(&cell("slowest_insert", 0)) {
        let results = (0..if t.smoke { 1 } else { 5 }).map(|_| {
            let mut p = P::new();
            let mut worst = 0.0f64;
            for i in 0..n {
                let start = Instant::now();
                black_box(p.insert(T::make(i as u64)));
                worst = worst.max(start.elapsed().as_nanos() as f64);
            }
            worst
        }).collect();
        t.report(&cell("slowest_insert", 0), results);
    }
}

impl Visitor for Timer {
    fn visit<T: Elem, P: Pool<T>>(&mut self, name: &'static str, cases: u32) {
        for &n in self.sizes() {
            read_cases::<T, P>(self, name, cases, n);
            write_cases::<T, P>(self, name, cases, n);
        }
    }
}
/// Nodes of a doubly linked list. elem is 0, because the size of a node depends on the variant.
struct NodeTimer<'a>(&'a Timer);
impl Visitor for NodeTimer<'_> {
    fn visit<T: Elem, P: Pool<T>>(&mut self, name: &'static str, _: u32) {
        for &n in self.0.sizes() {
            let cell = |case| Cell { name, case, elem: 0, n, holes: 0 };
            if !self.0.want(&cell("node_iter")) && !self.0.want(&cell("node_chase")) { continue; }
            let mut sets: Vec<(P, Vec<P::Id>)> = (0..WALK.div_ceil(n)).map(|k| build(n, k as u64)).collect();
            iterate(self.0, name, "node_iter", 0, n, 0, &sets);
            let (p, ids) = &mut sets[0];
            chase(self.0, &cell("node_chase"), p, ids);
        }
    }
}
fn bench(filter: Option<&str>, smoke: bool) {
    let filter = filter.map_or(Vec::new(), |f| f.split(',').map(str::to_owned).collect());
    let mut t = Timer { filter, smoke };
    variants::<u32, NONE, 1023>(&mut t);
    variants::<[u64; 2], NONE, 1023>(&mut t);
    variants::<[u64; 8], NONE, 1023>(&mut t);
    variants::<[u64; 32], NONE, 1023>(&mut t);
    nodes(&mut NodeTimer(&t));
}

// ================================================================ memory
#[cfg(count)]
mod memory {
    use super::*;
    use count::{LIVE, NOW, PEAK};
    use std::sync::atomic::Ordering::Relaxed;
    struct Meter { t: Timer, node: bool }
    impl Visitor for Meter {
        fn visit<T: Elem, P: Pool<T>>(&mut self, name: &'static str, _: u32) {
            let elem = if self.node { 0 } else { T::BYTES };
            for base in SIZES {
                // Between powers of two: exactly on one, a layout is favoured or not by a slot or two of overhead.
                for n in [base * 5 / 4, base * 3 / 2, base * 7 / 4] {
                    if n * T::BYTES > 256 << 20 || !self.t.want(&Cell { name, case: "mem_", elem, n, holes: 0 }) { continue; }
                    let row = |case: &str, holes: usize, value: f64| println!("{name},{case},{elem},{n},{holes},{value:.4},1");
                    let mut ids: Vec<P::Id> = Vec::with_capacity(n);
                    let before = NOW.load(Relaxed);
                    let blocks = LIVE.load(Relaxed);
                    PEAK.store(before, Relaxed);
                    let mut p = P::new();
                    for i in 0..n { ids.push(p.insert(T::make(i as u64))); }
                    let live = |p: &P| p.len() as f64;
                    row("mem_peak", 0, (PEAK.load(Relaxed) - before) as f64 / live(&p));
                    row("mem_blocks", 0, (LIVE.load(Relaxed) - blocks) as f64 / live(&p));
                    Random(9).shuffle(&mut ids);
                    for holes in HOLES {
                        for id in ids.drain(keep_of(n, holes)..) { p.remove(id); }
                        row("mem_live", holes, (NOW.load(Relaxed) - before) as f64 / live(&p));
                    }
                    drop(p);
                    assert_eq!((NOW.load(Relaxed), LIVE.load(Relaxed)), (before, blocks), "{name} leaks");
                }
            }
            // 1,000 entries, each replaced 1,000 times: slots ever used per live entry, retired ones included.
            if self.node || T::BYTES != 16 || !self.t.want(&Cell { name, case: "mem_slots_after_1000_lives", elem, n: 1000, holes: 0 }) { return; }
            let (mut p, mut ids) = build::<T, P>(1000, 1);
            let mut random = Random(2);
            for _ in 0..1_000_000 {
                let k = random.below(1000);
                p.remove(ids[k]);
                ids[k] = p.insert(T::make(k as u64));
            }
            println!("{name},mem_slots_after_1000_lives,{elem},1000,0,{:.4},1", p.slots() as f64 / 1000.0);
        }
    }
    pub fn run(filter: Option<&str>) {
        let filter = filter.map_or(Vec::new(), |f| f.split(',').map(str::to_owned).collect());
        drop(std::io::stdout().lock()); // allocates its buffer now, not inside the first measurement
        let mut m = Meter { t: Timer { filter, smoke: false }, node: false };
        variants::<u32, NONE, 1023>(&mut m);
        variants::<[u64; 1], NONE, 1023>(&mut m);
        variants::<[u64; 2], NONE, 1023>(&mut m);
        variants::<[u64; 8], NONE, 1023>(&mut m);
        variants::<[u64; 32], NONE, 1023>(&mut m);
        m.node = true;
        nodes(&mut m);
    }
}

// ================================================================ model check
struct Checker { steps: usize, tiny: bool, checked: usize }
fn same<T: Elem, P: Pool<T>>(p: &P, live: &[(P::Id, T)]) {
    assert_eq!(p.len(), live.len());
    for (id, v) in live { assert_eq!(p.find(*id), Some(v)); }
    let mut want: Vec<u64> = live.iter().map(|e| e.1.first()).collect();
    let mut got = Vec::new();
    p.each(|v| { assert!(live.len() > 300 || live.iter().any(|e| e.1 == *v)); got.push(v.first()); });
    want.sort_unstable();
    got.sort_unstable();
    assert_eq!(got, want);
    if P::IDS {
        let mut found = Vec::new();
        let mut cursor = 0;
        while let Some(id) = p.next_id(&mut cursor) { found.push(P::bits(id)); }
        let mut want: Vec<u64> = live.iter().map(|e| P::bits(e.0)).collect();
        found.sort_unstable();
        want.sort_unstable();
        assert_eq!(found, want);
    }
}
impl Visitor for Checker {
    fn visit<T: Elem, P: Pool<T>>(&mut self, name: &'static str, _: u32) {
        for seed in 1..=3 {
            let mut random = Random(seed);
            let mut p = P::new();
            let mut live: Vec<(P::Id, T)> = Vec::new();
            let mut dead: Vec<P::Id> = Vec::new();
            let mut issued = HashSet::new();
            if seed == 3 { p.reserve(100); }
            for step in 0..self.steps {
                // Phases that mostly add, then mostly remove, so that growth and empty pools both occur.
                let adding = step / 700 % 2 == 0;
                let choice = random.below(100);
                if choice < if adding { 55 } else { 25 } {
                    let v = T::make(random.next());
                    let id = p.insert(v);
                    if P::STALE { assert!(issued.insert(P::bits(id)), "{name}: an ID came back"); }
                    live.push((id, v));
                } else if choice < 80 && !live.is_empty() {
                    let (id, v) = live.swap_remove(random.below(live.len()));
                    assert_eq!(p.remove(id), Some(v));
                    dead.push(id);
                } else if choice < 90 && !live.is_empty() {
                    let k = random.below(live.len());
                    let v = T::make(random.next());
                    if choice % 2 == 0 { *p.find_mut(live[k].0).unwrap() = v } else { unsafe { *p.unchecked_mut(live[k].0) = v } }
                    live[k].1 = v;
                } else if P::STALE && !dead.is_empty() {
                    let id = dead[random.below(dead.len())];
                    assert!(p.find(id).is_none() && p.find_mut(id).is_none() && p.remove(id).is_none());
                }
                assert_eq!(p.len(), live.len());
                if step % 97 == 0 { same(&p, &live); }
                if P::IDS && step % 1500 == 1499 { edit_during_ids(&mut p, &mut live, &mut dead, &mut issued, &mut random); same(&p, &live); }
            }
            if P::STALE { for &id in &dead { assert!(p.find(id).is_none()); } }
            // Slots that were ever used are live, free or retired, and free ones are used before new ones.
            let (slots, free) = (p.slots(), p.slots() - p.len() - p.retired());
            for _ in 0..free { let v = T::make(1); let id = p.insert(v); live.push((id, v)); }
            assert_eq!(p.slots(), slots, "{name}: a free slot was not reused");
            same(&p, &live);
            let retires = matches!(name, "slotmap_like" | "slab_like" | "raw_box" | "hashmap_sip" | "hashmap_fast");
            assert_eq!(p.retired() > 0, self.tiny && !retires, "{name}: retired {}", p.retired());
            for (id, v) in live { assert_eq!(p.remove(id), Some(v)); }
            assert_eq!(p.len(), 0);
            same(&p, &[]);
            self.checked += 1;
        }
    }
}
/// `for id in p.ids` while the loop removes the current entry, removes others and inserts.
fn edit_during_ids<T: Elem, P: Pool<T>>(p: &mut P, live: &mut Vec<(P::Id, T)>, dead: &mut Vec<P::Id>, issued: &mut HashSet<u64>, random: &mut Random) {
    let start: Vec<u64> = live.iter().map(|e| P::bits(e.0)).collect();
    let mut seen = HashSet::new();
    let mut cursor = 0;
    let mut budget = 200;
    while let Some(id) = p.next_id(&mut cursor) {
        assert!(seen.insert(P::bits(id)), "an ID was visited twice");
        let k = live.iter().position(|e| e.0 == id).expect("a dead ID was visited");
        assert_eq!(p.find(id), Some(&live[k].1));
        match random.below(4) {
            0 => { live.swap_remove(k); assert!(p.remove(id).is_some()); dead.push(id); }
            1 => { let (other, v) = live.swap_remove(random.below(live.len())); assert_eq!(p.remove(other), Some(v)); dead.push(other); }
            2 if budget > 0 => {
                budget -= 1;
                let v = T::make(random.next());
                let id = p.insert(v);
                if P::STALE { assert!(issued.insert(P::bits(id))); }
                live.push((id, v));
            }
            _ => {}
        }
    }
    // Without generations, an entry added behind the cursor can have the name of one that was there at the start.
    if P::STALE { for (id, _) in live.iter() { let b = P::bits(*id); assert!(seen.contains(&b) || !start.contains(&b), "a live ID was skipped"); } }
}
/// The lowest free slot is the one that is reused, across several levels of the free bitmap.
fn check_lowest() {
    type L = Nex<u32, Block<u32, Beside<u32>>, NoBits, Lowest, Wide<NONE>, TEST>;
    let (mut p, mut ids) = build::<u32, L>(300_000, 4);
    let mut random = Random(6);
    let mut free = std::collections::BTreeSet::new();
    for _ in 0..200_000 {
        if random.below(3) != 0 || free.is_empty() {
            let id = ids.swap_remove(random.below(ids.len()));
            p.remove(id).unwrap();
            free.insert(<Wide<NONE> as Width>::slot(id));
        } else {
            let id = p.insert(0);
            assert_eq!(Some(<Wide<NONE> as Width>::slot(id)), free.pop_first());
            ids.push(id);
        }
    }
}
/// Real 10-bit generations: one slot serves 512 lives and is never used again.
fn check_id4() {
    type S = Nex<u32, Block<u32, Beside<u32>>, NoBits, Lifo, Slim<1023>, TEST>;
    let mut p = S::new();
    let mut issued = HashSet::new();
    for life in 0..2048 {
        assert_eq!((p.slots(), p.retired()), (if life == 0 { 0 } else { (life - 1) / 512 + 1 }, life / 512));
        let id = p.insert(7);
        assert!(issued.insert(id));
        p.remove(id).unwrap();
    }
}
fn check() {
    let mut total = 0;
    for tiny in [true, false] {
        let mut c = Checker { steps: 12_000, tiny, checked: 0 };
        macro_rules! run { ($($t:ty)*) => { $(
            if tiny { variants::<$t, 7, 7>(&mut c) } else { variants::<$t, NONE, 1023>(&mut c) }
        )* }; }
        run!(u32 [u64; 1] [u64; 2] [u64; 8] [u64; 32]);
        if !tiny { nodes(&mut c); }
        total += c.checked;
    }
    check_lowest();
    check_id4();
    println!("model check passed: {total} runs, debug assertions {}", cfg!(debug_assertions));
    assert!(cfg!(debug_assertions), "build the check with -C debug-assertions=on");
}

// ================================================================ the rules, applied
type Table = BTreeMap<(String, String), BTreeMap<String, Vec<f64>>>; // (case, "elem/n/holes") -> impl -> launches
struct Compared { ratio: f64, worst: f64, cells: usize, noisy: usize, bad: bool }
fn middle(v: &[f64]) -> f64 { let mut v = v.to_vec(); v.sort_by(f64::total_cmp); v[v.len() / 2] }
fn compare(table: &Table, case: &str, a: &str, b: &str) -> Option<Compared> {
    let (mut logs, mut worst, mut noisy, mut bad) = (Vec::new(), 0.0f64, 0, false);
    let spread = |v: &[f64]| v.iter().copied().fold(0.0, f64::max) / v.iter().copied().fold(f64::MAX, f64::min);
    for ((_, _), by) in table.iter().filter(|(k, _)| k.0 == case) {
        let (Some(x), Some(y)) = (by.get(a), by.get(b)) else { continue };
        if spread(x) > 1.3 || spread(y) > 1.3 { noisy += 1; continue; }
        let (x, y) = (middle(x), middle(y));
        logs.push((x / y).ln());
        worst = worst.max(x / y);
        bad |= x / y > 1.25 && (x - y > 0.5 || case.starts_with("mem_"));
    }
    if logs.is_empty() && noisy == 0 { return None; }
    let cells = logs.len();
    let ratio = if cells == 0 { f64::NAN } else { (logs.iter().sum::<f64>() / cells as f64).exp() };
    Some(Compared { ratio, worst, cells, noisy, bad })
}
fn decide(path: &str) {
    let mut table = Table::new();
    for line in std::fs::read_to_string(path).unwrap().lines().skip(1) {
        let f: Vec<&str> = line.split(',').collect();
        assert_eq!(f.len(), 8, "bad row: {line}");
        table.entry((f[2].into(), format!("{}/{}/{}", f[3], f[4], f[5]))).or_default()
            .entry(f[1].into()).or_default().push(f[6].parse().unwrap());
    }
    let question = |title: &str, a: &str, b: &str, targets: &[&str], guards: &[&str]| {
        println!("\n{title}: {a} vs {b}");
        let (mut gain, mut loss, mut missing, mut logs) = (false, false, false, Vec::new());
        for (&case, target) in targets.iter().map(|c| (c, true)).chain(guards.iter().map(|c| (c, false))) {
            let Some(c) = compare(&table, case, a, b) else { println!("  {case:<18} no data"); missing = true; continue };
            let limit = if case.starts_with("mem_") { 0.90 } else { 0.95 };
            let undecided = c.noisy * 4 > c.cells + c.noisy;
            let better = !undecided && c.ratio <= limit;
            let worse = !undecided && !target && (c.ratio > 1.05 || c.bad);
            gain |= target && better;
            loss |= worse;
            missing |= undecided;
            logs.push(c.ratio.ln());
            println!("  {case:<18} {} ratio {:.3}, worst cell {:.2}, {} cells, {} noisy{}", if target { "target" } else { "guard " },
                c.ratio, c.worst, c.cells, c.noisy, if undecided { "  TOO NOISY" } else if better { "  gain" } else if worse { "  LOSS" } else { "" });
        }
        let score = (logs.iter().sum::<f64>() / logs.len().max(1) as f64).exp();
        println!("  => {} (score {score:.3})", if missing { "NO DECISION" } else if gain && !loss { "passes" } else { "does not pass" });
    };
    for a in ["apart_simd", "group_simd"] { question("Q1 layout", a, "beside", &["iter", "mem_live"], &["get", "chase", "churn", "fill"]); }
    question("Q2 holes", "beside_bitmap", "beside", &["iter"], &["iter_ids", "churn", "fill"]);
    for a in ["apart_bitmap", "apart_simd"] { question("Q2 holes", a, "apart", &["iter"], &["iter_ids"]); }
    question("Q2 holes", "apart_bitmap", "apart_simd", &["iter"], &["iter_ids", "churn", "fill"]);
    for (a, b) in [("beside_chunk256", "beside"), ("beside_chunk4k", "beside"), ("beside_double", "beside"),
        ("apart_double_simd", "apart_simd"), ("group_double_simd", "group_simd")] {
        let targets: &[&str] = if a.contains("simd") { &["mem_peak"] } else { &["mem_peak", "slowest_insert"] };
        question("Q3 chunks", a, b, targets, &["get", "chase", "iter", "churn"]);
    }
    for (a, b) in [("beside_lowest", "beside"), ("apart_lowest_simd", "apart_simd")] {
        question("Q4 reuse", a, b, &["aged_iter", "aged_get"], &["churn", "get"]);
    }
    question("Q5 4-byte IDs (optional type at most)", "beside_id4", "beside", &["node_chase", "node_iter"], &[]);
    question("Q5 4-byte IDs (optional type at most)", "group_id4_simd", "group_simd", &["node_chase", "node_iter"], &[]);
    question("Q6 dense", "dense", "beside", &["iter"], &["get", "chase"]);
    println!("  break-even, iterated entries per random access (elem/n/holes of the iteration):");
    for ((_, key), by) in table.iter().filter(|(k, _)| k.0 == "iter") {
        let base = format!("{}/0", key.rsplit_once('/').unwrap().0);
        let Some(get) = table.get(&("get".into(), base)) else { continue };
        let value = |m: &BTreeMap<String, Vec<f64>>, i: &str| m.get(i).map(|v| middle(v));
        let (Some(di), Some(bi), Some(dg), Some(bg)) = (value(by, "dense"), value(by, "beside"), value(get, "dense"), value(get, "beside")) else { continue };
        println!("    {key:<16} {}", if di >= bi { "never".into() } else { format!("{:.1}", ((dg - bg) / (bi - di)).max(0.0)) });
    }
    println!("\nQ7 match once");
    for i in ["beside", "apart_simd", "group_simd", "dense", "slotmap_like"] {
        for (a, b) in [("rmw_once_opaque", "rmw_repeat_opaque"), ("rmw_once", "rmw_repeat"), ("rmw_once", "rmw_unchecked")] {
            // One implementation, two cases: put them side by side as if they were two implementations.
            let mut pair = Table::new();
            for (case, side) in [(a, "a"), (b, "b")] {
                for ((_, key), by) in table.iter().filter(|(k, _)| k.0 == case) {
                    if let Some(v) = by.get(i) { pair.entry((String::new(), key.clone())).or_default().insert(side.into(), v.clone()); }
                }
            }
            if let Some(c) = compare(&pair, "", "a", "b") {
                println!("  {i:<14} {a} / {b}: {:.3}, worst {:.2}, {} cells, {} noisy", c.ratio, c.worst, c.cells, c.noisy);
            }
        }
    }
    for a in ["beside", "beside_bitmap", "apart_simd", "group_simd", "beside_double", "apart_double_simd", "group_double_simd", "beside_lowest", "apart_lowest_simd"] {
        question("Baseline (any LOSS blocks approval)", a, "slotmap_like", &[], &["get", "chase", "iter", "churn", "fill"]);
    }
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let second = args.get(1).map(String::as_str);
    match (args.first().map(String::as_str), second) {
        (Some("check"), _) => check(),
        (Some("smoke"), f) => bench(f, true),
        (Some("rules"), _) => print!("{RULES}"),
        #[cfg(not(count))]
        (Some("bench"), f) => bench(f, false),
        #[cfg(count)]
        (Some("memory"), f) => memory::run(f),
        (Some("decide"), Some(path)) => decide(path),
        _ => { eprintln!("usage: pool_bench check | smoke | rules | bench [filter] | memory [filter] | decide <csv>"); std::process::exit(2) }
    }
}
