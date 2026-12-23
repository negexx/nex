// What every set variant offers, and the variants that wrap something else: std's HashSet, Map<K, bool>, the flat set.
//
// `other` is always a set of the same kind. Where the proposed API passes a view, the variant reads only its items.
// The set operations come in several ways, picked by number: which way is fastest is part of the question.
use crate::base::*;
use crate::flat::{self, Flat};
use crate::mapdense::{self, Dense};
use std::collections::{HashMap, HashSet};

pub trait SetOf<K: Key>: Sized {
    /// Has `items`, `find` and `find_or_add`.
    const POSITIONS: bool = false;
    /// What interning uses: this set when it has positions, otherwise a map from item to number.
    type Ids: Ids<K>;
    fn new() -> Self;
    fn has(&self, q: &K::Q) -> bool;
    fn find(&self, _: &K::Q) -> Option<usize> { unimplemented!("no positions") }
    /// True when new. On failure nothing changes. A present item asks for no memory.
    fn add(&mut self, q: &K::Q) -> Result<bool, Oom>;
    fn find_or_add(&mut self, _: &K::Q) -> Result<usize, Oom> { unimplemented!("no positions") }
    fn remove(&mut self, q: &K::Q) -> bool;
    fn reserve(&mut self, more: usize) -> Result<(), Oom>;
    fn len(&self) -> usize;
    fn clear(&mut self);
    fn each(&self, f: impl FnMut(&K));
    fn items(&self) -> Option<&[K]> { None }

    const ALL: &'static [&'static str];
    fn contains_all(&self, other: &Self, way: usize) -> bool;
    const KEEP: &'static [&'static str];
    fn keep_only(&mut self, other: &Self, way: usize);
    const REMOVE: &'static [&'static str];
    fn remove_all(&mut self, other: &Self, way: usize);
    const UNION: &'static [&'static str];
    fn add_all(&mut self, other: &Self, way: usize) -> Result<(), Oom>;

    /// Checks everything the layout promises.
    fn verify(&self) {}
    /// Groups read per hit and per miss, when the layout has groups.
    fn probes(&self) -> Option<(f64, f64)> { None }
}
pub trait Ids<K: Key>: Sized {
    fn new() -> Self;
    /// The number of `q`: the count of distinct items before it was first seen.
    fn id(&mut self, q: &K::Q) -> Result<usize, Oom>;
}
/// A map from item to number. Unlike a set with positions it cannot go back from the number to the item, so it does
/// less than `find_or_add` promises. A program that needs both ways keeps a second copy of every item.
pub struct MapIds<T> { map: T, next: u64 }
impl<K: Key, T: Table<K, u64>> Ids<K> for MapIds<T> {
    fn new() -> Self { Self { map: T::new(), next: 0 } }
    #[inline]
    fn id(&mut self, q: &K::Q) -> Result<usize, Oom> {
        let id = *self.map.add(q, self.next)?;
        self.next += (id == self.next) as u64;
        Ok(id as usize)
    }
}

// ================================================================ std
pub struct Hashbrown<K, H: Hash64>(HashSet<K, H::Std>);
impl<K: Key + Clone, H: Hash64> SetOf<K> for Hashbrown<K, H> {
    type Ids = StdIds<K, H>;
    fn new() -> Self { Self(HashSet::with_hasher(H::std())) }
    #[inline] fn has(&self, q: &K::Q) -> bool { self.0.contains(q) }
    /// Integers take one `insert`. A string is looked up first, so a present one is not copied: stable std has no
    /// call that hashes once and copies only a new item.
    #[inline]
    fn add(&mut self, q: &K::Q) -> Result<bool, Oom> {
        if std::mem::needs_drop::<K>() && self.0.contains(q) { return Ok(false); }
        Ok(self.0.insert(K::own(q)))
    }
    #[inline] fn remove(&mut self, q: &K::Q) -> bool { self.0.remove(q) }
    fn reserve(&mut self, more: usize) -> Result<(), Oom> { self.0.try_reserve(more).map_err(|_| Oom) }
    fn len(&self) -> usize { self.0.len() }
    fn clear(&mut self) { self.0.clear() }
    #[inline] fn each(&self, f: impl FnMut(&K)) { self.0.iter().for_each(f) }

    const ALL: &'static [&'static str] = &["is_subset"];
    fn contains_all(&self, other: &Self, _: usize) -> bool { other.0.is_subset(&self.0) }
    /// `collect` walks `other` and asks for memory, which keep_only promises not to do.
    const KEEP: &'static [&'static str] = &["retain", "collect"];
    fn keep_only(&mut self, other: &Self, way: usize) {
        if way == 0 { return self.0.retain(|k| other.0.contains::<K::Q>(k.borrow())); }
        let mut both = HashSet::with_hasher(H::std());
        both.extend(other.0.iter().filter(|k| self.0.contains::<K::Q>((*k).borrow())).cloned());
        self.0 = both;
    }
    const REMOVE: &'static [&'static str] = &["each", "retain"];
    fn remove_all(&mut self, other: &Self, way: usize) {
        if way == 1 { return self.0.retain(|k| !other.0.contains::<K::Q>(k.borrow())); }
        for k in &other.0 { self.0.remove::<K::Q>(k.borrow()); }
    }
    const UNION: &'static [&'static str] = &["extend"];
    fn add_all(&mut self, other: &Self, _: usize) -> Result<(), Oom> { self.0.extend(other.0.iter().cloned()); Ok(()) }
}
pub struct StdIds<K, H: Hash64>(HashMap<K, u64, H::Std>);
impl<K: Key, H: Hash64> Ids<K> for StdIds<K, H> {
    fn new() -> Self { Self(HashMap::with_hasher(H::std())) }
    #[inline]
    fn id(&mut self, q: &K::Q) -> Result<usize, Oom> {
        if let Some(id) = self.0.get(q) { return Ok(*id as usize); }
        let id = self.0.len();
        self.0.insert(K::own(q), id as u64);
        Ok(id)
    }
}

