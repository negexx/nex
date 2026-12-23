// The dense set: items contiguous, in insertion order and addressed by position, and an index of 64-byte groups that
// maps a hash to a position. It is "still split" (mapdense.rs) without the values array, with the index made a choice.
//
// Every group is one cache line: slots, and eight 4-bit counters of the items that passed the group because it was full.
//
//   Group12   12 tags of 8 bits, 12 positions of 32 bits    5.3 bytes a slot   any size             (the Map's index)
//   Group15   15 tags of 8 bits, 15 positions of 24 bits    4.3 bytes a slot   up to 2^24 items
//   Group20   20 tags of 8 bits, 20 positions of 16 bits    3.2 bytes a slot   up to 2^16 items
//   Packed15  15 words of 32 bits: the position in as many low bits as this size needs, hash bits in the rest
//
// A policy names the load (items per group before growing) of each kind it uses; the number of groups alone tells which
// kind a set has now. Every kind has 64-byte groups, so the index changes kind in place when it is built again.
use crate::api::*;
use crate::base::*;
use std::arch::x86_64::*;
use std::marker::PhantomData;
use std::ptr;

pub trait Policy {
    /// Load of a Group20, used while positions fit 16 bits. 0: not used.
    const NARROW: usize;
    /// Load of a Group15, used while positions fit 24 bits. 0: not used.
    const MID: usize;
    /// Load of a Packed15, used instead of Group15 and Group12. 0: not used.
    const PACKED: usize;
    /// Load of a Group12.
    const WIDE: usize;
    /// Up to this many items there is no index and no hashing. A multiple of `Key::LANES`.
    const SCAN: usize;
    /// New capacity over old, in percent.
    const GROW: usize;
    const REGION: usize;
    const AHEAD: usize;
    /// Takes this many bits off the item counts at which the index changes kind. Only the checks set it.
    const EARLY: u32;
    type Keep: Keep;
}

// ================================================================ groups
#[inline(always)]
fn byte_tag(h: u64) -> u8 { (h as u32).wrapping_add((h as u8 == 0) as u32) as u8 }
#[inline(always)]
fn counter(h: u64) -> u32 { (h >> 8 & 7) as u32 * 4 }
#[inline(always)]
fn prefetch<T>(p: *const T) { unsafe { _mm_prefetch::<_MM_HINT_T0>(p.cast()) } }

/// `bits` is how many bits a position plus one takes in this set. Only Packed15 reads it.
trait Group {
    const SLOTS: usize;
    type Tag: Copy;
    fn tag(h: u64, bits: u32) -> Self::Tag;
    fn matching(&self, t: Self::Tag, bits: u32) -> u32;
    fn free(&self) -> u32;
    fn position(&self, i: usize, bits: u32) -> usize;
    fn put(&mut self, i: usize, t: Self::Tag, p: usize);
    fn move_to(&mut self, i: usize, p: usize, bits: u32);
    fn erase(&mut self, i: usize);
    fn over(&mut self) -> &mut u32;
    #[inline(always)]
    fn passed(&self, h: u64) -> bool { self.count(h) != 0 }
    fn count(&self, h: u64) -> u32;
}

#[repr(C, align(64))]
struct Group12 { tags: [u8; 12], over: u32, positions: [u32; 12] }
#[repr(C, align(64))]
struct Group15 { tags: [u8; 15], positions: [[u8; 3]; 15], over: u32 }
#[repr(C, align(64))]
struct Group20 { tags: [u8; 20], over: u32, positions: [u16; 20] }
#[repr(C, align(64))]
struct Packed15 { words: [u32; 15], over: u32 }
const _: () = assert!(size_of::<Group12>() == 64 && size_of::<Group15>() == 64 && size_of::<Group20>() == 64 && size_of::<Packed15>() == 64);

macro_rules! counters { () => {
    #[inline(always)] fn over(&mut self) -> &mut u32 { &mut self.over }
    #[inline(always)] fn count(&self, h: u64) -> u32 { self.over >> counter(h) & 15 }
}; }
macro_rules! byte_tags { () => {
    type Tag = u8;
    #[inline(always)] fn tag(h: u64, _: u32) -> u8 { byte_tag(h) }
    #[inline(always)] fn free(&self) -> u32 { self.matching(0, 0) }
    #[inline(always)] fn erase(&mut self, i: usize) { unsafe { *self.tags.get_unchecked_mut(i) = 0 } }
    counters!();
}; }

