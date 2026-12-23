use crate::common::*;
use crate::simd::*;
use std::arch::x86_64::*;

/// Offset of the first bad byte. The flag: the input ended inside a character that was fine so far.
pub type Checked = Result<(), (usize, bool)>;
fn std_check(b: &[u8]) -> Checked { std::str::from_utf8(b).map(|_| ()).map_err(|e| (e.valid_up_to(), e.error_len().is_none())) }

/// Something is wrong at or after `i`, or in a character that runs into it; all before that is fine.
#[cold]
#[inline(never)]
fn locate(b: &[u8], i: usize) -> Checked {
    let mut j = i.min(b.len());
    for back in 1..=3.min(j) { if b[j - back] & 0xC0 != 0x80 { if b[j - back] >= 0xC0 { j -= back; } break; } }
    match std_check(&b[j..]) { Err((at, inc)) => Err((at + j, inc)), Ok(()) => unreachable!("no error found") }
}

/// Skips ASCII 32 bytes at a time, then leaves the rest to std.
unsafe fn ascii_then_std(b: &[u8]) -> Checked {
    let (p, n) = (b.as_ptr(), b.len());
    if n < 16 { return std_check(b); }
    let mut i = 0;
    while i + 32 <= n {
        if _mm_movemask_epi8(_mm_or_si128(_mm_loadu_si128(p.add(i).cast()), _mm_loadu_si128(p.add(i + 16).cast()))) != 0 { break; }
        i += 32;
    }
    std_check(b.get_unchecked(i..)).map_err(|(a, c)| (a + i, c))
}

// ---------------------------------------------------------------- one table step per byte
// The state is a shift. Each entry packs the next state of all nine states, 6 bits each.
const S: [u32; 9] = [0, 6, 12, 18, 24, 30, 36, 42, 48]; // reject, accept, 1, 2, 3 more, after E0, ED, F0, F4
static DFA: [u64; 256] = {
    let mut t = [0u64; 256];
    let mut b = 0;
    while b < 256 {
        let to = if b < 0x80 { S[1] } else if b < 0xC2 { 0 } else if b < 0xE0 { S[2] } else if b == 0xE0 { S[5] } else if b == 0xED { S[6] }
            else if b < 0xF0 { S[3] } else if b == 0xF0 { S[7] } else if b < 0xF4 { S[4] } else if b == 0xF4 { S[8] } else { 0 };
        t[b] |= (to as u64) << S[1];
        if b >= 0x80 && b < 0xC0 {
            t[b] |= (S[1] as u64) << S[2] | (S[2] as u64) << S[3] | (S[3] as u64) << S[4];
            if b >= 0xA0 { t[b] |= (S[2] as u64) << S[5]; } else { t[b] |= (S[2] as u64) << S[6]; }
            if b >= 0x90 { t[b] |= (S[3] as u64) << S[7]; } else { t[b] |= (S[3] as u64) << S[8]; }
        }
        b += 1;
    }
    t
};
fn dfa(b: &[u8]) -> Checked {
    let (mut s, mut i) = (S[1] as u64, 0);
    // Reject is state 0 and stays there, so a check every 16 bytes is enough.
    while i + 16 <= b.len() {
        for k in 0..16 { s = DFA[b[i + k] as usize] >> (s & 63); }
        if s & 63 == 0 { return locate(b, i); }
        i += 16;
    }
    let from = i;
    while i < b.len() { s = DFA[b[i] as usize] >> (s & 63); i += 1; }
    if s & 63 == S[1] as u64 { Ok(()) } else { locate(b, from) }
}

// ---------------------------------------------------------------- Keiser and Lemire's three table lookups
const SHORT: u8 = 1; const LONG: u8 = 2; const OVER3: u8 = 4; const LARGE: u8 = 8;
const SURR: u8 = 16; const OVER2: u8 = 32; const LARGE1000: u8 = 64; const OVER4: u8 = 64; const TWO: u8 = 128;
const CARRY: u8 = SHORT | LONG | TWO;
static T1H: [u8; 16] = [LONG, LONG, LONG, LONG, LONG, LONG, LONG, LONG, TWO, TWO, TWO, TWO, SHORT | OVER2, SHORT, SHORT | OVER3 | SURR, SHORT | LARGE | LARGE1000 | OVER4];
static T1L: [u8; 16] = { let l = CARRY | LARGE | LARGE1000;
    [CARRY | OVER3 | OVER2 | OVER4, CARRY | OVER2, CARRY, CARRY, CARRY | LARGE, l, l, l, l, l, l, l, l, l | SURR, l, l] };
