use crate::common::*;
use crate::simd::*;
use crate::variants;

extern "C" {
    fn cpp_find(h: *const u8, n: usize, q: *const u8, m: usize) -> usize;
    fn cpp_rfind(h: *const u8, n: usize, b: u8) -> usize;
    fn memchr(p: *const u8, b: i32, n: usize) -> *const u8;
}
/// The haystack and the needle; every search returns a position or NONE.
pub type Find = unsafe fn(&[u8], &[u8]) -> usize;

unsafe fn std_find(h: &[u8], q: &[u8]) -> usize { text(h).find(text(q)).unwrap_or(NONE) }
unsafe fn std_char(h: &[u8], q: &[u8]) -> usize { text(h).find(q[0] as char).unwrap_or(NONE) }
unsafe fn cpp(h: &[u8], q: &[u8]) -> usize { cpp_find(h.as_ptr(), h.len(), q.as_ptr(), q.len()) }
unsafe fn c_memchr(h: &[u8], q: &[u8]) -> usize {
    let r = memchr(h.as_ptr(), q[0] as i32, h.len());
    if r.is_null() { NONE } else { r as usize - h.as_ptr() as usize }
}
#[inline(never)] unsafe fn chr_sse2(h: &[u8], q: &[u8]) -> usize { memchr_sse2(h.as_ptr(), h.len(), q[0]) }
unsafe fn chr_avx2(h: &[u8], q: &[u8]) -> usize { memchr_avx2(h.as_ptr(), h.len(), q[0]) }
avx2! {
    /// Look for the first byte, then check. Restarts the search at every false hit.
    fn first_byte(h: &[u8], q: &[u8]) -> usize {
        if q.len() > h.len() { return NONE; }
        let (c, mut i) = (h.len() - q.len() + 1, 0);
        loop {
            let k = memchr_avx2(h.as_ptr().add(i), c - i, q[0]);
            if k == NONE { return NONE; }
            i += k;
            if eq(h.as_ptr().add(i), q.as_ptr(), q.len()) { return i; }
            i += 1;
        }
    }
}
unsafe fn ends_sse2(h: &[u8], q: &[u8]) -> usize {
    if q.len() > h.len() { return NONE; }
    pair_sse2(h.as_ptr(), h.len(), q.as_ptr(), q.len(), 0, q.len() - 1)
}
unsafe fn ends_avx2(h: &[u8], q: &[u8]) -> usize {
    if q.len() > h.len() { return NONE; }
    pair_avx2::<false>(h.as_ptr(), h.len(), q.as_ptr(), q.len(), 0, q.len() - 1)
}
unsafe fn rare_avx2(h: &[u8], q: &[u8]) -> usize {
    if q.len() > h.len() { return NONE; }
    let (a, b) = rare_pair(q);
    pair_avx2::<false>(h.as_ptr(), h.len(), q.as_ptr(), q.len(), a, b)
}
/// The proposed library function: any needle, linear worst case, CPU check at run time.
#[inline(never)]
pub unsafe fn library(h: &[u8], q: &[u8]) -> usize {
    let (n, m) = (h.len(), q.len());
    if m > n { return NONE; }
    if m == 0 { return 0; }
    if !std::arch::is_x86_feature_detected!("avx2") {
        return if m == 1 { memchr_sse2(h.as_ptr(), n, q[0]) } else { text(h).find(text(q)).unwrap_or(NONE) };
    }
    if m == 1 { return memchr_avx2(h.as_ptr(), n, q[0]); }
    // Choosing rare bytes costs a scan of the needle, which a short text does not pay back.
    let (a, b) = if n < 256 || m == 2 { (0, m - 1) } else { rare_pair(q) };
    pair_avx2::<true>(h.as_ptr(), n, q.as_ptr(), m, a, b)
}
/// A literal needle: the compiler chose the two bytes.
#[inline(never)]
pub unsafe fn literal(h: &[u8], q: &[u8], at: (usize, usize)) -> usize {
    if q.len() > h.len() { return NONE; }
    pair_avx2::<true>(h.as_ptr(), h.len(), q.as_ptr(), q.len(), at.0, at.1)
}

