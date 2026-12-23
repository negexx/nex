// The comparable cases of deque_bench.cpp with Rust's VecDeque and Vec. Prints the same CSV rows.
use std::collections::VecDeque;
use std::hint::black_box;
use std::time::Instant;

const SAMPLES: usize = 25;
const SMALL: usize = 16;
const MEDIUM: usize = 4096;
const BIG: usize = 1 << 20;
const OPS: usize = 1 << 16;
const SIZES: [usize; 3] = [SMALL, MEDIUM, BIG];

trait Element: Copy + 'static {
    const BYTES: usize;
    fn make(seed: usize) -> Self;
    fn fold(&self) -> u64;
}

impl Element for u32 {
    const BYTES: usize = 4;
    fn make(seed: usize) -> u32 {
        seed as u32
    }
    fn fold(&self) -> u64 {
        u64::from(*self)
    }
}

impl Element for [u32; 16] {
    const BYTES: usize = 64;
    fn make(seed: usize) -> [u32; 16] {
        std::array::from_fn(|k| (seed as u32).wrapping_add(k as u32))
    }
    fn fold(&self) -> u64 {
        self.iter().map(|&w| u64::from(w)).sum()
    }
}

fn report(implementation: &str, name: &str, elem: usize, n: usize, mut results: Vec<f64>) {
    results.sort_by(f64::total_cmp);
    let median = results[results.len() / 2];
    println!(
        "{implementation},{name},{elem},{n},{median:.4},{}",
        results.len()
    );
}

fn measure(
    implementation: &str,
    name: &str,
    elem: usize,
    n: usize,
    units: usize,
    mut body: impl FnMut(),
) {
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
    let results = (0..SAMPLES)
        .map(|_| time(repeats) / (repeats * units) as f64)
        .collect();
    report(implementation, name, elem, n, results);
}

// The same generator role as the C++ one: any fixed set of uniform indices.
fn random_indices(n: usize) -> Vec<u32> {
    let mut state = 0x9E37_79B9_7F4A_7C15u64;
    (0..OPS.max(n))
        .map(|_| {
            state ^= state << 13;
            state ^= state >> 7;
            state ^= state << 17;
            (state % n as u64) as u32
        })
        .collect()
}

fn index_cases<T: Element>() {
    for n in SIZES {
        let mut q: VecDeque<T> = VecDeque::with_capacity(n);
        for i in 0..n {
            q.push_back(T::make(i));
        }
        for _ in 0..n - n / 3 - 1 {
            let front = q.pop_front().unwrap();
            q.push_back(front);
        }
        assert!(q.capacity() == n && !q.as_slices().1.is_empty());
        let indices = random_indices(n);
        measure("rust_vecdeque", "index_seq", T::BYTES, n, n, || {
            let q = black_box(&q);
            let mut sum = 0u64;
            for i in 0..q.len() {
                sum += q[i].fold();
            }
            black_box(sum);
        });
        measure(
            "rust_vecdeque",
            "index_random",
            T::BYTES,
            n,
            indices.len(),
            || {
                let q = black_box(&q);
                let mut sum = 0u64;
                for &i in &indices {
                    sum += q[i as usize].fold();
                }
                black_box(sum);
            },
        );
        measure("rust_vecdeque", "iter_runs", T::BYTES, n, n, || {
            let (first, second) = black_box(&q).as_slices();
            let a: u64 = first.iter().map(Element::fold).sum();
            let b: u64 = second.iter().map(Element::fold).sum();
            black_box(a + b);
        });
    }
}

fn steady<T: Element>() {
    for n in SIZES {
        let mut q: VecDeque<T> = VecDeque::with_capacity(2 * n);
        for i in 0..n {
            q.push_back(T::make(i));
        }
        measure("rust_vecdeque", "steady", T::BYTES, n, OPS, || {
            let q = black_box(&mut q);
            let mut sum = 0u64;
            for i in 0..OPS {
                q.push_back(T::make(i));
                sum += q.pop_front().unwrap().fold();
            }
            black_box(sum);
            black_box(q.as_slices().0.as_ptr());
        });
    }
}

fn bulk<T: Element>() {
    for n in SIZES {
        let source: Vec<T> = (0..n).map(T::make).collect();
        let mut q: VecDeque<T> = VecDeque::with_capacity(n);
        measure("rust_vecdeque", "push_loop", T::BYTES, n, n, || {
            let q = black_box(&mut q);
            q.clear();
            for &value in &source[..black_box(n)] {
                q.push_back(value);
            }
            black_box(q.as_slices().0.as_ptr());
        });
        // VecDeque has no extend_from_slice; this is its bulk form.
        measure("rust_vecdeque", "append", T::BYTES, n, n, || {
            let q = black_box(&mut q);
            q.clear();
            q.extend(&source[..black_box(n)]);
            black_box(q.as_slices().0.as_ptr());
        });
    }
}

fn slowest_push() {
    for n in SIZES {
        let results = (0..SAMPLES)
            .map(|_| {
                let mut q: VecDeque<u32> = VecDeque::new();
                let mut worst = 0.0f64;
                for i in 0..n {
                    let start = Instant::now();
                    q.push_back(i as u32);
                    worst = worst.max(start.elapsed().as_nanos() as f64);
                }
                black_box(&q);
                worst
            })
            .collect();
        report("rust_vecdeque", "slowest_push", 4, n, results);
    }
}

fn remove_zero(n: usize) {
    let source: Vec<u32> = (0..n as u32).collect();
    let mut values: Vec<u32> = Vec::with_capacity(2 * n);
    let mut q: VecDeque<u32> = VecDeque::with_capacity(2 * n);
    measure("rust_vec_remove0", "drain", 4, n, n, || {
        let values = black_box(&mut values);
        let count = black_box(n);
        values.extend_from_slice(&source);
        let mut sum = 0u64;
        for _ in 0..count {
            sum += u64::from(values.remove(0));
        }
        black_box(sum);
    });
    measure("rust_vecdeque", "drain", 4, n, n, || {
        let q = black_box(&mut q);
        let count = black_box(n);
        q.extend(&source);
        let mut sum = 0u64;
        for _ in 0..count {
            sum += u64::from(q.pop_front().unwrap());
        }
        black_box(sum);
    });
    values.clear();
    values.extend_from_slice(&source);
    q.clear();
    q.extend(&source);
    measure("rust_vec_remove0", "steady_queue", 4, n, OPS, || {
        let values = black_box(&mut values);
        let mut sum = 0u64;
        for i in 0..OPS {
            values.push(i as u32);
            sum += u64::from(values.remove(0));
        }
        black_box(sum);
    });
    measure("rust_vecdeque", "steady_queue", 4, n, OPS, || {
        let q = black_box(&mut q);
        let mut sum = 0u64;
        for i in 0..OPS {
            q.push_back(i as u32);
            sum += u64::from(q.pop_front().unwrap());
        }
        black_box(sum);
    });
}

fn main() {
    index_cases::<u32>();
    steady::<u32>();
    bulk::<u32>();
    index_cases::<[u32; 16]>();
    steady::<[u32; 16]>();
    bulk::<[u32; 16]>();
    slowest_push();
    for n in [1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024, 4096] {
        remove_zero(n);
    }
}