// ================================================================ Map<K, bool>
/// "Still split", as chosen for Map: entries never copied past 256 KiB, a 12-slot index, load 10.
pub struct StillSplit<C>(std::marker::PhantomData<C>);
impl<C: Keep> mapdense::Policy for StillSplit<C> {
    const WIDE: bool = true;
    const GROW: usize = 150;
    const REGION: usize = 256 << 10;
    type Keep = C;
}
/// What a program does while there is no Set. The set operations are the loops it would write.
pub struct MapBool<K: Key, H: Hash64, C: Keep>(Dense<K, bool, H, StillSplit<C>>);
impl<K: Key, H: Hash64, C: Keep> MapBool<K, H, C> {
    fn keep_if(&mut self, other: &Self, present: bool) {
        for p in (0..self.0.len()).rev() {
            let k = &raw const self.0.keys()[p];
            // SAFETY: the key is read before the removal drops it.
            let q: &K::Q = unsafe { (*k).borrow() };
            if other.has(q) != present { self.0.remove_at(p); }
        }
    }
}
impl<K: Key, H: Hash64, C: Keep> SetOf<K> for MapBool<K, H, C> {
    type Ids = MapIds<Dense<K, u64, H, StillSplit<C>>>;
    fn new() -> Self { Self(Table::new()) }
    #[inline] fn has(&self, q: &K::Q) -> bool { self.0.get(q).is_some() }
    #[inline]
    fn add(&mut self, q: &K::Q) -> Result<bool, Oom> {
        let before = self.0.len();
        self.0.add(q, true)?;
        Ok(self.0.len() != before)
    }
    #[inline] fn remove(&mut self, q: &K::Q) -> bool { self.0.remove(q).is_some() }
    fn reserve(&mut self, more: usize) -> Result<(), Oom> { self.0.reserve(more) }
    fn len(&self) -> usize { self.0.len() }
    fn clear(&mut self) { *self = Self::new(); }
    #[inline] fn each(&self, f: impl FnMut(&K)) { self.0.each_key(f) }
    fn items(&self) -> Option<&[K]> { Some(self.0.keys()) }
    const ALL: &'static [&'static str] = &["each"];
    fn contains_all(&self, other: &Self, _: usize) -> bool { other.0.keys().iter().all(|k| self.has(k.borrow())) }
    const KEEP: &'static [&'static str] = &["swap"];
    fn keep_only(&mut self, other: &Self, _: usize) { self.keep_if(other, true) }
    const REMOVE: &'static [&'static str] = &["each"];
    fn remove_all(&mut self, other: &Self, _: usize) { for k in other.0.keys() { self.0.remove(k.borrow()); } }
    const UNION: &'static [&'static str] = &["each"];
    fn add_all(&mut self, other: &Self, _: usize) -> Result<(), Oom> {
        for k in other.0.keys() { self.0.add(k.borrow(), true)?; }
        Ok(())
    }
    fn verify(&self) { self.0.verify() }
    fn probes(&self) -> Option<(f64, f64)> { self.0.probes() }
}

// ================================================================ flat, 15 tags and one overflow byte a group
impl<K: Key, H: Hash64, P: flat::Policy> SetOf<K> for Flat<K, (), H, P> {
    type Ids = MapIds<Flat<K, u64, H, P>>;
    fn new() -> Self { Table::new() }
    #[inline] fn has(&self, q: &K::Q) -> bool { self.get(q).is_some() }
    #[inline]
    fn add(&mut self, q: &K::Q) -> Result<bool, Oom> {
        let before = Table::len(self);
        Table::add(self, q, ())?;
        Ok(Table::len(self) != before)
    }
    #[inline] fn remove(&mut self, q: &K::Q) -> bool { Table::remove(self, q).is_some() }
    fn reserve(&mut self, more: usize) -> Result<(), Oom> { Table::reserve(self, more) }
    fn len(&self) -> usize { Table::len(self) }
    fn clear(&mut self) { Flat::clear(self) }
    #[inline] fn each(&self, f: impl FnMut(&K)) { self.each_key(f) }
    const ALL: &'static [&'static str] = &["each"];
    fn contains_all(&self, other: &Self, _: usize) -> bool {
        let mut all = true;
        other.each_key(|k| all &= self.has(k.borrow()));
        all
    }
    const KEEP: &'static [&'static str] = &["retain"];
    fn keep_only(&mut self, other: &Self, _: usize) { self.retain(|k| other.has(k.borrow())) }
    const REMOVE: &'static [&'static str] = &["each", "retain"];
    fn remove_all(&mut self, other: &Self, way: usize) {
        if way == 1 { return self.retain(|k| !other.has(k.borrow())); }
        other.each_key(|k| { Table::remove(self, k.borrow()); });
    }
    const UNION: &'static [&'static str] = &["each"];
    fn add_all(&mut self, other: &Self, _: usize) -> Result<(), Oom> {
        let mut ok = Ok(());
        other.each_key(|k| if ok.is_ok() { ok = Table::add(self, k.borrow(), ()).map(|_| ()) });
        ok
    }
    fn verify(&self) { Table::verify(self) }
    fn probes(&self) -> Option<(f64, f64)> { Table::probes(self) }
}
