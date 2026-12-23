use crate::common::*;
use crate::simd::*;
use crate::variants;
use std::alloc::{alloc, dealloc, realloc, Layout};
use std::fmt::{self, Write};
use std::hint::black_box;

extern "C" {
    fn cpp_ints(v: *const u64, n: usize) -> u64;
    fn cpp_line(kind: i32, t: *const u8, r: *const Rec, n: usize) -> u64;
    fn cpp_points(p: *const Point, n: usize) -> u64;
}
#[derive(Debug, PartialEq)]
pub struct Full;
type R = Result<(), Full>;

// ---------------------------------------------------------------- a growable text: pointer, length, capacity
#[repr(C)]
pub struct Text { ptr: *mut u8, len: usize, cap: usize }
impl Text {
    pub const fn new() -> Self { Text { ptr: std::ptr::null_mut(), len: 0, cap: 0 } }
    pub fn bytes(&self) -> &[u8] { if self.len == 0 { &[] } else { unsafe { std::slice::from_raw_parts(self.ptr, self.len) } } }
    pub fn len(&self) -> usize { self.len }
    pub fn cap(&self) -> usize { self.cap }
    pub fn ptr(&self) -> *mut u8 { self.ptr }
    pub fn clear(&mut self) { self.len = 0; }
    #[cold]
    #[inline(never)]
    pub fn grow_to(&mut self, cap: usize) -> bool {
        unsafe {
            let p = if self.cap == 0 { alloc(Layout::from_size_align_unchecked(cap, 1)) } else { realloc(self.ptr, Layout::from_size_align_unchecked(self.cap, 1), cap) };
            if p.is_null() { return false; }
            self.ptr = p;
            self.cap = cap;
        }
        true
    }
    #[inline(always)]
    pub fn room(&mut self, n: usize) -> R {
        if self.cap - self.len >= n || self.grow_to((self.len + n).max(self.cap * 2).max(8)) { Ok(()) } else { Err(Full) }
    }
    #[inline(always)] unsafe fn at(&mut self) -> *mut u8 { self.ptr.add(self.len) }
    /// `f` writes at the end and returns how much; the room was asked for before.
    #[inline(always)]
    pub unsafe fn fill(&mut self, f: impl FnOnce(*mut u8) -> usize) { let n = f(self.at()); self.len += n; }
    /// The simplest append: a check and a memcpy.
    #[inline(always)]
    pub fn append(&mut self, s: &[u8]) -> R {
        self.room(s.len())?;
        unsafe { std::ptr::copy_nonoverlapping(s.as_ptr(), self.at(), s.len()); }
        self.len += s.len();
        Ok(())
    }
}
impl Drop for Text { fn drop(&mut self) { if self.cap > 0 { unsafe { dealloc(self.ptr, Layout::from_size_align_unchecked(self.cap, 1)) } } } }

