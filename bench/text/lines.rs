// `for line in s.lines()` and `for part in s.split(sep)`: a search for every part, or one bitmask kept between parts.
// `body` is written once in each lowering, as a compiler would emit it.
use crate::common::*;
use crate::simd::*;
use crate::variants;
use std::arch::x86_64::*;

extern "C" {
    fn cpp_lines(p: *const u8, n: usize) -> u64;
    fn cpp_split_records(t: *const u8, r: *const Span, n: usize) -> u64;
    fn cpp_split2(p: *const u8, n: usize) -> u64;
}

/// Bit masks of 64 bytes, for one separator byte or for the first and last byte of a longer one.
trait Mask: Copy {
    unsafe fn full(self, p: *const u8) -> u64;
    /// n is 1 to 63.
    unsafe fn part(self, p: *const u8, n: usize) -> u64;
}
#[derive(Clone, Copy)] struct Sse(__m128i);
impl Mask for Sse {
    #[inline(always)]
    unsafe fn full(self, p: *const u8) -> u64 {
        m16(p, self.0) as u64 | (m16(p.add(16), self.0) as u64) << 16 | (m16(p.add(32), self.0) as u64) << 32 | (m16(p.add(48), self.0) as u64) << 48
    }
    #[inline(always)]
    unsafe fn part(self, p: *const u8, n: usize) -> u64 {
        let (mut m, mut i) = (0, 0);
        while i + 16 <= n { m |= (m16(p.add(i), self.0) as u64) << i; i += 16; }
        if i < n { m |= (m16_short(p.add(i), n - i, self.0) as u64) << i; }
        m
    }
}
#[derive(Clone, Copy)] struct Avx(__m256i);
impl Mask for Avx {
    #[inline(always)]
    unsafe fn full(self, p: *const u8) -> u64 { m32(p, self.0) as u64 | (m32(p.add(32), self.0) as u64) << 32 }
    #[inline(always)]
    unsafe fn part(self, p: *const u8, n: usize) -> u64 {
        if n <= 32 { m32_short(p, n, self.0) as u64 }
        else { m32(p, self.0) as u64 | (m32_short(p.add(32), n - 32, self.0) as u64) << 32 }
    }
}
#[derive(Clone, Copy)] struct Pair(Avx, Avx, usize);
impl Mask for Pair {
    #[inline(always)]
    unsafe fn full(self, p: *const u8) -> u64 { self.0.full(p) & self.1.full(p.add(self.2)) }
    #[inline(always)]
    unsafe fn part(self, p: *const u8, n: usize) -> u64 { self.0.part(p, n) & self.1.part(p.add(self.2), n) }
}

/// `c` is the number of places a separator may start, `w` its width.
/// LINES drops an empty last part and a `\r` before the separator.
#[inline(always)]
unsafe fn masked<M: Mask, const LINES: bool>(s: &[u8], c: usize, w: usize, m: M, check: impl Fn(usize) -> bool, mut body: impl FnMut(&[u8])) {
    let (p, n) = (s.as_ptr(), s.len());
    let (mut start, mut next, mut base, mut mask) = (0usize, 0usize, 0usize, 0u64);
    loop {
        let (mut e, last) = loop {
            if mask != 0 {
                let at = base + mask.trailing_zeros() as usize;
                mask &= mask - 1;
                if w > 1 && (at < start || !check(at)) { continue; }
                break (at, false);
            }
            if next >= c { break (n, true); }
            base = next;
            mask = if c - next >= 64 { m.full(p.add(next)) } else { m.part(p.add(next), c - next) };
            next += 64;
        };
        if LINES && last && start == n { return; }
        let after = e + w;
        if LINES && !last && e > start && *p.add(e - 1) == b'\r' { e -= 1; }
        body(s.get_unchecked(start..e));
        if last { return; }
        start = after;
    }
}
#[inline(always)]
unsafe fn searched<const LINES: bool>(s: &[u8], find: impl Fn(*const u8, usize) -> usize, mut body: impl FnMut(&[u8])) {
    let (p, n) = (s.as_ptr(), s.len());
    let mut start = 0;
    loop {
        let k = find(p.add(start), n - start);
        let last = k == NONE;
        if LINES && last && start == n { return; }
        let mut e = if last { n } else { start + k };
        let after = e + 1;
        if LINES && !last && e > start && *p.add(e - 1) == b'\r' { e -= 1; }
        body(s.get_unchecked(start..e));
        if last { return; }
        start = after;
    }
}

