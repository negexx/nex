// The search primitives. "short" loads may read past either end of the text, but never into another page.
use crate::common::NONE;
use std::arch::x86_64::*;

/// Loading `W` bytes at p stays in p's page.
#[inline(always)]
pub fn same_page(p: *const u8, w: usize) -> bool { p as usize & 4095 <= 4096 - w }
#[inline(always)]
pub unsafe fn r8(p: *const u8) -> u64 { p.cast::<u64>().read_unaligned() }
#[inline(always)]
pub unsafe fn r4(p: *const u8) -> u32 { p.cast::<u32>().read_unaligned() }
#[inline(always)]
pub unsafe fn r2(p: *const u8) -> u16 { p.cast::<u16>().read_unaligned() }

/// The first n <= 8 bytes, zero-extended. Reads only those bytes.
#[inline(always)]
pub unsafe fn load_upto8(p: *const u8, n: usize) -> u64 {
    if n >= 4 {
        r4(p) as u64 | (r4(p.add(n - 4)) as u64) << (8 * (n - 4))
    } else if n > 0 {
        *p as u64 | (*p.add(n / 2) as u64) << (8 * (n / 2)) | (*p.add(n - 1) as u64) << (8 * (n - 1))
    } else { 0 }
}
/// The bytes are equal. No call up to 32 bytes.
#[inline(always)]
pub unsafe fn eq(a: *const u8, b: *const u8, n: usize) -> bool {
    if n <= 16 {
        if n >= 8 { return (r8(a) ^ r8(b)) | (r8(a.add(n - 8)) ^ r8(b.add(n - 8))) == 0; }
        if n >= 4 { return (r4(a) ^ r4(b)) | (r4(a.add(n - 4)) ^ r4(b.add(n - 4))) == 0; }
        if n >= 2 { return (r2(a) ^ r2(b)) | (r2(a.add(n - 2)) ^ r2(b.add(n - 2))) == 0; }
        return n == 0 || *a == *b;
    }
    if n <= 32 {
        let x = _mm_cmpeq_epi8(_mm_loadu_si128(a.cast()), _mm_loadu_si128(b.cast()));
        let y = _mm_cmpeq_epi8(_mm_loadu_si128(a.add(n - 16).cast()), _mm_loadu_si128(b.add(n - 16).cast()));
        return _mm_movemask_epi8(_mm_and_si128(x, y)) == 0xFFFF;
    }
    std::slice::from_raw_parts(a, n) == std::slice::from_raw_parts(b, n)
}

