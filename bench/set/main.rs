// Stand-ins for the proposed Nex Set<K>. No Nex compiler takes part: every variant is Rust.
//
//   setbench check                     compare every variant with std's HashSet, without timing (run checked.exe)
//   setbench mem                       bytes per item, 12 sizes per doubling. Counted, not timed: one launch is enough
//   setbench tune  [launch=0|1|2]      stage 1: load factors and growth step of the dense index, u64
//   setbench bench [launch=] [val=] [oct=] [var=] [case=]     stage 2: the layouts
//   setbench ops   [launch=] [oct=] [var=]                    stage 2: set operations and their strategies, u64
//   setbench tiny  [launch=] [val=] [var=]                    stage 2: 4096 sets of 1 to 32 items
//
// Lists are comma-separated; var matches any part of a name. launch rotates the order of the variants.
// val: u64, u32, str      oct: 64, 1k, 32k, 256k, 2m (three sizes each: 1, 1.26 and 1.59 times)
// case: hit miss half dedup intern build reserve churn drain iterate slowest, and by name only: chain probes
// Output: raw,val,case,octave,n,variant,value and then sum,val,case,octave,variant,geomean,worst,times_control
// Values are ns per operation (per stream item for dedup and intern, per item of the larger set for ops), and ns of one
// insert for slowest. mem_* are requested bytes per item.
//
// ================================================================ DECISION RULES, written before any timing
//
// START is split_12: the Map chosen in ADR 0019 without its values array. Every figure is the median of three launches of
// the geometric mean over the sizes of an octave. The noise N of a case and octave is the largest gap between a
// variant and its twin ("#again") there, and never less than 5%. A difference within N is a tie.
//
//   S  speed: geometric mean of time over START's time, over hit, miss, half, dedup, build, churn and drain, every
//      octave, u64 and u32, each cell alike. Below 1 is faster.
//   M  memory: the same for mem_live from `mem`, octaves 1k to 2m, u64 and u32.
//
// 1. LOAD AND GROWTH (tune; u64; hit, miss, build, churn and mem_live). For each kind of group start at its lowest load
//    and go one step up while the memory saved, in percent, is at least the time lost, in percent, and no single case
//    loses more than 10% + N. Growth step: 150 stays unless 125 or 200 wins by the same exchange. Set the constants
//    below and build again before stage 2.
// 2. DENSE INDEX (bench, mem). A candidate replaces split_12 only if both hold:
//      a. S x M is at most 0.95;
//      b. no case in any octave is slower than split_12 by more than 10% + N, for u64 or u32.
//    Of those that pass, the lowest S x M wins. Within 3% of it, the one with fewer kinds of group wins (split_15 and
//    packed_15 before split_20_15). If none passes, Set uses the Map's index as it is.
// 3. OWN LAYOUT OR A WRAPPER. The chosen set is compared with map_bool. If it is not at least 10% better in S or in M,
//    Set should be Map with an empty value and nothing else, whatever rule 2 says.
// 4. DENSE OR FLAT. Dense is kept unless a flat one (flat_tags or direct, one of them for all types or direct for
//    integers and flat_tags for the rest) is better than the dense winner by 1.5 times in S, or by 1.25 times in S and
//    1.25 times in M together. Below that, `items`, positions, `find_or_add`, insertion order and one layout for Map
//    and Set are worth more. Even above it this is a recommendation to the owner, since the API changes: the loss in
//    iterate and intern is reported next to it.
// 5. UNINDEXED LIMIT (tiny). Per item type, the largest limit L such that at every size up to L, hit, miss and build are
//    no slower than scan_0 (index from the first item) beyond N, or the set takes less memory and the three together
//    are no slower. One limit for all types if the best ones agree within one step; otherwise a limit per item size.
// 6. KEPT HASH (str). Strings keep a 64-bit hash only if build or churn at 32k or 256k is more than 10% + N faster
//    with it; its cost is 8 bytes an item.
// 7. SET OPERATIONS (ops). For each operation, the fastest way in each shape and octave. The rule in the library may use
//    only the two lengths. Take the simplest such rule whose loss against the best way is at most 15% + N in every
//    cell; "compact" and "walk_other" win ties, because compact keeps the order. Asking about 16 items at once is
//    used if it is at least 10% + N faster at 256k and 2m and at most 10% + N slower at 1k and 32k.
// 8. SIGNATURES. remove_all takes a View today, which hides that `other` can be searched. If walking the set and asking
//    `other` beats every way that reads only a view by 2 times in some shape, remove_all should also take a Set.
//    add_all for Copy items is worth its place if "each16" is at least 1.25 times faster than the loop at 2m.
// 9. CLAIMS. Nothing is called faster or slower than Rust within N. hashbrown_aes is the comparison of layouts,
//    hashbrown_sip that of what users get today. Cells where the choice loses more than 10% + N to hashbrown_aes are
//    listed, not averaged away.
//
// What would make this run void: a twin gap over 30% in more than two octave-cases of the same launch, a launch whose S
// for hashbrown_aes differs from the other two by more than 10%, or a failed check.
#![allow(clippy::all)]
mod api;
mod base;
mod direct;
mod flat;
mod mapdense;
mod split;
use api::*;
use base::*;
use direct::Direct;
use flat::Flat;
use split::Split;
use std::collections::HashSet;
use std::hint::black_box;
use std::marker::PhantomData;
use std::sync::atomic::Ordering::Relaxed;
use std::time::Instant;

#[global_allocator]
static HEAP: mem::Counting = mem::Counting;

// ================================================================ variants
const BIG: usize = 256 << 10;
/// Set by rule 1, except L12: START is the Map as chosen, so it keeps 10 although 9 won. Items per group of 12, 15, 15 packed and 20 slots, and the growth step in percent.
const L12: usize = 10;
const L15: usize = 12;
const LP: usize = 12;
const L20: usize = 16;
const STEP: usize = 150;