static T2H: [u8; 16] = { let c = LONG | OVER2 | TWO;
    [SHORT, SHORT, SHORT, SHORT, SHORT, SHORT, SHORT, SHORT, c | OVER3 | LARGE1000 | OVER4, c | OVER3 | LARGE, c | SURR | LARGE, c | SURR | LARGE, SHORT, SHORT, SHORT, SHORT] };
static ENDS: [u8; 32] = { let mut t = [255u8; 32]; t[29] = 0xEF; t[30] = 0xDF; t[31] = 0xBF; t };

avx2! { #[inline] fn errors32(x: __m256i, prev: __m256i) -> __m256i {
    let t = |a: &'static [u8; 16]| _mm256_broadcastsi128_si256(_mm_loadu_si128(a.as_ptr().cast()));
    let low = _mm256_set1_epi8(15);
    let mid = _mm256_permute2x128_si256::<0x21>(prev, x);
    let p1 = _mm256_alignr_epi8::<15>(x, mid);
    let hi = |v| _mm256_and_si256(_mm256_srli_epi16::<4>(v), low);
    let special = _mm256_and_si256(_mm256_and_si256(_mm256_shuffle_epi8(t(&T1H), hi(p1)), _mm256_shuffle_epi8(t(&T1L), _mm256_and_si256(p1, low))),
        _mm256_shuffle_epi8(t(&T2H), hi(x)));
    let third = _mm256_subs_epu8(_mm256_alignr_epi8::<14>(x, mid), _mm256_set1_epi8((0xE0u8 - 0x80) as i8));
    let fourth = _mm256_subs_epu8(_mm256_alignr_epi8::<13>(x, mid), _mm256_set1_epi8((0xF0u8 - 0x80) as i8));
    _mm256_xor_si256(_mm256_and_si256(_mm256_or_si256(third, fourth), _mm256_set1_epi8(-128)), special)
} }
avx2! { #[inline] fn unfinished32(x: __m256i) -> __m256i { _mm256_subs_epu8(x, _mm256_loadu_si256(ENDS.as_ptr().cast())) } }
// The first n <= 32 bytes, then zeros.
avx2! { #[inline] fn part32(p: *const u8, n: usize) -> __m256i {
    static KEEP: [u8; 64] = { let mut t = [0u8; 64]; let mut i = 0; while i < 32 { t[i] = 255; i += 1; } t };
    if same_page(p, 32) {
        _mm256_and_si256(_mm256_loadu_si256(p.cast()), _mm256_loadu_si256(KEEP.as_ptr().add(32 - n).cast()))
    } else {
        let mut t = [0u8; 32];
        std::ptr::copy_nonoverlapping(p, t.as_mut_ptr(), n);
        _mm256_loadu_si256(t.as_ptr().cast())
    }
} }
avx2! { fn lookup_avx2_(b: &[u8]) -> Checked {
    let (p, n) = (b.as_ptr(), b.len());
    let (mut i, mut prev, mut open) = (0, _mm256_setzero_si256(), _mm256_setzero_si256());
    while i + 64 <= n {
        let (x, y) = (_mm256_loadu_si256(p.add(i).cast()), _mm256_loadu_si256(p.add(i + 32).cast()));
        if _mm256_movemask_epi8(_mm256_or_si256(x, y)) == 0 {
            if _mm256_testz_si256(open, open) == 0 { return locate(b, i); }
            // ASCII until something else comes.
            i += 64;
            while i + 64 <= n && _mm256_movemask_epi8(_mm256_or_si256(_mm256_loadu_si256(p.add(i).cast()), _mm256_loadu_si256(p.add(i + 32).cast()))) == 0 { i += 64; }
            prev = _mm256_setzero_si256();
            continue;
        }
        let e = _mm256_or_si256(errors32(x, prev), errors32(y, x));
        if _mm256_testz_si256(e, e) == 0 { return locate(b, i); }
        prev = y;
        open = unfinished32(y);
        i += 64;
    }
    while i < n {
        let x = if n - i >= 32 { _mm256_loadu_si256(p.add(i).cast()) } else { part32(p.add(i), n - i) };
        if _mm256_movemask_epi8(x) == 0 {
            if _mm256_testz_si256(open, open) == 0 { return locate(b, i); }
            open = _mm256_setzero_si256();
        } else {
            let e = errors32(x, prev);
            if _mm256_testz_si256(e, e) == 0 { return locate(b, i); }
            // Zeros after a short end make an unfinished character an error above.
            open = unfinished32(x);
        }
        prev = x;
        i += 32;
    }
    if _mm256_testz_si256(open, open) == 0 { return locate(b, n); }
    Ok(())
} }
pub fn lookup_avx2(b: &[u8]) -> Checked { unsafe { lookup_avx2_(b) } }

