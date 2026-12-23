// Harness, random numbers, counting allocator, guard pages, corpora.
use std::alloc::{GlobalAlloc, Layout, System};
use std::hint::black_box;
use std::sync::atomic::{AtomicUsize, Ordering::Relaxed};
use std::time::Instant;

pub const NONE: usize = usize::MAX;

// ---------------------------------------------------------------- allocation counters (one thread, plain adds)
static LIVE: AtomicUsize = AtomicUsize::new(0);
static PEAK: AtomicUsize = AtomicUsize::new(0);
static CALLS: AtomicUsize = AtomicUsize::new(0);
#[inline]
fn plus(n: usize) {
    let l = LIVE.load(Relaxed).wrapping_add(n);
    LIVE.store(l, Relaxed);
    CALLS.store(CALLS.load(Relaxed) + 1, Relaxed);
    if l > PEAK.load(Relaxed) { PEAK.store(l, Relaxed); }
}
#[inline]
fn minus(n: usize) { LIVE.store(LIVE.load(Relaxed).wrapping_sub(n), Relaxed); }
pub struct Counting;
unsafe impl GlobalAlloc for Counting {
    #[inline]
    unsafe fn alloc(&self, l: Layout) -> *mut u8 { plus(l.size()); System.alloc(l) }
    #[inline]
    unsafe fn dealloc(&self, p: *mut u8, l: Layout) { minus(l.size()); System.dealloc(p, l) }
    unsafe fn alloc_zeroed(&self, l: Layout) -> *mut u8 { plus(l.size()); System.alloc_zeroed(l) }
    unsafe fn realloc(&self, p: *mut u8, l: Layout, n: usize) -> *mut u8 {
        plus(n);
        let q = System.realloc(p, l, n);
        minus(l.size());
        q
    }
}
/// The C++ `operator new` and `delete` report here, so both languages are counted alike.
#[no_mangle] pub extern "C" fn tb_plus(n: usize) { plus(n) }
#[no_mangle] pub extern "C" fn tb_minus(n: usize) { minus(n) }
pub fn live() -> usize { LIVE.load(Relaxed) }
pub fn peak() -> usize { PEAK.load(Relaxed) }
pub fn calls() -> usize { CALLS.load(Relaxed) }
pub fn reset_peak() { PEAK.store(live(), Relaxed) }

// ---------------------------------------------------------------- Windows
#[repr(C)]
#[derive(Default)]
struct Counters { cb: u32, faults: u32, a: [usize; 8], private: usize }
#[link(name = "kernel32")]
extern "system" {
    fn VirtualAlloc(p: *mut u8, n: usize, t: u32, f: u32) -> *mut u8;
    fn VirtualProtect(p: *mut u8, n: usize, f: u32, old: *mut u32) -> i32;
    fn GetCurrentThread() -> isize;
    fn GetCurrentProcess() -> isize;
    fn SetThreadAffinityMask(h: isize, m: usize) -> usize;
    fn SetPriorityClass(h: isize, c: u32) -> i32;
    fn K32GetProcessMemoryInfo(h: isize, c: *mut Counters, n: u32) -> i32;
}
pub fn pin(cpu: usize) { unsafe { SetThreadAffinityMask(GetCurrentThread(), 1 << cpu); SetPriorityClass(GetCurrentProcess(), 0x80); } }
pub fn idle_priority() { unsafe { SetPriorityClass(GetCurrentProcess(), 0x40); } }
pub fn private_bytes() -> usize {
    let mut c = Counters { cb: size_of::<Counters>() as u32, ..Default::default() };
    unsafe { K32GetProcessMemoryInfo(GetCurrentProcess(), &mut c, c.cb) };
    c.private
}

/// Four usable pages with an unreadable page on each side.
pub struct Guard(*mut u8);
const ROOM: usize = 4 * 4096;
impl Guard {
    pub fn new() -> Self {
        unsafe {
            let p = VirtualAlloc(std::ptr::null_mut(), ROOM + 8192, 0x3000, 4);
            assert!(!p.is_null());
            let mut old = 0;
            assert!(VirtualProtect(p, 4096, 1, &mut old) != 0 && VirtualProtect(p.add(4096 + ROOM), 4096, 1, &mut old) != 0);
            Guard(p.add(4096))
        }
    }
    /// The bytes, ending exactly at the unreadable page.
    pub fn end(&self, b: &[u8]) -> &'static [u8] { let r = self.end_room(b.len()); r.copy_from_slice(b); r }
    /// The bytes, starting right after the unreadable page.
    pub fn start(&self, b: &[u8]) -> &'static [u8] {
        assert!(b.len() <= ROOM);
        unsafe { let r = std::slice::from_raw_parts_mut(self.0, b.len()); r.copy_from_slice(b); r }
    }
    pub fn end_room(&self, n: usize) -> &'static mut [u8] {
        assert!(n <= ROOM);
        unsafe { std::slice::from_raw_parts_mut(self.0.add(ROOM - n), n) }
    }
}