impl Group for Group12 {
    const SLOTS: usize = 12;
    byte_tags!();
    #[inline(always)]
    fn matching(&self, t: u8, _: u32) -> u32 {
        unsafe {
            let m = _mm_load_si128((self as *const Self).cast());
            _mm_movemask_epi8(_mm_cmpeq_epi8(m, _mm_set1_epi8(t as i8))) as u32 & 0xFFF
        }
    }
    #[inline(always)] fn position(&self, i: usize, _: u32) -> usize { unsafe { *self.positions.get_unchecked(i) as usize } }
    #[inline(always)]
    fn put(&mut self, i: usize, t: u8, p: usize) {
        unsafe { *self.tags.get_unchecked_mut(i) = t };
        self.move_to(i, p, 0);
    }
    #[inline(always)] fn move_to(&mut self, i: usize, p: usize, _: u32) { unsafe { *self.positions.get_unchecked_mut(i) = p as u32 } }
}
impl Group for Group15 {
    const SLOTS: usize = 15;
    byte_tags!();
    #[inline(always)]
    fn matching(&self, t: u8, _: u32) -> u32 {
        unsafe {
            let m = _mm_load_si128((self as *const Self).cast());
            _mm_movemask_epi8(_mm_cmpeq_epi8(m, _mm_set1_epi8(t as i8))) as u32 & 0x7FFF
        }
    }
    /// Four bytes are read. For the last slot the fourth is the first counter byte, still in the group.
    #[inline(always)]
    fn position(&self, i: usize, _: u32) -> usize {
        debug_assert!(i < 15);
        unsafe { ((self as *const Self).cast::<u8>().add(15 + 3 * i).cast::<u32>().read_unaligned() & 0xFF_FFFF) as usize }
    }
    #[inline(always)]
    fn put(&mut self, i: usize, t: u8, p: usize) {
        unsafe { *self.tags.get_unchecked_mut(i) = t };
        self.move_to(i, p, 0);
    }
    #[inline(always)]
    fn move_to(&mut self, i: usize, p: usize, _: u32) {
        debug_assert!(p >> 24 == 0);
        let b = (p as u32).to_le_bytes();
        unsafe { *self.positions.get_unchecked_mut(i) = [b[0], b[1], b[2]] };
    }
}
impl Group for Group20 {
    const SLOTS: usize = 20;
    byte_tags!();
    #[inline(always)]
    fn matching(&self, t: u8, _: u32) -> u32 {
        unsafe {
            let m = _mm256_load_si256((self as *const Self).cast());
            _mm256_movemask_epi8(_mm256_cmpeq_epi8(m, _mm256_set1_epi8(t as i8))) as u32 & 0xF_FFFF
        }
    }
    #[inline(always)] fn position(&self, i: usize, _: u32) -> usize { unsafe { *self.positions.get_unchecked(i) as usize } }
    #[inline(always)]
    fn put(&mut self, i: usize, t: u8, p: usize) {
        unsafe { *self.tags.get_unchecked_mut(i) = t };
        self.move_to(i, p, 0);
    }
    #[inline(always)]
    fn move_to(&mut self, i: usize, p: usize, _: u32) {
        debug_assert!(p >> 16 == 0);
        unsafe { *self.positions.get_unchecked_mut(i) = p as u16 }
    }
}
/// A free slot is 0. A used one is never 0, since it holds the position plus one, and its hash bits are never all 0
/// either, so a free slot does not match any tag.
impl Group for Packed15 {
    const SLOTS: usize = 15;
    type Tag = u32;
    counters!();
    #[inline(always)]
    fn tag(h: u64, bits: u32) -> u32 {
        let t = h as u32 >> bits << bits;
        if t == 0 { 1 << bits } else { t }
    }
    #[inline(always)]
    fn matching(&self, t: u32, bits: u32) -> u32 {
        unsafe {
            let (at, high, want) = ((self as *const Self).cast::<__m256i>(), _mm256_set1_epi32((u32::MAX << bits) as i32), _mm256_set1_epi32(t as i32));
            let half = |i| {
                let hit = _mm256_cmpeq_epi32(_mm256_and_si256(_mm256_load_si256(at.add(i)), high), want);
                _mm256_movemask_ps(_mm256_castsi256_ps(hit)) as u32
            };
            (half(0) | half(1) << 8) & 0x7FFF
        }
    }
    #[inline(always)] fn free(&self) -> u32 { self.matching(0, 0) }
    #[inline(always)]
    fn position(&self, i: usize, bits: u32) -> usize { unsafe { (*self.words.get_unchecked(i) & !(u32::MAX << bits)) as usize - 1 } }
    #[inline(always)]
    fn put(&mut self, i: usize, t: u32, p: usize) { unsafe { *self.words.get_unchecked_mut(i) = t | (p as u32 + 1) } }
    #[inline(always)]
    fn move_to(&mut self, i: usize, p: usize, bits: u32) {
        unsafe {
            let w = self.words.get_unchecked_mut(i);
            *w = *w & u32::MAX << bits | (p as u32 + 1);
        }
    }
    #[inline(always)] fn erase(&mut self, i: usize) { unsafe { *self.words.get_unchecked_mut(i) = 0 } }
}