// ---------------------------------------------------------------- pieces, written where there is room already
/// Copies n bytes and touches no others. No call up to 32.
#[inline(always)]
pub unsafe fn put(d: *mut u8, s: *const u8, n: usize) -> usize {
    use std::arch::x86_64::*;
    if n > 32 { std::ptr::copy_nonoverlapping(s, d, n); }
    else if n >= 16 {
        let (a, b) = (_mm_loadu_si128(s.cast()), _mm_loadu_si128(s.add(n - 16).cast()));
        _mm_storeu_si128(d.cast(), a);
        _mm_storeu_si128(d.add(n - 16).cast(), b);
    } else if n >= 8 {
        let (a, b) = (r8(s), r8(s.add(n - 8)));
        d.cast::<u64>().write_unaligned(a);
        d.add(n - 8).cast::<u64>().write_unaligned(b);
    } else if n >= 4 {
        let (a, b) = (r4(s), r4(s.add(n - 4)));
        d.cast::<u32>().write_unaligned(a);
        d.add(n - 4).cast::<u32>().write_unaligned(b);
    } else if n > 0 {
        let (a, b, c) = (*s, *s.add(n / 2), *s.add(n - 1));
        *d = a; *d.add(n / 2) = b; *d.add(n - 1) = c;
    }
    n
}
static PAIRS: [u8; 200] = { let mut t = [0u8; 200]; let mut i = 0; while i < 100 { t[i * 2] = b'0' + (i / 10) as u8; t[i * 2 + 1] = b'0' + (i % 10) as u8; i += 1; } t };
static POW: [u64; 20] = { let mut t = [1u64; 20]; let mut i = 1; while i < 20 { t[i] = t[i - 1] * 10; i += 1; } t[0] = 0; t };
#[inline(always)]
pub fn count_digits(v: u64) -> usize {
    let t = (64 - (v | 1).leading_zeros() as usize) * 1233 >> 12;
    t + (v >= POW[t]) as usize
}
/// Digits written backward from `end`, two at a time.
#[inline(always)]
unsafe fn backward(mut end: *mut u8, mut v: u64) -> *mut u8 {
    while v >= 100 {
        end = end.sub(2);
        std::ptr::copy_nonoverlapping(PAIRS.as_ptr().add((v % 100) as usize * 2), end, 2);
        v /= 100;
    }
    if v >= 10 { end = end.sub(2); std::ptr::copy_nonoverlapping(PAIRS.as_ptr().add(v as usize * 2), end, 2); }
    else { end = end.sub(1); *end = b'0' + v as u8; }
    end
}
/// v < 10^8 as eight digit values, the first digit in the lowest byte.
#[inline(always)]
fn spread(v: u64) -> u64 {
    let x = v / 10_000 | (v % 10_000) << 32;
    let q = (x * 10486 >> 20) & 0x0000007F_0000007F;
    let x = (x - q * 100) << 16 | q;
    let q = (x * 103 >> 10) & 0x000F000F_000F000F;
    (x - q * 10) << 8 | q
}
const ZEROS: u64 = 0x3030303030303030;
/// Needs room for 20 bytes (8 when v < 10^8). Eight digits per step, no table.
#[inline(always)]
pub unsafe fn put_u64(d: *mut u8, v: u64) -> usize {
    #[inline(always)]
    unsafe fn first(d: *mut u8, v: u64) -> usize {
        let x = spread(v);
        let skip = (x | 1 << 56).trailing_zeros() as usize / 8;
        d.cast::<u64>().write_unaligned((x + ZEROS) >> (8 * skip));
        8 - skip
    }
    #[inline(always)]
    unsafe fn rest(d: *mut u8, v: u64) { d.cast::<u64>().write_unaligned(spread(v) + ZEROS) }
    const E8: u64 = 100_000_000;
    if v < E8 { return first(d, v); }
    let (h, l) = (v / E8, v % E8);
    if h < E8 { let n = first(d, h); rest(d.add(n), l); return n + 8; }
    let n = first(d, h / E8);
    rest(d.add(n), h % E8);
    rest(d.add(n + 8), l);
    n + 16
}
#[inline(always)]
unsafe fn put_i32(d: *mut u8, v: i32) -> usize {
    let neg = (v < 0) as usize;
    *d = b'-';
    neg + put_u64(d.add(neg), v.unsigned_abs() as u64)
}
#[inline(always)]
unsafe fn put_u64_table(d: *mut u8, v: u64) -> usize { let n = count_digits(v); backward(d.add(n), v); n }
/// Right-aligned in 6. Needs room for 20.
#[inline(always)]
unsafe fn put_w6(d: *mut u8, v: u64) -> usize {
    if v < 1_000_000 {
        // Eight digits, spaces for the leading zeros, and the first two dropped.
        let x = spread(v);
        let skip = (x | 1 << 56).trailing_zeros() as u64 / 8 * 8;
        let blank = 0x1010101010101010u64 & ((1u64 << skip) - 1);
        let y = (x + ZEROS - blank) >> 16;
        d.cast::<u32>().write_unaligned(y as u32);
        d.add(4).cast::<u16>().write_unaligned((y >> 32) as u16);
        return 6;
    }
    put_u64(d, v)
}
/// Exactly eight hex digits.
#[inline(always)]
unsafe fn put_x8(d: *mut u8, v: u32) -> usize {
    let mut x = v as u64;
    x = (x | x << 16) & 0x0000FFFF0000FFFF;
    x = (x | x << 8) & 0x00FF00FF00FF00FF;
    x = (x | x << 4) & 0x0F0F0F0F0F0F0F0F;
    let letters = (x + 0x0606060606060606) >> 4 & 0x0101010101010101;
    d.cast::<u64>().write_unaligned((x + ZEROS + letters * 39).swap_bytes());
    8
}