struct Q { h: Span, q: Vec<u8>, at: (usize, usize) }
const MANY: &[(&str, Find)] = &[
    ("rust_find", std_find), ("cpp_find", cpp), ("first_byte_avx2", first_byte_), ("ends_sse2", ends_sse2),
    ("ends_avx2", ends_avx2), ("rare_avx2", rare_avx2), ("library", library),
];
unsafe fn first_byte_(h: &[u8], q: &[u8]) -> usize { first_byte(h, q) }
const ONE: &[(&str, Find)] = &[
    ("rust_find", std_find), ("rust_find_char", std_char), ("cpp_find", cpp), ("c_memchr", c_memchr),
    ("sse2", chr_sse2), ("avx2", chr_avx2), ("library", library),
];

fn all(d: &(Vec<Q>, &[u8]), f: Find) -> u64 {
    d.0.iter().fold(0u64, |a, q| a.wrapping_mul(3).wrapping_add(unsafe { f(q.h.of(d.1), &q.q) } as u64))
}
pub fn bench(b: &Bench) {
    let corpus = prose(1, 4 << 20);
    let t = corpus.as_bytes();
    for m in [1usize, 2, 8, 32] {
        for n in [16usize, 64, 256, 4096, 65536, 1 << 20] {
            if m > n { continue; }
            for present in [true, false] {
                let case = format!("needle{m}/hay{n}/{}", if present { "present" } else { "absent" });
                let count = ((4 << 20) / n).clamp(8, 32768);
                let data = |seed: u64| {
                    let mut r = Rng(seed);
                    let mut qs = Vec::with_capacity(count);
                    while qs.len() < count {
                        let h = Span { off: r.below(t.len() - n + 1) as u32, len: n as u32 };
                        // Present: a piece of the haystack. Absent: a piece of the text with one letter changed, so that
                        // its bytes are as common as real ones. One byte: a rare letter that is not there.
                        let from = if present { h } else { Span { off: 0, len: t.len() as u32 } }.of(t);
                        let at = r.below(from.len() - m + 1);
                        let mut q = from[at..at + m].to_vec();
                        if !present {
                            match m {
                                1 => q[0] = *r.pick(b"#$%&*+;<>@[]^`{|}~"),
                                2 => q = vec![*r.pick(b"etaoinshrdlucm zqxjk"), *r.pick(b"etaoinshrdlucm.,zqxjkZQXJ")],
                                _ => { let k = r.below(m); q[k] = *r.pick(b"etaoinshrdlucm"); }
                            }
                            if library_ref(h.of(t), &q) != NONE { continue; }
                        }
                        let at = if m > 1 { rare_pair(&q) } else { (0, 0) };
                        qs.push(Q { h, q, at });
                    }
                    ((qs, t), count)
                };
                let mut vs: Vec<Variant<(Vec<Q>, &[u8])>> = Vec::new();
                for &(name, f) in if m == 1 { ONE } else { MANY } { vs.push((name, Box::new(move |d| all(d, f)))); }
                if m > 1 {
                    vs.push(("literal", Box::new(|d| d.0.iter().fold(0u64, |a, q| {
                        a.wrapping_mul(3).wrapping_add(unsafe { literal(q.h.of(d.1), &q.q, q.at) } as u64)
                    }))));
                }
                b.run("find", &case, 11, data, vs);
            }
        }
    }
    // Every place looks right until the middle: quadratic for a plain first-and-last search.
    for (m, n) in [(32usize, 65536usize), (1024, 65536), (4096, 1 << 18)] {
        let (h, q) = hard(m, n);
        let d = |_| (((vec![Q { h: Span { off: 0, len: n as u32 }, q: q.clone(), at: (0, m - 1) }], &h[..])), 1);
        b.run("find", &format!("worst/needle{m}/hay{n}"), 7, d, variants! {
            "rust_find" => |d: &_| all(d, std_find), "cpp_find" => |d: &_| all(d, cpp), "ends_avx2" => |d: &_| all(d, ends_avx2),
            "library" => |d: &_| all(d, library),
        });
    }
    for n in [16usize, 64, 1024] {
        let count = ((4 << 20) / n).min(32768);
        let data = |seed: u64| {
            let mut r = Rng(seed);
            let qs = (0..count).map(|_| {
                let h = Span { off: r.below(t.len() - n + 1) as u32, len: n as u32 };
                Q { h, q: vec![h.of(t)[r.below(n)]], at: (0, 0) }
            }).collect::<Vec<_>>();
            ((qs, t), count)
        };
        b.run("find_last", &format!("byte/hay{n}/present"), 11, data, variants! {
            "rust_rfind_char" => |d: &_| all(d, last_std), "cpp_rfind" => |d: &_| all(d, last_cpp),
            "sse2" => |d: &_| all(d, last_sse2), "avx2" => |d: &_| all(d, last_avx2),
        });
    }
}
fn library_ref(h: &[u8], q: &[u8]) -> usize { text(h).find(text(q)).unwrap_or(NONE) }
unsafe fn last_std(h: &[u8], q: &[u8]) -> usize { text(h).rfind(q[0] as char).unwrap_or(NONE) }
unsafe fn last_cpp(h: &[u8], q: &[u8]) -> usize { cpp_rfind(h.as_ptr(), h.len(), q[0]) }
#[inline(never)] unsafe fn last_sse2(h: &[u8], q: &[u8]) -> usize { memrchr_sse2(h.as_ptr(), h.len(), q[0]) }
unsafe fn last_avx2(h: &[u8], q: &[u8]) -> usize { memrchr_avx2(h.as_ptr(), h.len(), q[0]) }
fn hard(m: usize, n: usize) -> (Vec<u8>, Vec<u8>) {
    let mut q = vec![b'z'; m];
    q[m / 2] = b'e';
    (vec![b'z'; n], q)
}