struct Index<const NARROW: usize, const MID: usize, const PACKED: usize, const WIDE: usize, const SCAN: usize, const GROW: usize, const LOW: bool, C>(PhantomData<C>);
impl<const NARROW: usize, const MID: usize, const PACKED: usize, const WIDE: usize, const SCAN: usize, const GROW: usize, const LOW: bool, C: Keep> split::Policy
    for Index<NARROW, MID, PACKED, WIDE, SCAN, GROW, LOW, C> {
    const NARROW: usize = NARROW;
    const MID: usize = MID;
    const PACKED: usize = PACKED;
    const WIDE: usize = WIDE;
    const SCAN: usize = SCAN;
    const GROW: usize = GROW;
    // The checks use regions, moves between regions and changes of index kind almost at once.
    const REGION: usize = if LOW { 4096 } else { BIG };
    const AHEAD: usize = if LOW { 3 } else { 1024 };
    const EARLY: u32 = if LOW { 9 } else { 0 };
    type Keep = C;
}
struct FlatOf<const SMALL: usize, const GROW: usize, const LOW: bool, C>(PhantomData<C>);
impl<const SMALL: usize, const GROW: usize, const LOW: bool, C: Keep> flat::Policy for FlatOf<SMALL, GROW, LOW, C> {
    const POW2: bool = false;
    const SMALL: usize = SMALL;
    const GROW: usize = GROW;
    const REGION: usize = if LOW { 4096 } else { BIG };
    const AHEAD: usize = if LOW { 3 } else { 1024 };
    type Keep = C;
}
/// The dense set with this index, over an unindexed limit of SCAN items.
type Dense<K, const NARROW: usize, const MID: usize, const PACKED: usize, const SCAN: usize, C> =
    Split<K, Aes, Index<NARROW, MID, PACKED, L12, SCAN, STEP, false, C>>;
type Tuned<const NARROW: usize, const MID: usize, const PACKED: usize, const WIDE: usize, const GROW: usize> =
    Split<u64, Aes, Index<NARROW, MID, PACKED, WIDE, 8, GROW, false, ()>>;
type FlatTags<K, C> = Flat<K, (), Aes, FlatOf<150, 125, false, C>>;

/// `[(name, $f::<K, type> as $F)]` for integer items. The twins stand far from each other.
macro_rules! integer_variants {
    ($f:ident as $F:ty, $K:ty) => { vec![
        ("hashbrown_sip", $f::<$K, Hashbrown<$K, Sip>> as $F),
        ("hashbrown_aes", $f::<$K, Hashbrown<$K, Aes>> as $F),
        ("map_bool", $f::<$K, MapBool<$K, Aes, ()>> as $F),
        ("split_12", $f::<$K, Dense<$K, 0, 0, 0, 8, ()>> as $F),
        ("split_15", $f::<$K, Dense<$K, 0, L15, 0, 8, ()>> as $F),
        ("split_20_15", $f::<$K, Dense<$K, L20, L15, 0, 8, ()>> as $F),
        ("packed_15", $f::<$K, Dense<$K, 0, 0, LP, 8, ()>> as $F),
        ("flat_tags", $f::<$K, FlatTags<$K, ()>> as $F),
        ("hashbrown_aes#again", $f::<$K, Hashbrown<$K, Aes>> as $F),
        ("direct", $f::<$K, Direct<$K, Aes, 125, 0>> as $F),
        ("split_20_15#again", $f::<$K, Dense<$K, L20, L15, 0, 8, ()>> as $F),
    ] };
}
/// A 64-bit hash is stored per item, except in `bare`, so growth and removal read no text.
macro_rules! string_variants {
    ($f:ident as $F:ty) => { vec![
        ("hashbrown_sip", $f::<String, Hashbrown<String, Sip>> as $F),
        ("hashbrown_aes", $f::<String, Hashbrown<String, Aes>> as $F),
        ("map_bool", $f::<String, MapBool<String, Aes, u64>> as $F),
        ("split_12", $f::<String, Dense<String, 0, 0, 0, 8, u64>> as $F),
        ("split_20_15", $f::<String, Dense<String, L20, L15, 0, 8, u64>> as $F),
        ("split_20_15_bare", $f::<String, Dense<String, L20, L15, 0, 8, ()>> as $F),
        ("flat_tags", $f::<String, FlatTags<String, ()>> as $F),
        ("split_20_15#again", $f::<String, Dense<String, L20, L15, 0, 8, u64>> as $F),
    ] };
}
macro_rules! tiny_variants {
    ($f:ident as $F:ty, $K:ty, $C:ty, $($scan:literal $name:literal),*) => { vec![
        ("hashbrown_aes", $f::<$K, Hashbrown<$K, Aes>> as $F),
        ("map_bool", $f::<$K, MapBool<$K, Aes, $C>> as $F),
        ("scan_0", $f::<$K, Dense<$K, L20, L15, 0, 0, $C>> as $F),
        $(($name, $f::<$K, Dense<$K, L20, L15, 0, $scan, $C>> as $F),)*
        ("flat_tags", $f::<$K, FlatTags<$K, ()>> as $F),
        ("scan_0#again", $f::<$K, Dense<$K, L20, L15, 0, 0, $C>> as $F),
    ] };
}
/// Loads and growth steps. The 20-slot group is only in use up to 65,536 items, so it is not timed at 2m.
macro_rules! tune_variants {
    ($f:ident) => { vec![
        ("12@9", $f::<u64, Tuned<0, 0, 0, 9, 150>> as Run),
        ("12@10", $f::<u64, Tuned<0, 0, 0, 10, 150>> as Run),
        ("12@11", $f::<u64, Tuned<0, 0, 0, 11, 150>> as Run),
        ("15@12", $f::<u64, Tuned<0, 12, 0, 10, 150>> as Run),
        ("15@13", $f::<u64, Tuned<0, 13, 0, 10, 150>> as Run),
        ("15@14", $f::<u64, Tuned<0, 14, 0, 10, 150>> as Run),
        ("packed@12", $f::<u64, Tuned<0, 0, 12, 10, 150>> as Run),
        ("packed@13", $f::<u64, Tuned<0, 0, 13, 10, 150>> as Run),
        ("packed@14", $f::<u64, Tuned<0, 0, 14, 10, 150>> as Run),
        ("20@16", $f::<u64, Tuned<16, 13, 0, 10, 150>> as Run),
        ("20@17", $f::<u64, Tuned<17, 13, 0, 10, 150>> as Run),
        ("20@18", $f::<u64, Tuned<18, 13, 0, 10, 150>> as Run),
        ("15@13_grow125", $f::<u64, Tuned<0, 13, 0, 10, 125>> as Run),
        ("15@13_grow200", $f::<u64, Tuned<0, 13, 0, 10, 200>> as Run),
        ("12@10#again", $f::<u64, Tuned<0, 0, 0, 10, 150>> as Run),
    ] };
}