#[target_feature(enable = "ssse3")]
#[inline]
unsafe fn errors16(x: __m128i, prev: __m128i) -> __m128i {
    let t = |a: &'static [u8; 16]| _mm_loadu_si128(a.as_ptr().cast());
    let low = _mm_set1_epi8(15);
    let p1 = _mm_alignr_epi8::<15>(x, prev);
    let hi = |v| _mm_and_si128(_mm_srli_epi16::<4>(v), low);
    let special = _mm_and_si128(_mm_and_si128(_mm_shuffle_epi8(t(&T1H), hi(p1)), _mm_shuffle_epi8(t(&T1L), _mm_and_si128(p1, low))), _mm_shuffle_epi8(t(&T2H), hi(x)));
    let third = _mm_subs_epu8(_mm_alignr_epi8::<14>(x, prev), _mm_set1_epi8((0xE0u8 - 0x80) as i8));
    let fourth = _mm_subs_epu8(_mm_alignr_epi8::<13>(x, prev), _mm_set1_epi8((0xF0u8 - 0x80) as i8));
    _mm_xor_si128(_mm_and_si128(_mm_or_si128(third, fourth), _mm_set1_epi8(-128)), special)
}
#[target_feature(enable = "ssse3")]
unsafe fn lookup_ssse3_(b: &[u8]) -> Checked {
    let (p, n) = (b.as_ptr(), b.len());
    let zero = _mm_setzero_si128();
    let any = |v| _mm_movemask_epi8(_mm_cmpeq_epi8(v, zero)) != 0xFFFF;
    let (mut i, mut prev, mut open) = (0, zero, zero);
    let mut t = [0u8; 16];
    while i < n {
        let x = if n - i >= 16 { _mm_loadu_si128(p.add(i).cast()) } else {
            std::ptr::copy_nonoverlapping(p.add(i), t.as_mut_ptr(), n - i);
            _mm_loadu_si128(t.as_ptr().cast())
        };
        if _mm_movemask_epi8(x) == 0 {
            if any(open) { return locate(b, i); }
            open = zero;
        } else {
            if any(errors16(x, prev)) { return locate(b, i); }
            open = _mm_subs_epu8(x, _mm_loadu_si128(ENDS.as_ptr().add(16).cast()));
        }
        prev = x;
        i += 16;
    }
    if any(open) { return locate(b, n); }
    Ok(())
}
fn lookup_ssse3(b: &[u8]) -> Checked { unsafe { lookup_ssse3_(b) } }
fn ascii_std(b: &[u8]) -> Checked { unsafe { ascii_then_std(b) } }
/// The proposed library function: short ASCII is answered inline, everything else by the lookups.
fn library(b: &[u8]) -> Checked {
    let (p, n) = (b.as_ptr(), b.len());
    unsafe {
        const HIGH: u64 = 0x8080808080808080;
        if n <= 16 {
            let any = if n >= 8 { r8(p) | r8(p.add(n - 8)) } else { load_upto8(p, n) };
            if any & HIGH == 0 { return Ok(()); }
        } else if n <= 32 {
            if _mm_movemask_epi8(_mm_or_si128(_mm_loadu_si128(p.cast()), _mm_loadu_si128(p.add(n - 16).cast()))) == 0 { return Ok(()); }
        }
    }
    if std::arch::is_x86_feature_detected!("avx2") { lookup_avx2(b) } else { std_check(b) }
}

const ALL: &[(&str, fn(&[u8]) -> Checked)] = &[("rust_from_utf8", std_check), ("ascii_sse2_then_std", ascii_std), ("dfa", dfa),
    ("lookup_ssse3", lookup_ssse3), ("lookup_avx2", lookup_avx2), ("library", library)];

