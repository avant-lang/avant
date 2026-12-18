// Real World benchmark suite (Rust): serde_json, libdeflater, flate2 (zlib-rs),
// lz4_flex, memchr, rustc-hash, sha2, rayon, crc32fast.
use flate2::{Compress, Compression, Decompress, FlushCompress, FlushDecompress};
use libdeflater::{CompressionLvl, Compressor, Decompressor};
use memchr::{memchr, memchr_iter};
use rayon::prelude::*;
use rustc_hash::FxHashMap;
use serde::Deserialize;
use sha2::{Digest, Sha256};
use std::env;
use std::fs;
use std::time::Instant;

#[derive(Deserialize)]
struct Record<'a> {
    dept: &'a str,
    active: bool,
    score: i64,
}

fn sha_hex(data: &[u8]) -> String {
    let d = Sha256::digest(data);
    let mut s = String::with_capacity(64);
    for b in d {
        s.push_str(&format!("{:02x}", b));
    }
    s
}

fn run_json_ingest(dir: &str) {
    let raw = fs::read_to_string(format!("{dir}/records.json")).unwrap();
    let t0 = Instant::now();
    let recs: Vec<Record<'_>> = serde_json::from_str(&raw).unwrap();
    let mut map: FxHashMap<&str, (i64, i64)> = FxHashMap::default();
    for r in recs {
        if r.active {
            let e = map.entry(r.dept).or_insert((0, 0));
            e.0 += 1;
            e.1 += r.score;
        }
    }
    let mut keys: Vec<&str> = map.keys().copied().collect();
    keys.sort_unstable();
    let mut out = String::new();
    for k in keys {
        let (c, s) = map[k];
        out.push_str(&format!("{k}={c}:{s}\n"));
    }
    println!("ok json_ingest {} {}", t0.elapsed().as_millis(), sha_hex(out.as_bytes()));
}

fn run_gzip_seq(dir: &str) {
    let data = fs::read(format!("{dir}/corpus.json")).unwrap();
    let mut comp = Compressor::new(CompressionLvl::new(6).unwrap());
    let mut decomp = Decompressor::new();
    let mut gz = vec![0u8; comp.gzip_compress_bound(data.len())];
    let mut back = vec![0u8; data.len()];
    let t0 = Instant::now();
    let cn = comp.gzip_compress(&data, &mut gz).unwrap();
    let t1 = Instant::now();
    let dn = decomp.gzip_decompress(&gz[..cn], &mut back).unwrap();
    let t2 = Instant::now();
    println!("ok gzip_seq_comp {} {}", (t1 - t0).as_millis(), cn);
    println!("ok gzip_seq_decomp {} {}", (t2 - t1).as_millis(), sha_hex(&back[..dn]));
}

fn run_gzip_par(dir: &str) {
    let data = fs::read(format!("{dir}/corpus.json")).unwrap();
    let t0 = Instant::now();
    let chunks: Vec<&[u8]> = data.chunks(262_144).collect();
    let last_idx = chunks.len() - 1;
    let parts: Vec<(Vec<u8>, u32, usize)> = chunks
        .par_iter()
        .enumerate()
        .map(|(idx, ch)| {
            let mut c = Compress::new(Compression::default(), false);
            let mut out = vec![0u8; ch.len() + 256];
            let flush = if idx == last_idx { FlushCompress::Finish } else { FlushCompress::Sync };
            c.compress(ch, &mut out, flush).unwrap();
            out.truncate(c.total_out() as usize);
            let mut h = crc32fast::Hasher::new();
            h.update(ch);
            (out, h.finalize(), ch.len())
        })
        .collect();
    let mut gz = Vec::with_capacity(data.len() / 2 + 64);
    gz.extend_from_slice(&[0x1f, 0x8b, 8, 0, 0, 0, 0, 0, 0, 255]);
    let mut combined = crc32fast::Hasher::new();
    for (p, crc, len) in parts {
        gz.extend_from_slice(&p);
        combined.combine(&crc32fast::Hasher::new_with_initial_len(crc, len as u64));
    }
    gz.extend_from_slice(&combined.finalize().to_le_bytes());
    gz.extend_from_slice(&(data.len() as u32).to_le_bytes());
    let dt = t0.elapsed().as_millis();
    let mut back = vec![0u8; data.len()];
    let mut decomp = Decompressor::new();
    let dn = decomp.gzip_decompress(&gz, &mut back).unwrap();
    println!("ok gzip_par_comp {} {}", dt, sha_hex(&back[..dn]));
}

