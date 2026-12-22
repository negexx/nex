// The same cases as buffer_bench.cpp with Rust's Vec. Prints CSV rows.
use std::hint::black_box;
use std::time::Instant;

struct Owner {
    data: Option<Box<u8>>,
    size: usize,
}

fn measure(name: &str, n: usize, mut body: impl FnMut()) {
    const SAMPLES: usize = 25;
    let mut time = |times: usize| {
        let start = Instant::now();
        for _ in 0..times {
            body();
        }
        start.elapsed().as_nanos() as f64
    };
    let mut repeats = 1usize;
    while time(repeats) < 10e6 && repeats < (1 << 24) {
        repeats *= 2;
    }
    let mut results: Vec<f64> = (0..SAMPLES).map(|_| time(repeats) / (repeats * n) as f64).collect();
    results.sort_by(f64::total_cmp);
    println!("rust_vec,{name},{n},{:.4},{SAMPLES}", results[SAMPLES / 2]);
}

fn main() {
    let source = vec![7u32; 4096];
    for n in [16usize, 4096, 1 << 23] {
        measure("push_grow", n, || {
            let mut v = Vec::new();
            for i in 0..black_box(n) {
                v.push(i as u32);
            }
            black_box(v.as_ptr());
        });
        measure("reserve_push", n, || {
            let mut v = Vec::with_capacity(n);
            for i in 0..black_box(n) {
                v.push(i as u32);
            }
            black_box(v.as_ptr());
        });
    }
    let total = 1usize << 23;
    measure("append_4096", total, || {
        let mut v: Vec<u32> = Vec::new();
        for _ in 0..total / 4096 {
            v.extend_from_slice(black_box(&source));
        }
        black_box(v.as_ptr());
    });

    let owners = 1usize << 20;
    measure("push_owner", owners, || {
        let mut v = Vec::new();
        for i in 0..black_box(owners) {
            v.push(Owner { data: None, size: i });
        }
        black_box(v.as_ptr());
        black_box(v.last().map(|o| (o.size, o.data.is_some())));
    });

    for bytes in [4096usize, 65536, 1 << 20] {
        let input = vec![3u8; bytes];
        let mut v: Vec<u8> = Vec::with_capacity(bytes);
        measure("zero_then_fill", bytes, || {
            v.clear();
            v.resize(black_box(bytes), 0);
            v.copy_from_slice(black_box(&input));
            black_box(v.as_ptr());
        });
        measure("fill_spare", bytes, || {
            v.clear();
            v.extend_from_slice(black_box(&input));
            black_box(v.as_ptr());
        });
    }
}