// ================================================================ the set
/// 32 bytes and the seed. The order of the fields matters: a compiler may load the seed as 16 bytes, and if `len` were in
/// them, every operation after a write would wait about 8 ns for that write (a failed store forward). So the seed comes
/// first, followed by a pointer.
#[repr(C)]
pub struct Split<K: Key, H: Hash64, P: Policy> {
    hs: H,
    index: *mut u8,
    keys: *mut u8,
    len: u32,
    /// Items that fit before `grow`. Never more than the capacity of the index.
    room: u32,
    /// 0: up to SCAN items, found by a scan, never hashed.
    groups: u32,
    /// Items the address space has room for. 0 when the block is on the heap.
    reserved: u32,
    _p: PhantomData<(K, P)>,
}

/// Runs `$e` with `$G` naming the kind of group this set has now.
macro_rules! on_index {
    ($s:expr, $G:ident => $e:expr) => {{
        let groups = $s.groups as usize;
        if P::NARROW > 0 && groups <= Self::NARROW_GROUPS { type $G = Group20; $e }
        else if P::PACKED > 0 { type $G = Packed15; $e }
        else if P::MID > 0 && groups <= Self::MID_GROUPS { type $G = Group15; $e }
        else { type $G = Group12; $e }
    }};
}

/// Byte offsets in one block or one region: the index, the items, the kept hashes.
struct Plan { keys: usize, end: usize }

impl<K: Key, H: Hash64, P: Policy> Split<K, H, P> {
    const KS: usize = size_of::<K>();
    const CS: usize = size_of::<P::Keep>();
    const NARROW_GROUPS: usize = if P::NARROW > 0 { (1 << (16 - P::EARLY)) / P::NARROW } else { 0 };
    const MID_GROUPS: usize = if P::MID > 0 { (1 << (24 - P::EARLY)) / P::MID } else { 0 };
    /// Packed positions leave at least 4 hash bits.
    const MOST: usize = if P::PACKED > 0 { 1 << 27 } else { u32::MAX as usize & !0xFFFF };
    const LEAST_LOAD: usize = {
        let mut least = if P::PACKED > 0 { P::PACKED } else { P::WIDE };
        if P::MID > 0 && P::MID < least { least = P::MID; }
        if P::NARROW > 0 && P::NARROW < least { least = P::NARROW; }
        least
    };

    fn empty(hs: H) -> Self {
        Self { index: ptr::null_mut(), keys: ptr::null_mut(), hs, len: 0, room: 0, groups: 0, reserved: 0, _p: PhantomData }
    }
    fn load(groups: usize) -> usize {
        if P::NARROW > 0 && groups <= Self::NARROW_GROUPS { P::NARROW }
        else if P::PACKED > 0 { P::PACKED }
        else if P::MID > 0 && groups <= Self::MID_GROUPS { P::MID }
        else { P::WIDE }
    }
    fn capacity(groups: usize) -> usize { groups * Self::load(groups) }
    fn groups_for(n: usize) -> usize {
        let g = if P::NARROW > 0 && n <= Self::NARROW_GROUPS * P::NARROW { n.div_ceil(P::NARROW) }
            else if P::PACKED > 0 { n.div_ceil(P::PACKED) }
            else if P::MID > 0 && n <= Self::MID_GROUPS * P::MID { n.div_ceil(P::MID) }
            else { n.div_ceil(P::WIDE) };
        debug_assert!(Self::capacity(g) >= n);
        g
    }
    #[inline(always)]
    fn bits(&self) -> u32 { 32 - (self.groups * 15).leading_zeros() }

    // Hash bits: 0..8 tag (Packed15: the high bits of the low 32), 8..11 counter, the group from the top.
    #[inline(always)]
    fn hash(&self, q: &K::Q) -> u64 { K::hashed(q, &self.hs) }
    #[inline(always)]
    fn home(&self, h: u64) -> usize { ((h as u128 * self.groups as u128) >> 64) as usize }
    #[inline(always)]
    fn next(&self, g: usize) -> usize { if g + 1 == self.groups as usize { 0 } else { g + 1 } }
    #[inline(always)]
    fn group<G: Group>(&self, g: usize) -> *mut G { debug_assert!(g < self.groups as usize); unsafe { self.index.cast::<G>().add(g) } }
    #[inline(always)]
    fn key(&self, p: usize) -> *mut K { debug_assert!(p < self.room as usize); unsafe { self.keys.cast::<K>().add(p) } }
    /// The kept hashes follow the room of the items. Their place is computed: only adding and removing need it.
    #[inline(always)]
    fn keep(&self, p: usize) -> *mut P::Keep {
        debug_assert!(p < self.room as usize && self.groups > 0);
        let (room, unit) = if self.reserved > 0 { (self.reserved, mem::UNIT) } else { (self.room, 8) };
        unsafe { self.keys.add(mem::round(room as usize * Self::KS, unit)).cast::<P::Keep>().add(p) }
    }
    #[inline(always)]
    fn rehash(&self, p: usize) -> u64 {
        if !P::Keep::ON { return self.hash(unsafe { (*self.key(p)).borrow() }); }
        unsafe { (*self.keep(p)).hash(|| 0) }
    }
    #[inline(always)]
    fn as_items(&self) -> &[K] { if self.len == 0 { &[] } else { unsafe { std::slice::from_raw_parts(self.keys.cast(), self.len as usize) } } }
    #[inline(always)]
    fn scan(&self, q: &K::Q) -> Option<usize> { unsafe { K::scan(self.keys.cast(), self.len as usize, q) } }