// ---------------------------------------------------------------- f"{path}: {count:>6} files, {mask:08x}\n"
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Rec { path: Span, count: u64, mask: u32 }
fn line_std(o: &mut String, p: &[u8], r: &Rec) { write!(o, "{}: {:>6} files, {:08x}\n", text(p), r.count, r.mask).unwrap() }
/// One append per piece, numbers through a small buffer: the plainest lowering.
#[inline(never)]
fn line_pieces(o: &mut Text, p: &[u8], r: &Rec) -> R {
    o.append(p)?;
    o.append(b": ")?;
    let mut t = [b' '; 20];
    unsafe {
        let end = t.as_mut_ptr().add(20);
        let n = (end as usize - backward(end, r.count) as usize).max(6);
        o.append(&t[20 - n..])?;
        o.append(b" files, ")?;
        let mut h = [0u8; 8];
        let mut v = r.mask;
        for k in (0..8).rev() { h[k] = b"0123456789abcdef"[v as usize & 15]; v >>= 4; }
        o.append(&h)?;
    }
    o.append(b"\n")
}
/// One check per piece, but every piece written in place.
#[inline(never)]
fn line_checks(o: &mut Text, p: &[u8], r: &Rec) -> R { unsafe {
    o.room(p.len())?; o.len += put(o.at(), p.as_ptr(), p.len());
    o.room(2)?; o.len += put(o.at(), b": ".as_ptr(), 2);
    o.room(20)?; o.len += put_w6(o.at(), r.count);
    o.room(8)?; o.len += put(o.at(), b" files, ".as_ptr(), 8);
    o.room(8)?; o.len += put_x8(o.at(), r.mask);
    o.room(1)?; *o.at() = b'\n'; o.len += 1;
    Ok(())
} }
/// The fixed bytes and the longest numbers.
const LINE_MAX: usize = 2 + 20 + 8 + 8 + 1;
#[inline(always)]
unsafe fn line_write<const CALL: bool>(d: *mut u8, p: &[u8], r: &Rec) -> usize {
    let mut n = p.len();
    if CALL { std::ptr::copy_nonoverlapping(p.as_ptr(), d, n); } else { put(d, p.as_ptr(), n); }
    d.add(n).cast::<u16>().write_unaligned(u16::from_le_bytes(*b": "));
    n += 2;
    n += put_w6(d.add(n), r.count);
    d.add(n).cast::<u64>().write_unaligned(u64::from_le_bytes(*b" files, "));
    n += 8;
    n += put_x8(d.add(n), r.mask);
    *d.add(n) = b'\n';
    n + 1
}
/// One check for the longest result.
#[inline(never)]
fn line_bound<const CALL: bool>(o: &mut Text, p: &[u8], r: &Rec) -> R {
    o.room(p.len() + LINE_MAX)?;
    unsafe { o.len += line_write::<CALL>(o.at(), p, r); }
    Ok(())
}
/// Counts digits first, then asks for exactly what is needed. The number may not write past its end.
#[inline(always)]
unsafe fn line_exact_write(d: *mut u8, p: &[u8], r: &Rec, digits: usize) -> usize {
    let w = digits.max(6);
    let mut n = put(d, p.as_ptr(), p.len());
    n += put(d.add(n), b": ".as_ptr(), 2);
    for k in 0..w - digits { *d.add(n + k) = b' '; }
    backward(d.add(n + w), r.count);
    n += w;
    n += put(d.add(n), b" files, ".as_ptr(), 8);
    n += put_x8(d.add(n), r.mask);
    *d.add(n) = b'\n';
    n + 1
}
#[inline(never)]
fn line_exact(o: &mut Text, p: &[u8], r: &Rec) -> R {
    let digits = count_digits(r.count);
    o.room(p.len() + 2 + digits.max(6) + 17)?;
    unsafe { o.len += line_exact_write(o.at(), p, r, digits); }
    Ok(())
}
/// The bound when it fits already; otherwise the exact size, so that a new text wastes nothing.
#[inline(never)]
fn line_bound_exact(o: &mut Text, p: &[u8], r: &Rec) -> R {
    if o.cap - o.len >= p.len() + LINE_MAX { unsafe { o.len += line_write::<false>(o.at(), p, r); } return Ok(()); }
    line_grow(o, p, r)
}
#[cold]
#[inline(never)]
fn line_grow(o: &mut Text, p: &[u8], r: &Rec) -> R {
    let digits = count_digits(r.count);
    let need = p.len() + 2 + digits.max(6) + 17;
    if o.cap - o.len < need && !o.grow_to(if o.cap == 0 { need } else { (o.len + need).max(o.cap * 2) }) { return Err(Full); }
    unsafe { o.len += line_exact_write(o.at(), p, r, digits); }
    Ok(())
}
const LINES: &[(&str, fn(&mut Text, &[u8], &Rec) -> R)] = &[("pieces", line_pieces), ("check_per_piece", line_checks),
    ("one_bound_memcpy", line_bound::<true>), ("one_bound", line_bound::<false>), ("exact", line_exact), ("bound_else_exact", line_bound_exact)];