// ================================================================ checks
/// The ids a set should hold, and their order for a set that has positions.
#[derive(Default)]
struct Model { ids: HashSet<u64>, order: Vec<u64> }

fn same<K: Key, T: SetOf<K>>(set: &T, model: &Model) {
    assert_eq!(set.len(), model.ids.len());
    set.verify();
    let mut count = 0;
    set.each(|_| count += 1);
    assert_eq!(count, set.len());
    for &id in &model.ids { assert!(set.has(K::view(&K::make(id)))); }
    if let Some(items) = set.items().filter(|_| T::POSITIONS) {
        assert_eq!(items.len(), model.order.len());
        for (k, &id) in items.iter().zip(&model.order) { assert!(k.borrow() == K::view(&K::make(id))); }
    }
}
/// One set operation in one way against a random other set, with every request for memory failing.
fn check_operation<K: Key, T: SetOf<K>>(set: &mut T, model: &mut Model, domain: u64, seed: u64) {
    let mut other = T::new();
    let mut ids = HashSet::new();
    // From empty to larger than the set, sharing much or little with it.
    let size = [0, model.ids.len() as u64 / 16 + 1, model.ids.len() as u64, domain][(seed % 4) as usize];
    let spread = domain * (1 + seed / 4 % 3);
    for i in 0..size {
        let id = mix(seed ^ i << 20) % spread;
        assert_eq!(other.add(K::view(&K::make(id))).unwrap(), ids.insert(id));
    }
    let pick = (seed / 64) as usize;
    let mut stable = false;
    mem::FAIL.store(1, Relaxed);
    match seed / 16 % 4 {
        0 => {
            for way in 0..T::ALL.len() { assert_eq!(set.contains_all(&other, way), ids.is_subset(&model.ids)); }
            for way in 0..T::ALL.len() { assert!(set.contains_all(set, way)); }
        }
        1 => {
            let way = pick % T::KEEP.len();
            stable = T::KEEP[way] == "compact";
            set.keep_only(&other, way);
            model.ids.retain(|id| ids.contains(id));
        }
        2 => {
            let way = pick % T::REMOVE.len();
            stable = T::REMOVE[way] == "compact";
            set.remove_all(&other, way);
            model.ids.retain(|id| !ids.contains(id));
        }
        _ => {
            mem::FAIL.store(0, Relaxed);
            set.add_all(&other, pick % T::UNION.len()).unwrap();
            model.ids.extend(&ids);
        }
    }
    mem::FAIL.store(0, Relaxed);
    assert_eq!(set.len(), model.ids.len());
    if T::POSITIONS {
        let before = std::mem::take(&mut model.order);
        model.order = vec![u64::MAX; model.ids.len()];
        for &id in &model.ids {
            let p = set.find(K::view(&K::make(id))).expect("present");
            assert_eq!(std::mem::replace(&mut model.order[p], id), u64::MAX, "two items at one position");
        }
        if stable { assert!(before.iter().filter(|id| model.ids.contains(id)).eq(&model.order), "compact changed the order"); }
    }
    same::<K, T>(set, model);
    other.verify();
}
/// Random operations against a model, sizes sweeping up and down, with one allocation in three failing if `fail`.
fn against_model<K: Key, T: SetOf<K>>(ops: usize, domain: u64, fail: bool) {
    let mut set = T::new();
    let mut model = Model::default();
    let mut failures = 0;
    for step in 0..ops {
        let raw = mix(step as u64 ^ domain << 32);
        let id = raw % domain;
        let b = K::make(id);
        let q = K::view(&b);
        let growing = step / (domain as usize * 3) % 2 == 0;
        match (raw >> 60, growing) {
            (0..=8, true) | (0..=3, false) => {
                let known = model.ids.contains(&id);
                // A present item must not ask for memory at all.
                mem::FAIL.store(if known { 1 } else if fail { 3 } else { 0 }, Relaxed);
                let got = if T::POSITIONS && raw >> 59 & 1 == 0 {
                    set.find_or_add(q).map(|p| {
                        if known { assert_eq!(model.order[p], id); } else { assert_eq!(p, model.order.len()); }
                        !known
                    })
                } else { set.add(q) };
                mem::FAIL.store(0, Relaxed);
                match got {
                    Ok(new) => {
                        assert_eq!(new, !known);
                        if new { model.ids.insert(id); if T::POSITIONS { model.order.push(id); } }
                    }
                    Err(Oom) => {
                        failures += 1;
                        assert!(!known && !set.has(q));
                        if failures % 16 == 1 { same::<K, T>(&set, &model); }
                    }
                }
            }
            (9..=10, true) | (4..=11, false) => {
                let at = if T::POSITIONS && model.ids.contains(&id) { set.find(q) } else { None };
                assert_eq!(set.remove(q), model.ids.remove(&id));
                if let Some(p) = at { assert_eq!(model.order.swap_remove(p), id); }
            }
            _ => assert_eq!(set.has(q), model.ids.contains(&id)),
        }
        assert_eq!(set.len(), model.ids.len());
        if step % (ops / 40) == 0 { same::<K, T>(&set, &model); }
        if step % (ops / 60) == 7 { check_operation::<K, T>(&mut set, &mut model, domain, raw >> 8); }
        if step % (ops / 7) == ops / 9 {
            let more = domain as usize / 5 + 1;
            set.reserve(more).unwrap();
            mem::FAIL.store(1, Relaxed);
            // Reserved room takes that many items without a request.
            for i in 0..more as u64 {
                let id = domain * 4 + i;
                let new = model.ids.insert(id);
                assert_eq!(set.add(K::view(&K::make(id))).unwrap(), new);
                if new && T::POSITIONS { model.order.push(id); }
            }
            mem::FAIL.store(0, Relaxed);
            same::<K, T>(&set, &model);
        }
        if step == ops * 2 / 3 {
            set.clear();
            model = Model::default();
            same::<K, T>(&set, &model);
        }
    }
    same::<K, T>(&set, &model);
    // Half of the items are removed here, and the others by dropping the set.
    for id in 0..domain / 2 { assert_eq!(set.remove(K::view(&K::make(id))), model.ids.remove(&id)); }
    set.verify();
}
type Check = fn(&str, bool);
fn checked<K: Key, T: SetOf<K>>(name: &str, good: bool) {
    let before = mem::live();
    if good {
        for domain in [3, 6, 12, 20, 60, 512, 7000] { against_model::<K, T>(40_000, domain, true); }
        against_model::<K, T>(400_000, 40_000, true);
    } else { for domain in [10, 60, 400] { against_model::<K, T>(12_000, domain, true); } }
    assert_eq!(mem::live(), before, "leak or double count in {name}");
    eprintln!("ok {name}");
}
/// Past 65,536 items the index changes kind at the real limit.
fn checked_large<K: Key, T: SetOf<K>>(name: &str) {
    against_model::<K, T>(700_000, 150_000, true);
    eprintln!("ok {name}, large");
}
fn check() {
    eprintln!("-- as timed");
    for (name, f) in integer_variants!(checked as Check, u64) { f(name, true); }
    for (name, f) in integer_variants!(checked as Check, u32) { f(name, true); }
    for (name, f) in string_variants!(checked as Check) { f(name, true); }
    for (name, f) in tiny_variants!(checked as Check, u64, (), 4 "scan_4", 16 "scan_16", 32 "scan_32") { f(name, true); }
    for (name, f) in tiny_variants!(checked as Check, u32, (), 16 "scan_16", 32 "scan_32") { f(name, true); }
    for (name, f) in tiny_variants!(checked as Check, String, u64, 4 "scan_4", 16 "scan_16") { f(name, true); }
    checked_large::<u64, Dense<u64, L20, L15, 0, 8, ()>>("split_20_15");
    checked_large::<u32, Dense<u32, L20, L15, 0, 8, ()>>("split_20_15 u32");
    checked_large::<String, Dense<String, L20, L15, 0, 8, u64>>("split_20_15 str");
    checked_large::<u64, Dense<u64, 0, 0, LP, 8, ()>>("packed_15");
    checked_large::<u64, Direct<u64, Aes, 125, 0>>("direct");
    checked_large::<u32, Direct<u32, Aes, 125, 0>>("direct u32");

    // The same code with limits so low that regions, moves between regions and changes of index kind happen at once,
    // under good hashes and under hashes that collide.
    macro_rules! hard {
        ($good:expr, $K:ty, $H:ty, $C:ty) => {{
            type K = $K; type H = $H; type C = $C;
            let g = $good;
            checked::<K, Split<K, H, Index<0, 0, 0, 10, 8, 150, true, C>>>("12", g);
            checked::<K, Split<K, H, Index<0, 0, 0, 11, 0, 125, true, C>>>("12@11", g);
            checked::<K, Split<K, H, Index<0, 14, 0, 10, 8, 150, true, C>>>("15@14", g);
            checked::<K, Split<K, H, Index<17, 0, 0, 10, 8, 150, true, C>>>("20, 12", g);
            checked::<K, Split<K, H, Index<17, 13, 0, 10, 8, 150, true, C>>>("20, 15, 12", g);
            checked::<K, Split<K, H, Index<18, 14, 0, 11, 16, 200, true, C>>>("20@18, 15@14, 12@11", g);
            checked::<K, Split<K, H, Index<0, 0, 13, 10, 8, 150, true, C>>>("packed", g);
            checked::<K, Split<K, H, Index<17, 0, 14, 10, 0, 125, true, C>>>("20, packed@14", g);
            checked::<K, Flat<K, (), H, FlatOf<150, 125, true, C>>>("flat tags", g);
        }};
    }
    macro_rules! hard_direct { ($good:expr, $K:ty, $H:ty) => {
        checked::<$K, Direct<$K, $H, 125, 0, true>>("direct", $good);
        checked::<$K, Direct<$K, $H, 150, 1, true>>("direct, load less", $good);
    }; }
    eprintln!("-- low limits");
    hard!(true, u64, Aes, ());
    hard!(true, u32, Fold, u64);
    hard!(true, String, Aes, ());
    hard!(true, String, Fold, u64);
    hard_direct!(true, u64, Aes);
    hard_direct!(true, u32, Aes);
    eprintln!("-- colliding hashes: 1, 3 and 40 values, and all ones");
    hard!(false, u64, Bad<1>, ());
    hard!(false, u64, Bad<3>, u64);
    hard!(false, u32, Bad<40>, ());
    hard!(false, u64, Bad<0>, ());
    hard!(false, String, Bad<3>, u64);
    hard_direct!(false, u64, Bad<1>);
    hard_direct!(false, u64, Bad<3>);
    hard_direct!(false, u32, Bad<40>);
    hard_direct!(false, u32, Bad<0>);
    eprintln!("all checks passed");
}

