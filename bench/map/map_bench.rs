// A safe-Rust stand-in for the proposed dense Map<K, V>, against Rust's HashMap (hashbrown).
// Both use the same hasher (std's seeded SipHash-1-3), so the difference is the layout.
// No Nex compiler takes part. Prints CSV rows: impl,case,n,median_ns_per_op,samples
use std::collections::HashMap;
use std::hash::{BuildHasher, RandomState};
use std::hint::black_box;
use std::time::Instant;

const EMPTY: u32 = u32::MAX;

/// Keys and values in two arrays, plus an open-addressed index of (position, hash bits).
/// Linear probing, at most LOAD/8 full. With STORE, each entry keeps its hash so removal
/// need not hash the moved key again. Removal is swap-remove plus backward shift in the index.
struct Dense<S: BuildHasher, const LOAD: usize, const STORE: bool> {
    hashes: Vec<u32>,
    keys: Vec<u64>,
    values: Vec<u64>,
    slots: Vec<(u32, u32)>,
    hasher: S,
}

impl<S: BuildHasher, const LOAD: usize, const STORE: bool> Dense<S, LOAD, STORE> {
    fn new(hasher: S) -> Self {
        Self { hashes: Vec::new(), keys: Vec::new(), values: Vec::new(), slots: Vec::new(), hasher }
    }

    fn hash(&self, key: u64) -> u32 {
        (self.hasher.hash_one(key) >> 32) as u32
    }

    /// The slot holding `key`, or the empty slot where it would go.
    fn probe(&self, key: u64, hash: u32) -> Result<usize, usize> {
        let mask = self.slots.len() - 1;
        let mut at = hash as usize & mask;
        loop {
            let (position, bits) = self.slots[at];
            if position == EMPTY {
                return Err(at);
            }
            if bits == hash && self.keys[position as usize] == key {
                return Ok(at);
            }
            at = (at + 1) & mask;
        }
    }

    fn find(&self, key: u64) -> Option<usize> {
        if self.slots.is_empty() {
            return None;
        }
        self.probe(key, self.hash(key)).ok().map(|slot| self.slots[slot].0 as usize)
    }

    fn grow(&mut self) {
        let size = (self.slots.len() * 2).max(8);
        let old = std::mem::replace(&mut self.slots, vec![(EMPTY, 0); size]);
        let mask = size - 1;
        for (position, hash) in old.into_iter().filter(|slot| slot.0 != EMPTY) {
            let mut at = hash as usize & mask;
            while self.slots[at].0 != EMPTY {
                at = (at + 1) & mask;
            }
            self.slots[at] = (position, hash);
        }
    }

    fn find_or_add(&mut self, key: u64, value: u64) -> usize {
        if self.slots.is_empty() {
            self.grow();
        }
        let hash = self.hash(key);
        match self.probe(key, hash) {
            Ok(slot) => self.slots[slot].0 as usize,
            Err(mut slot) => {
                if (self.keys.len() + 1) * 8 > self.slots.len() * LOAD {
                    self.grow();
                    slot = self.probe(key, hash).unwrap_err();
                }
                if STORE {
                    self.hashes.push(hash);
                }
                let position = self.keys.len();
                self.keys.push(key);
                self.values.push(value);
                self.slots[slot] = (position as u32, hash);
                position
            }
        }
    }

    fn remove(&mut self, key: u64) -> Option<u64> {
        if self.slots.is_empty() {
            return None;
        }
        let mut hole = self.probe(key, self.hash(key)).ok()?;
        let position = self.slots[hole].0 as usize;
        let mask = self.slots.len() - 1;
        let mut next = (hole + 1) & mask;
        while self.slots[next].0 != EMPTY {
            let home = self.slots[next].1 as usize & mask;
            if (next.wrapping_sub(home) & mask) >= (next.wrapping_sub(hole) & mask) {
                self.slots[hole] = self.slots[next];
                hole = next;
            }
            next = (next + 1) & mask;
        }
        self.slots[hole].0 = EMPTY;

        let last = self.keys.len() - 1;
        self.keys.swap_remove(position);
        let value = self.values.swap_remove(position);
        if STORE {
            self.hashes.swap_remove(position);
        }
        if position != last {
            // The former last entry moved to `position`: repoint its slot.
            let moved = if STORE { self.hashes[position] } else { self.hash(self.keys[position]) };
            let mut at = moved as usize & mask;
            while self.slots[at].0 as usize != last {
                at = (at + 1) & mask;
            }
            self.slots[at].0 = position as u32;
        }
        Some(value)
    }
}

