// Stand-ins for a redesigned Nex Map<K, V>. No Nex compiler takes part.
//
//   mapv2 check                         compare every variant with std's HashMap, without timing
//   mapv2 bench [val=] [oct=] [var=] [case=]     each a comma-separated list; var matches any part of a name
//   mapv2 tiny  [var=]
//
// val: u64, v64 (64-byte values), str (String keys)       oct: 1k, 32k, 256k, 2m
// case: mem, build, reserve, slowest, hit, hit16, miss, half, chain, iterate, churn, drain. probes only by name.
// Output: raw,val,case,octave,n,variant,value and then sum,val,case,octave,variant,geomean,worst,times_hashbrown
// Values are ns per operation. `slowest` is the ns of one insert. mem_* are requested bytes per entry.
#![allow(clippy::all)]
mod base;
mod dense;
mod flat;
use base::*;
use dense::Dense;
use flat::{Flat, Sharded};
use std::collections::HashMap;
use std::hint::black_box;
use std::marker::PhantomData;
use std::sync::atomic::Ordering::Relaxed;
use std::time::Instant;

#[global_allocator]
static HEAP: mem::Counting = mem::Counting;

// ================================================================ variants
const NEVER: usize = usize::MAX;
const BIG: usize = 256 << 10;

struct FlatOf<const POW2: bool, const SMALL: usize, const GROW: usize, const REGION: usize, const AHEAD: usize, const NEAR: bool, const HINT: bool, C>(PhantomData<C>);
impl<const POW2: bool, const SMALL: usize, const GROW: usize, const REGION: usize, const AHEAD: usize, const NEAR: bool, const HINT: bool, C: Keep> flat::Policy
    for FlatOf<POW2, SMALL, GROW, REGION, AHEAD, NEAR, HINT, C> {
    const POW2: bool = POW2;
    const SMALL: usize = SMALL;
    const GROW: usize = GROW;
    const REGION: usize = REGION;
    const AHEAD: usize = AHEAD;
    const NEAR: bool = NEAR;
    const HINT: bool = HINT;
    type Keep = C;
}
struct DenseOf<const WIDE: bool, const PAIRS: bool, const GROW: usize, const REGION: usize, const AHEAD: usize, C>(PhantomData<C>);
impl<const WIDE: bool, const PAIRS: bool, const GROW: usize, const REGION: usize, const AHEAD: usize, C: Keep> dense::Policy
    for DenseOf<WIDE, PAIRS, GROW, REGION, AHEAD, C> {
    const WIDE: bool = WIDE;
    const PAIRS: bool = PAIRS;
    const GROW: usize = GROW;
    const REGION: usize = REGION;
    const AHEAD: usize = AHEAD;
    type Keep = C;
}

/// The layout proposed in docs/proposals/api/collections/map.md.
type Current = DenseOf<false, false, 200, NEVER, 0, u32>;
/// Dense, entries never copied past 256 KB, no hash kept.
type Still<const PAIRS: bool, C> = DenseOf<true, PAIRS, 150, BIG, 1024, C>;
/// Flat, powers of two, on the heap: boost::unordered_flat_map.
type Two<C> = FlatOf<true, 200, 200, NEVER, 0, false, false, C>;
/// Flat, any number of groups: doubles up to 256 KB, then grows in place by GROW percent.
type Mix<const GROW: usize, C> = FlatOf<false, 200, GROW, BIG, 1024, false, false, C>;
/// Flat, any number of groups, on the heap.
type Any<const GROW: usize, C> = FlatOf<false, GROW, GROW, NEVER, 0, false, false, C>;
const SPLIT: usize = 8192;

