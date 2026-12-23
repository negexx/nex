// `match line { f"GET {url} {status: u16}" => .., f"#{_}" => .., f"{key}={value}" => .., _ => .. }` and one long pattern,
// as a programmer writes them in Rust and C++, and as the Nex compiler could lower them.
use crate::common::*;
use crate::parse::{mixed, swar};
use crate::simd::*;
use crate::variants;
use std::arch::x86_64::*;

extern "C" {
    fn cpp_arms(t: *const u8, r: *const Span, n: usize) -> u64;
    fn cpp_access(t: *const u8, r: *const Span, n: usize) -> u64;
}

#[derive(Clone, Copy, PartialEq, Debug)]
enum Arm<'a> { Get(&'a [u8], u16), Comment, Set(&'a [u8], &'a [u8]), Unknown }
#[derive(Clone, Copy, PartialEq, Debug)]
struct Access<'a> { ip: &'a [u8], time: &'a [u8], method: &'a [u8], path: &'a [u8], ver: &'a [u8], status: u16, bytes: u64 }

// ---------------------------------------------------------------- hand-written
fn digits_only(s: &str) -> bool { !s.starts_with('+') }
fn rust_arms(line: &str) -> Arm<'_> {
    if let Some((url, status)) = line.strip_prefix("GET ").and_then(|r| r.split_once(' ')) {
        if let Ok(status) = status.parse::<u16>() { if digits_only(&line[4 + url.len() + 1..]) { return Arm::Get(url.as_bytes(), status); } }
    }
    if line.starts_with('#') { return Arm::Comment; }
    if let Some((k, v)) = line.split_once('=') { return Arm::Set(k.as_bytes(), v.as_bytes()); }
    Arm::Unknown
}
fn rust_access(line: &str) -> Option<Access<'_>> {
    let (ip, rest) = line.split_once(" - - [")?;
    let (time, rest) = rest.split_once("] \"")?;
    let (method, rest) = rest.split_once(' ')?;
    let (path, rest) = rest.split_once(" HTTP/")?;
    let (ver, rest) = rest.split_once("\" ")?;
    let (status, bytes) = rest.split_once(' ')?;
    if !digits_only(status) || !digits_only(bytes) { return None; }
    Some(Access { ip: ip.as_bytes(), time: time.as_bytes(), method: method.as_bytes(), path: path.as_bytes(), ver: ver.as_bytes(),
        status: status.parse().ok()?, bytes: bytes.parse().ok()? })
}
/// What a careful Rust programmer writes when it matters: search for single bytes, then compare.
fn rust_access_tuned(line: &str) -> Option<Access<'_>> {
    fn cut<'a>(s: &'a [u8], q: &[u8]) -> Option<(&'a [u8], &'a [u8])> {
        let mut from = 0;
        loop {
            let i = from + s[from..].iter().position(|&c| c == q[0])?;
            if s[i..].starts_with(q) { return Some((&s[..i], &s[i + q.len()..])); }
            from = i + 1;
        }
    }
    let (ip, rest) = cut(line.as_bytes(), b" - - [")?;
    let (time, rest) = cut(rest, b"] \"")?;
    let (method, rest) = cut(rest, b" ")?;
    let (path, rest) = cut(rest, b" HTTP/")?;
    let (ver, rest) = cut(rest, b"\" ")?;
    let (status, bytes) = cut(rest, b" ")?;
    if !digits_only(text(status)) || !digits_only(text(bytes)) { return None; }
    Some(Access { ip, time, method, path, ver, status: text(status).parse().ok()?, bytes: text(bytes).parse().ok()? })
}