    /// The slot (group, place) whose position `is` accepts, among those with this hash.
    #[inline(always)]
    fn slot<G: Group>(&self, h: u64, is: impl Fn(usize) -> bool) -> Option<(usize, usize)> {
        let g = self.home(h);
        let found = self.slot_in::<G>(g, h, &is);
        if found.is_some() || !unsafe { &*self.group::<G>(g) }.passed(h) { return found; }
        self.slot_past::<G>(g, h, is)
    }
    #[inline(always)]
    fn slot_in<G: Group>(&self, g: usize, h: u64, is: &impl Fn(usize) -> bool) -> Option<(usize, usize)> {
        let (group, bits) = (unsafe { &*self.group::<G>(g) }, self.bits());
        let mut m = group.matching(G::tag(h, bits), bits);
        while m != 0 {
            let i = m.trailing_zeros() as usize;
            if is(group.position(i, bits)) { return Some((g, i)); }
            m &= m - 1;
        }
        None
    }
    #[cold]
    #[inline(never)]
    fn slot_past<G: Group>(&self, mut g: usize, h: u64, is: impl Fn(usize) -> bool) -> Option<(usize, usize)> {
        for _ in 1..self.groups {
            g = self.next(g);
            let found = self.slot_in::<G>(g, h, &is);
            if found.is_some() || !unsafe { &*self.group::<G>(g) }.passed(h) { return found; }
        }
        None
    }
    #[inline(always)]
    fn position<G: Group>(&self, (g, i): (usize, usize)) -> usize { unsafe { &*self.group::<G>(g) }.position(i, self.bits()) }
    #[inline(always)]
    fn find_h<G: Group>(&self, h: u64, q: &K::Q) -> Option<(usize, usize)> {
        self.slot::<G>(h, |p| unsafe { (*self.key(p)).borrow() == q })
    }
    #[inline(always)]
    fn place<G: Group>(&self, h: u64, p: usize) {
        let mut g = self.home(h);
        loop {
            let group = unsafe { &mut *self.group::<G>(g) };
            let free = group.free();
            if free != 0 { return group.put(free.trailing_zeros() as usize, G::tag(h, self.bits()), p); }
            // A full counter sticks until the index is built again.
            if group.count(h) != 15 { *group.over() += 1 << counter(h); }
            g = self.next(g);
        }
    }
    #[inline(always)]
    fn erase<G: Group>(&self, h: u64, (at, i): (usize, usize)) {
        unsafe { &mut *self.group::<G>(at) }.erase(i);
        let mut g = self.home(h);
        while g != at {
            let group = unsafe { &mut *self.group::<G>(g) };
            if group.count(h) != 15 { *group.over() -= 1 << counter(h); }
            g = self.next(g);
        }
    }

    // ------------------------------------------------ memory
    fn plan(room: usize, groups: usize, unit: usize) -> Plan {
        let keys = mem::round(groups * 64, unit);
        let keeps = keys + mem::round(room * Self::KS, unit);
        Plan { keys, end: if groups > 0 { keeps + room * Self::CS } else { keeps } }
    }
    /// What a region commits to go from `old` to `new` (items, groups).
    fn parts(&self, old: (usize, usize), new: (usize, usize)) -> [(*mut u8, usize, usize); 3] {
        let keeps = unsafe { self.keys.add(mem::round(self.reserved as usize * Self::KS, mem::UNIT)) };
        [(self.index, old.1 * 64, new.1 * 64), (self.keys, old.0 * Self::KS, new.0 * Self::KS), (keeps, old.0 * Self::CS, new.0 * Self::CS)]
    }
    fn align(groups: usize) -> usize { if groups > 0 { 64 } else { 16 } }
    /// Frees the storage, not the items.
    fn free(&mut self) {
        if self.room == 0 { return; }
        let (room, groups) = (self.room as usize, self.groups as usize);
        if self.reserved > 0 {
            let used = self.parts((0, 0), (room, groups)).iter().map(|p| mem::round(p.2, 4096)).sum();
            mem::release(self.index, used);
        } else { mem::put(self.index, Self::plan(room, groups, 8).end, Self::align(groups)); }
        self.room = 0;
    }