/// Calls `$do!(name, also_with_64_byte_values, type)` for integer keys.
macro_rules! integer_variants {
    ($do:ident, $K:ty, $V:ty) => {
        $do!("hashbrown_sip", true, Std<$K, $V, Sip>);
        $do!("hashbrown_aes", true, Std<$K, $V, Aes>);
        $do!("hashbrown_fold", false, Std<$K, $V, Fold>);
        $do!("current_sip", true, Dense<$K, $V, Sip, Current>);
        $do!("current_aes", false, Dense<$K, $V, Aes, Current>);
        $do!("still_split_aes", true, Dense<$K, $V, Aes, Still<false, ()>>);
        $do!("still_pairs_aes", false, Dense<$K, $V, Aes, Still<true, ()>>);
        $do!("flat_2x_aes", true, Flat<$K, $V, Aes, Two<()>>);
        $do!("mix_1.5x_aes", true, Flat<$K, $V, Aes, Mix<150, ()>>);
        $do!("mix_1.25x_aes", true, Flat<$K, $V, Aes, Mix<125, ()>>);
        $do!("mix_1.25x_fold", false, Flat<$K, $V, Fold, Mix<125, ()>>);
        $do!("mix_1.25x_sip8", false, Flat<$K, $V, Sip8, Mix<125, ()>>);
        $do!("mix_1.25x_hint_aes", false, Flat<$K, $V, Aes, FlatOf<false, 200, 125, BIG, 1024, false, true, ()>>);
        $do!("shards_1.25x_aes", true, Sharded<$K, $V, Aes, Any<125, ()>, SPLIT>);
        // The same types again, far from their twins in time: how much two equal things differ.
        $do!("mix_1.25x_aes#again", true, Flat<$K, $V, Aes, Mix<125, ()>>);
        $do!("hashbrown_sip#again", true, Std<$K, $V, Sip>);
    };
}
/// `kept`: each entry keeps its 64-bit hash, so growth reads no text.
macro_rules! string_variants {
    ($do:ident, $K:ty, $V:ty) => {
        $do!("hashbrown_sip", true, Std<$K, $V, Sip>);
        $do!("hashbrown_aes", true, Std<$K, $V, Aes>);
        $do!("current_sip", true, Dense<$K, $V, Sip, Current>);
        $do!("still_split_kept_aes", true, Dense<$K, $V, Aes, Still<false, u64>>);
        $do!("flat_2x_aes", true, Flat<$K, $V, Aes, Two<()>>);
        $do!("flat_2x_kept_aes", true, Flat<$K, $V, Aes, Two<u64>>);
        $do!("flat_2x_kept_fold", true, Flat<$K, $V, Fold, Two<u64>>);
        $do!("mix_1.25x_aes", true, Flat<$K, $V, Aes, Mix<125, ()>>);
        $do!("mix_1.25x_kept_aes", true, Flat<$K, $V, Aes, Mix<125, u64>>);
        $do!("mix_1.5x_kept_aes", true, Flat<$K, $V, Aes, Mix<150, u64>>);
        $do!("shards_1.25x_kept_aes", true, Sharded<$K, $V, Aes, Any<125, u64>, SPLIT>);
        $do!("hashbrown_sip#again", true, Std<$K, $V, Sip>);
    };
}