pub fn verify() {
    let (g, g2) = (Guard::new(), Guard::new());
    let mut r = Rng(5);
    let naive = |h: &[u8], q: &[u8]| (0..(h.len() + 1).saturating_sub(q.len())).find(|&i| &h[i..i + q.len()] == q).unwrap_or(NONE);
    let mut checks = 0u64;
    let mut one = |h0: &[u8], q0: &[u8]| {
        let want = naive(h0, q0);
        for side in 0..2 {
            let (h, q) = if side == 0 { (g.end(h0), g2.end(q0)) } else { (g.start(h0), g2.start(q0)) };
            unsafe {
                let set = if q.len() == 1 { ONE } else { MANY };
                for (n, f) in set { assert_eq!(f(h, q), want, "{n} {:?} in {:?}", text(q), text(h)); }
                if q.len() > 1 {
                    assert_eq!(literal(h, q, rare_pair(q)), want);
                    // Any pair of places must do.
                    let (a, b) = (q.len() / 3, q.len() - 1);
                    if a < b { assert_eq!(literal(h, q, (a, b)), want); }
                } else {
                    let last = h.iter().rposition(|&x| x == q[0]).unwrap_or(NONE);
                    for f in [last_std, last_cpp, last_sse2, last_avx2] as [Find; 4] { assert_eq!(f(h, q), last); }
                }
            }
            checks += 1;
        }
    };
    for round in 0..60_000 {
        let alphabet: &[u8] = [&b"ab"[..], b"zzzzzzze", b"abcdefgh \n"][round % 3];
        let n = if round % 10 == 0 { r.below(1500) } else { r.below(140) };
        let h: Vec<u8> = (0..n).map(|_| *r.pick(alphabet)).collect();
        let m = r.range(1, if round % 7 == 0 { 70 } else { 9 });
        let q: Vec<u8> = if n >= m && round % 2 == 0 {
            let i = if round % 4 == 0 { n - m } else { r.below(n - m + 1) };
            h[i..i + m].to_vec()
        } else { (0..m).map(|_| *r.pick(alphabet)).collect() };
        one(&h, &q);
    }
    // Not ASCII: the linear fallback must restart at a character.
    for _ in 0..4000 {
        let s = |r: &mut Rng, n: usize| (0..n).map(|_| *r.pick(&['é', 'e', 'я', '漢', '😀'])).collect::<String>();
        let h = { let n = r.below(400); s(&mut r, n) };
        let q = { let n = r.range(2, 5); s(&mut r, n) };
        one(h.as_bytes(), q.as_bytes());
    }
    for (m, n) in [(32usize, 3000usize), (500, 4000), (1024, 9000), (64, 16000)] {
        let (mut h, q) = hard(m, n);
        one(&h, &q);
        let at = n - m - 1;
        h[at + m / 2] = b'e';
        one(&h, &q);
        let c = "é".repeat(n / 2);
        let mut q = "é".repeat(m / 2);
        q.replace_range(m / 4 * 2..m / 4 * 2 + 2, "è");
        one(c.as_bytes(), q.as_bytes());
        let k = (n - q.len()) / 2 * 2;
        one((c[..k].to_string() + &q).as_bytes(), q.as_bytes());
    }
    unsafe { assert_eq!(library(b"abc", b""), 0); assert_eq!(library(b"", b""), 0); assert_eq!(library(b"", b"a"), NONE); }
    eprintln!("find: {checks} searches, every routine equals the reference");
}