    /// Room for `more` items, or nothing changes.
    #[cold]
    #[inline(never)]
    fn grow(&mut self, more: usize) -> Result<(), Oom> {
        const {
            assert!(align_of::<K>() <= 8 && P::SCAN % K::LANES == 0);
            assert!(P::NARROW < 20 && P::MID < 15 && P::PACKED < 15 && P::WIDE < 12);
        };
        let (len, room, groups) = (self.len as usize, self.room as usize, self.groups as usize);
        let need = len + more;
        if need <= room { return Ok(()); }
        assert!(need <= Self::MOST);
        let small = groups == 0 && need <= P::SCAN;
        let capacity = Self::capacity(groups);
        let new = if small { 0 } else if need > capacity { Self::groups_for(need.max((capacity * P::GROW / 100).min(Self::MOST))) } else { groups };

        if self.reserved as usize >= need.max(Self::capacity(new)) {
            // In place. Items stay where they are, and get an eighth more room at a time.
            let more_room = need.max(room + (room / 8).max(mem::UNIT / Self::KS)).min(Self::capacity(new));
            if !mem::commit_all(&self.parts((room, groups), (more_room, new))) { return Err(Oom); }
            self.room = more_room as u32;
            if new != groups {
                self.groups = new as u32;
                self.fill(groups);
            }
            return Ok(());
        }

        let room = if small { need.max(room + room / 2).next_multiple_of(K::LANES).min(P::SCAN) } else { Self::capacity(new) };
        let mut t = Self::empty(self.hs.clone());
        let plan = Self::plan(room, new, 8);
        if plan.end >= P::REGION {
            let reserved = (room * P::AHEAD).min(Self::MOST);
            // Growth may take a few groups more than the least load says, never as many as 64.
            let plan = Self::plan(reserved, reserved / Self::LEAST_LOAD + 64, mem::UNIT);
            t.index = mem::reserve(plan.end).ok_or(Oom)?;
            t.keys = unsafe { t.index.add(plan.keys) };
            t.reserved = reserved as u32;
            if !mem::commit_all(&t.parts((0, 0), (room, new))) {
                mem::release(t.index, 0);
                return Err(Oom);
            }
        } else {
            t.index = mem::get(plan.end, Self::align(new)).ok_or(Oom)?;
            t.keys = unsafe { t.index.add(plan.keys) };
            if small { unsafe { t.keys.write_bytes(0, room * Self::KS) }; } // `Key::scan` may read past `len`
        }
        t.room = room as u32;
        t.groups = new as u32;
        if len > 0 {
            unsafe {
                ptr::copy_nonoverlapping(self.keys, t.keys, len * Self::KS);
                if P::Keep::ON && new > 0 {
                    if groups > 0 { ptr::copy_nonoverlapping(self.keep(0), t.keep(0), len); }
                    else { for p in 0..len { t.keep(p).write(P::Keep::of(self.hash((*self.key(p)).borrow()))); } }
                }
            }
        }
        t.len = len as u32;
        if new > 0 { t.fill(new); }
        self.len = 0; // the items moved: dropping the old set frees only its storage
        *self = t;
        Ok(())
    }
    /// Builds the index again from the items, in position order. The first `dirty` groups hold old data.
    fn fill(&mut self, dirty: usize) {
        unsafe { self.index.write_bytes(0, dirty * 64) };
        on_index!(self, G => self.fill_as::<G>())
    }
    fn fill_as<G: Group>(&self) {
        let (mut p, len) = (0, self.len as usize);
        while p + 16 <= len {
            let hashes: [u64; 16] = std::array::from_fn(|i| {
                let h = self.rehash(p + i);
                prefetch(self.group::<G>(self.home(h)));
                h
            });
            for h in hashes { self.place::<G>(h, p); p += 1; }
        }
        while p < len { self.place::<G>(self.rehash(p), p); p += 1; }
    }