macro_rules! kinds { ($($name:ident, $feature:literal, |$s:ident, $b:ident, $f:ident| $e:expr;)*) => { $(
    #[target_feature(enable = $feature)]
    unsafe fn $name<const LINES: bool>($s: &[u8], $b: u8, $f: impl FnMut(&[u8])) { $e }
)* } }
kinds! {
    search_sse2, "sse2", |s, b, f| searched::<LINES>(s, |p, n| memchr_sse2(p, n, b), f);
    search_avx2, "avx2,bmi1,bmi2,lzcnt,popcnt", |s, b, f| searched::<LINES>(s, |p, n| memchr_avx2(p, n, b), f);
    mask_sse2, "sse2", |s, b, f| masked::<_, LINES>(s, s.len(), 1, Sse(_mm_set1_epi8(b as i8)), |_| true, f);
    mask_avx2, "avx2,bmi1,bmi2,lzcnt,popcnt", |s, b, f| masked::<_, LINES>(s, s.len(), 1, Avx(_mm256_set1_epi8(b as i8)), |_| true, f);
}
avx2! {
    /// A separator of two bytes or more.
    fn mask_text(s: &[u8], q: &[u8], f: impl FnMut(&[u8])) {
        let (n, m) = (s.len(), q.len());
        let v = Pair(Avx(_mm256_set1_epi8(q[0] as i8)), Avx(_mm256_set1_epi8(q[m - 1] as i8)), m - 1);
        masked::<_, false>(s, (n + 1).saturating_sub(m), m, v, |at| m == 2 || eq(s.as_ptr().add(at), q.as_ptr(), m), f)
    }
}
unsafe fn search_text(s: &[u8], q: &[u8], mut f: impl FnMut(&[u8])) {
    let mut start = 0;
    loop {
        let k = crate::find::library(&s[start..], q);
        if k == NONE { return f(&s[start..]); }
        f(&s[start..start + k]);
        start += k + q.len();
    }
}

/// The work done for each part: its length and its first byte.
#[inline(always)]
fn use_part(a: &mut u64, p: &[u8]) { *a = a.wrapping_mul(5).wrapping_add(p.len() as u64 * 256 + p.first().map_or(0, |&b| b as u64)); }
macro_rules! sum { (|$f:ident| $e:expr) => {{ let mut a = 0u64; { let $f = |p: &[u8]| use_part(&mut a, p); $e; } a }} }

fn make_lines(seed: u64, bytes: usize, avg: usize, crlf: bool) -> (String, usize) {
    let (mut r, src) = (Rng(seed), prose(seed, bytes + avg * 3));
    let (mut s, mut at, mut count) = (String::with_capacity(bytes + avg * 3), 0, 0);
    while s.len() < bytes {
        let n = r.below(avg * 2 + 1);
        s.extend(src[at..at + n].chars().map(|c| if c == '\n' { ' ' } else { c }));
        s.push_str(if crlf { "\r\n" } else { "\n" });
        at += n;
        count += 1;
    }
    (s, count)
}

