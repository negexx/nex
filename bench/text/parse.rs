use crate::common::*;
use crate::simd::*;
use std::arch::x86_64::*;

extern "C" { fn cpp_parse(t: *const u8, r: *const Span, n: usize) -> u64; }

/// A text with a byte that is not a digit is `Invalid`, also when it is too long for the type.
#[derive(Clone, Copy, PartialEq, Debug)]
pub enum E { Empty, Invalid, Range }
type R = Result<u64, E>;

fn std_parse(b: &[u8]) -> R {
    use std::num::IntErrorKind::*;
    text(b).parse::<u64>().map_err(|e| match e.kind() { Empty => E::Empty, PosOverflow => E::Range, _ => E::Invalid })
}
/// A check for overflow at every digit.
#[inline]
fn checked(b: &[u8]) -> R {
    if b.is_empty() { return Err(E::Empty); }
    let mut v = 0u64;
    for (i, &c) in b.iter().enumerate() {
        let d = c.wrapping_sub(b'0');
        if d > 9 { return Err(E::Invalid); }
        match v.checked_mul(10).and_then(|x| x.checked_add(d as u64)) {
            Some(x) => v = x,
            None => return Err(if b[i..].iter().all(u8::is_ascii_digit) { E::Range } else { E::Invalid }),
        }
    }
    Ok(v)
}
pub fn checked_for_log(b: &[u8]) -> Option<u64> { checked(b).ok() }
/// 19 digits always fit, so only longer texts need the checks.
#[inline]
fn plain(b: &[u8]) -> R {
    if b.len() > 19 { return checked(b); }
    if b.is_empty() { return Err(E::Empty); }
    let mut v = 0u64;
    for &c in b {
        let d = c.wrapping_sub(b'0');
        if d > 9 { return Err(E::Invalid); }
        v = v * 10 + d as u64;
    }
    Ok(v)
}

const ZEROS: u64 = 0x3030303030303030;
/// Eight ASCII digits, the first in the lowest byte.
#[inline(always)]
fn eight(x: u64) -> u64 {
    let x = x.wrapping_sub(ZEROS);
    let x = x.wrapping_mul(10).wrapping_add(x >> 8);
    ((x & 0x000000FF000000FF).wrapping_mul(0x000F424000000064).wrapping_add((x >> 16 & 0x000000FF000000FF).wrapping_mul(0x0000271000000001))) >> 32
}
/// Has a high bit set somewhere unless all eight bytes are digits.
#[inline(always)]
fn bad(x: u64) -> u64 { (x.wrapping_add(0x4646464646464646) | x.wrapping_sub(ZEROS)) & 0x8080808080808080 }
/// n < 8 digits, moved up so that '0' fills the front.
#[inline(always)]
unsafe fn few(p: *const u8, n: usize) -> u64 {
    let x = load_upto8(p, n);
    if n == 0 { ZEROS } else { x << (64 - 8 * n) | ZEROS >> (8 * n) }
}
/// The first n digits, 1 to 8, of a text of 8 or more.
#[inline(always)]
unsafe fn head(p: *const u8, n: usize) -> u64 {
    let x = r8(p);
    if n == 8 { x } else { x << (64 - 8 * n) | ZEROS >> (8 * n) }
}
#[cold]
#[inline(never)]
fn long(b: &[u8]) -> R {
    let k = b.iter().position(|&c| c != b'0').unwrap_or(b.len() - 1);
    if b.len() - k <= 20 { return if k == 0 { checked(b) } else { swar(&b[k..]) }; }
    Err(if b[k..].iter().all(u8::is_ascii_digit) { E::Range } else { E::Invalid })
}
/// Eight digits per step, no loop over digits. Reads only the text.
#[inline]
pub fn swar(b: &[u8]) -> R {
    let (p, n) = (b.as_ptr(), b.len());
    unsafe {
        if n <= 8 {
            if n == 0 { return Err(E::Empty); }
            let x = if n == 8 { r8(p) } else { few(p, n) };
            return if bad(x) == 0 { Ok(eight(x)) } else { Err(E::Invalid) };
        }
        if n <= 16 {
            let (x, y) = (head(p, n - 8), r8(p.add(n - 8)));
            return if bad(x) | bad(y) == 0 { Ok(eight(x) * 100_000_000 + eight(y)) } else { Err(E::Invalid) };
        }
        if n <= 20 {
            let (w, x, y) = (head(p, n - 16), r8(p.add(n - 16)), r8(p.add(n - 8)));
            if bad(w) | bad(x) | bad(y) != 0 { return Err(E::Invalid); }
            return top(eight(w), eight(x) * 100_000_000 + eight(y));
        }
    }
    long(b)
}
#[inline(always)]
fn top(hi: u64, lo: u64) -> R { hi.checked_mul(10_000_000_000_000_000).and_then(|h| h.checked_add(lo)).ok_or(E::Range) }
/// One loop for the short numbers that are most common, eight digits per step after that.
#[inline]
pub fn mixed(b: &[u8]) -> R { if b.len() <= 3 { plain(b) } else { swar(b) } }