// ================================================================ timing
#[derive(Default)]
struct Options { val: Vec<String>, oct: Vec<String>, var: Vec<String>, case: Vec<String>, launch: usize }
impl Options {
    fn parse(args: &[String]) -> (Self, usize) {
        let (mut o, mut cpu) = (Self::default(), 4);
        for a in args {
            let (k, v) = a.split_once('=').expect("name=value");
            let list = v.split(',').map(str::to_owned).collect();
            match k { "val" => o.val = list, "oct" => o.oct = list, "var" => o.var = list, "case" => o.case = list,
                "cpu" => cpu = v.parse().unwrap(), "launch" => o.launch = v.parse().unwrap(),
                _ => panic!("val, oct, var, case, launch or cpu") }
        }
        (o, cpu)
    }
    fn case(&self, name: &str) -> bool {
        if self.case.is_empty() { name != "probes" && name != "chain" } else { self.case.iter().any(|c| c == name) }
    }
    /// The variants asked for, starting a third of the list later in each launch, so that no variant always
    /// has the same place in a run.
    fn order(&self, mut list: Vec<(&'static str, Run)>) -> Vec<(&'static str, Run)> {
        list.retain(|(name, _)| self.var.is_empty() || self.var.iter().any(|x| name.contains(x.as_str())));
        let n = list.len();
        if n > 0 { list.rotate_left(self.launch * n.div_ceil(3) % n); }
        list
    }
}
fn wanted(list: &[String], name: &str) -> bool { list.is_empty() || list.iter().any(|x| x == name) }

struct Row { group: String, name: String, value: f64 }
#[derive(Default)]
struct Out(Vec<Row>);
impl Out {
    fn add(&mut self, val: &str, case: &str, oct: &str, n: usize, name: &str, value: f64) {
        println!("raw,{val},{case},{oct},{n},{name},{value:.4}");
        self.0.push(Row { group: format!("{val},{case},{oct}"), name: name.to_owned(), value });
    }
    fn summary(&self) {
        let mut groups: Vec<&str> = Vec::new();
        for r in &self.0 { if !groups.contains(&r.group.as_str()) { groups.push(&r.group); } }
        for g in groups {
            let mut names: Vec<&str> = Vec::new();
            for r in self.0.iter().filter(|r| r.group == g) { if !names.contains(&r.name.as_str()) { names.push(&r.name); } }
            names.sort();
            let stats = |name: &str| {
                let v: Vec<f64> = self.0.iter().filter(|r| r.group == g && r.name == name).map(|r| r.value).collect();
                ((v.iter().map(|x| x.ln()).sum::<f64>() / v.len() as f64).exp(), v.iter().cloned().fold(0.0, f64::max))
            };
            let control = ["split_12", "12@10", "scan_0"].iter().find(|c| names.contains(c)).map_or(f64::NAN, |c| stats(c).0);
            for name in names {
                let (mean, worst) = stats(name);
                println!("sum,{g},{name},{mean:.4},{worst:.4},{:.3}", mean / control);
            }
        }
    }
}

/// Lookup choices made in registers: no arrays of items to read back, and no fixed sequence to learn.
struct Gen(u64);
impl Gen {
    /// A number below `n`, by multiply and shift.
    #[inline(always)]
    fn below(&mut self, n: u64) -> u64 {
        self.0 = self.0.wrapping_mul(0x5851_F42D_4C95_7F2D).wrapping_add(0x1405_7B7E_F767_814F);
        ((self.0 as u128 * n as u128) >> 64) as u64
    }
}
/// Every number below `n` once, by steps of a constant that has no factor in common with `n`.
struct Walk { n: u64, step: u64, at: u64 }
impl Walk {
    fn new(n: u64, round: u64) -> Self {
        fn gcd(a: u64, b: u64) -> u64 { if b == 0 { a } else { gcd(b, a % b) } }
        let share = [0.6180, 0.7549, 0.5698, 0.4142, 0.7321][(round % 5) as usize];
        let mut step = ((n as f64 * share) as u64).max(1);
        while gcd(step, n) != 1 { step += 1; }
        Self { n, step, at: round % n }
    }
    #[inline(always)]
    fn next(&mut self) -> u64 {
        let at = self.at;
        self.at += self.step;
        if self.at >= self.n { self.at -= self.n; }
        at
    }
}
/// Ids live now: a full turn of `n` ids, of which the current round has replaced `done`.
struct Churn { base: u64, done: u64, round: u64, out: Walk }
impl Churn {
    #[inline(always)]
    fn step<K: Key, T: SetOf<K>>(&mut self, m: &mut T) -> bool {
        let n = self.out.n;
        let gone = K::make(self.base + self.out.next());
        let there = m.remove(K::view(&gone));
        let b = K::make(self.base + n + self.done);
        let new = matches!(m.add(K::view(&b)), Ok(true));
        self.done += 1;
        if self.done == n {
            self.base += n;
            self.done = 0;
            self.round += 1;
            self.out = Walk::new(n, self.round);
        }
        there && new
    }
}

fn median(mut v: Vec<f64>) -> f64 { v.sort_by(f64::total_cmp); v[v.len() / 2] }
/// Median ns of one of the `ops` operations in `body`, over samples of at least 3 ms.
fn timed(samples: usize, ops: usize, mut body: impl FnMut()) -> f64 {
    let mut time = |times: usize| {
        let start = Instant::now();
        for _ in 0..times { body(); }
        start.elapsed().as_nanos() as f64 / times as f64
    };
    let mut times = 1;
    while time(times) * (times as f64) < 3e6 { times *= 2; }
    median((0..samples).map(|_| time(times) / ops as f64).collect())
}
fn ns_per_tick() -> f64 {
    let (start, t) = (Instant::now(), unsafe { std::arch::x86_64::_rdtsc() });
    while start.elapsed().as_millis() < 30 {}
    start.elapsed().as_nanos() as f64 / (unsafe { std::arch::x86_64::_rdtsc() } - t) as f64
}
/// Ids from here on are never added. Below 2^32, for u32 items.
const ABSENT: u64 = 3 << 30;

fn add_ids<K: Key, T: SetOf<K>>(m: &mut T, ids: impl Iterator<Item = u64>) {
    for id in ids {
        let b = K::make(id);
        if m.add(K::view(&b)).is_err() { panic!("out of memory"); }
    }
}

type Run = fn(&Options, &mut Out, &str, &str, usize, &'static str);
fn run<K: Key, T: SetOf<K>>(o: &Options, out: &mut Out, val: &str, oct: &str, n: usize, name: &'static str) {
    let samples = if n >= 1 << 20 { 3 } else { 5 };
    let ops = n.clamp(4096, 1 << 20);
    // Kept aside until the end: the rows use the allocator that is being counted.
    let mut rows: Vec<(&'static str, f64)> = Vec::with_capacity(32);
    let mut row = |case: &'static str, value: f64| rows.push((case, value));
    let text = val == "str";

    let before = mem::live();
    let mut m = T::new();
    add_ids(&mut m, 0..n as u64);
    if o.case("probes") && let Some((hit, miss)) = m.probes() { row("probes_hit", hit); row("probes_miss", miss); }

    let mut g = Gen(mix(n as u64));
    if o.case("hit") {
        row("hit", timed(samples, ops, || {
            let mut found = 0;
            for _ in 0..ops { let b = K::make(g.below(n as u64)); found += m.has(K::view(&b)) as usize; }
            assert!(found == ops);
        }));
    }
    if o.case("miss") {
        row("miss", timed(samples, ops, || {
            let mut found = 0;
            for _ in 0..ops { let b = K::make(ABSENT + g.below(n as u64)); found += m.has(K::view(&b)) as usize; }
            assert!(found == 0);
        }));
    }
    if o.case("half") {
        // Half of the answers are yes, in no order a predictor can learn, and the program branches on them.
        row("half", timed(samples, ops, || {
            let mut sum = 0u64;
            for _ in 0..ops {
                let i = g.below(2 * n as u64);
                let b = K::make(i);
                if m.has(K::view(&b)) { sum = black_box(sum.wrapping_add(i)); }
            }
            black_box(sum);
        }));
    }
    if o.case("chain") {
        // Each item depends on the answer before, so nothing overlaps.
        let (few, zero) = (ops / 4, black_box(0u64));
        row("chain", timed(samples, few, || {
            for _ in 0..few {
                let b = K::make(g.below(n as u64));
                g.0 ^= m.has(K::view(&b)) as u64 & zero;
            }
        }));
        black_box(g.0);
    }
    if o.case("iterate") {
        row("iterate", timed(samples, n, || {
            let mut sum = 0u64;
            black_box(&m).each(|k| sum = sum.wrapping_add(k.word()));
            black_box(sum);
        }));
    }
    if o.case("churn") {
        let mut c = Churn { base: 0, done: 0, round: 0, out: Walk::new(n as u64, 0) };
        let turns = if n >= 1 << 20 { 2 } else { 4 };
        for _ in 0..turns * n { assert!(c.step::<K, T>(&mut m)); }
        row("churn", timed(samples, ops, || {
            let mut ok = true;
            for _ in 0..ops { ok &= c.step::<K, T>(&mut m); }
            assert!(ok);
        }));
        assert_eq!(m.len(), n);
        row("mem_churned", (mem::live() - before) as f64 / n as f64);
    }
    drop(m);

    let rounds = (100_000 / n).max(1);
    if o.case("build") || o.case("drain") {
        let (mut builds, mut drains) = (Vec::new(), Vec::new());
        for s in 0..samples {
            let (mut build, mut drain) = (0, 0);
            for _ in 0..rounds {
                let start = Instant::now();
                let mut m = T::new();
                add_ids(&mut m, 0..n as u64);
                build += start.elapsed().as_nanos();
                if o.case("drain") {
                    let mut w = Walk::new(n as u64, s as u64);
                    let start = Instant::now();
                    let mut ok = true;
                    for _ in 0..n { let b = K::make(w.next()); ok &= m.remove(K::view(&b)); }
                    drain += start.elapsed().as_nanos();
                    assert!(ok && m.len() == 0);
                }
            }
            builds.push(build as f64 / (rounds * n) as f64);
            drains.push(drain as f64 / (rounds * n) as f64);
        }
        if o.case("build") { row("build", median(builds)); }
        if o.case("drain") { row("drain", median(drains)); }
    }
    if o.case("reserve") {
        row("reserve", median((0..samples).map(|_| {
            let mut time = 0;
            for _ in 0..rounds {
                let start = Instant::now();
                let mut m = T::new();
                m.reserve(n).unwrap();
                add_ids(&mut m, 0..n as u64);
                time += start.elapsed().as_nanos();
            }
            time as f64 / (rounds * n) as f64
        }).collect()));
    }
    // A stream from which an empty set takes each distinct item once: 8 draws per id, 4 for the largest.
    let stream = n * if n >= 1 << 20 { 4 } else { 8 };
    let rounds = (100_000 / stream).max(1);
    if o.case("dedup") && !text {
        row("dedup", median((0..samples).map(|_| {
            let mut time = 0;
            for _ in 0..rounds {
                let start = Instant::now();
                let (mut m, mut new) = (T::new(), 0);
                for _ in 0..stream { let b = K::make(g.below(n as u64)); new += matches!(m.add(K::view(&b)), Ok(true)) as usize; }
                time += start.elapsed().as_nanos();
                assert!(new == m.len());
            }
            time as f64 / (rounds * stream) as f64
        }).collect()));
    }
    if o.case("intern") && text {
        // Words are skewed as in text: low ids come far more often than high ones.
        row("intern", median((0..samples).map(|_| {
            let mut time = 0;
            for _ in 0..rounds {
                let start = Instant::now();
                let (mut ids, mut last, mut sum) = (T::Ids::new(), 0, 0usize);
                for _ in 0..stream {
                    let most = g.below(n as u64) + 1;
                    let b = K::make(g.below(most));
                    let Ok(id) = ids.id(K::view(&b)) else { panic!("out of memory") };
                    last = id.max(last);
                    sum = sum.wrapping_add(id);
                }
                time += start.elapsed().as_nanos();
                black_box(sum);
                assert!(last < n);
            }
            time as f64 / (rounds * stream) as f64
        }).collect()));
    }
    if o.case("slowest") {
        // The least of the maxima of several builds, since an interrupt also makes an insert slow.
        let scale = ns_per_tick();
        let worst = (0..samples).map(|_| {
            let mut m = T::new();
            let mut worst = 0;
            for i in 0..n as u64 {
                let b = K::make(i);
                let start = unsafe { std::arch::x86_64::_rdtsc() };
                let ok = m.add(K::view(&b)).is_ok();
                worst = worst.max(unsafe { std::arch::x86_64::_rdtsc() } - start);
                assert!(ok);
            }
            worst
        }).min().unwrap();
        row("slowest", worst as f64 * scale);
    }
    assert_eq!(mem::live(), before, "leak in {name}");
    for (case, value) in rows { out.add(val, case, oct, n, name, value); }
}

/// Bytes only.
fn memory<K: Key, T: SetOf<K>>(_: &Options, out: &mut Out, val: &str, oct: &str, n: usize, name: &'static str) {
    let before = mem::live();
    mem::reset_peak();
    let mut m = T::new();
    add_ids(&mut m, 0..n as u64);
    let (live, peak) = (mem::live() - before, mem::peak() - before);
    drop(m);
    // Strings own 21 more bytes each, in every variant alike. They are counted.
    out.add(val, "mem_live", oct, n, name, live as f64 / n as f64);
    out.add(val, "mem_peak", oct, n, name, peak as f64 / n as f64);
    if n == 1024 { out.add(val, "header", oct, n, name, size_of::<T>() as f64); }
}

/// Set operations, every way a variant has, on sets of equal size and with one side 16 times smaller. `n` is the
/// size of the larger one, and times are per item of it.
fn operations<K: Key, T: SetOf<K>>(_: &Options, out: &mut Out, val: &str, oct: &str, n: usize, name: &'static str) {
    let few = n / 16;
    // (shape, items here, items in other, items in both)
    let equal = [("equal_5%", n, n, n / 20), ("equal_50%", n, n, n / 2), ("equal_95%", n, n, n - n / 20)];
    let uneven = [("small_other", n, few, few / 2), ("small_self", few, n, few / 2)];
    let samples = if n >= 1 << 20 { 3 } else { 5 };
    let copies = (50_000 / n).max(1);
    // An eighth more room than needed, so that no variant is measured exactly full.
    let build = |ids: &mut dyn Iterator<Item = u64>, len: usize| {
        let mut m = T::new();
        m.reserve(len + len / 8).unwrap();
        add_ids(&mut m, ids);
        assert_eq!(m.len(), len);
        m
    };
    // The shared items are spread over both sets.
    let make_other = |here: usize, len: usize, both: usize| {
        let (mut order, mut shared) = (Walk::new(len as u64, 1), Walk::new(here as u64, 2));
        build(&mut (0..len).map(|_| { let t = order.next(); if t < both as u64 { shared.next() } else { here as u64 + t } }), len)
    };

    for (shape, len) in [("equal_100%", n), ("small_other", few)] {
        let (set, other) = (build(&mut (0..n as u64), n), make_other(n, len, len));
        for (way, label) in T::ALL.iter().enumerate() {
            let t = timed(samples, n, || assert!(set.contains_all(&other, way)));
            out.add(val, &format!("contains_all {shape}"), oct, n, &format!("{name}/{label}"), t);
        }
    }
    let mut go = |op: &str, ways: &[&str], shapes: &[(&str, usize, usize, usize)], after: fn(usize, usize, usize) -> usize, act: fn(&mut T, &T, usize)| {
        for &(shape, here, there, both) in shapes {
            let other = make_other(here, there, both);
            for (way, label) in ways.iter().enumerate() {
                let t = median((0..samples).map(|_| {
                    let mut sets: Vec<T> = (0..copies).map(|_| build(&mut (0..here as u64), here)).collect();
                    let start = Instant::now();
                    for s in &mut sets { act(s, &other, way); }
                    let t = start.elapsed().as_nanos() as f64;
                    for s in &sets { assert_eq!(s.len(), after(here, there, both)); }
                    t / (copies * n) as f64
                }).collect());
                out.add(val, &format!("{op} {shape}"), oct, n, &format!("{name}/{label}"), t);
            }
        }
    };
    let all = [&equal[..], &uneven[..]].concat();
    go("keep_only", T::KEEP, &all, |_, _, both| both, |s, o, way| s.keep_only(o, way));
    go("remove_all", T::REMOVE, &all, |here, _, both| here - both, |s, o, way| s.remove_all(o, way));
    let some = [&equal[1..2], &uneven[..]].concat();
    go("add_all", T::UNION, &some, |here, there, both| here + there - both, |s, o, way| s.add_all(o, way).unwrap());
}

/// Many small sets, visited at random: what a set field in every object costs.
fn tiny<K: Key, T: SetOf<K>>(_: &Options, out: &mut Out, val: &str, _: &str, n: usize, name: &'static str) {
    const SETS: usize = 4096;
    let oct = format!("tiny{n}");
    let mut row = |case: &str, value: f64| out.add(val, case, &oct, n, name, value);
    let build = || -> Vec<T> {
        (0..SETS as u64).map(|i| {
            let mut m = T::new();
            add_ids(&mut m, i * 64..i * 64 + n as u64);
            m
        }).collect()
    };
    let before = mem::live();
    let sets = build();
    // The vector holds the headers. The allocator's own 16 or so bytes per block are not counted.
    let bytes = (mem::live() - before) as f64 / SETS as f64;
    row("mem_per_set", bytes);
    let ops = 1 << 16;
    let mut g = Gen(mix(n as u64));
    for (case, first) in [("hit", 0u64), ("miss", 32)] {
        row(case, timed(5, ops, || {
            let mut found = 0;
            for _ in 0..ops {
                let r = g.below((SETS * n) as u64) as usize;
                // One division by a value the compiler cannot see, the same for every variant.
                let (i, j) = (r / n, r % n);
                let b = K::make((i * 64 + j) as u64 + first);
                found += sets[i].has(K::view(&b)) as usize;
            }
            assert!(found == if first == 0 { ops } else { 0 });
        }));
    }
    drop(sets);
    row("build", median((0..5).map(|_| {
        let start = Instant::now();
        let sets = build();
        let t = start.elapsed().as_nanos() as f64;
        black_box(&sets);
        t / (SETS * n) as f64
    }).collect()));
}

fn pin(cpu: usize) {
    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn GetCurrentProcess() -> isize;
        fn SetProcessAffinityMask(p: isize, mask: usize) -> i32;
    }
    assert!(unsafe { SetProcessAffinityMask(GetCurrentProcess(), 1 << cpu) } != 0);
}

const OCTAVES: [(&str, usize); 5] = [("64", 1 << 6), ("1k", 1 << 10), ("32k", 1 << 15), ("256k", 1 << 18), ("2m", 1 << 21)];
fn sizes(base: usize, steps: usize) -> impl Iterator<Item = usize> {
    (0..steps).map(move |i| (base as f64 * 2f64.powf(i as f64 / steps as f64)) as usize)
}

fn main() {
    assert!(is_x86_feature_detected!("aes") && is_x86_feature_detected!("avx2"));
    start();
    let args: Vec<String> = std::env::args().skip(1).collect();
    let mode = args.first().map(String::as_str);
    let (o, cpu) = Options::parse(args.get(1..).unwrap_or(&[]));
    if mode == Some("check") { return check(); }
    pin(cpu);
    let mut out = Out::default();
    let begun = Instant::now();
    let done = |what: &str| eprintln!("{what} done at {:.0} s", begun.elapsed().as_secs_f64());
    match mode {
        Some("mem") => {
            for val in ["u64", "u32", "str", "tune"] {
                if !wanted(&o.val, val) { continue; }
                let mut list = o.order(match val {
                    "u64" => integer_variants!(memory as Run, u64),
                    "u32" => integer_variants!(memory as Run, u32),
                    "str" => string_variants!(memory as Run),
                    _ => tune_variants!(memory),
                });
                list.retain(|(name, _)| !name.ends_with("#again"));
                for (oct, base) in OCTAVES {
                    if !wanted(&o.oct, oct) || (val == "str" && oct == "2m" && o.oct.is_empty()) { continue; }
                    for n in sizes(base, 12) { for &(name, f) in &list { f(&o, &mut out, val, oct, n, name); } }
                    done(&format!("mem {val} {oct}"));
                }
            }
        }
        Some("tune") => {
            let o = Options { case: ["hit", "miss", "build", "churn"].map(str::to_owned).to_vec(), ..o };
            for (oct, base) in OCTAVES {
                if !["1k", "32k", "2m"].contains(&oct) || !wanted(&o.oct, oct) { continue; }
                for n in sizes(base, if oct == "2m" { 2 } else { 3 }) {
                    for (name, f) in o.order(tune_variants!(run)) {
                        if oct == "2m" && name.starts_with("20@") { continue; }
                        f(&o, &mut out, "tune", oct, n, name);
                    }
                    done(&format!("tune {oct} {n}"));
                }
            }
        }
        Some("bench") => {
            for val in ["u64", "u32", "str"] {
                if !wanted(&o.val, val) { continue; }
                let list = o.order(match val { "u64" => integer_variants!(run as Run, u64), "u32" => integer_variants!(run as Run, u32), _ => string_variants!(run as Run) });
                for (oct, base) in OCTAVES {
                    // Two million strings, and u32 at a size its neighbours cover, only when asked for.
                    let extra = val == "str" && oct == "2m" || val == "u32" && oct == "256k";
                    if !wanted(&o.oct, oct) || (extra && o.oct.is_empty()) { continue; }
                    for n in sizes(base, if oct == "256k" { 2 } else { 3 }) {
                        for &(name, f) in &list { f(&o, &mut out, val, oct, n, name); }
                        done(&format!("{val} {oct} {n}"));
                    }
                }
            }
        }
        Some("ops") => {
            let mut list = integer_variants!(operations as Run, u64);
            if o.var.is_empty() {
                list.retain(|(name, _)| ["hashbrown_aes", "split_20_15", "flat_tags", "direct", "split_20_15#again"].contains(name));
            }
            let list = o.order(list);
            for (oct, base) in OCTAVES {
                if oct == "64" && o.oct.is_empty() || !wanted(&o.oct, oct) { continue; }
                let n = (base as f64 * 1.26) as usize;
                for &(name, f) in &list { f(&o, &mut out, "u64", oct, n, name); }
                done(&format!("ops {oct}"));
            }
        }
        Some("tiny") => {
            for val in ["u64", "u32", "str"] {
                if !wanted(&o.val, val) { continue; }
                let list = o.order(match val {
                    "u64" => {
                        let mut v = tiny_variants!(tiny as Run, u64, (), 4 "scan_4", 8 "scan_8", 16 "scan_16", 32 "scan_32");
                        v.push(("direct", tiny::<u64, Direct<u64, Aes, 125, 0>> as Run));
                        v
                    }
                    "u32" => {
                        let mut v = tiny_variants!(tiny as Run, u32, (), 8 "scan_8", 16 "scan_16", 32 "scan_32");
                        v.push(("direct", tiny::<u32, Direct<u32, Aes, 125, 0>> as Run));
                        v
                    }
                    _ => tiny_variants!(tiny as Run, String, u64, 4 "scan_4", 8 "scan_8", 16 "scan_16"),
                });
                for n in [1usize, 2, 4, 6, 8, 10, 12, 16, 20, 24, 32] {
                    for &(name, f) in &list { f(&o, &mut out, val, "tiny", n, name); }
                }
                done(&format!("tiny {val}"));
            }
        }
        _ => panic!("check, mem, tune, bench, ops or tiny"),
    }
    out.summary();
}