/// No index at all: a scan of the keys, for very small maps.
fn scan(keys: &[u64], key: u64) -> Option<usize> {
    keys.iter().position(|&k| k == key)
}

fn keys(count: usize, seed: u64) -> Vec<u64> {
    let mut state = seed;
    (0..count)
        .map(|_| {
            state = state.wrapping_add(0x9E37_79B9_7F4A_7C15);
            let mut z = state;
            z = (z ^ (z >> 30)).wrapping_mul(0xBF58_476D_1CE4_E5B9);
            z = (z ^ (z >> 27)).wrapping_mul(0x94D0_49BB_1331_11EB);
            z ^ (z >> 31)
        })
        .collect()
}

fn measure(implementation: &str, case: &str, n: usize, ops: usize, mut body: impl FnMut()) {
    const SAMPLES: usize = 15;
    let mut time = |times: usize| {
        let start = Instant::now();
        for _ in 0..times {
            body();
        }
        start.elapsed().as_nanos() as f64
    };
    let mut repeats = 1usize;
    while time(repeats) < 10e6 && repeats < (1 << 22) {
        repeats *= 2;
    }
    let mut results: Vec<f64> = (0..SAMPLES).map(|_| time(repeats) / (repeats * ops) as f64).collect();
    results.sort_by(f64::total_cmp);
    println!("{implementation},{case},{n},{:.4},{SAMPLES}", results[SAMPLES / 2]);
}

/// The reference behaviour must agree before anything is timed.
fn check() {
    let mut dense = Dense::<_, 7, false>::new(RandomState::new());
    let mut stored = Dense::<_, 6, true>::new(RandomState::new());
    let mut model = HashMap::new();
    let ops = keys(200_000, 7);
    for (step, &raw) in ops.iter().enumerate() {
        let key = raw % 512;
        match raw >> 61 {
            0..=3 => {
                let at = dense.find_or_add(key, step as u64);
                let other = stored.find_or_add(key, step as u64);
                assert_eq!(dense.values[at], stored.values[other]);
                let expected = *model.entry(key).or_insert(step as u64);
                assert_eq!(dense.values[at], expected);
            }
            4 | 5 => {
                let expected = model.remove(&key);
                assert_eq!(dense.remove(key), expected);
                assert_eq!(stored.remove(key), expected);
            }
            _ => assert_eq!(dense.find(key).map(|at| dense.values[at]), model.get(&key).copied()),
        }
        assert_eq!(dense.keys.len(), model.len());
    }
}

/// The same dense arrays with a one-byte tag per slot and positions held apart, so a miss
/// usually touches only the tags.
struct Tagged<S: BuildHasher> {
    keys: Vec<u64>,
    values: Vec<u64>,
    tags: Vec<u8>,
    positions: Vec<u32>,
    hasher: S,
}

impl<S: BuildHasher> Tagged<S> {
    fn new(hasher: S) -> Self {
        Self { keys: Vec::new(), values: Vec::new(), tags: Vec::new(), positions: Vec::new(), hasher }
    }

    /// Zero marks an empty slot. The slot comes from the low bits, the tag from the high ones.
    fn split(&self, key: u64) -> (usize, u8) {
        let hash = self.hasher.hash_one(key);
        (hash as usize & (self.tags.len() - 1), (hash >> 57) as u8 | 0x80)
    }

