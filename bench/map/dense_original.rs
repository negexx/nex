// Verbatim from bench/map/map_bench.rs, with `pub` added.
use std::hash::BuildHasher;

const EMPTY: u32 = u32::MAX;

/// Keys and values in two arrays, plus an open-addressed index of (position, hash bits).
/// Linear probing, at most LOAD/8 full. With STORE, each entry keeps its hash so removal
/// need not hash the moved key again. Removal is swap-remove plus backward shift in the index.
pub struct Dense<S: BuildHasher, const LOAD: usize, const STORE: bool> {
    pub hashes: Vec<u32>,
    pub keys: Vec<u64>,
    pub values: Vec<u64>,
    pub slots: Vec<(u32, u32)>,
    pub hasher: S,
}

impl<S: BuildHasher, const LOAD: usize, const STORE: bool> Dense<S, LOAD, STORE> {
    pub fn new(hasher: S) -> Self {
        Self { hashes: Vec::new(), keys: Vec::new(), values: Vec::new(), slots: Vec::new(), hasher }
    }

    pub fn hash(&self, key: u64) -> u32 {
        (self.hasher.hash_one(key) >> 32) as u32
    }

    /// The slot holding `key`, or the empty slot where it would go.
    pub fn probe(&self, key: u64, hash: u32) -> Result<usize, usize> {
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

    pub fn find(&self, key: u64) -> Option<usize> {
        if self.slots.is_empty() {
            return None;
        }
        self.probe(key, self.hash(key)).ok().map(|slot| self.slots[slot].0 as usize)
    }

    pub fn grow(&mut self) {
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

    pub fn find_or_add(&mut self, key: u64, value: u64) -> usize {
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

    pub fn remove(&mut self, key: u64) -> Option<u64> {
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
