// Core Internals benchmark suite (Rust stdlib baseline; HashMap uses hashbrown
// SwissTable + SipHash-1-3). Usage: bench_rs <case_name>
use std::collections::HashMap;
use std::env;
use std::fmt::Write as _;
use std::hint::black_box;
use std::time::Instant;

#[inline(always)]
fn rng_next(s: u64) -> u64 {
    s.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407)
}

fn make_keys_str(n: usize, pad: usize) -> Vec<String> {
    let mut prefix = String::from("k_");
    while prefix.len() < pad {
        prefix.push('x');
    }
    (0..n).map(|i| format!("{prefix}_{i}")).collect()
}

fn main() {
    let args: Vec<String> = env::args().collect();
    let name = args.get(1).map(|s| s.as_str()).unwrap_or("");
    match name {
        "hash_int_insert" => {
            let n = 200_000i64;
            let t0 = Instant::now();
            let mut m: HashMap<i64, i64> = HashMap::new();
            for i in 0..n {
                let k = ((i as u64).wrapping_mul(2654435761) & 0x7fffffff) as i64;
                m.insert(k, i + 1);
            }
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {}", m.len());
        }
        "hash_int_hit" => {
            let n = 100_000u64;
            let mut m: HashMap<i64, i64> = HashMap::new();
            for i in 0..n as i64 {
                m.insert(i, i * 3 + 7);
            }
            let t0 = Instant::now();
            let mut acc = 0u64;
            let mut s = 12345u64;
            for _ in 0..2_000_000 {
                s = rng_next(s);
                let k = ((s >> 16) % n) as i64;
                acc = acc.wrapping_add(*m.get(&k).unwrap_or(&0) as u64);
            }
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {}", black_box(acc));
        }
        "hash_int_miss" => {
            let n = 100_000u64;
            let mut m: HashMap<i64, i64> = HashMap::new();
            for i in 0..n as i64 {
                m.insert(i * 2, i);
            }
            let t0 = Instant::now();
            let mut acc = 0u64;
            let mut s = 54321u64;
            for _ in 0..2_000_000 {
                s = rng_next(s);
                let k = (((s >> 16) % n) * 2 + 1) as i64;
                acc = acc.wrapping_add(*m.get(&k).unwrap_or(&1) as u64);
            }
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {}", black_box(acc));
        }
        "hash_int_update" => {
            let n = 100_000u64;
            let mut m: HashMap<i64, i64> = HashMap::new();
            for i in 0..n as i64 {
                m.insert(i, 0);
            }
            let t0 = Instant::now();
            let mut s = 99991u64;
            for i in 0..2_000_000i64 {
                s = rng_next(s);
                let k = ((s >> 16) % n) as i64;
                m.insert(k, i);
            }
            let acc = (*m.get(&0).unwrap_or(&0) as u64)
                .wrapping_add(*m.get(&(n as i64 - 1)).unwrap_or(&0) as u64)
                .wrapping_add(m.len() as u64);
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {acc}");
        }
        "hash_int_churn" => {
            let n = 100_000i64;
            let mut m: HashMap<i64, i64> = HashMap::new();
            for i in 0..n {
                m.insert(i, i);
            }
            let t0 = Instant::now();
            for i in 0..500_000i64 {
                m.remove(&i);
                m.insert(n + i, i);
            }
            let acc = (m.len() as u64).wrapping_add(*m.get(&(n + 499_999)).unwrap_or(&0) as u64);
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {acc}");
        }
        "hash_int_iter" => {
            let n = 100_000i64;
            let mut m: HashMap<i64, i64> = HashMap::new();
            for i in 0..n {
                m.insert(i, i * 2);
            }
            let t0 = Instant::now();
            let mut acc = 0u64;
            for _ in 0..200 {
                for (&k, &v) in &m {
                    acc = acc.wrapping_add(k as u64).wrapping_add(v as u64);
                }
            }
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {}", black_box(acc));
        }
        "hash_str_short_insert" => {
            let keys = make_keys_str(100_000, 6);
            let t0 = Instant::now();
            let mut m: HashMap<&str, i64> = HashMap::new();
            for (i, k) in keys.iter().enumerate() {
                m.insert(k.as_str(), i as i64);
            }
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {}", m.len());
        }
        "hash_str_short_hit" => {
            let n = 50_000usize;
            let keys = make_keys_str(n, 6);
            let mut m: HashMap<&str, i64> = HashMap::new();
            for (i, k) in keys.iter().enumerate() {
                m.insert(k.as_str(), i as i64 + 1);
            }
            let t0 = Instant::now();
            let mut acc = 0u64;
            let mut s = 77777u64;
            for _ in 0..1_000_000 {
                s = rng_next(s);
                let idx = ((s >> 16) % n as u64) as usize;
                acc = acc.wrapping_add(*m.get(keys[idx].as_str()).unwrap_or(&0) as u64);
            }
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {}", black_box(acc));
        }
        "hash_str_long_hit" => {
            let n = 20_000usize;
            let keys = make_keys_str(n, 88);
            let mut m: HashMap<&str, i64> = HashMap::new();
            for (i, k) in keys.iter().enumerate() {
                m.insert(k.as_str(), i as i64 + 1);
            }
            let t0 = Instant::now();
            let mut acc = 0u64;
            let mut s = 88888u64;
            for _ in 0..500_000 {
                s = rng_next(s);
                let idx = ((s >> 16) % n as u64) as usize;
                acc = acc.wrapping_add(*m.get(keys[idx].as_str()).unwrap_or(&0) as u64);
            }
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {}", black_box(acc));
        }
        "str_find" => {
            let hay = format!("{}NEEDLE_HEREklmnop", "abcdefghij".repeat(400));
            let t0 = Instant::now();
            let mut acc = 0u64;
            for _ in 0..500_000 {
                acc = acc.wrapping_add(black_box(&hay).find("NEEDLE_HERE").unwrap_or(0) as u64);
            }
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {}", black_box(acc));
        }
        "str_split" => {
            let line = format!("{}last", "field,".repeat(99));
            let t0 = Instant::now();
            let mut acc = 0u64;
            for _ in 0..20_000 {
                let parts: Vec<&str> = black_box(&line).split(',').collect();
                acc = acc.wrapping_add(parts.len() as u64);
            }
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {}", black_box(acc));
        }
        "str_replace" => {
            let src = "hello foo world foo! ".repeat(48);
            let t0 = Instant::now();
            let mut acc = 0u64;
            for _ in 0..50_000 {
                let out = black_box(&src).replace("foo", "barbaz");
                acc = acc.wrapping_add(out.len() as u64);
            }
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {}", black_box(acc));
        }
        "str_trim" => {
            let src = "   \t  hello_world_payload_123456  \r\n  ";
            let t0 = Instant::now();
            let mut acc = 0u64;
            for _ in 0..2_000_000 {
                acc = acc.wrapping_add(black_box(src).trim().len() as u64);
            }
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {}", black_box(acc));
        }
        "str_lower" => {
            let src = "TheQuickBrownFoxJumpsOverTheLazyDog0123456789!@#".repeat(5);
            let t0 = Instant::now();
            let mut acc = 0u64;
            for _ in 0..200_000 {
                acc = acc.wrapping_add(black_box(&src).to_ascii_lowercase().len() as u64);
            }
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {}", black_box(acc));
        }
        "str_join" => {
            let parts = make_keys_str(64, 4);
            let t0 = Instant::now();
            let mut acc = 0u64;
            for _ in 0..50_000 {
                acc = acc.wrapping_add(black_box(&parts).join(",").len() as u64);
            }
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {}", black_box(acc));
        }
        "str_starts_ends" => {
            let src = "https://example.com/api/v1/resources/items/12345/details.json";
            let t0 = Instant::now();
            let mut acc = 0u64;
            for _ in 0..5_000_000 {
                let s = black_box(src);
                if s.starts_with("https://") { acc += 1; }
                if s.ends_with(".json") { acc += 1; }
            }
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {}", black_box(acc));
        }
        "arr_push_grow" => {
            let t0 = Instant::now();
            let mut acc = 0u64;
            for _ in 0..50 {
                let mut xs: Vec<i64> = Vec::new();
                for i in 0..200_000i64 {
                    xs.push(i);
                }
                acc = acc.wrapping_add(xs.len() as u64).wrapping_add(xs[199_999] as u64);
            }
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {acc}");
        }
        "arr_push_res" => {
            let t0 = Instant::now();
            let mut acc = 0u64;
            for _ in 0..50 {
                let mut xs: Vec<i64> = Vec::with_capacity(200_000);
                for i in 0..200_000i64 {
                    xs.push(i);
                }
                acc = acc.wrapping_add(xs.len() as u64).wrapping_add(xs[199_999] as u64);
            }
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {acc}");
        }
        "arr_sort_rand" => {
            let n = 100_000usize;
            let mut base = Vec::with_capacity(n);
            let mut s = 42u64;
            for _ in 0..n {
                s = rng_next(s);
                base.push((s & 0x7fffffffffffffff) as i64);
            }
            let t0 = Instant::now();
            let mut acc = 0u64;
            for _ in 0..10 {
                let mut xs = base.clone();
                xs.sort();
                acc = acc.wrapping_add(xs[0] as u64).wrapping_add(xs[n / 2] as u64).wrapping_add(xs[n - 1] as u64);
            }
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {acc}");
        }
        "arr_sort_sorted" => {
            let n = 100_000usize;
            let mut xs: Vec<i64> = (0..n as i64).collect();
            let t0 = Instant::now();
            let mut acc = 0u64;
            for _ in 0..50 {
                black_box(&mut xs).sort();
                acc = acc.wrapping_add(xs[n - 1] as u64);
            }
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {acc}");
        }
        "arr_sort_rev" => {
            let n = 100_000usize;
            let base: Vec<i64> = (0..n as i64).map(|i| n as i64 - i).collect();
            let t0 = Instant::now();
            let mut acc = 0u64;
            for _ in 0..50 {
                let mut xs = base.clone();
                xs.sort();
                acc = acc.wrapping_add(xs[0] as u64).wrapping_add(xs[n - 1] as u64);
            }
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {acc}");
        }
        "arr_sort_few" => {
            let n = 100_000usize;
            let mut base = Vec::with_capacity(n);
            let mut s = 1337u64;
            for _ in 0..n {
                s = rng_next(s);
                base.push((s & 7) as i64);
            }
            let t0 = Instant::now();
            let mut acc = 0u64;
            for _ in 0..20 {
                let mut xs = base.clone();
                xs.sort();
                acc = acc.wrapping_add(xs[0] as u64).wrapping_add(xs[n / 2] as u64).wrapping_add(xs[n - 1] as u64);
            }
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {acc}");
        }
        "arr_sum" => {
            let n = 200_000usize;
            let xs: Vec<i64> = (0..n as i64).collect();
            let t0 = Instant::now();
            let mut acc = 0u64;
            for _ in 0..500 {
                for &v in black_box(&xs) {
                    acc = acc.wrapping_add(v as u64);
                }
            }
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {}", black_box(acc));
        }
        "arr_reverse" => {
            let n = 200_000usize;
            let mut xs: Vec<i64> = (0..n as i64).collect();
            let t0 = Instant::now();
            let mut acc = 0u64;
            for _ in 0..500 {
                black_box(&mut xs).reverse();
                acc = acc.wrapping_add(xs[0] as u64);
            }
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {}", black_box(acc));
        }
        "buf_push_byte" => {
            let t0 = Instant::now();
            let mut acc = 0u64;
            for _ in 0..50 {
                let mut b: Vec<u8> = Vec::with_capacity(200_000);
                for i in 0..200_000usize {
                    b.push((i & 255) as u8);
                }
                acc = acc.wrapping_add(black_box(b.len()) as u64);
            }
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {acc}");
        }
        "buf_push_str" => {
            let chunk = "0123456789abcdef";
            let t0 = Instant::now();
            let mut acc = 0u64;
            for _ in 0..200 {
                let mut b = String::with_capacity(16384);
                for _ in 0..10_000 {
                    b.push_str(black_box(chunk));
                }
                acc = acc.wrapping_add(black_box(b.len()) as u64);
            }
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {acc}");
        }
        "buf_fmt_i64" => {
            let t0 = Instant::now();
            let mut acc = 0u64;
            for _ in 0..20 {
                let mut b = String::with_capacity(65536);
                for i in 0..50_000i64 {
                    let _ = write!(b, "{}\n", i.wrapping_mul(1234567));
                }
                acc = acc.wrapping_add(b.len() as u64);
            }
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {acc}");
        }
        "buf_fmt_f64" => {
            let t0 = Instant::now();
            let mut acc = 0u64;
            for _ in 0..10 {
                let mut b = String::with_capacity(65536);
                for i in 0..50_000i64 {
                    let _ = write!(b, "{}\n", (i as f64) * 0.123456789);
                }
                acc = acc.wrapping_add(b.len() as u64);
            }
            let dt = t0.elapsed().as_millis();
            println!("ok {name} {dt} {acc}");
        }
        _ => {
            eprintln!("unknown case: {name}");
            std::process::exit(2);
        }
    }
}