    // ------------------------------------------------ one item
    /// The position of `q`, and whether it is new.
    #[inline(always)]
    fn put(&mut self, q: &K::Q) -> Result<(usize, bool), Oom> {
        if self.groups == 0 {
            if let Some(p) = self.scan(q) { return Ok((p, false)); }
            if self.len == self.room { self.grow(1)?; }
            if self.groups == 0 {
                let p = self.len as usize;
                unsafe { self.key(p).write(K::own(q)) };
                self.len += 1;
                return Ok((p, true));
            }
        }
        self.put_h(self.hash(q), q)
    }
    #[inline(always)]
    fn put_h(&mut self, h: u64, q: &K::Q) -> Result<(usize, bool), Oom> {
        if let Some(p) = on_index!(self, G => self.find_h::<G>(h, q).map(|s| self.position::<G>(s))) { return Ok((p, false)); }
        if self.len == self.room { self.grow(1)?; }
        let p = self.len as usize;
        on_index!(self, G => self.place::<G>(h, p));
        unsafe {
            self.key(p).write(K::own(q));
            if P::Keep::ON { self.keep(p).write(P::Keep::of(h)); }
        }
        self.len += 1;
        Ok((p, true))
    }
    /// Takes the item at `p` out and moves the last one there.
    #[inline(always)]
    fn take(&mut self, p: usize) {
        self.len -= 1;
        let last = self.len as usize;
        unsafe {
            self.key(p).drop_in_place();
            if p != last {
                ptr::copy_nonoverlapping(self.key(last), self.key(p), 1);
                if P::Keep::ON && self.groups > 0 { ptr::copy_nonoverlapping(self.keep(last), self.keep(p), 1); }
            }
        }
    }
    #[inline(always)]
    fn remove_slot<G: Group>(&mut self, h: u64, s: (usize, usize)) {
        let (p, last) = (self.position::<G>(s), self.len as usize - 1);
        self.erase::<G>(h, s);
        if p != last {
            let (g, i) = self.slot::<G>(self.rehash(last), |x| x == last).unwrap();
            unsafe { &mut *self.group::<G>(g) }.move_to(i, p, self.bits());
        }
        self.take(p);
    }
    #[inline(always)]
    fn remove_h(&mut self, h: u64, q: &K::Q) -> bool {
        on_index!(self, G => {
            let Some(s) = self.find_h::<G>(h, q) else { return false };
            self.remove_slot::<G>(h, s);
        });
        true
    }
    #[inline(always)]
    fn remove_at(&mut self, p: usize) {
        assert!(p < self.len as usize);
        if self.groups == 0 { return self.take(p); }
        let h = self.rehash(p);
        on_index!(self, G => {
            let s = self.slot::<G>(h, |x| x == p).unwrap();
            self.remove_slot::<G>(h, s);
        })
    }

    // ------------------------------------------------ many items
    /// Bit j: is `items[j]` in this set? At most 16. A full 16 is prefetched: groups, then items, then compared.
    #[inline(always)]
    fn present(&self, items: &[K]) -> u32 {
        if self.groups > 0 && let Ok(items) = <&[K; 16]>::try_from(items) { return on_index!(self, G => self.present16::<G>(items)); }
        items.iter().enumerate().fold(0, |m, (j, k)| m | (self.has(k.borrow()) as u32) << j)
    }
    #[inline(always)]
    fn present16<G: Group>(&self, items: &[K; 16]) -> u32 {
        let (hashes, first) = self.look16::<G>(items);
        let mut found = 0;
        for j in 0..16 {
            let q: &K::Q = items[j].borrow();
            let hit = if first[j] != u32::MAX {
                (unsafe { (*self.key(first[j] as usize)).borrow() == q }) || self.find_h::<G>(hashes[j], q).is_some()
            } else {
                (unsafe { &*self.group::<G>(self.home(hashes[j])) }).passed(hashes[j]) && self.find_h::<G>(hashes[j], q).is_some()
            };
            found |= (hit as u32) << j;
        }
        found
    }
    /// The hashes of 16 items, and for each the first position its home group offers, or u32::MAX. Groups and items
    /// are on their way into the cache afterwards.
    #[inline(always)]
    fn look16<G: Group>(&self, items: &[K; 16]) -> ([u64; 16], [u32; 16]) {
        let hashes: [u64; 16] = std::array::from_fn(|j| {
            let h = self.hash(items[j].borrow());
            prefetch(self.group::<G>(self.home(h)));
            h
        });
        let bits = self.bits();
        let first = std::array::from_fn(|j| {
            let group = unsafe { &*self.group::<G>(self.home(hashes[j])) };
            let m = group.matching(G::tag(hashes[j], bits), bits);
            if m == 0 { return u32::MAX; }
            let p = group.position(m.trailing_zeros() as usize, bits);
            prefetch(self.key(p));
            p as u32
        });
        (hashes, first)
    }

