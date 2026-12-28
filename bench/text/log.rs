// The example of docs/proposals/api/text/string.md: total sizes per path, then a report.
use crate::common::*;
use crate::fmt::{put, put_u64, Text};
use crate::parse::{mixed, swar};
use crate::simd::*;
use crate::sso::*;
use std::collections::{BTreeMap, HashMap};
use std::fmt::Write;
use std::hash::BuildHasher;

extern "C" { fn cpp_log(p: *const u8, n: usize, out: *mut u8, room: usize) -> i64; }

#[derive(Clone, Copy, Default, PartialEq, Debug)]
pub struct Stats { files: u64, bytes: u64 }
#[derive(Debug, PartialEq, Clone, Copy)]
pub enum LogError { NoSize, BadSize }

// ---------------------------------------------------------------- idiomatic Rust, as in the design
fn read_log<S: BuildHasher>(log: &str, totals: &mut HashMap<String, Stats, S>) -> Result<(), LogError> {
    for line in log.lines() {
        let (path, size) = line.rsplit_once(' ').ok_or(LogError::NoSize)?;
        let size: u64 = size.parse().map_err(|_| LogError::BadSize)?;
        if let Some(s) = totals.get_mut(path) {
            s.files += 1;
            s.bytes += size;
        } else {
            totals.insert(path.to_owned(), Stats { files: 1, bytes: size });
        }
    }
    Ok(())
}
fn rust<S: BuildHasher + Default>(log: &str) -> Result<String, LogError> {
    let mut totals = HashMap::<String, Stats, S>::default();
    read_log(log, &mut totals)?;
    let mut out = String::new();
    for (path, stats) in &totals { write!(out, "{path} {}\n", stats.bytes).unwrap(); }
    Ok(out)
}

// ---------------------------------------------------------------- Nex, lowered plainly and with the best routines
#[inline(always)]
fn add<K: Keys, H: Hash64>(m: &mut Map<K, Stats, H>, path: &[u8], size: u64) {
    let i = m.find_or_add(path, Stats::default);
    let s = unsafe { m.values.get_unchecked_mut(i) };
    s.files += 1;
    s.bytes = s.bytes.wrapping_add(size);
}
fn report<K: Keys, H: Hash64>(m: &Map<K, Stats, H>, simple: bool) -> Text {
    let mut out = Text::new();
    for i in 0..m.len() {
        let k = m.keys.get(i);
        if simple {
            let mut t = [0u8; 20];
            let n = unsafe { put_u64(t.as_mut_ptr(), m.values[i].bytes) };
            out.append(k).unwrap(); out.append(b" ").unwrap(); out.append(&t[..n]).unwrap(); out.append(b"\n").unwrap();
        } else {
            out.room(k.len() + 22).unwrap();
            unsafe { out.fill(|d| { let mut n = put(d, k.as_ptr(), k.len()); *d.add(n) = b' '; n += 1; n += put_u64(d.add(n), m.values[i].bytes); *d.add(n) = b'\n'; n + 1 }); }
        }
    }
    out
}
/// One search per line, a check at every digit.
fn plain<K: Keys, H: Hash64>(log: &[u8]) -> Result<Text, LogError> {
    let mut m = Map::<K, Stats, H>::default();
    let mut start = 0;
    while start < log.len() {
        let k = unsafe { memchr_sse2(log.as_ptr().add(start), log.len() - start, b'\n') };
        let (mut line, next) = if k == NONE { (&log[start..], log.len()) } else { (&log[start..start + k], start + k + 1) };
        if k != NONE && line.last() == Some(&b'\r') { line = &line[..line.len() - 1]; }
        start = next;
        let at = unsafe { memrchr_sse2(line.as_ptr(), line.len(), b' ') };
        if at == NONE { return Err(LogError::NoSize); }
        let size = crate::parse::checked_for_log(&line[at + 1..]).ok_or(LogError::BadSize)?;
        add(&mut m, &line[..at], size);
    }
    Ok(report(&m, true))
}
avx2! {
    /// The newline mask, the last blank by vector, eight digits at a time.
    fn tuned_<K: Keys, H: Hash64>(log: &[u8]) -> Result<Text, LogError> {
        let mut m = Map::<K, Stats, H>::default();
        let mut error = None;
        crate::lines::each_line(log, |line| {
            if error.is_some() { return; }
            let at = memrchr_avx2(line.as_ptr(), line.len(), b' ');
            if at == NONE { error = Some(LogError::NoSize); return; }
            match swar(line.get_unchecked(at + 1..)) { Ok(size) => add(&mut m, line.get_unchecked(..at), size), Err(_) => error = Some(LogError::BadSize) }
        });
        if let Some(e) = error { return Err(e); }
        Ok(report(&m, false))
    }
}
fn tuned<K: Keys, H: Hash64>(log: &[u8]) -> Result<Text, LogError> { unsafe { tuned_::<K, H>(log) } }
// Reading only: how much of the time is text, and how much is the map.
avx2! { fn text_only_(log: &[u8]) -> u64 {
    let mut a = 0u64;
    crate::lines::each_line(log, |line| {
        let at = memrchr_avx2(line.as_ptr(), line.len(), b' ');
        if at != NONE { a = a.wrapping_add(at as u64 + mixed(line.get_unchecked(at + 1..)).unwrap_or(0)); }
    });
    a
} }
fn text_only_std(log: &str) -> u64 {
    log.lines().fold(0u64, |a, line| match line.rsplit_once(' ') { Some((p, s)) => a.wrapping_add(p.len() as u64 + s.parse::<u64>().unwrap_or(0)), None => a })
}