// ================================================================ checks
/// Random operations against `HashMap`, sizes sweeping up and down, with one allocation in three failing if `fail`.
fn against_model<K: Key, V: Val, T: Table<K, V>>(ops: usize, domain: u64, fail: bool) {
    let mut map = T::new();
    let mut model: HashMap<u64, u64> = HashMap::new();
    let same = |map: &T, model: &HashMap<u64, u64>| {
        assert_eq!(map.len(), model.len());
        assert_eq!(map.sum(), model.values().fold(0u64, |a, v| a.wrapping_add(*v)));
        map.verify();
    };
    let mut failures = 0;
    for step in 0..ops {
        let raw = mix(step as u64 ^ domain << 32);
        let id = raw % domain;
        let b = K::make(id);
        let q = K::view(&b);
        let growing = step / (domain as usize * 3) % 2 == 0;
        match (raw >> 61, growing) {
            (0..=3, true) | (0..=1, false) => {
                mem::FAIL.store(if fail { 3 } else { 0 }, Relaxed);
                let got = map.add(q, V::new(step as u64)).map(|v| v.word());
                mem::FAIL.store(0, Relaxed);
                match got {
                    Ok(v) => assert_eq!(v, *model.entry(id).or_insert(step as u64)),
                    Err(Oom) => {
                        failures += 1;
                        assert!(!model.contains_key(&id), "a hit asked for memory");
                        assert!(map.get(q).is_none());
                        if failures % 16 == 1 { same(&map, &model); }
                    }
                }
            }
            (4, true) | (2..=5, false) => assert_eq!(map.remove(q).map(|v| v.word()), model.remove(&id)),
            _ => assert_eq!(map.get(q).map(|v| v.word()), model.get(&id).copied()),
        }
        assert_eq!(map.len(), model.len());
        if step % (ops / 40) == 0 {
            same(&map, &model);
            let ids: [u64; 16] = std::array::from_fn(|i| mix(raw ^ i as u64) % (domain * 2));
            let bufs = ids.map(K::make);
            let got = map.get_many(&std::array::from_fn(|i| K::view(&bufs[i])));
            for i in 0..16 { assert_eq!(got[i].map(|v| v.word()), model.get(&ids[i]).copied()); }
        }
        if step % (ops / 7) == ops / 9 {
            map.reserve(domain as usize / 5 + 1).unwrap();
            same(&map, &model);
        }
    }
    same(&map, &model);
    for id in 0..domain {
        let b = K::make(id);
        assert_eq!(map.get(K::view(&b)).map(|v| v.word()), model.get(&id).copied());
        // Half of the entries are removed here, and the others by dropping the map.
        if id % 2 == 0 { assert_eq!(map.remove(K::view(&b)).map(|v| v.word()), model.remove(&id)); }
    }
    same(&map, &model);
}
fn checked<K: Key, V: Val, T: Table<K, V>>(name: &str, good: bool) {
    let before = mem::live();
    if good {
        for domain in [3, 6, 12, 20, 60, 512, 7000] { against_model::<K, V, T>(40_000, domain, true); }
        against_model::<K, V, T>(400_000, 40_000, true);
    } else { for domain in [10, 60, 400] { against_model::<K, V, T>(12_000, domain, true); } }
    assert_eq!(mem::live(), before, "leak or double count in {name}");
    eprintln!("ok {name}");
}
fn check() {
    // std's SipHash-1-3 with zero keys, against the written-out one.
    for i in 0..1000 {
        let mut h = std::hash::DefaultHasher::new();
        std::hash::Hasher::write_u64(&mut h, mix(i));
        assert_eq!(std::hash::Hasher::finish(&h), sip13(0, 0, mix(i)));
    }
    // Every length of text, with a guard that a one-byte change or another seed changes the hash.
    fn text<H: Hash64>() {
        let (h, other) = (H::new(), H::new());
        for n in 0..100usize {
            let s = "x".repeat(n);
            assert_ne!(h.text(&s), other.text(&s));
            for i in 0..n {
                let mut t = s.clone().into_bytes();
                t[i] = b'y';
                assert_ne!(h.text(&s), h.text(std::str::from_utf8(&t).unwrap()), "{n} {i}");
            }
            assert_ne!(h.text(&s), h.text(&"x".repeat(n + 1)));
        }
    }
    text::<Aes>();
    text::<Fold>();
    eprintln!("ok hashes");

    macro_rules! go_u { ($name:expr, $w:expr, $T:ty) => { checked::<u64, u64, $T>($name, true) }; }
    macro_rules! go_v { ($name:expr, $w:expr, $T:ty) => { if $w { checked::<u64, [u64; 8], $T>(concat!($name, " v64"), true) } }; }
    macro_rules! go_s { ($name:expr, $w:expr, $T:ty) => { checked::<String, u64, $T>(concat!($name, " str"), true) }; }
    integer_variants!(go_u, u64, u64);
    integer_variants!(go_v, u64, [u64; 8]);
    string_variants!(go_s, String, u64);

    // The same code with thresholds so low that regions, moves between regions and splits happen at once,
    // under good hashes and under hashes that collide.
    macro_rules! hard {
        ($good:expr, $K:ty, $V:ty, $H:ty, $C:ty) => {{
            type K = $K; type V = $V; type H = $H; type C = $C;
            const LOW: usize = 4096;
            let g = $good;
            checked::<K, V, Dense<K, V, H, DenseOf<false, false, 200, NEVER, 0, u32>>>("current", g);
            checked::<K, V, Dense<K, V, H, DenseOf<true, false, 150, LOW, 3, C>>>("still split", g);
            checked::<K, V, Dense<K, V, H, DenseOf<true, true, 150, LOW, 3, C>>>("still pairs", g);
            checked::<K, V, Flat<K, V, H, FlatOf<true, 200, 200, NEVER, 0, false, false, C>>>("flat 2x", g);
            checked::<K, V, Flat<K, V, H, FlatOf<true, 200, 200, NEVER, 0, false, true, C>>>("flat 2x hint", g);
            checked::<K, V, Flat<K, V, H, FlatOf<true, 200, 200, LOW, 4, true, true, C>>>("flat 2x near", g);
            checked::<K, V, Flat<K, V, H, FlatOf<false, 125, 125, NEVER, 0, false, false, C>>>("flat 1.25x", g);
            checked::<K, V, Flat<K, V, H, FlatOf<true, 200, 200, LOW, 4, false, false, C>>>("here 2x", g);
            checked::<K, V, Flat<K, V, H, FlatOf<false, 125, 125, LOW, 2, false, false, C>>>("here 1.25x", g);
            checked::<K, V, Flat<K, V, H, FlatOf<false, 200, 125, LOW, 64, false, false, C>>>("mix 1.25x", g);
            checked::<K, V, Flat<K, V, H, FlatOf<false, 113, 113, 1, 3, false, true, C>>>("here 1.125x", g);
            checked::<K, V, Sharded<K, V, H, FlatOf<false, 125, 125, NEVER, 0, false, false, C>, 64>>("shards", g);
            checked::<K, V, Sharded<K, V, H, FlatOf<false, 113, 113, 1, 3, false, false, C>, 20>>("shards here", g);
        }};
    }
    eprintln!("-- low thresholds");
    hard!(true, u64, u64, Aes, ());
    hard!(true, u64, [u64; 8], Fold, u64);
    hard!(true, String, u64, Aes, ());
    hard!(true, String, u64, Fold, u64);
    eprintln!("-- colliding hashes: 1, 3 and 40 values, and all ones");
    hard!(false, u64, u64, Bad<1>, ());
    hard!(false, u64, u64, Bad<3>, u64);
    hard!(false, u64, u64, Bad<40>, ());
    hard!(false, u64, u64, Bad<0>, ());
    hard!(false, String, u64, Bad<3>, u64);
    eprintln!("all checks passed");
}