// ---------------------------------------------------------------- show, through different kinds of TextOut
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Point { x: i32, y: i32 }
impl fmt::Display for Point { fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result { write!(f, "({}, {})", self.x, self.y) } }
/// Any destination that takes text.
trait Sink { fn append(&mut self, s: &[u8]) -> R; }
impl Sink for Text { #[inline] fn append(&mut self, s: &[u8]) -> R { Text::append(self, s) } }

#[inline(always)]
unsafe fn int_text(t: &mut [u8; 24], v: i32) -> &[u8] { let n = put_i32(t.as_mut_ptr(), v); t.get_unchecked(..n) }
#[inline(never)]
fn show_static<W: Sink>(p: &Point, o: &mut W) -> R {
    let mut t = [0u8; 24];
    o.append(b"(")?;
    o.append(unsafe { int_text(&mut t, p.x) })?;
    o.append(b", ")?;
    o.append(unsafe { int_text(&mut t, p.y) })?;
    o.append(b")")
}
#[inline(never)]
fn show_dyn(p: &Point, o: &mut dyn Sink) -> R {
    let mut t = [0u8; 24];
    o.append(b"(")?;
    o.append(unsafe { int_text(&mut t, p.x) })?;
    o.append(b", ")?;
    o.append(unsafe { int_text(&mut t, p.y) })?;
    o.append(b")")
}
/// `f"({x}, {y})"` where there is room for 26 bytes.
#[inline(always)]
unsafe fn point_write(p: &Point, d: *mut u8) -> usize {
    *d = b'(';
    let mut n = 1 + put_i32(d.add(1), p.x);
    d.add(n).cast::<u16>().write_unaligned(u16::from_le_bytes(*b", "));
    n += 2;
    n += put_i32(d.add(n), p.y);
    *d.add(n) = b')';
    n + 1
}
const POINT_MAX: usize = 4 + 11 + 11;
/// The whole literal in a stack buffer, then one append.
#[inline(never)]
fn show_dyn_once(p: &Point, o: &mut dyn Sink) -> R {
    let mut t = [0u8; 32];
    let n = unsafe { point_write(p, t.as_mut_ptr()) };
    o.append(&t[..n])
}

/// The proposed TextOut: one concrete type. A window of free bytes, and a function for when it is full.
/// `more(n)`: make room for n bytes if possible. The caller falls back to piece after piece when it is not.
pub struct TextOut { cur: *mut u8, end: *mut u8, more: unsafe fn(&mut TextOut, usize) -> bool, owner: *mut u8 }
impl TextOut {
    #[inline(always)] fn left(&self) -> usize { self.end as usize - self.cur as usize }
    #[inline(always)]
    fn room(&mut self, n: usize) -> bool { self.left() >= n || unsafe { (self.more)(self, n) } }
    #[inline(always)]
    fn append(&mut self, s: &[u8]) -> R {
        if self.left() < s.len() { return self.append_slow(s); }
        unsafe { self.cur = self.cur.add(put(self.cur, s.as_ptr(), s.len())); }
        Ok(())
    }
    /// In as many parts as the destination needs.
    #[cold]
    #[inline(never)]
    fn append_slow(&mut self, mut s: &[u8]) -> R {
        if self.room(s.len()) { return self.append(s); }
        while !s.is_empty() {
            if !self.room(1) { return Err(Full); }
            let n = self.left().min(s.len());
            unsafe { std::ptr::copy_nonoverlapping(s.as_ptr(), self.cur, n); self.cur = self.cur.add(n); }
            s = &s[n..];
        }
        Ok(())
    }
}
#[inline(never)]
fn show_window(p: &Point, o: &mut TextOut) -> R {
    if !o.room(POINT_MAX) { return show_window_slow(p, o); }
    unsafe { o.cur = o.cur.add(point_write(p, o.cur)); }
    Ok(())
}
#[cold]
#[inline(never)]
fn show_window_slow(p: &Point, o: &mut TextOut) -> R {
    let mut t = [0u8; 32];
    let n = unsafe { point_write(p, t.as_mut_ptr()) };
    o.append(&t[..n])
}
unsafe fn grow_text(o: &mut TextOut, n: usize) -> bool {
    let t = &mut *o.owner.cast::<Text>();
    t.len = if t.ptr.is_null() { 0 } else { o.cur as usize - t.ptr as usize };
    let ok = t.room(n).is_ok();
    o.cur = t.ptr.wrapping_add(t.len);
    o.end = t.ptr.wrapping_add(t.cap);
    ok
}
unsafe fn no_more(_: &mut TextOut, _: usize) -> bool { false }
/// `text.append(f"...")` with holes that have `show`: the text lends its free room and takes its length back.
#[inline(always)]
fn with_window(t: &mut Text, f: impl FnOnce(&mut TextOut) -> R) -> R {
    let len = t.len;
    let mut o = TextOut { cur: t.ptr.wrapping_add(len), end: t.ptr.wrapping_add(t.cap), more: grow_text, owner: (t as *mut Text).cast() };
    let r = f(&mut o);
    t.len = if r.is_ok() && !t.ptr.is_null() { o.cur as usize - t.ptr as usize } else { len }; // a failure leaves the text as it was
    r
}
/// `format_into(dst, f"...")`.
fn into_fixed(d: &mut [u8], f: impl FnOnce(&mut TextOut) -> R) -> Option<usize> {
    let p = d.as_mut_ptr();
    let mut o = TextOut { cur: p, end: unsafe { p.add(d.len()) }, more: no_more, owner: p };
    f(&mut o).ok()?;
    Some(o.cur as usize - p as usize)
}
/// The console: a buffer that is handed on when full. Here "handed on" is a checksum of its length.
struct Console { buf: [u8; 4096], sent: usize, keep: Option<Vec<u8>> }
unsafe fn flush(o: &mut TextOut, n: usize) -> bool {
    let c = &mut *o.owner.cast::<Console>();
    let p = c.buf.as_mut_ptr();
    let len = o.cur as usize - p as usize;
    black_box(&c.buf);
    c.sent += len;
    if let Some(k) = &mut c.keep { k.extend_from_slice(&c.buf[..len]); }
    o.cur = p;
    n <= c.buf.len()
}
fn to_console(c: &mut Console, f: impl FnOnce(&mut TextOut) -> R) -> R {
    let p = c.buf.as_mut_ptr();
    let mut o = TextOut { cur: p, end: unsafe { p.add(c.buf.len()) }, more: flush, owner: (c as *mut Console).cast() };
    let r = f(&mut o);
    unsafe { flush(&mut o, 0); }
    r
}
#[inline(always)]
fn at_window(p: &Point, o: &mut TextOut) -> R { o.append(b"at ")?; show_window(p, o)?; o.append(b"\n") }
/// `show` is one literal, so the compiler can put it into the caller's literal.
#[inline(never)]
fn at_flat(p: &Point, o: &mut Text) -> R {
    o.room(4 + POINT_MAX)?;
    unsafe {
        let d = o.at();
        d.cast::<u32>().write_unaligned(u32::from_le_bytes(*b"at ("));
        let n = 3 + point_write(p, d.add(3));
        *d.add(n) = b'\n';
        o.len += n + 1;
    }
    Ok(())
}
fn at_static(p: &Point, o: &mut Text) -> R { o.append(b"at ")?; show_static(p, o)?; o.append(b"\n") }
fn at_dyn(p: &Point, o: &mut Text) -> R { let o: &mut dyn Sink = black_box(o); o.append(b"at ")?; show_dyn(p, o)?; o.append(b"\n") }
fn at_dyn_once(p: &Point, o: &mut Text) -> R { let o: &mut dyn Sink = black_box(o); o.append(b"at ")?; show_dyn_once(p, o)?; o.append(b"\n") }
fn at_text_window(p: &Point, o: &mut Text) -> R { with_window(o, |o| at_window(p, o)) }
const SHOWS: &[(&str, fn(&Point, &mut Text) -> R)] = &[("dyn_per_piece", at_dyn), ("dyn_once", at_dyn_once), ("static_per_piece", at_static),
    ("window", at_text_window), ("flattened", at_flat)];

// ----------------------------------------------------------------
const CLEAR: usize = 32768;
fn points(seed: u64) -> (Vec<Point>, usize) {
    let mut r = Rng(seed);
    let mut c = || { let d = r.range(1, 6); let v = r.digits(d) as i32; if r.below(4) == 0 { -v } else { v } };
    ((0..32768).map(|_| Point { x: c(), y: c() }).collect(), 32768)
}
fn records(seed: u64) -> ((String, Vec<Rec>), usize) {
    let (mut r, mut t) = (Rng(seed), String::new());
    let v = (0..32768).map(|_| {
        let n = r.range(4, 44);
        let path = Span { off: t.len() as u32, len: n as u32 };
        t += &letters(&mut r, n);
        let d = r.range(1, 8);
        Rec { path, count: r.digits(d), mask: r.next() as u32 }
    }).collect();
    ((t, v), 32768)
}
pub fn bench(b: &Bench) {
    for (name, lo, hi) in [("digits1", 1, 1), ("mix1to5", 1, 5), ("mix1to8", 1, 8), ("mix1to20", 1, 20), ("digits20", 20, 20)] {
        let data = |seed: u64| { let mut r = Rng(seed); ((0..65536).map(|_| { let d = r.range(lo, hi); r.digits(d) }).collect::<Vec<u64>>(), 65536) };
        fn direct(v: &[u64], f: unsafe fn(*mut u8, u64) -> usize) -> u64 {
            let mut buf = [0u8; 4096 + 32];
            let (mut at, mut sum) = (0, 0);
            for &x in v { if at > 4096 { black_box(&buf); at = 0; } let n = unsafe { f(buf.as_mut_ptr().add(at), x) }; at += n; sum += n as u64; }
            black_box(&buf);
            sum
        }
        #[inline(never)] unsafe fn table(d: *mut u8, v: u64) -> usize { put_u64_table(d, v) }
        #[inline(never)] unsafe fn swar(d: *mut u8, v: u64) -> usize { put_u64(d, v) }
        #[inline(never)] unsafe fn copied(d: *mut u8, v: u64) -> usize {
            let mut t = [0u8; 20];
            let end = t.as_mut_ptr().add(20);
            let s = backward(end, v);
            let n = end as usize - s as usize;
            std::ptr::copy_nonoverlapping(s, d, n);
            n
        }
        b.run("int_format", name, 11, data, variants! {
            "rust_write" => |v: &Vec<u64>| { let mut o = String::with_capacity(4200); let mut sum = 0; for x in v { if o.len() > 4096 { black_box(&o); sum += o.len(); o.clear(); } write!(o, "{x}").unwrap(); } black_box(&o); (sum + o.len()) as u64 },
            "cpp_to_chars" => |v: &Vec<u64>| unsafe { cpp_ints(v.as_ptr(), v.len()) },
            "pairs_then_copy" => |v: &Vec<u64>| direct(v, copied), "count_then_pairs" => |v: &Vec<u64>| direct(v, table), "swar" => |v: &Vec<u64>| direct(v, swar),
        });
    }