fn make(seed: u64, bytes: usize, paths: usize) -> (String, usize) {
    let mut r = Rng(seed);
    let dirs: Vec<String> = (0..64).map(|_| { let n = r.range(2, 9); letters(&mut r, n) }).collect();
    let names: Vec<String> = (0..paths).map(|i| {
        let mut p = String::new();
        for _ in 0..r.range(0, 3) { p.push('/'); p += r.pick(&dirs); }
        let n = r.range(3, 10);
        p + "/" + &letters(&mut r, n) + &i.to_string()
    }).collect();
    let (mut s, mut n) = (String::with_capacity(bytes + 100), 0);
    while s.len() < bytes {
        let d = r.range(1, 7);
        s += &names[r.zipf(paths)];
        writeln!(s, " {}", r.digits(d)).unwrap();
        n += 1;
    }
    (s, n)
}
const VARIANTS: &[(&str, fn(&[u8]) -> Result<Text, LogError>)] = &[
    ("nex_plain", plain::<Vec<Text>, SipStd>),
    ("nex_tuned_text", tuned::<Vec<Text>, SipStd>),
    ("nex_tuned_sip", tuned::<Vec<Text>, SipOnce>),
    ("nex_tuned_sip_inline22", tuned::<Vec<Inline>, SipOnce>),
    ("nex_tuned_sip_packed16", tuned::<Vec<Key16>, SipOnce>),
    ("nex_tuned_fold_heap24", tuned::<Vec<Text>, Fold>),
    ("nex_tuned_fold_inline22", tuned::<Vec<Inline>, Fold>),
    ("nex_tuned_fold_arena", tuned::<Arena, Fold>),
];
fn cpp(log: &[u8], out: &mut Vec<u8>) -> Result<usize, LogError> {
    match unsafe { cpp_log(log.as_ptr(), log.len(), out.as_mut_ptr(), out.capacity()) } { -1 => Err(LogError::NoSize), -2 => Err(LogError::BadSize), n => { let n = n as usize; if n <= out.capacity() { unsafe { out.set_len(n) } } Ok(n) } }
}
pub fn bench(b: &Bench) {
    for (paths, bytes) in [(1000usize, 16usize << 20), (100_000, 16 << 20), (1_000_000, 32 << 20)] {
        let bytes = if b.check { 1 << 20 } else { bytes };
        let mut vs: Vec<Variant<String>> = VARIANTS.iter().map(|&(name, f)| -> Variant<String> { (name, Box::new(move |s| f(s.as_bytes()).unwrap().len() as u64)) }).collect();
        vs.push(("rust_idiomatic", Box::new(|s| rust::<std::hash::RandomState>(s).unwrap().len() as u64)));
        vs.push(("rust_fold_hash", Box::new(|s| rust::<FoldState>(s).unwrap().len() as u64)));
        vs.push(("cpp_idiomatic", Box::new(|s| cpp(s.as_bytes(), &mut Vec::new()).unwrap() as u64)));
        let case = format!("paths{paths}");
        b.run("log", &case, 7, |seed| make(seed, bytes, paths), vs);
        b.run("log", &format!("{case}/reading_only"), 7, |seed| make(seed, bytes, paths), crate::variants! {
            "rust_std" => |s: &String| text_only_std(s), "nex_tuned" => |s: &String| unsafe { text_only_(s.as_bytes()) },
        });
        if b.wants_case("log", &format!("{case}/memory"), &["memory"]) {
            let (s, _) = make(1, bytes, paths);
            let row = |name: &str, f: &mut dyn FnMut()| {
                let (l, c) = (live(), calls());
                reset_peak();
                f();
                b.row("log", &format!("{case}/memory"), name, "peak MiB", (peak() - l) as f64 / 1048576.0);
                b.row("log", &format!("{case}/memory"), name, "allocations", (calls() - c) as f64);
            };
            for (name, f) in VARIANTS { row(name, &mut || drop(f(s.as_bytes()).unwrap())); }
            row("rust_idiomatic", &mut || drop(rust::<std::hash::RandomState>(&s).unwrap()));
            row("cpp_idiomatic", &mut || { cpp(s.as_bytes(), &mut Vec::new()).unwrap(); });
        }
    }
}

