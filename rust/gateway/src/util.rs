//! Small helpers shared by the Rust port.

use std::sync::atomic::{AtomicU64, Ordering};
use std::time::{SystemTime, UNIX_EPOCH};

pub fn now_ms() -> i64 {
    match SystemTime::now().duration_since(UNIX_EPOCH) {
        Ok(d) => d.as_millis() as i64,
        Err(_) => 0,
    }
}

pub fn lower(s: &str) -> String {
    s.to_ascii_lowercase()
}

pub fn trim(s: &str) -> &str {
    s.trim_matches(|c: char| c == ' ' || c == '\t' || c == '\r' || c == '\n')
}

pub fn ieq(a: &str, b: &str) -> bool {
    a.len() == b.len() && a.eq_ignore_ascii_case(b)
}

pub fn split(s: &str, sep: char) -> Vec<String> {
    s.split(sep).map(|p| p.to_string()).collect()
}

pub fn json_escape(s: &str) -> String {
    let mut out = String::with_capacity(s.len() + 8);
    for c in s.chars() {
        match c {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if (c as u32) < 0x20 => out.push_str(&format!("\\u{:04x}", c as u32)),
            c => out.push(c),
        }
    }
    out
}

static RNG_STATE: AtomicU64 = AtomicU64::new(0);

/// xorshift64* — enough for request ids and sampling, no dependencies.
pub fn rand_u64() -> u64 {
    let mut s = RNG_STATE.load(Ordering::Relaxed);
    if s == 0 {
        let seed = (now_ms() as u64) ^ ((std::process::id() as u64) << 32) ^ 0x9e3779b97f4a7c15;
        s = if seed == 0 { 0x2545f4914f6cdd1d } else { seed };
    }
    s ^= s >> 12;
    s ^= s << 25;
    s ^= s >> 27;
    RNG_STATE.store(s, Ordering::Relaxed);
    s.wrapping_mul(0x2545f4914f6cdd1d)
}

pub fn random_hex(bytes: usize) -> String {
    const DIGITS: &[u8; 16] = b"0123456789abcdef";
    let mut out = String::with_capacity(bytes * 2);
    let mut n = 0u64;
    let mut left = 0;
    for _ in 0..bytes {
        if left == 0 {
            n = rand_u64();
            left = 8;
        }
        out.push(DIGITS[((n & 0xff) >> 4) as usize] as char);
        out.push(DIGITS[(n & 0x0f) as usize] as char);
        n >>= 8;
        left -= 1;
    }
    out
}

pub fn rand_f64() -> f64 {
    (rand_u64() >> 11) as f64 / ((1u64 << 53) as f64)
}