    /// Keeps the items whose presence in `other` is `keep`, in their order, and builds the index again.
    fn compact(&mut self, other: &Self, keep: bool) {
        let len = self.len as usize;
        let (mut kept, mut at) = (0, 0);
        while at < len {
            let n = (len - at).min(16);
            let m = other.present(unsafe { std::slice::from_raw_parts(self.key(at), n) });
            for j in 0..n {
                let (p, stays) = (at + j, (m >> j & 1 == 1) == keep);
                unsafe {
                    if std::mem::needs_drop::<K>() && !stays { self.key(p).drop_in_place(); continue; }
                    // Integers are written always and counted only when they stay: no branch to mispredict.
                    ptr::copy(self.key(p), self.key(kept), 1);
                    if P::Keep::ON && self.groups > 0 { ptr::copy(self.keep(p), self.keep(kept), 1); }
                }
                kept += stays as usize;
            }
            at += n;
        }
        self.len = kept as u32;
        if kept < len && self.groups > 0 { self.fill(self.groups as usize); }
    }
    /// The same by removing one at a time from the back. `batch` asks `other` about 16 at once.
    fn swap_out(&mut self, other: &Self, keep: bool, batch: bool) {
        let mut end = self.len as usize;
        while end > 0 {
            let n = if batch { 16.min(end) } else { 1 };
            let at = end - n;
            let m = other.present(unsafe { std::slice::from_raw_parts(self.key(at), n) });
            for j in (0..n).rev() { if (m >> j & 1 == 1) != keep { self.remove_at(at + j); } }
            end = at;
        }
    }
    /// Intersection by walking `other`: each of its items found here is swapped to the front, the rest is dropped.
    fn gather(&mut self, other: &Self) {
        if self.groups == 0 { return self.compact(other, true); }
        let kept = on_index!(self, G => self.gather_as::<G>(other));
        let len = std::mem::replace(&mut self.len, kept as u32) as usize;
        if std::mem::needs_drop::<K>() { for p in kept..len { unsafe { self.key(p).drop_in_place() } } }
        if kept < len { self.fill(self.groups as usize); }
    }
    fn gather_as<G: Group>(&mut self, other: &Self) -> usize {
        let mut kept = 0;
        let mut one = |set: &mut Self, h: u64, q: &K::Q| {
            let Some(s) = set.find_h::<G>(h, q) else { return };
            let p = set.position::<G>(s);
            debug_assert!(p >= kept); // the items of a set are distinct
            if p != kept {
                // The index must stay right for the item that makes way. The one found is not looked up again.
                let (g, i) = set.slot::<G>(set.rehash(kept), |x| x == kept).unwrap();
                unsafe {
                    (*set.group::<G>(g)).move_to(i, p, set.bits());
                    (*set.group::<G>(s.0)).move_to(s.1, kept, set.bits());
                    ptr::swap(set.key(p), set.key(kept));
                    if P::Keep::ON { ptr::swap(set.keep(p), set.keep(kept)); }
                }
            }
            kept += 1;
        };
        let items = other.as_items();
        let (chunks, rest) = items.as_chunks::<16>();
        for chunk in chunks {
            let (hashes, _) = self.look16::<G>(chunk);
            for j in 0..16 { one(self, hashes[j], chunk[j].borrow()); }
        }
        for k in rest { one(self, self.hash(k.borrow()), k.borrow()); }
        kept
    }
    fn remove16(&mut self, items: &[K]) {
        let (chunks, rest) = items.as_chunks::<16>();
        for chunk in chunks {
            if self.groups == 0 { for k in chunk { self.remove(k.borrow()); } continue; }
            let (hashes, _) = on_index!(self, G => self.look16::<G>(chunk));
            for j in 0..16 { self.remove_h(hashes[j], chunk[j].borrow()); }
        }
        for k in rest { self.remove(k.borrow()); }
    }
    fn add16(&mut self, items: &[K]) -> Result<(), Oom> {
        let (chunks, rest) = items.as_chunks::<16>();
        for chunk in chunks {
            if self.groups == 0 { for k in chunk { self.put(k.borrow())?; } continue; }
            let (hashes, _) = on_index!(self, G => self.look16::<G>(chunk));
            for j in 0..16 { self.put_h(hashes[j], chunk[j].borrow())?; }
        }
        for k in rest { self.put(k.borrow())?; }
        Ok(())
    }

    fn verify_as<G: Group>(&self) {
        let mut passed = vec![[0u32; 8]; self.groups as usize];
        for p in 0..self.len as usize {
            let q: &K::Q = unsafe { (*self.key(p)).borrow() };
            let h = self.hash(q);
            assert_eq!(self.rehash(p), P::Keep::of(h).hash(|| h));
            let s = self.find_h::<G>(h, q).expect("reachable");
            assert_eq!(self.position::<G>(s), p);
            let mut g = self.home(h);
            while g != s.0 { passed[g][counter(h) as usize / 4] += 1; g = self.next(g); }
        }
        let mut used = 0;
        for g in 0..self.groups as usize {
            let group = unsafe { &mut *self.group::<G>(g) };
            used += G::SLOTS - group.free().count_ones() as usize;
            for c in 0..8 {
                let n = *group.over() >> (c * 4) & 15;
                assert!(n == 15 || n == passed[g][c], "counter {n} for {}", passed[g][c]);
            }
        }
        assert_eq!(used, self.len as usize);
    }
    fn probes_as<G: Group>(&self) -> (f64, f64) {
        let path = |h: u64, end: Option<usize>| {
            let (mut g, mut n) = (self.home(h), 1);
            while end.map_or(unsafe { &*self.group::<G>(g) }.passed(h), |e| e != g) { g = self.next(g); n += 1; }
            n
        };
        let hits: usize = self.as_items().iter().map(|k| {
            let h = self.hash(k.borrow());
            path(h, Some(self.find_h::<G>(h, k.borrow()).unwrap().0))
        }).sum();
        let misses: usize = (0..4096).map(|i| path(mix(mix(i)), None)).sum();
        (hits as f64 / self.len as f64, misses as f64 / 4096.0)
    }
}
impl<K: Key, H: Hash64, P: Policy> Drop for Split<K, H, P> {
    fn drop(&mut self) {
        if std::mem::needs_drop::<K>() { for p in 0..self.len as usize { unsafe { self.key(p).drop_in_place() } } }
        self.free();
    }
}