// ================================================================ timing
#[derive(Default)]
struct Options { val: Vec<String>, oct: Vec<String>, var: Vec<String>, case: Vec<String> }
impl Options {
    fn parse(args: &[String]) -> (Self, usize) {
        let (mut o, mut cpu) = (Self::default(), 4);
        for a in args {
            let (k, v) = a.split_once('=').expect("name=value");
            let list = v.split(',').map(str::to_owned).collect();
            match k { "val" => o.val = list, "oct" => o.oct = list, "var" => o.var = list, "case" => o.case = list,
                "cpu" => cpu = v.parse().unwrap(), _ => panic!("val, oct, var, case or cpu") }
        }
        (o, cpu)
    }
    fn var(&self, name: &str) -> bool { self.var.is_empty() || self.var.iter().any(|v| name.contains(v.as_str())) }
    fn case(&self, name: &str) -> bool { if self.case.is_empty() { name != "probes" } else { self.case.iter().any(|c| c == name) } }
}
fn wanted(list: &[String], name: &str) -> bool { list.is_empty() || list.iter().any(|x| x == name) }

struct Row { group: String, name: &'static str, value: f64 }
#[derive(Default)]
struct Out(Vec<Row>);
impl Out {
    fn add(&mut self, val: &str, case: &str, oct: &str, n: usize, name: &'static str, value: f64) {
        println!("raw,{val},{case},{oct},{n},{name},{value:.4}");
        self.0.push(Row { group: format!("{val},{case},{oct}"), name, value });
    }
    fn summary(&self) {
        let mut groups: Vec<&str> = Vec::new();
        for r in &self.0 { if !groups.contains(&r.group.as_str()) { groups.push(&r.group); } }
        for g in groups {
            let mut names: Vec<&str> = Vec::new();
            for r in self.0.iter().filter(|r| r.group == g) { if !names.contains(&r.name) { names.push(r.name); } }
            let stats = |name: &str| {
                let v: Vec<f64> = self.0.iter().filter(|r| r.group == g && r.name == name).map(|r| r.value).collect();
                ((v.iter().map(|x| x.ln()).sum::<f64>() / v.len() as f64).exp(), v.iter().cloned().fold(0.0, f64::max))
            };
            let control = stats("hashbrown_sip").0;
            for name in names {
                let (mean, worst) = stats(name);
                println!("sum,{g},{name},{mean:.4},{worst:.4},{:.3}", mean / control);
            }
        }
    }
}

/// Lookup choices made in registers: no arrays of keys to read back, and no fixed sequence to learn.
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
    fn step<K: Key, V: Val, T: Table<K, V>>(&mut self, m: &mut T) -> bool {
        let n = self.out.n;
        let gone = K::make(self.base + self.out.next());
        let there = m.remove(K::view(&gone)).is_some();
        let id = self.base + n + self.done;
        let b = K::make(id);
        let _ = m.add(K::view(&b), V::new(id));
        self.done += 1;
        if self.done == n {
            self.base += n;
            self.done = 0;
            self.round += 1;
            self.out = Walk::new(n, self.round);
        }
        there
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
const ABSENT: u64 = 1 << 40;

fn run<K: Key, V: Val, T: Table<K, V>>(o: &Options, out: &mut Out, val: &str, oct: &str, n: usize, name: &'static str) {
    if !o.var(name) { return; }
    let samples = if n >= 1 << 20 { 3 } else { 5 };
    let ops = n.clamp(4096, 1 << 20);
    let fill = |m: &mut T| for i in 0..n as u64 {
        let b = K::make(i);
        if m.add(K::view(&b), V::new(i)).is_err() { panic!("out of memory"); }
    };
    // Kept aside until the end: the rows use the allocator that is being counted.
    let mut rows: Vec<(&'static str, f64)> = Vec::with_capacity(32);
    let mut row = |case: &'static str, value: f64| rows.push((case, value));
    let per = |bytes: usize| bytes as f64 / n as f64;

    let before = mem::live();
    mem::reset_peak();
    let mut m = T::new();
    fill(&mut m);
    if o.case("mem") {
        // String keys own 21 more bytes each, in every variant alike.
        row("mem_live", per(mem::live() - before));
        row("mem_peak", per(mem::peak() - before));
    }
    if o.case("probes") && let Some((hit, miss)) = m.probes() { row("probes_hit", hit); row("probes_miss", miss); }

    let mut g = Gen(mix(n as u64));
    if o.case("hit") {
        row("hit", timed(samples, ops, || {
            let (mut wrong, mut found) = (0, 0);
            for _ in 0..ops {
                let i = g.below(n as u64);
                let b = K::make(i);
                if let Some(v) = m.get(K::view(&b)) { wrong |= v.word() ^ i; found += 1; }
            }
            assert!(wrong == 0 && found == ops);
        }));
    }
    if o.case("hit16") {
        row(if T::BATCH { "hit16" } else { "hit16_by_one" }, timed(samples, ops / 16 * 16, || {
            let (mut wrong, mut found) = (0, 0);
            for _ in 0..ops / 16 {
                let ids: [u64; 16] = std::array::from_fn(|_| g.below(n as u64));
                let bufs: [K::Buf; 16] = std::array::from_fn(|j| K::make(ids[j]));
                let got = m.get_many(&std::array::from_fn(|j| K::view(&bufs[j])));
                for j in 0..16 { if let Some(v) = got[j] { wrong |= v.word() ^ ids[j]; found += 1; } }
            }
            assert!(wrong == 0 && found == ops / 16 * 16);
        }));
    }
    if o.case("miss") {
        row("miss", timed(samples, ops, || {
            let mut found = 0;
            for _ in 0..ops {
                let b = K::make(ABSENT + g.below(n as u64));
                found += m.get(K::view(&b)).is_some() as usize;
            }
            assert!(found == 0);
        }));
    }
    if o.case("half") {
        row("half", timed(samples, ops, || {
            let mut sum = 0u64;
            for _ in 0..ops {
                let b = K::make(g.below(2 * n as u64));
                if let Some(v) = m.get(K::view(&b)) { sum = sum.wrapping_add(v.word()); }
            }
            black_box(sum);
        }));
    }
    if o.case("chain") {
        // Each key depends on the value found before, so nothing overlaps.
        let (few, zero) = (ops / 4, black_box(0u64));
        row("chain", timed(samples, few, || {
            for _ in 0..few {
                let b = K::make(g.below(n as u64));
                g.0 ^= m.get(K::view(&b)).map_or(1, |v| v.word() & zero);
            }
        }));
        black_box(g.0);
    }
    if o.case("iterate") { row("iterate", timed(samples, n, || { black_box(black_box(&m).sum()); })); }
    if o.case("churn") {
        let mut c = Churn { base: 0, done: 0, round: 0, out: Walk::new(n as u64, 0) };
        let turns = if n >= 1 << 20 { 2 } else { 4 };
        mem::reset_peak();
        for _ in 0..turns * n { assert!(c.step::<K, V, T>(&mut m)); }
        row("churn", timed(samples, ops, || {
            let mut ok = true;
            for _ in 0..ops { ok &= c.step::<K, V, T>(&mut m); }
            assert!(ok);
        }));
        assert_eq!(m.len(), n);
        if o.case("mem") {
            row("mem_churn_live", per(mem::live() - before));
            row("mem_churn_peak", per(mem::peak() - before));
        }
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
                fill(&mut m);
                build += start.elapsed().as_nanos();
                if o.case("drain") {
                    let mut w = Walk::new(n as u64, s as u64);
                    let start = Instant::now();
                    let mut ok = true;
                    for _ in 0..n { let b = K::make(w.next()); ok &= m.remove(K::view(&b)).is_some(); }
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
                fill(&mut m);
                time += start.elapsed().as_nanos();
            }
            time as f64 / (rounds * n) as f64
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
                let ok = m.add(K::view(&b), V::new(i)).is_ok();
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

/// Many small maps, visited at random: what a map field in every object costs.
fn tiny<K: Key, V: Val, T: Table<K, V>>(o: &Options, out: &mut Out, val: &str, n: usize, name: &'static str) {
    if !o.var(name) { return; }
    const MAPS: usize = 4096;
    let mut row = |case: &str, value: f64| out.add(val, case, &format!("tiny{n}"), n, name, value);
    let build = || -> Vec<T> {
        (0..MAPS as u64).map(|i| {
            let mut m = T::new();
            for j in 0..n as u64 { let b = K::make(i * 64 + j); let _ = m.add(K::view(&b), V::new(i * 64 + j)); }
            m
        }).collect()
    };
    let before = mem::live();
    let maps = build();
    // The vector holds the headers. The allocator's own 16 or so bytes per block are not counted.
    row("mem_per_map", (mem::live() - before) as f64 / MAPS as f64);
    let ops = 1 << 16;
    let mut g = Gen(mix(n as u64));
    for (case, first) in [("hit", 0u64), ("miss", 32)] {
        row(case, timed(7, ops, || {
            let mut found = 0;
            for _ in 0..ops {
                let r = g.below((MAPS * n) as u64) as usize;
                // One division by a value the compiler cannot see, the same for every variant.
                let (i, j) = (r / n, r % n);
                let b = K::make((i * 64 + j) as u64 + first);
                found += maps[i].get(K::view(&b)).is_some() as usize;
            }
            assert!(found == if first == 0 { ops } else { 0 });
        }));
    }
    drop(maps);
    row("build", median((0..7).map(|_| {
        let start = Instant::now();
        let maps = build();
        let t = start.elapsed().as_nanos() as f64;
        black_box(&maps);
        t / (MAPS * n) as f64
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

fn main() {
    assert!(is_x86_feature_detected!("aes") && is_x86_feature_detected!("avx2"));
    start();
    let args: Vec<String> = std::env::args().skip(1).collect();
    let mode = args.first().map(String::as_str);
    let (o, cpu) = Options::parse(args.get(1..).unwrap_or(&[]));
    pin(cpu);
    let mut out = Out::default();
    let begun = Instant::now();
    match mode {
        Some("check") => return check(),
        Some("bench") => {
            for val in ["u64", "v64", "str"] {
                if !wanted(&o.val, val) { continue; }
                for (oct, base) in [("1k", 1usize << 10), ("32k", 1 << 15), ("256k", 1 << 18), ("2m", 1 << 21)] {
                    // Two million strings only when asked for.
                    if !wanted(&o.oct, oct) || (val == "str" && oct == "2m" && o.oct.is_empty()) { continue; }
                    for step in 0..6 {
                        let n = (base as f64 * 2f64.powf(step as f64 / 6.0)) as usize;
                        macro_rules! go_u { ($name:expr, $w:expr, $T:ty) => { run::<u64, u64, $T>(&o, &mut out, val, oct, n, $name) }; }
                        macro_rules! go_v { ($name:expr, $w:expr, $T:ty) => { if $w { run::<u64, [u64; 8], $T>(&o, &mut out, val, oct, n, $name) } }; }
                        macro_rules! go_s { ($name:expr, $w:expr, $T:ty) => { run::<String, u64, $T>(&o, &mut out, val, oct, n, $name) }; }
                        match val {
                            "u64" => { integer_variants!(go_u, u64, u64); }
                            "v64" => { integer_variants!(go_v, u64, [u64; 8]); }
                            _ => { string_variants!(go_s, String, u64); }
                        }
                        eprintln!("{val} {oct} {}/6 done at {:.0} s", step + 1, begun.elapsed().as_secs_f64());
                    }
                }
            }
        }
        Some("tiny") => {
            for n in [1usize, 2, 3, 4, 6, 8, 9, 12, 15, 16, 24, 32] {
                macro_rules! go { ($name:expr, $w:expr, $T:ty) => { if $w { tiny::<u64, u64, $T>(&o, &mut out, "u64", n, $name) } }; }
                integer_variants!(go, u64, u64);
            }
            eprintln!("done at {:.0} s", begun.elapsed().as_secs_f64());
        }
        _ => panic!("check, bench or tiny"),
    }
    out.summary();
}