pub fn verify() {
    let g = Guard::new();
    let mut r = Rng(29);
    let (mut fine, mut wrong) = (0, 0);
    let mut one = |s: &str, small: bool| {
        // The reference: the first bad line decides.
        let mut m = BTreeMap::<&str, u64>::new();
        let want = s.lines().try_for_each(|l| {
            let at = l.rfind(' ').ok_or(LogError::NoSize)?;
            let d = &l[at + 1..];
            if d.is_empty() || !d.bytes().all(|c| c.is_ascii_digit()) { return Err(LogError::BadSize); }
            *m.entry(&l[..at]).or_default() += d.parse::<u64>().map_err(|_| LogError::BadSize)?;
            Ok(())
        }).map(|()| m.iter().map(|(k, v)| format!("{k} {v}")).collect::<Vec<_>>());
        if want.is_ok() { fine += 1 } else { wrong += 1 }
        let sorted = |b: &[u8]| { let mut v: Vec<String> = text(b).split_terminator('\n').map(str::to_owned).collect(); v.sort_by(|a, b| a.rsplit_once(' ').unwrap().0.cmp(b.rsplit_once(' ').unwrap().0)); v };
        let sides: Vec<&[u8]> = if small { vec![g.end(s.as_bytes()), g.start(s.as_bytes())] } else { vec![s.as_bytes()] };
        for s in sides {
            for (n, f) in VARIANTS { assert_eq!(f(s).map(|t| sorted(t.bytes())), want, "{n} {:?}", text(s)); }
            assert_eq!(rust::<FoldState>(text(s)).map(|t| sorted(t.as_bytes())), want);
            let mut out = Vec::with_capacity(s.len() * 20 + 100);
            assert_eq!(cpp(s, &mut out).map(|_| sorted(&out)), want, "C++ {:?}", text(s));
        }
    };
    one("", true);
    for _ in 0..20_000 {
        let mut s = String::new();
        for _ in 0..r.below(12) {
            let n = r.below(30);
            for _ in 0..n { s.push(*r.pick(&['a', 'b', '/', ' ', 'c', 'é'])); }
            let d = r.range(1, 9);
            if r.below(60) != 0 { write!(s, " {}", r.digits(d)).unwrap(); }
            if r.below(60) == 0 { s += r.pick(&["x", " ", "99999999999999999999999", "-1"]); }
            s += r.pick(&["\n", "\n", "\r\n"]);
        }
        if r.below(3) == 0 { s.pop(); }
        if s.len() > 16000 { continue; }
        one(&s, true);
    }
    for p in [10, 5000] { one(&make(3, 300_000, p).0, false); }
    assert!(fine > 5000 && wrong > 500);
    eprintln!("log: {fine} good and {wrong} bad logs, every program equals the reference");
}