// ---------------------------------------------------------------- random numbers and text
#[derive(Clone)]
pub struct Rng(pub u64);
impl Rng {
    #[inline]
    pub fn next(&mut self) -> u64 {
        self.0 = self.0.wrapping_add(0x9E3779B97F4A7C15);
        let mut z = self.0;
        z = (z ^ z >> 30).wrapping_mul(0xBF58476D1CE4E5B9);
        z = (z ^ z >> 27).wrapping_mul(0x94D049BB133111EB);
        z ^ z >> 31
    }
    #[inline]
    pub fn below(&mut self, n: usize) -> usize { ((self.next() as u128 * n as u128) >> 64) as usize }
    pub fn range(&mut self, lo: usize, hi: usize) -> usize { lo + self.below(hi - lo + 1) }
    pub fn f(&mut self) -> f64 { (self.next() >> 11) as f64 / (1u64 << 53) as f64 }
    pub fn pick<'a, T>(&mut self, s: &'a [T]) -> &'a T { &s[self.below(s.len())] }
    /// An index below n, small ones much more often (close to Zipf with exponent 1).
    pub fn zipf(&mut self, n: usize) -> usize { (((n as f64 + 1.0).powf(self.f())) as usize - 1).min(n - 1) }
    /// Exactly `d` decimal digits (at most 20, below 2^64), no leading zero unless d = 1.
    pub fn digits(&mut self, d: usize) -> u64 {
        if d == 1 { return self.below(10) as u64; }
        let lo = 10u64.pow(d as u32 - 1);
        let hi = if d == 20 { u64::MAX } else { lo * 10 - 1 };
        lo + self.next() % (hi - lo + 1)
    }
}
pub fn letters(r: &mut Rng, n: usize) -> String {
    const F: &[u8] = b"eeeeeeeeeeeetttttttttaaaaaaaaooooooooiiiiiiinnnnnnnsssssshhhhhhrrrrrrddddllllcccuuummmwwffggyyppbbvkjxqz";
    (0..n).map(|_| *r.pick(F) as char).collect()
}
/// English-like text: Zipf words, punctuation, capitals, now and then a number.
pub fn prose(seed: u64, bytes: usize) -> String {
    let mut r = Rng(seed);
    let words: Vec<String> = (0..4096).map(|i| { let n = if i < 64 { r.range(1, 4) } else { r.range(3, 11) }; letters(&mut r, n) }).collect();
    let mut s = String::with_capacity(bytes + 32);
    while s.len() < bytes {
        let w = &words[r.zipf(words.len())];
        match r.below(40) {
            0 => { s.push(w.as_bytes()[0].to_ascii_uppercase() as char); s.push_str(&w[1..]); }
            1 => s.push_str(&r.below(10000).to_string()),
            _ => s.push_str(w),
        }
        s.push_str(match r.below(60) { 0..=3 => ", ", 4..=6 => ". ", 7 => ".\n", 8 => "-", 9 => " (", _ => " " });
    }
    s.truncate(bytes);
    s
}

/// A piece of a shared text. The layout is known to the C++ side.
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct Span { pub off: u32, pub len: u32 }
impl Span {
    #[inline(always)]
    pub fn of(self, t: &[u8]) -> &[u8] { unsafe { t.get_unchecked(self.off as usize..self.off as usize + self.len as usize) } }
}
#[inline(always)]
pub fn text(b: &[u8]) -> &str { unsafe { std::str::from_utf8_unchecked(b) } }

// ---------------------------------------------------------------- timing
pub struct Bench { pub filter: Vec<String>, pub check: bool, pub rounds: usize }
pub type Variant<'a, D> = (&'static str, Box<dyn FnMut(&D) -> u64 + 'a>);
#[macro_export]
macro_rules! variants { ($($n:expr => $f:expr),* $(,)?) => { vec![$(($n, Box::new($f) as Box<dyn FnMut(&_) -> u64>)),*] } }

impl Bench {
    /// `filter` words are matched as "group/case/variant"; every word given must occur, `|` separates alternatives.
    pub fn wants(&self, name: &str) -> bool { self.filter.iter().all(|f| f.split('|').any(|x| name.contains(x))) }
    /// True when some variant of this group and case could be wanted: words may also name variants.
    pub fn wants_case(&self, group: &str, case: &str, names: &[&str]) -> bool {
        names.iter().any(|v| self.wants(&format!("{group}/{case}/{v}")))
    }
    /// Every round makes new input; all variants then run on it, in an order that rotates. The results must agree.
    pub fn run<D>(&self, group: &str, case: &str, rounds: usize, mut data: impl FnMut(u64) -> (D, usize), vs: Vec<Variant<D>>) {
        let mut vs: Vec<_> = vs.into_iter().filter(|v| self.wants(&format!("{group}/{case}/{}", v.0))).collect();
        if vs.is_empty() { return; }
        let rounds = if self.check { 1 } else { rounds.min(self.rounds) };
        let mut times = vec![Vec::with_capacity(rounds); vs.len()];
        for round in 0..rounds {
            let (d, ops) = data(0xD1CE + round as u64 * 7919);
            let mut want = None;
            for k in 0..vs.len() {
                let i = (k + round) % vs.len();
                let t = Instant::now();
                let got = black_box(vs[i].1(black_box(&d)));
                times[i].push(t.elapsed().as_nanos() as f64 / ops as f64);
                match want { None => want = Some((got, vs[i].0)), Some((w, n)) => assert_eq!(w, got, "{group}/{case}: {n} and {}", vs[i].0) }
            }
        }
        if self.check { eprintln!("ok {group}/{case} ({} variants agree)", vs.len()); return; }
        for (v, mut t) in vs.iter().zip(times) {
            t.sort_by(f64::total_cmp);
            println!("{group},{case},{},ns/op,{:.3},{:.3}", v.0, t[t.len() / 2], t[0]);
        }
    }
    pub fn row(&self, group: &str, case: &str, variant: &str, unit: &str, v: f64) {
        if !self.check { println!("{group},{case},{variant},{unit},{v:.2},{v:.2}"); }
    }
}