    type L = (String, Vec<Rec>);
    let mut vs: Vec<Variant<L>> = LINES.iter().map(|&(name, f)| -> Variant<L> {
        let mut o = Text::new();
        let _ = o.room(CLEAR + 256);
        (name, Box::new(move |d| { let mut sum = 0; o.clear(); for r in &d.1 { if o.len > CLEAR { sum += o.len; o.clear(); } f(&mut o, r.path.of(d.0.as_bytes()), r).unwrap(); } (sum + o.len) as u64 }))
    }).collect();
    vs.push(("rust_write", Box::new(|d| { let mut o = String::with_capacity(CLEAR + 256); let mut sum = 0; for r in &d.1 { if o.len() > CLEAR { sum += o.len(); o.clear(); } line_std(&mut o, r.path.of(d.0.as_bytes()), r); } (sum + o.len()) as u64 })));
    vs.push(("cpp_format_to", Box::new(|d| unsafe { cpp_line(0, d.0.as_ptr(), d.1.as_ptr(), d.1.len()) })));
    vs.push(("cpp_to_chars", Box::new(|d| unsafe { cpp_line(1, d.0.as_ptr(), d.1.as_ptr(), d.1.len()) })));
    b.run("format", "append_line", 11, records, vs);

    let mut vs: Vec<Variant<L>> = LINES.iter().map(|&(name, f)| -> Variant<L> {
        (name, Box::new(move |d| { let mut sum = 0; for r in &d.1 { let mut o = Text::new(); f(&mut o, r.path.of(d.0.as_bytes()), r).unwrap(); sum += black_box(&o).len; } sum as u64 }))
    }).collect();
    vs.push(("rust_format", Box::new(|d| { let mut sum = 0; for r in &d.1 { let o = format!("{}: {:>6} files, {:08x}\n", text(r.path.of(d.0.as_bytes())), r.count, r.mask); sum += black_box(&o).len(); } sum as u64 })));
    vs.push(("cpp_format", Box::new(|d| unsafe { cpp_line(2, d.0.as_ptr(), d.1.as_ptr(), d.1.len()) })));
    b.run("format", "new_text", 11, records, vs);
    if b.wants_case("format", "new_text", &["memory"]) {
        let ((t, v), _) = records(1);
        let row = |name: &str, f: &mut dyn FnMut(&Rec) -> (usize, usize)| {
            let c = calls();
            let (mut len, mut cap) = (0, 0);
            for r in &v { let (l, k) = f(r); len += l; cap += k; }
            b.row("format", "new_text/memory", name, "allocations/text", (calls() - c) as f64 / v.len() as f64);
            b.row("format", "new_text/memory", name, "capacity % over length", (cap as f64 / len as f64 - 1.0) * 100.0);
        };
        for (name, f) in LINES { row(name, &mut |r| { let mut o = Text::new(); f(&mut o, r.path.of(t.as_bytes()), r).unwrap(); (o.len(), o.cap()) }); }
        row("rust_format", &mut |r| { let o = format!("{}: {:>6} files, {:08x}\n", text(r.path.of(t.as_bytes())), r.count, r.mask); (o.len(), o.capacity()) });
    }