    fn find(&self, key: u64) -> Option<usize> {
        if self.tags.is_empty() {
            return None;
        }
        let (mut at, tag) = self.split(key);
        loop {
            let found = self.tags[at];
            if found == 0 {
                return None;
            }
            if found == tag && self.keys[self.positions[at] as usize] == key {
                return Some(self.positions[at] as usize);
            }
            at = (at + 1) & (self.tags.len() - 1);
        }
    }

    fn place(&mut self, key: u64, position: usize) {
        let (mut at, tag) = self.split(key);
        while self.tags[at] != 0 {
            at = (at + 1) & (self.tags.len() - 1);
        }
        self.tags[at] = tag;
        self.positions[at] = position as u32;
    }

    /// Insert a key that is not yet present. Enough for the lookup measurements.
    fn add(&mut self, key: u64, value: u64) {
        if (self.keys.len() + 1) * 8 > self.tags.len() * 7 {
            let size = (self.tags.len() * 2).max(8);
            self.tags = vec![0; size];
            self.positions = vec![0; size];
            for position in 0..self.keys.len() {
                self.place(self.keys[position], position);
            }
        }
        let position = self.keys.len();
        self.keys.push(key);
        self.values.push(value);
        self.place(key, position);
    }
}

/// A fast seeded mixer, for comparison with SipHash. It offers no protection against chosen keys.
#[derive(Clone)]
struct Fast(u64);
struct FastState(u64);

impl std::hash::Hasher for FastState {
    fn finish(&self) -> u64 {
        let product = u128::from(self.0) * 0x9E37_79B9_7F4A_7C15_u128;
        (product as u64) ^ ((product >> 64) as u64)
    }
    fn write(&mut self, bytes: &[u8]) {
        for &byte in bytes {
            self.0 = (self.0 ^ u64::from(byte)).wrapping_mul(0x100_0000_01B3);
        }
    }
    fn write_u64(&mut self, value: u64) {
        self.0 ^= value;
    }
}

impl BuildHasher for Fast {
    type Hasher = FastState;
    fn build_hasher(&self) -> FastState {
        FastState(self.0)
    }
}

/// Lookups in nearly full indexes, where probe chains are longest.
fn loaded<S: BuildHasher + Clone>(hash_name: &str, hasher: S, sizes: &[usize]) {
    for &n in sizes {
        let present = keys(n, 1);
        let absent = keys(n, 2);
        let order: Vec<u64> = keys(n, 3).iter().map(|r| present[*r as usize % n]).collect();
        let mut std_map = HashMap::with_hasher(hasher.clone());
        let mut three = Dense::<S, 6, false>::new(hasher.clone());
        let mut seven = Dense::<S, 7, false>::new(hasher.clone());
        let mut tagged = Tagged::new(hasher.clone());
        for &k in &present {
            std_map.insert(k, k);
            three.find_or_add(k, k);
            seven.find_or_add(k, k);
            tagged.add(k, k);
        }
        macro_rules! lookups {
            ($name:expr, $find:expr) => {
                let find = $find;
                assert_eq!(order.iter().filter_map(|&k| find(k)).count(), n);
                assert!(absent.iter().all(|&k| find(k).is_none()));
                measure(&format!("{}-{hash_name}", $name), "load_hit", n, n, || {
                    black_box(order.iter().filter_map(|&k| find(k)).fold(0u64, u64::wrapping_add));
                });
                measure(&format!("{}-{hash_name}", $name), "load_miss", n, n, || {
                    black_box(absent.iter().filter(|&&k| find(k).is_some()).count());
                });
            };
        }
        lookups!("hashbrown", |k| std_map.get(&k).copied());
        lookups!("linear_3_4", |k| three.find(k).map(|at| three.values[at]));
        lookups!("linear_7_8", |k| seven.find(k).map(|at| seven.values[at]));
        lookups!("tags_7_8", |k| tagged.find(k).map(|at| tagged.values[at]));
    }
}