macro_rules! avx2 { ($(#[$m:meta])* $v:vis fn $($rest:tt)*) => {
    $(#[$m])* #[target_feature(enable = "avx2,bmi1,bmi2,lzcnt,popcnt")] $v unsafe fn $($rest)*
} }

// ---------------------------------------------------------------- masks
#[inline(always)]
pub unsafe fn m16(p: *const u8, v: __m128i) -> u32 { _mm_movemask_epi8(_mm_cmpeq_epi8(_mm_loadu_si128(p.cast()), v)) as u32 }
/// Which of the n bytes, 1 to 16, equal v.
#[inline(always)]
pub unsafe fn m16_short(p: *const u8, n: usize, v: __m128i) -> u32 {
    if same_page(p, 16) { m16(p, v) & ((1u32 << n) - 1) } else { m16(p.add(n).sub(16), v) >> (16 - n) }
}
avx2! { #[inline] pub fn m32(p: *const u8, v: __m256i) -> u32 { _mm256_movemask_epi8(_mm256_cmpeq_epi8(_mm256_loadu_si256(p.cast()), v)) as u32 } }
avx2! {
    /// Which of the n bytes, 1 to 32, equal v.
    #[inline] pub fn m32_short(p: *const u8, n: usize, v: __m256i) -> u32 {
        if same_page(p, 32) { m32(p, v) & (u32::MAX >> (32 - n)) } else { m32(p.add(n).sub(32), v) >> (32 - n) }
    }
}

// ---------------------------------------------------------------- one byte
#[inline]
pub unsafe fn memchr_sse2(p: *const u8, n: usize, b: u8) -> usize {
    let v = _mm_set1_epi8(b as i8);
    if n <= 16 {
        if n == 0 { return NONE; }
        let m = m16_short(p, n, v);
        return if m != 0 { m.trailing_zeros() as usize } else { NONE };
    }
    let m = m16(p, v);
    if m != 0 { return m.trailing_zeros() as usize; }
    let mut i = 16 - (p as usize & 15);
    while i + 64 <= n {
        let c = |k| _mm_cmpeq_epi8(_mm_loadu_si128(p.add(i + k).cast()), v);
        let (a, b, d, e) = (c(0), c(16), c(32), c(48));
        if _mm_movemask_epi8(_mm_or_si128(_mm_or_si128(a, b), _mm_or_si128(d, e))) != 0 {
            let m = _mm_movemask_epi8(a) as u64 | (_mm_movemask_epi8(b) as u64) << 16
                | (_mm_movemask_epi8(d) as u64) << 32 | (_mm_movemask_epi8(e) as u64) << 48;
            return i + m.trailing_zeros() as usize;
        }
        i += 64;
    }
    while i + 16 <= n {
        let m = m16(p.add(i), v);
        if m != 0 { return i + m.trailing_zeros() as usize; }
        i += 16;
    }
    let m = m16(p.add(n - 16), v);
    if m != 0 { n - 16 + m.trailing_zeros() as usize } else { NONE }
}
avx2! { #[inline] pub fn memchr_avx2(p: *const u8, n: usize, b: u8) -> usize {
    let v = _mm256_set1_epi8(b as i8);
    if n <= 32 {
        if n == 0 { return NONE; }
        let m = m32_short(p, n, v);
        return if m != 0 { m.trailing_zeros() as usize } else { NONE };
    }
    let m = m32(p, v);
    if m != 0 { return m.trailing_zeros() as usize; }
    let mut i = 32 - (p as usize & 31);
    while i + 128 <= n {
        let a = _mm256_cmpeq_epi8(_mm256_loadu_si256(p.add(i).cast()), v);
        let b = _mm256_cmpeq_epi8(_mm256_loadu_si256(p.add(i + 32).cast()), v);
        let c = _mm256_cmpeq_epi8(_mm256_loadu_si256(p.add(i + 64).cast()), v);
        let d = _mm256_cmpeq_epi8(_mm256_loadu_si256(p.add(i + 96).cast()), v);
        let (ab, cd) = (_mm256_or_si256(a, b), _mm256_or_si256(c, d));
        if _mm256_movemask_epi8(_mm256_or_si256(ab, cd)) != 0 {
            let lo = _mm256_movemask_epi8(a) as u32 as u64 | (_mm256_movemask_epi8(b) as u32 as u64) << 32;
            if lo != 0 { return i + lo.trailing_zeros() as usize; }
            let hi = _mm256_movemask_epi8(c) as u32 as u64 | (_mm256_movemask_epi8(d) as u32 as u64) << 32;
            return i + 64 + hi.trailing_zeros() as usize;
        }
        i += 128;
    }
    while i + 32 <= n {
        let m = m32(p.add(i), v);
        if m != 0 { return i + m.trailing_zeros() as usize; }
        i += 32;
    }
    let m = m32(p.add(n - 32), v);
    if m != 0 { n - 32 + m.trailing_zeros() as usize } else { NONE }
} }
avx2! {
    /// The last place of a byte.
    #[inline] pub fn memrchr_avx2(p: *const u8, n: usize, b: u8) -> usize {
        let v = _mm256_set1_epi8(b as i8);
        let mut n = n;
        while n > 32 {
            let m = m32(p.add(n - 32), v);
            if m != 0 { return n - 1 - m.leading_zeros() as usize; }
            n -= 32;
        }
        if n == 0 { return NONE; }
        let m = m32_short(p, n, v);
        if m != 0 { 31 - m.leading_zeros() as usize } else { NONE }
    }
}
pub unsafe fn memrchr_sse2(p: *const u8, n: usize, b: u8) -> usize {
    let v = _mm_set1_epi8(b as i8);
    let mut n = n;
    while n > 16 {
        let m = m16(p.add(n - 16), v);
        if m != 0 { return n - 16 + 31 - m.leading_zeros() as usize; }
        n -= 16;
    }
    if n == 0 { return NONE; }
    let m = m16_short(p, n, v);
    if m != 0 { 31 - m.leading_zeros() as usize } else { NONE }
}