    let mut vs: Vec<Variant<Vec<Point>>> = SHOWS.iter().map(|&(name, f)| -> Variant<Vec<Point>> {
        let mut o = Text::new();
        let _ = o.room(CLEAR + 256);
        (name, Box::new(move |d| { let mut sum = 0; o.clear(); for p in d { if o.len > CLEAR { sum += o.len; o.clear(); } f(p, &mut o).unwrap(); } (sum + o.len) as u64 }))
    }).collect();
    vs.push(("rust_display", Box::new(|d| { let mut o = String::with_capacity(CLEAR + 256); let mut sum = 0; for p in d { if o.len() > CLEAR { sum += o.len(); o.clear(); } write!(o, "at {p}\n").unwrap(); } (sum + o.len()) as u64 })));
    vs.push(("cpp_formatter", Box::new(|d| unsafe { cpp_points(d.as_ptr(), d.len()) })));
    b.run("show", "point_to_string", 11, points, vs);

    struct Null(usize);
    impl std::io::Write for Null { fn write(&mut self, b: &[u8]) -> std::io::Result<usize> { black_box(b); self.0 += b.len(); Ok(b.len()) } fn flush(&mut self) -> std::io::Result<()> { Ok(()) } }
    b.run("show", "point_to_console", 11, points, variants! {
        "rust_bufwriter" => |d: &Vec<Point>| { use std::io::Write; let mut n = Null(0); { let mut w = std::io::BufWriter::with_capacity(4096, &mut n); for p in d { write!(w, "at {p}\n").unwrap(); } } n.0 as u64 },
        "window" => |d: &Vec<Point>| { let mut c = Console { buf: [0; 4096], sent: 0, keep: None }; to_console(&mut c, |o| { for p in d { at_window(p, o)?; } Ok(()) }).unwrap(); c.sent as u64 },
    });
}