// ---------------------------------------------------------------- lowerings: how one hole finds its end
// Literals are known to the compiler, so their two compared bytes are too: the first and last.
trait Cut { unsafe fn cut(s: &[u8], q: &'static [u8]) -> usize; }
/// A call to the library for every hole.
struct Call;
impl Cut for Call { #[inline(always)] unsafe fn cut(s: &[u8], q: &'static [u8]) -> usize { crate::find::library(s, q) } }
/// 16 bytes at a time in line, SSE2 only.
struct Inline16;
impl Cut for Inline16 {
    #[inline(always)]
    unsafe fn cut(s: &[u8], q: &'static [u8]) -> usize {
        let (p, n, m) = (s.as_ptr(), s.len(), q.len());
        if n < m { return NONE; }
        let c = n - m + 1;
        let v1 = _mm_set1_epi8(q[0] as i8);
        let v2 = _mm_set1_epi8(q[m - 1] as i8);
        let mut i = 0;
        while i < c {
            let k = (c - i).min(16);
            let mut x = m16_short(p.add(i), k, v1);
            if m > 1 { x &= m16_short(p.add(i + m - 1), k, v2); }
            while x != 0 {
                let at = i + x.trailing_zeros() as usize;
                if m <= 2 || eq(p.add(at), q.as_ptr(), m) { return at; }
                x &= x - 1;
            }
            i += 16;
        }
        NONE
    }
}
/// 32 bytes at a time in line; the caller is compiled for AVX2.
struct Inline32;
impl Cut for Inline32 {
    #[inline(always)]
    unsafe fn cut(s: &[u8], q: &'static [u8]) -> usize {
        let (p, n, m) = (s.as_ptr(), s.len(), q.len());
        if n < m { return NONE; }
        let c = n - m + 1;
        let v1 = _mm256_set1_epi8(q[0] as i8);
        let v2 = _mm256_set1_epi8(q[m - 1] as i8);
        let mut i = 0;
        while i < c {
            let k = (c - i).min(32);
            let mut x = m32_short(p.add(i), k, v1);
            if m > 1 { x &= m32_short(p.add(i + m - 1), k, v2); }
            while x != 0 {
                let at = i + x.trailing_zeros() as usize;
                if m <= 2 || eq(p.add(at), q.as_ptr(), m) { return at; }
                x &= x - 1;
            }
            i += 32;
        }
        NONE
    }
}
#[inline(always)]
unsafe fn u16_of(s: &[u8]) -> Option<u16> { mixed(s).ok().and_then(|v| u16::try_from(v).ok()) }

/// Arms tried in order. An arm that begins with a literal costs one compare of those bytes.
#[inline(always)]
unsafe fn arms<C: Cut>(s: &[u8]) -> Arm<'_> {
    let (p, n) = (s.as_ptr(), s.len());
    if n >= 4 && r4(p) == u32::from_le_bytes(*b"GET ") {
        let rest = s.get_unchecked(4..);
        let k = C::cut(rest, b" ");
        if k != NONE { if let Some(v) = u16_of(rest.get_unchecked(k + 1..)) { return Arm::Get(rest.get_unchecked(..k), v); } }
    } else if n >= 1 && *p == b'#' { return Arm::Comment; } // cannot also start with "GET "
    let k = C::cut(s, b"=");
    if k != NONE { return Arm::Set(s.get_unchecked(..k), s.get_unchecked(k + 1..)); }
    Arm::Unknown
}
#[inline(always)]
unsafe fn access<C: Cut>(s: &[u8]) -> Option<Access<'_>> {
    let mut s = s;
    macro_rules! hole { ($q:literal) => {{
        let k = C::cut(s, $q);
        if k == NONE { return None; }
        let h = s.get_unchecked(..k);
        s = s.get_unchecked(k + $q.len()..);
        h
    }} }
    let ip = hole!(b" - - [");
    let time = hole!(b"] \"");
    let method = hole!(b" ");
    let path = hole!(b" HTTP/");
    let ver = hole!(b"\" ");
    let status = u16_of(hole!(b" "))?;
    Some(Access { ip, time, method, path, ver, status, bytes: swar(s).ok()? })
}
#[inline(never)] unsafe fn arms_call(s: &[u8]) -> Arm<'_> { arms::<Call>(s) }
#[inline(never)] unsafe fn arms_16(s: &[u8]) -> Arm<'_> { arms::<Inline16>(s) }
avx2! { fn arms_32(s: &[u8]) -> Arm<'_> { arms::<Inline32>(s) } }
#[inline(never)] unsafe fn access_call(s: &[u8]) -> Option<Access<'_>> { access::<Call>(s) }
#[inline(never)] unsafe fn access_16(s: &[u8]) -> Option<Access<'_>> { access::<Inline16>(s) }
avx2! { fn access_32(s: &[u8]) -> Option<Access<'_>> { access::<Inline32>(s) } }

#[inline(always)]
fn arm_sum(a: Arm) -> u64 {
    match a { Arm::Get(u, s) => 1 + u.len() as u64 * 8 + s as u64 * 4096, Arm::Comment => 2, Arm::Set(k, v) => 3 + k.len() as u64 * 8 + v.len() as u64 * 4096, Arm::Unknown => 4 }
}
#[inline(always)]
fn access_sum(a: Option<Access>) -> u64 {
    match a { None => 1, Some(a) => (a.ip.len() + a.time.len() * 3 + a.method.len() * 5 + a.path.len() * 7 + a.ver.len() * 11) as u64 + a.status as u64 * 13 + a.bytes * 17 }
}

fn arm_line(r: &mut Rng, t: &mut String) {
    let word = |r: &mut Rng, lo, hi| { let n = r.range(lo, hi); letters(r, n) };
    match r.below(16) {
        0..=5 => { *t += "GET "; for _ in 0..r.range(1, 4) { t.push('/'); *t += &word(r, 2, 12); } *t += &format!(" {}", r.pick(&[200, 200, 200, 304, 404, 500, 7])); }
        6 => { *t += "GET /"; *t += &word(r, 1, 9); *t += r.pick(&[" ok", " 70000", "", " ", "?a=1 b", " +5"]); }
        7..=8 => { t.push('#'); for _ in 0..r.below(8) { *t += &word(r, 1, 9); t.push(' '); } }
        9..=14 => { *t += &word(r, 3, 20); t.push('='); *t += &word(r, 1, 30); }
        _ => { *t += &word(r, 1, 40); }
    }
}
fn access_line(r: &mut Rng, t: &mut String) {
    let ip = r.next();
    *t += &format!("{}.{}.{}.{} - - [{:02}/Dec/2026:{:02}:{:02}:{:02} +0000] \"{} ", ip as u8, (ip >> 8) as u8, (ip >> 16) as u8, (ip >> 24) as u8,
        r.range(1, 31), r.below(24), r.below(60), r.below(60), r.pick(&["GET", "GET", "GET", "POST", "HEAD", "DELETE"]));
    for _ in 0..r.range(1, 6) { t.push('/'); let n = r.range(2, 14); *t += &letters(r, n); }
    let size = { let d = r.range(1, 7); r.digits(d) };
    *t += &format!(" HTTP/{}\" {} {}", r.pick(&["1.1", "1.0", "2"]), r.pick(&[200, 200, 200, 301, 404, 500]), size);
}
type D = (String, Vec<Span>);
fn lines(seed: u64, n: usize, one: fn(&mut Rng, &mut String)) -> (D, usize) {
    let (mut r, mut t, mut v) = (Rng(seed), String::new(), Vec::with_capacity(n));
    for _ in 0..n {
        let off = t.len();
        one(&mut r, &mut t);
        v.push(Span { off: off as u32, len: (t.len() - off) as u32 });
        t.push('\n');
    }
    ((t, v), n)
}
pub fn bench(b: &Bench) {
    macro_rules! each { ($f:expr, $sum:ident) => { |d: &D| d.1.iter().fold(0u64, |a, s| { #[allow(unused_unsafe)] let x = unsafe { $f(s.of(d.0.as_bytes())) }; a.wrapping_mul(3).wrapping_add($sum(x)) }) } }
    b.run("pattern", "four_arms", 11, |s| lines(s, 65536, arm_line), variants! {
        "rust_idiomatic" => each!(|s| rust_arms(text(s)), arm_sum),
        "cpp_string_view" => |d: &D| unsafe { cpp_arms(d.0.as_ptr(), d.1.as_ptr(), d.1.len()) },
        "nex_call" => each!(arms_call, arm_sum), "nex_inline_sse2" => each!(arms_16, arm_sum), "nex_inline_avx2" => each!(arms_32, arm_sum),
    });
    b.run("pattern", "access_log", 11, |s| lines(s, 65536, access_line), variants! {
        "rust_idiomatic" => each!(|s| rust_access(text(s)), access_sum), "rust_tuned" => each!(|s| rust_access_tuned(text(s)), access_sum),
        "cpp_string_view" => |d: &D| unsafe { cpp_access(d.0.as_ptr(), d.1.as_ptr(), d.1.len()) },
        "nex_call" => each!(access_call, access_sum), "nex_inline_sse2" => each!(access_16, access_sum), "nex_inline_avx2" => each!(access_32, access_sum),
    });
}

pub fn verify() {
    let g = Guard::new();
    let mut r = Rng(17);
    let (mut seen, mut full) = ([0u64; 4], 0u64);
    for k in 0..200_000 {
        let mut t = String::new();
        if k % 2 == 0 { arm_line(&mut r, &mut t) } else { access_line(&mut r, &mut t) }
        let mut b = t.into_bytes();
        // Damage: cut the end, drop or change bytes to ones that matter.
        if k % 6 >= 3 {
            let n = r.below(b.len() + 1);
            if r.below(3) == 0 { b.truncate(n); }
            for _ in 0..r.below(4) { if !b.is_empty() { let i = r.below(b.len()); if r.below(2) == 0 { b.remove(i); } else { b[i] = *r.pick(b" -[]\"=#HTTP/019+G"); } } }
        }
        for s in [g.end(&b), g.start(&b)] {
            let want = rust_arms(text(s));
            seen[match want { Arm::Get(..) => 0, Arm::Comment => 1, Arm::Set(..) => 2, Arm::Unknown => 3 }] += 1;
            let access = rust_access(text(s));
            full += access.is_some() as u64;
            unsafe {
                for f in [arms_call, arms_16, arms_32] as [unsafe fn(&[u8]) -> Arm<'_>; 3] { assert_eq!(f(s), want, "{:?}", text(s)); }
                for f in [access_call, access_16, access_32] as [unsafe fn(&[u8]) -> Option<Access<'_>>; 3] { assert_eq!(f(s), access, "{:?}", text(s)); }
            }
            assert_eq!(rust_access_tuned(text(s)), access);
        }
    }
    assert!(seen.iter().all(|&n| n > 1000) && full > 1000);
    eprintln!("pattern: 400000 lines, arms taken {seen:?}, whole access lines {full}, all equal the idiomatic Rust");
}