pub fn bench(b: &Bench) {
    for (avg, crlf) in [(8usize, false), (32, false), (32, true), (100, false), (1000, false)] {
        let case = format!("avg{avg}{}", if crlf { "crlf" } else { "" });
        b.run("lines", &case, 11, |seed| make_lines(seed, 2 << 20, avg, crlf), variants! {
            "rust_lines" => |s: &String| sum!(|f| s.lines().map(str::as_bytes).for_each(f)),
            "cpp_find" => |s: &String| unsafe { cpp_lines(s.as_ptr(), s.len()) },
            "search_sse2" => |s: &String| sum!(|f| unsafe { search_sse2::<true>(s.as_bytes(), b'\n', f) }),
            "search_avx2" => |s: &String| sum!(|f| unsafe { search_avx2::<true>(s.as_bytes(), b'\n', f) }),
            "mask_sse2" => |s: &String| sum!(|f| unsafe { mask_sse2::<true>(s.as_bytes(), b'\n', f) }),
            "mask_avx2" => |s: &String| sum!(|f| unsafe { mask_avx2::<true>(s.as_bytes(), b'\n', f) }),
        });
    }
    // Short records, each split on its own: the cost of starting matters.
    for (name, fields, width) in [("fields6x5", 6usize, 5usize), ("fields3x3", 3, 3), ("fields12x12", 12, 12)] {
        let data = |seed: u64| {
            let (mut r, mut t, mut spans, mut parts) = (Rng(seed), String::new(), Vec::new(), 0);
            for _ in 0..32768 {
                let (off, k) = (t.len(), r.range(1, fields * 2 - 1));
                for i in 0..k {
                    if i > 0 { t.push(','); }
                    let n = r.below(width * 2 + 1);
                    t.push_str(&letters(&mut r, n));
                }
                spans.push(Span { off: off as u32, len: (t.len() - off) as u32 });
                parts += k;
            }
            ((t, spans), parts)
        };
        type D = (String, Vec<Span>);
        macro_rules! each { ($d:ident, |$s:ident, $f:ident| $e:expr) => { sum!(|f| { let mut f = f; for sp in &$d.1 { let $s = sp.of($d.0.as_bytes()); let $f = &mut f; $e; } }) } }
        b.run("split_short", name, 11, data, variants! {
            "rust_split_char" => |d: &D| each!(d, |s, f| text(s).split(',').map(str::as_bytes).for_each(f)),
            "cpp_find" => |d: &D| unsafe { cpp_split_records(d.0.as_ptr(), d.1.as_ptr(), d.1.len()) },
            "search_sse2" => |d: &D| each!(d, |s, f| unsafe { search_sse2::<false>(s, b',', f) }),
            "search_avx2" => |d: &D| each!(d, |s, f| unsafe { search_avx2::<false>(s, b',', f) }),
            "mask_sse2" => |d: &D| each!(d, |s, f| unsafe { mask_sse2::<false>(s, b',', f) }),
            "mask_avx2" => |d: &D| each!(d, |s, f| unsafe { mask_avx2::<false>(s, b',', f) }),
        });
    }
    // ", " in a long text.
    let data = |seed: u64| { let s = prose(seed, 2 << 20).replace(' ', ", "); let n = s.split(", ").count(); (s, n) };
    b.run("split_text", "comma_space", 11, data, variants! {
        "rust_split_str" => |s: &String| sum!(|f| s.split(", ").map(str::as_bytes).for_each(f)),
        "cpp_find" => |s: &String| unsafe { cpp_split2(s.as_ptr(), s.len()) },
        "search_library" => |s: &String| sum!(|f| unsafe { search_text(s.as_bytes(), b", ", f) }),
        "mask_avx2" => |s: &String| sum!(|f| unsafe { mask_text(s.as_bytes(), b", ", f) }),
    });
}

pub fn verify() {
    let g = Guard::new();
    let mut r = Rng(9);
    let mut checks = 0u64;
    for round in 0..60_000 {
        let alphabet: &[u8] = [&b"a\n"[..], b"a\r\n", b"abcdefghijkl\r\n", b"\n", b"abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyz\n"][round % 5];
        let n = if round % 9 == 0 { r.below(700) } else { r.below(140) };
        let v: Vec<u8> = (0..n).map(|_| *r.pick(alphabet)).collect();
        let want: Vec<&[u8]> = text(&v).lines().map(str::as_bytes).collect();
        let parts: Vec<&[u8]> = text(&v).split('\n').map(str::as_bytes).collect();
        let sep: &[u8] = [&b"aa"[..], b"\n\n", b"a\n", b"aba", b"\na\n", b"aaaa"][r.below(6)];
        let by: Vec<&[u8]> = text(&v).split(text(sep)).map(str::as_bytes).collect();
        for s in [g.end(&v), g.start(&v)] {
            unsafe {
                macro_rules! same { ($want:expr, |$f:ident| $e:expr) => {{ let mut got = Vec::new(); { let $f = |p: &[u8]| got.push(p.to_vec()); $e; } assert_eq!(got, $want, "{:?} {:?}", text(s), stringify!($e)); checks += 1; }} }
                same!(want, |f| search_sse2::<true>(s, b'\n', f));
                same!(want, |f| search_avx2::<true>(s, b'\n', f));
                same!(want, |f| mask_sse2::<true>(s, b'\n', f));
                same!(want, |f| mask_avx2::<true>(s, b'\n', f));
                same!(parts, |f| search_sse2::<false>(s, b'\n', f));
                same!(parts, |f| search_avx2::<false>(s, b'\n', f));
                same!(parts, |f| mask_sse2::<false>(s, b'\n', f));
                same!(parts, |f| mask_avx2::<false>(s, b'\n', f));
                same!(by, |f| mask_text(s, sep, f));
                same!(by, |f| search_text(s, sep, f));
                let sum = sum!(|f| want.iter().copied().for_each(f));
                assert_eq!(cpp_lines(s.as_ptr(), s.len()), sum);
            }
        }
    }
    eprintln!("lines and split: {checks} runs equal the reference");
}

// For the log program.
avx2! { #[inline] pub fn each_line(s: &[u8], f: impl FnMut(&[u8])) { masked::<_, true>(s, s.len(), 1, Avx(_mm256_set1_epi8(b'\n' as i8)), |_| true, f) } }