/// 16 digits in one vector. May read before the text, inside its page.
#[target_feature(enable = "sse4.1")]
#[inline]
unsafe fn sixteen(p: *const u8, n: usize) -> Option<u64> {
    static KEEP: [u8; 32] = { let mut t = [0u8; 32]; let mut i = 16; while i < 32 { t[i] = 255; i += 1; } t };
    let d = _mm_sub_epi8(_mm_loadu_si128(p.add(n).sub(16).cast()), _mm_set1_epi8(b'0' as i8));
    let d = _mm_and_si128(d, _mm_loadu_si128(KEEP.as_ptr().add(n).cast()));
    let nine = _mm_set1_epi8(9);
    if _mm_movemask_epi8(_mm_cmpeq_epi8(_mm_max_epu8(d, nine), nine)) != 0xFFFF { return None; }
    let x = _mm_maddubs_epi16(d, _mm_set1_epi16(0x010A));
    let x = _mm_madd_epi16(x, _mm_set1_epi32(0x0001_0064));
    let x = _mm_packus_epi32(x, x);
    let x = _mm_cvtsi128_si64(_mm_madd_epi16(x, _mm_set1_epi32(0x0001_2710))) as u64;
    Some((x & 0xFFFFFFFF) * 100_000_000 + (x >> 32))
}
#[target_feature(enable = "sse4.1")]
unsafe fn sse41_(b: &[u8]) -> R {
    let (p, n) = (b.as_ptr(), b.len());
    if n <= 16 {
        if n == 0 { return Err(E::Empty); }
        // The text starts in the first bytes of a page: one time in 256 or fewer.
        if (p as usize + n) & 4095 < 16 && (p as usize & 4095) < 16 { return swar(b); }
        return sixteen(p, n).ok_or(E::Invalid);
    }
    if n <= 20 {
        let (w, lo) = (head(p, n - 16), sixteen(p.add(n - 16), 16));
        return match lo { Some(lo) if bad(w) == 0 => top(eight(w), lo), _ => Err(E::Invalid) };
    }
    long(b)
}
fn sse41(b: &[u8]) -> R { unsafe { sse41_(b) } }
#[inline(never)] fn checked_call(b: &[u8]) -> R { checked(b) }
#[inline(never)] fn plain_call(b: &[u8]) -> R { plain(b) }
#[inline(never)] fn swar_call(b: &[u8]) -> R { swar(b) }
#[inline(never)] fn mixed_call(b: &[u8]) -> R { mixed(b) }
const ALL: &[(&str, fn(&[u8]) -> R)] = &[("rust_parse", std_parse), ("digit_checked", checked_call), ("digit_plain19", plain_call),
    ("swar", swar_call), ("short_loop_then_swar", mixed_call), ("sse41", sse41)];