fn sample(kind: &str, seed: u64, bytes: usize) -> String {
    let mut r = Rng(seed);
    let base = prose(seed, bytes);
    let mut s = String::with_capacity(bytes + 8);
    let from = |r: &mut Rng, lo: u32, n: usize| char::from_u32(lo + r.below(n) as u32).unwrap();
    for c in base.chars() {
        if s.len() >= bytes { break; }
        let space = !c.is_ascii_alphabetic();
        match kind {
            "ascii" => s.push(c),
            "latin" => s.push(if !space && r.below(20) == 0 { from(&mut r, 0xE0, 30) } else { c }),
            "cyrillic" => s.push(if space { c } else { from(&mut r, 0x430, 32) }),
            "chinese" => s.push(if space && r.below(3) == 0 { c } else { from(&mut r, 0x4E00, 20000) }),
            _ => s.push(match r.below(8) { 0 => from(&mut r, 0x1F600, 64), 1 => from(&mut r, 0x4E00, 20000), 2 => from(&mut r, 0x430, 32), _ => c }),
        }
    }
    s
}
pub fn bench(b: &Bench) {
    for kind in ["ascii", "latin", "cyrillic", "chinese", "mixed"] {
        let t = sample(kind, 3, 4 << 20);
        for n in [8usize, 24, 100, 1024, 65536, 1 << 20] {
            // Lengths vary by up to half, so that short loops cannot be learned.
            let count = ((4 << 20) / n).clamp(8, 32768);
            let data = |seed: u64| {
                let mut r = Rng(seed);
                let v: Vec<Span> = (0..count).map(|_| {
                    let len = n / 2 + r.below(n + 1);
                    let (mut a, mut z) = { let a = r.below(t.len() - len); (a, a + len) };
                    while !t.is_char_boundary(a) { a -= 1; }
                    while !t.is_char_boundary(z) { z += 1; }
                    Span { off: a as u32, len: (z - a) as u32 }
                }).collect();
                (v, count)
            };
            let vs = ALL.iter().map(|&(name, f)| -> Variant<Vec<Span>> {
                let t = t.as_bytes();
                (name, Box::new(move |d| d.iter().map(|s| f(s.of(t)).is_ok() as u64).sum()))
            }).collect();
            b.run("utf8", &format!("{kind}/{n}"), 11, data, vs);
        }
    }
}

pub fn verify() {
    let g = Guard::new();
    let mut r = Rng(11);
    let mut checks = 0u64;
    let mut one = |b: &[u8]| {
        let want = std_check(b);
        for s in [g.end(b), g.start(b)] {
            for (n, f) in ALL { assert_eq!(f(s), want, "{n} {s:02x?}"); }
        }
        checks += 1;
    };
    // Every sequence of up to three bytes, and four after F0 to F5, at places around the block edges.
    let mut pad = vec![b'a'; 200];
    for v in 0u32..1 << 24 {
        let s = v.to_le_bytes();
        if s[2] != 0 && !(s[0] >= 0xC0 && [0, 0x41, 0x7F, 0x80, 0x8F, 0x90, 0x9F, 0xA0, 0xBF, 0xC0, 0xE1, 0xFF].contains(&s[1])) { continue; }
        if s[2] != 0 && ![0x41, 0x7F, 0x80, 0xBF, 0xC2, 0xFF].contains(&s[2]) { continue; }
        let k = if s[2] != 0 { 3 } else if s[1] != 0 { 2 } else { 1 };
        one(&s[..k]);
        let at = [13, 14, 15, 29, 30, 31, 61, 62, 63, 94, 125, 126][v as usize % 12];
        for tail in [0, 40] {
            pad[at..at + k].copy_from_slice(&s[..k]);
            one(&pad[..at + k + tail]);
            pad[at..at + k].fill(b'a');
        }
    }
    let edge = [0x00, 0x7F, 0x80, 0x8F, 0x90, 0x9F, 0xA0, 0xBF, 0xC0, 0xFF];
    for a in 0xEFu8..=0xF8 { for b in 0..=255u8 { for c in edge { for d in edge {
        let at = 1 + r.below(130);
        pad[at..at + 4].copy_from_slice(&[a, b, c, d]);
        one(&pad[..at + 4 + r.below(66)]);
        pad[at..at + 4].fill(b'a');
    } } } }
    // Valid text, cut anywhere, with some bytes changed.
    for kind in ["ascii", "latin", "cyrillic", "chinese", "mixed"] {
        let t = sample(kind, 4, 100_000);
        for k in 0..20_000 {
            let n = r.below(if k % 8 == 0 { 600 } else { 140 });
            let a = r.below(t.len() - n);
            let mut v = t.as_bytes()[a..a + n].to_vec();
            if k % 2 == 0 { while v.first().is_some_and(|b| b & 0xC0 == 0x80) { v.remove(0); } }
            if k % 3 == 0 && !v.is_empty() { for _ in 0..r.range(1, 2) { let i = r.below(v.len()); v[i] = r.next() as u8; } }
            one(&v);
        }
    }
    eprintln!("utf8: {checks} inputs, each at both page edges, equal std (result, offset, incomplete)");
}