pub fn verify() {
    let g = Guard::new();
    let mut r = Rng(19);
    let mut checks = 0u64;
    // Numbers, with the last allowed byte of room at an unreadable page.
    let mut number = |v: u64| {
        let want = v.to_string();
        unsafe {
            assert_eq!(count_digits(v), want.len());
            for f in [put_u64, put_u64_table, put_w6] as [unsafe fn(*mut u8, u64) -> usize; 3] {
                let d = g.end_room(20);
                let n = f(d.as_mut_ptr(), v);
                let got = text(&d[..n]);
                if n != want.len() || got != want { assert_eq!(got, format!("{v:>6}")); assert!(std::ptr::fn_addr_eq(f, put_w6 as unsafe fn(*mut u8, u64) -> usize)); }
                if std::ptr::fn_addr_eq(f, put_w6 as unsafe fn(*mut u8, u64) -> usize) { assert_eq!(got, format!("{v:>6}")); }
            }
            if v < 100_000_000 { let d = g.end_room(8); let n = put_u64(d.as_mut_ptr(), v); assert_eq!(&d[..n], want.as_bytes()); }
            let d = g.end_room(8);
            assert_eq!(put_x8(d.as_mut_ptr(), v as u32), 8);
            assert_eq!(text(d), format!("{:08x}", v as u32));
            for i in [v as i32, -(v as i32 & i32::MAX)] { let d = g.end_room(11); let n = put_i32(d.as_mut_ptr(), i); assert_eq!(text(&d[..n]), i.to_string()); }
        }
        checks += 1;
    };
    for v in 0..1_000_000 { number(v); }
    for k in 0..20 { let p = 10u64.pow(k); for v in [p - 1, p, p + 1, p * 9 + (p - 1) / 2] { number(v); } }
    for v in [u64::MAX, u64::MAX - 1, 1 << 31, (1 << 31) - 1, u32::MAX as u64] { number(v); }
    for _ in 0..1_000_000 { let d = r.range(1, 20); number(r.digits(d)); }
    for n in 0..100 { let s = letters(&mut r, n); let d = g.end_room(n); unsafe { put(d.as_mut_ptr(), g.start(s.as_bytes()).as_ptr(), n); } assert_eq!(text(d), s); }

    for (_, f) in LINES {
        let ((t, v), _) = records(3);
        let (mut want, mut o) = (String::new(), Text::new());
        for (i, rec) in v.iter().take(20000).enumerate() {
            let mut rec = *rec;
            if i % 5 == 0 { rec.count = r.next() >> r.below(64); }
            line_std(&mut want, rec.path.of(t.as_bytes()), &rec);
            f(&mut o, rec.path.of(t.as_bytes()), &rec).unwrap();
            if i % 700 == 0 { assert_eq!(text(o.bytes()), want); o = Text::new(); want.clear(); }
        }
        assert_eq!(text(o.bytes()), want);
    }
    let mut ps = points(5).0;
    ps.truncate(8000);
    ps.extend([Point { x: i32::MIN, y: i32::MIN }, Point { x: i32::MAX, y: 0 }]);
    for (_, f) in SHOWS {
        let (mut want, mut o) = (String::new(), Text::new());
        for p in &ps { write!(want, "at {p}\n").unwrap(); f(p, &mut o).unwrap(); }
        assert_eq!(text(o.bytes()), want);
    }
    // The console gets the same bytes, also text longer than its buffer.
    let mut c = Console { buf: [0; 4096], sent: 0, keep: Some(Vec::new()) };
    let long = letters(&mut r, 10_000);
    to_console(&mut c, |o| { for p in &ps { at_window(p, o)?; } o.append(long.as_bytes())?; at_window(&ps[0], o) }).unwrap();
    let mut want: String = ps.iter().map(|p| format!("at {p}\n")).collect();
    want += &long;
    write!(want, "at {}\n", ps[0]).unwrap();
    assert_eq!(text(c.keep.as_ref().unwrap()), want);
    // A fixed buffer of any size: whole text or nothing, and never a byte outside.
    for p in ps.iter().rev().take(300) {
        let want = format!("at {p}\n");
        for size in 0..60 {
            let d = g.end_room(size);
            match into_fixed(d, |o| at_window(p, o)) { Some(n) => assert_eq!(text(&d[..n]), want), None => assert!(size < want.len()) }
        }
    }
    eprintln!("fmt: {checks} numbers, lines, show and buffers equal std");
}