pub fn bench(b: &Bench) {
    type D = (String, Vec<Span>);
    let mut cases: Vec<(String, usize, usize)> = (1..=20).map(|d| (format!("digits{d}"), d, d)).collect();
    cases.extend([("mix1to3", 1, 3), ("mix1to5", 1, 5), ("mix5to10", 5, 10), ("mix1to20", 1, 20)].map(|(n, a, z)| (n.to_string(), a, z)));
    for (name, lo, hi) in cases {
        let data = |seed: u64| {
            let (mut r, mut t, mut v) = (Rng(seed), String::new(), Vec::new());
            for _ in 0..65536 {
                let d = r.range(lo, hi);
                let s = r.digits(d).to_string();
                v.push(Span { off: t.len() as u32, len: s.len() as u32 });
                t += &s;
                t.push(' ');
            }
            ((t, v), 65536)
        };
        let mut vs: Vec<Variant<D>> = ALL.iter().map(|&(name, f)| -> Variant<D> {
            (name, Box::new(move |d| d.1.iter().fold(0u64, |a, s| a.wrapping_add(f(s.of(d.0.as_bytes())).unwrap()))))
        }).collect();
        vs.push(("cpp_from_chars", Box::new(|d| unsafe { cpp_parse(d.0.as_ptr(), d.1.as_ptr(), d.1.len()) })));
        // Inlined into the loop, as a compiler could do for this one.
        vs.push(("swar_inlined", Box::new(|d| d.1.iter().fold(0u64, |a, s| a.wrapping_add(swar(s.of(d.0.as_bytes())).unwrap())))));
        b.run("parse", &name, 11, data, vs);
    }
}

pub fn verify() {
    let g = Guard::new();
    let mut r = Rng(13);
    let mut checks = 0u64;
    let reference = |b: &[u8]| -> R {
        if b.is_empty() { return Err(E::Empty); }
        if !b.iter().all(u8::is_ascii_digit) { return Err(E::Invalid); }
        let mut v = 0u128;
        for &c in b { v = v * 10 + (c - b'0') as u128; if v > u64::MAX as u128 { return Err(E::Range); } }
        Ok(v as u64)
    };
    let mut one = |b: &[u8]| {
        let want = reference(b);
        for s in [g.end(b), g.start(b)] {
            for (n, f) in &ALL[1..] { assert_eq!(f(s), want, "{n} {:?}", s); }
            if want.is_ok() { assert_eq!(std_parse(s), want); }
        }
        checks += 1;
    };
    one(b"");
    for v in 0..200_000u64 { one(v.to_string().as_bytes()); }
    for v in (0..=20).flat_map(|k| { let p = if k == 20 { u64::MAX } else { 10u64.pow(k) }; [p.wrapping_sub(1), p, p.saturating_add(1)] }) { one(v.to_string().as_bytes()); }
    for v in 0..2000u128 { one((u64::MAX as u128 - 1000 + v).to_string().as_bytes()); }
    // Every byte value at every place of every length.
    for n in 1..=26 { for at in 0..n { for c in 0..=255u8 {
        let mut b: Vec<u8> = (0..n).map(|_| b'0' + r.below(10) as u8).collect();
        b[at] = c;
        one(&b);
    } } }
    for _ in 0..300_000 {
        let n = r.range(1, 24);
        let zeros = if r.below(4) == 0 { r.below(n + 1) } else { 0 };
        let b: Vec<u8> = (0..n).map(|i| if i < zeros { b'0' } else { b'0' + r.below(10) as u8 }).collect();
        one(&b);
    }
    one("0".repeat(100).as_bytes());
    one(("0".repeat(100) + "18446744073709551615").as_bytes());
    one(("0".repeat(100) + "18446744073709551616").as_bytes());
    eprintln!("parse: {checks} texts, each at both page edges, equal the reference");
}
