// Idea 4: the same loop with and without the promise that the output is unshared.
// Rust states it through `&mut`; raw pointers do not. Prints CSV rows.
use std::hint::black_box;
use std::time::Instant;

#[inline(never)]
fn add_exclusive(d: &mut [f32], a: &[f32], b: &[f32]) {
    let n = d.len();
    let (a, b) = (&a[..n], &b[..n]);
    for i in 0..n {
        d[i] = a[i] + b[i];
    }
}

/// # Safety
/// All three pointers must be valid for `n` elements.
#[inline(never)]
unsafe fn add_shared(d: *mut f32, a: *const f32, b: *const f32, n: usize) {
    for i in 0..n {
        unsafe { *d.add(i) = *a.add(i) + *b.add(i) };
    }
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
    println!("{name},add_f32,{n},{:.4},{SAMPLES}", results[SAMPLES / 2]);
}

fn main() {
    for n in [16usize, 4096, 1 << 22] {
        let a = vec![1.0f32; n];
        let b = vec![2.0f32; n];
        let mut d = vec![0.0f32; n];
        measure("unshared_output", n, || {
            add_exclusive(black_box(&mut d), black_box(&a), black_box(&b));
        });
        measure("maybe_shared", n, || {
            let out = black_box(d.as_mut_ptr());
            // SAFETY: the three vectors each hold n elements.
            unsafe { add_shared(out, black_box(a.as_ptr()), black_box(b.as_ptr()), black_box(n)) };
        });
    }
}