// ---------------------------------------------------------------- two bytes at i1 < i2 of the needle, then a check
/// Lower is rarer in text. Rough, from English letters and common punctuation.
pub static RANK: [u8; 256] = {
    let mut t = [60u8; 256];
    let mut i = 0;
    while i < 32 { t[i] = 20; i += 1; }
    i = 0x80;
    while i < 0xC0 { t[i] = 120; i += 1; }
    let common = b" etaoinsrhldcumfpgwybv,.k01-_/2\n:=3\"458679\r()xSTACIMEPjRDqzNLOBFHGWU'";
    i = 0;
    while i < common.len() { t[common[i] as usize] = 255 - i as u8 * 2; i += 1; }
    t
};
/// The two rarest of the first 64 bytes, at different places. The needle has 2 bytes or more.
pub fn rare_pair(nd: &[u8]) -> (usize, usize) {
    let n = nd.len().min(64);
    let r = |i: usize| RANK[nd[i] as usize];
    let (mut a, mut b) = if r(1) < r(0) { (1, 0) } else { (0, 1) };
    for i in 2..n {
        if r(i) < r(a) { b = a; a = i; } else if r(i) < r(b) { b = i; }
    }
    (a.min(b), a.max(b))
}
// SAFETY for callers: i1 < i2 < m <= n.
avx2! {
    /// LINEAR: after too much checking, hands the rest to a search with a linear bound (here std's Two-Way).
    #[inline] pub fn pair_avx2<const LINEAR: bool>(p: *const u8, n: usize, q: *const u8, m: usize, i1: usize, i2: usize) -> usize {
        let c = n - m + 1; // places to try
        let (v1, v2) = (_mm256_set1_epi8(*q.add(i1) as i8), _mm256_set1_epi8(*q.add(i2) as i8));
        if c < 32 {
            let mut k = m32_short(p.add(i1), c, v1) & m32_short(p.add(i2), c, v2);
            // At most 31 checks of m bytes, so no bound is needed.
            while k != 0 {
                let i = k.trailing_zeros() as usize;
                if m == 2 || eq(p.add(i), q, m) { return i; }
                k &= k - 1;
            }
            return NONE;
        }
        let (mut i, mut work) = (0, 0usize);
        loop {
            let mut k = m32(p.add(i + i1), v1) & m32(p.add(i + i2), v2);
            while k != 0 {
                let at = i + k.trailing_zeros() as usize;
                if m == 2 || eq(p.add(at), q, m) { return at; }
                k &= k - 1;
                if LINEAR { work += m; }
            }
            if LINEAR && work > 8 * (i + m + 32) { return two_way(p, n, i + 32, q, m); }
            if i + 32 == c { return NONE; }
            i = (i + 32).min(c - 32);
        }
    }
}
#[cold]
#[inline(never)]
unsafe fn two_way(p: *const u8, n: usize, from: usize, q: *const u8, m: usize) -> usize {
    let mut from = from.min(n);
    while from < n && *p.add(from) & 0xC0 == 0x80 { from += 1; } // a match starts at a character
    let h = crate::common::text(std::slice::from_raw_parts(p.add(from), n - from));
    h.find(crate::common::text(std::slice::from_raw_parts(q, m))).map_or(NONE, |i| i + from)
}
pub unsafe fn pair_sse2(p: *const u8, n: usize, q: *const u8, m: usize, i1: usize, i2: usize) -> usize {
    let c = n - m + 1;
    let (v1, v2) = (_mm_set1_epi8(*q.add(i1) as i8), _mm_set1_epi8(*q.add(i2) as i8));
    let check = |mut k: u32, i: usize| {
        while k != 0 {
            let at = i + k.trailing_zeros() as usize;
            if m == 2 || eq(p.add(at), q, m) { return at; }
            k &= k - 1;
        }
        NONE
    };
    if c < 16 { return check(m16_short(p.add(i1), c, v1) & m16_short(p.add(i2), c, v2), 0); }
    let mut i = 0;
    loop {
        let k = m16(p.add(i + i1), v1) & m16(p.add(i + i2), v2);
        if k != 0 { let r = check(k, i); if r != NONE { return r; } }
        if i + 16 == c { return NONE; }
        i = (i + 16).min(c - 16);
    }
}