impl<K: Key, H: Hash64, P: Policy> SetOf<K> for Split<K, H, P> {
    const POSITIONS: bool = true;
    type Ids = Self;
    fn new() -> Self { Self::empty(H::new()) }
    #[inline]
    fn has(&self, q: &K::Q) -> bool {
        if self.groups == 0 { return self.scan(q).is_some(); }
        let h = self.hash(q);
        on_index!(self, G => self.find_h::<G>(h, q).is_some())
    }
    #[inline]
    fn find(&self, q: &K::Q) -> Option<usize> {
        if self.groups == 0 { return self.scan(q); }
        let h = self.hash(q);
        on_index!(self, G => self.find_h::<G>(h, q).map(|s| self.position::<G>(s)))
    }
    #[inline]
    fn add(&mut self, q: &K::Q) -> Result<bool, Oom> { self.put(q).map(|(_, new)| new) }
    #[inline]
    fn find_or_add(&mut self, q: &K::Q) -> Result<usize, Oom> { self.put(q).map(|(p, _)| p) }
    #[inline]
    fn remove(&mut self, q: &K::Q) -> bool {
        if self.groups == 0 { return self.scan(q).map(|p| self.take(p)).is_some(); }
        self.remove_h(self.hash(q), q)
    }
    fn reserve(&mut self, more: usize) -> Result<(), Oom> { self.grow(more) }
    fn len(&self) -> usize { self.len as usize }
    fn clear(&mut self) {
        if std::mem::needs_drop::<K>() { for p in 0..self.len as usize { unsafe { self.key(p).drop_in_place() } } }
        self.len = 0;
        if self.groups > 0 { unsafe { self.index.write_bytes(0, self.groups as usize * 64) }; }
    }
    #[inline]
    fn each(&self, f: impl FnMut(&K)) { self.as_items().iter().for_each(f) }
    fn items(&self) -> Option<&[K]> { Some(self.as_items()) }

    const ALL: &'static [&'static str] = &["each", "each16"];
    fn contains_all(&self, other: &Self, way: usize) -> bool {
        let items = other.as_items();
        if way == 0 { items.iter().all(|k| self.has(k.borrow())) }
        else { items.chunks(16).all(|c| self.present(c) == !0 >> (32 - c.len())) }
    }
    const KEEP: &'static [&'static str] = &["swap", "swap16", "compact", "walk_other"];
    fn keep_only(&mut self, other: &Self, way: usize) {
        match way { 0 | 1 => self.swap_out(other, true, way == 1), 2 => self.compact(other, true), _ => self.gather(other) }
    }
    const REMOVE: &'static [&'static str] = &["each", "each16", "compact", "swap16"];
    fn remove_all(&mut self, other: &Self, way: usize) {
        match way {
            0 => for k in other.as_items() { self.remove(k.borrow()); },
            1 => self.remove16(other.as_items()),
            2 => self.compact(other, false),
            _ => self.swap_out(other, false, true),
        }
    }
    const UNION: &'static [&'static str] = &["each", "each16"];
    fn add_all(&mut self, other: &Self, way: usize) -> Result<(), Oom> {
        if way == 1 { return self.add16(other.as_items()); }
        for k in other.as_items() { self.put(k.borrow())?; }
        Ok(())
    }

    fn verify(&self) {
        assert!(self.len <= self.room);
        if self.groups == 0 {
            assert!(self.len as usize <= P::SCAN);
            for (p, k) in self.as_items().iter().enumerate() { assert_eq!(self.scan(k.borrow()), Some(p)); }
            return;
        }
        assert!(self.room as usize <= Self::capacity(self.groups as usize));
        on_index!(self, G => self.verify_as::<G>())
    }
    fn probes(&self) -> Option<(f64, f64)> {
        if self.groups == 0 { return None; }
        Some(on_index!(self, G => self.probes_as::<G>()))
    }
}
/// A position is an id, and `items[id]` is the way back.
impl<K: Key, H: Hash64, P: Policy> Ids<K> for Split<K, H, P> {
    fn new() -> Self { <Self as SetOf<K>>::new() }
    #[inline]
    fn id(&mut self, q: &K::Q) -> Result<usize, Oom> { self.find_or_add(q) }
}