fn run_deflate_sync(dir: &str) {
    let msg = fs::read(format!("{dir}/ws_msg.json")).unwrap();
    let rounds = 2000;
    let mut comp = Compress::new(Compression::default(), false);
    let mut decomp = Decompress::new(false);
    let mut cbuf = vec![0u8; msg.len() + 256];
    let mut dbuf = vec![0u8; msg.len() + 64];
    let mut total_c = 0usize;
    let mut last_cn = 0usize;
    let t0 = Instant::now();
    for _ in 0..rounds {
        comp.reset();
        comp.compress(&msg, &mut cbuf, FlushCompress::Sync).unwrap();
        last_cn = comp.total_out() as usize;
        total_c += last_cn;
    }
    let t1 = Instant::now();
    let mut last_dn = 0usize;
    for _ in 0..rounds {
        decomp.reset(false);
        decomp.decompress(&cbuf[..last_cn], &mut dbuf, FlushDecompress::Sync).unwrap();
        last_dn = decomp.total_out() as usize;
    }
    let t2 = Instant::now();
    println!("ok deflate_sync_comp {} {}", (t1 - t0).as_millis(), total_c);
    println!("ok deflate_sync_decomp {} {}", (t2 - t1).as_millis(), sha_hex(&dbuf[..last_dn]));
}

fn run_lz4_block(dir: &str) {
    let data = fs::read(format!("{dir}/corpus.json")).unwrap();
    let t0 = Instant::now();
    let comp = lz4_flex::block::compress(&data);
    let t1 = Instant::now();
    let back = lz4_flex::block::decompress(&comp, data.len()).unwrap();
    let t2 = Instant::now();
    println!("ok lz4_comp {} {}", (t1 - t0).as_millis(), comp.len());
    println!("ok lz4_decomp {} {}", (t2 - t1).as_millis(), sha_hex(&back));
}

fn run_log_etl(dir: &str) {
    let raw = fs::read(format!("{dir}/access.log")).unwrap();
    let t0 = Instant::now();
    let mut map: FxHashMap<&[u8], (i64, i64)> = FxHashMap::default();
    let mut start = 0usize;
    for nl in memchr_iter(b'\n', &raw) {
        let line = &raw[start..nl];
        start = nl + 1;
        if let Some(f1) = memchr(b'|', line) {
            let r1 = &line[f1 + 1..];
            if let Some(f2) = memchr(b'|', r1) {
                let r2 = &r1[f2 + 1..];
                if let Some(f3) = memchr(b'|', r2) {
                    let path = &r2[..f3];
                    let r3 = &r2[f3 + 1..];
                    if let Some(f4) = memchr(b'|', r3) {
                        if &r3[..f4] == b"200" {
                            let r4 = &r3[f4 + 1..];
                            if let Some(f5) = memchr(b'|', r4) {
                                let mut nb = 0i64;
                                for &b in &r4[..f5] {
                                    nb = nb * 10 + (b - b'0') as i64;
                                }
                                let e = map.entry(path).or_insert((0, 0));
                                e.0 += 1;
                                e.1 += nb;
                            }
                        }
                    }
                }
            }
        }
    }
    let mut keys: Vec<&[u8]> = map.keys().copied().collect();
    keys.sort_unstable();
    let mut out = String::new();
    for k in keys {
        let (c, s) = map[k];
        out.push_str(&format!("{}={c}:{s}\n", std::str::from_utf8(k).unwrap()));
    }
    println!("ok log_etl {} {}", t0.elapsed().as_millis(), sha_hex(out.as_bytes()));
}

fn run_parallel_crc(dir: &str) {
    let data = fs::read(format!("{dir}/records_bin.dat")).unwrap();
    let t0 = Instant::now();
    let total: u64 = data
        .par_chunks_exact(256)
        .map(|rec| crc32fast::hash(rec) as u64)
        .reduce(|| 0u64, |a, b| a ^ b);
    println!("ok parallel_crc {} {:016x}", t0.elapsed().as_millis(), total);
}

fn main() {
    let args: Vec<String> = env::args().collect();
    if args.len() < 2 || args[1] == "noop" {
        println!("ok noop 0 0");
        return;
    }
    let dir = args.get(2).map(|s| s.as_str()).unwrap_or(".");
    match args[1].as_str() {
        "json_ingest" => run_json_ingest(dir),
        "gzip_seq" => run_gzip_seq(dir),
        "gzip_par" => run_gzip_par(dir),
        "deflate_sync" => run_deflate_sync(dir),
        "lz4_block" => run_lz4_block(dir),
        "log_etl" => run_log_etl(dir),
        "parallel_crc" => run_parallel_crc(dir),
        other => eprintln!("unknown case: {other}"),
    }
}