fn main() {
    check();
    let state = RandomState::new();
    for n in [8usize, 64, 1024, 65_536, 1 << 21] {
        let present = keys(n, 1);
        let absent = keys(n, 2);
        // Lookups in an order unrelated to insertion order.
        let order: Vec<u64> = keys(n.max(4096), 3).iter().map(|r| present[*r as usize % n]).collect();

        let mut std_map = HashMap::with_hasher(state.clone());
        let mut dense = Dense::<_, 6, false>::new(state.clone());
        let mut stored = Dense::<_, 6, true>::new(state.clone());
        for &k in &present {
            std_map.insert(k, k);
            dense.find_or_add(k, k);
            stored.find_or_add(k, k);
        }

        measure("hashbrown", "find_hit", n, order.len(), || {
            let sum: u64 = order.iter().filter_map(|k| std_map.get(k)).fold(0, |a, &v| a.wrapping_add(v));
            black_box(sum);
        });
        measure("dense", "find_hit", n, order.len(), || {
            let sum = order
                .iter()
                .filter_map(|&k| dense.find(k))
                .fold(0u64, |a, at| a.wrapping_add(dense.values[at]));
            black_box(sum);
        });
        if n <= 64 {
            measure("scan", "find_hit", n, order.len(), || {
                let sum = order
                    .iter()
                    .filter_map(|&k| scan(black_box(&dense.keys), k))
                    .fold(0u64, |a, at| a.wrapping_add(dense.values[at]));
                black_box(sum);
            });
            measure("scan", "find_miss", n, absent.len(), || {
                black_box(absent.iter().filter(|&&k| scan(black_box(&dense.keys), k).is_some()).count());
            });
        }
        measure("hashbrown", "find_miss", n, absent.len(), || {
            black_box(absent.iter().filter(|k| std_map.contains_key(k)).count());
        });
        measure("dense", "find_miss", n, absent.len(), || {
            black_box(absent.iter().filter(|&&k| dense.find(k).is_some()).count());
        });
        measure("hashbrown", "iterate", n, n, || {
            black_box(black_box(&std_map).values().fold(0u64, |a, &v| a.wrapping_add(v)));
        });
        measure("dense", "iterate", n, n, || {
            black_box(black_box(&dense.values).iter().fold(0u64, |a, &v| a.wrapping_add(v)));
        });
        measure("hashbrown", "build", n, n, || {
            let mut map = HashMap::with_hasher(state.clone());
            for &k in &present {
                map.insert(k, k);
            }
            black_box(map.len());
        });
        measure("dense", "build", n, n, || {
            let mut map = Dense::<_, 6, false>::new(state.clone());
            for &k in &present {
                map.find_or_add(k, k);
            }
            black_box(map.keys.len());
        });
        // Remove one key and add it back, keeping the size constant.
        measure("hashbrown", "remove_add", n, order.len(), || {
            for &k in &order {
                if let Some(v) = std_map.remove(&k) {
                    std_map.insert(k, v);
                }
            }
        });
        measure("dense", "remove_add", n, order.len(), || {
            for &k in &order {
                if let Some(v) = dense.remove(k) {
                    dense.find_or_add(k, v);
                }
            }
        });
        measure("dense_stored", "remove_add", n, order.len(), || {
            for &k in &order {
                if let Some(v) = stored.remove(k) {
                    stored.find_or_add(k, v);
                }
            }
        });
        println!("hashbrown,bytes,{n},{},1", std_map.capacity() * 8 / 7 * 17);
        println!(
            "dense,bytes,{n},{},1",
            (dense.keys.capacity() + dense.values.capacity()) * 8 + dense.slots.capacity() * 8
        );
    }
    let large = [98_000usize, 114_000, 1_550_000, 1_830_000];
    loaded("sip", state.clone(), &large);
    loaded("fast", Fast(0x517C_C1B7_2722_0A95), &[900, 98_000, 1_550_000]);
    loaded("sip", state, &[900]);
}
