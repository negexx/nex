#![allow(static_mut_refs)]
#[macro_use] mod simd;
mod common; mod find; mod fmt; mod lines; mod log; mod parse; mod pattern; mod sso; mod utf8;
use common::*;
#[global_allocator] static A: Counting = Counting;

fn main() {
    let a: Vec<String> = std::env::args().skip(1).collect();
    let word = a.first().map_or("", |s| s.as_str());
    let verifiers: [(&str, fn()); 8] = [("find", find::verify), ("lines", lines::verify), ("utf8", utf8::verify), ("parse", parse::verify),
        ("pattern", pattern::verify), ("fmt", fmt::verify), ("sso", sso::verify), ("log", log::verify)];
    let benches: [fn(&Bench); 8] = [find::bench, lines::bench, utf8::bench, parse::bench, pattern::bench, fmt::bench, sso::bench, log::bench];
    match word {
        "verify" => { idle_priority(); for (n, f) in verifiers { if a.len() == 1 || a[1..].iter().any(|x| x == n) { f(); } } }
        // Runs every benchmark once and compares the results of all variants. Prints no time.
        "check" => { idle_priority(); let b = Bench { filter: a[1..].to_vec(), check: true, rounds: 1 }; for f in benches { f(&b); } }
        "mem" => sso::memory(&a[1], &a[2], a[3].parse().unwrap()),
        "bench" => {
            pin(std::env::var("TB_CPU").map_or(4, |s| s.parse().unwrap()));
            let b = Bench { filter: a[1..].to_vec(), check: false, rounds: std::env::var("TB_ROUNDS").map_or(99, |s| s.parse().unwrap()) };
            for f in benches { f(&b); }
        }
        _ => { eprintln!("textbench verify [module..] | check [filter..] | bench [filter..]"); std::process::exit(2) }
    }
}
