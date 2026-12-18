# Core Internals benchmark suite (Crystal stdlib baseline; Hash preserves insertion order).
# Usage: bench_cr <case_name>

def rng_next(s : UInt64) : UInt64
  s &* 6364136223846793005_u64 &+ 1442695040888963407_u64
end

def make_keys_str(n : Int32, pad : Int32) : Array(String)
  prefix = "k_".ljust(pad, 'x')
  Array(String).new(n) { |i| "#{prefix}_#{i}" }
end

name = ARGV[0]? || ""
case name
when "hash_int_insert"
  t0 = Time.instant
  m = Hash(Int64, Int64).new
  i = 0_i64
  while i < 200_000
    k = ((i.to_u64! &* 2654435761_u64) & 0x7fffffff_u64).to_i64!
    m[k] = i &+ 1
    i &+= 1
  end
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{m.size}"
when "hash_int_hit"
  n = 100_000_u64
  m = Hash(Int64, Int64).new
  n.times { |i| m[i.to_i64!] = i.to_i64! &* 3 &+ 7 }
  t0 = Time.instant
  acc = 0_u64
  s = 12345_u64
  2_000_000.times do
    s = rng_next(s)
    k = ((s >> 16) % n).to_i64!
    acc &+= (m[k]? || 0_i64).to_u64!
  end
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{acc}"
when "hash_int_miss"
  n = 100_000_u64
  m = Hash(Int64, Int64).new
  n.times { |i| m[i.to_i64! &* 2] = i.to_i64! }
  t0 = Time.instant
  acc = 0_u64
  s = 54321_u64
  2_000_000.times do
    s = rng_next(s)
    k = (((s >> 16) % n) &* 2 &+ 1).to_i64!
    acc &+= (m[k]? || 1_i64).to_u64!
  end
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{acc}"
when "hash_int_update"
  n = 100_000_u64
  m = Hash(Int64, Int64).new
  n.times { |i| m[i.to_i64!] = 0_i64 }
  t0 = Time.instant
  s = 99991_u64
  i = 0_i64
  while i < 2_000_000
    s = rng_next(s)
    k = ((s >> 16) % n).to_i64!
    m[k] = i
    i &+= 1
  end
  acc = (m[0_i64]? || 0_i64).to_u64! &+ (m[(n - 1).to_i64!]? || 0_i64).to_u64! &+ m.size.to_u64!
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{acc}"
when "hash_int_churn"
  n = 100_000_i64
  m = Hash(Int64, Int64).new
  n.times { |i| m[i] = i }
  t0 = Time.instant
  i = 0_i64
  while i < 500_000
    m.delete(i)
    m[n &+ i] = i
    i &+= 1
  end
  acc = m.size.to_u64! &+ (m[n &+ 499_999]? || 0_i64).to_u64!
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{acc}"
when "hash_int_iter"
  n = 100_000_i64
  m = Hash(Int64, Int64).new
  n.times { |i| m[i] = i &* 2 }
  t0 = Time.instant
  acc = 0_u64
  200.times do
    m.each { |k, v| acc &+= k.to_u64! &+ v.to_u64! }
  end
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{acc}"
when "hash_str_short_insert"
  keys = make_keys_str(100_000, 6)
  t0 = Time.instant
  m = Hash(String, Int64).new
  keys.each_with_index { |k, i| m[k] = i.to_i64! }
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{m.size}"
when "hash_str_short_hit"
  n = 50_000_u64
  keys = make_keys_str(n.to_i32, 6)
  m = Hash(String, Int64).new
  keys.each_with_index { |k, i| m[k] = (i + 1).to_i64! }
  t0 = Time.instant
  acc = 0_u64
  s = 77777_u64
  1_000_000.times do
    s = rng_next(s)
    idx = ((s >> 16) % n).to_i32!
    acc &+= (m[keys.unsafe_fetch(idx)]? || 0_i64).to_u64!
  end
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{acc}"
when "hash_str_long_hit"
  n = 20_000_u64
  keys = make_keys_str(n.to_i32, 88)
  m = Hash(String, Int64).new
  keys.each_with_index { |k, i| m[k] = (i + 1).to_i64! }
  t0 = Time.instant
  acc = 0_u64
  s = 88888_u64
  500_000.times do
    s = rng_next(s)
    idx = ((s >> 16) % n).to_i32!
    acc &+= (m[keys.unsafe_fetch(idx)]? || 0_i64).to_u64!
  end
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{acc}"
when "str_find"
  hay = ("abcdefghij" * 400) + "NEEDLE_HERE" + "klmnop"
  t0 = Time.instant
  acc = 0_u64
  500_000.times { acc &+= (hay.byte_index("NEEDLE_HERE") || 0).to_u64! }
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{acc}"
when "str_split"
  line = ("field," * 99) + "last"
  t0 = Time.instant
  acc = 0_u64
  20_000.times { acc &+= line.split(',').size.to_u64! }
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{acc}"
when "str_replace"
  src = "hello foo world foo! " * 48
  t0 = Time.instant
  acc = 0_u64
  50_000.times { acc &+= src.gsub("foo", "barbaz").bytesize.to_u64! }
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{acc}"
when "str_trim"
  src = "   \t  hello_world_payload_123456  \r\n  "
  t0 = Time.instant
  acc = 0_u64
  2_000_000.times { acc &+= src.strip.bytesize.to_u64! }
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{acc}"
when "str_lower"
  src = "TheQuickBrownFoxJumpsOverTheLazyDog0123456789!@#" * 5
  t0 = Time.instant
  acc = 0_u64
  200_000.times { acc &+= src.downcase(:ascii).bytesize.to_u64! }
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{acc}"
when "str_join"
  parts = make_keys_str(64, 4)
  t0 = Time.instant
  acc = 0_u64
  50_000.times { acc &+= parts.join(",").bytesize.to_u64! }
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{acc}"
when "str_starts_ends"
  base = ARGV.size > 99 ? ARGV[0] : "https://example.com/api/v1/resources/items/12345/details.json"
  slot = Pointer(String).malloc(1)
  slot.value = base
  t0 = Time.instant
  acc = 0_u64
  5_000_000.times do
    src = slot.value
    acc &+= 1 if src.starts_with?("https://")
    acc &+= 1 if src.ends_with?(".json")
  end
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{acc}"
when "arr_push_grow"
  t0 = Time.instant
  acc = 0_u64
  50.times do
    xs = Array(Int64).new
    i = 0_i64
    while i < 200_000
      xs << i
      i &+= 1
    end
    acc &+= xs.size.to_u64! &+ xs[199_999].to_u64!
  end
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{acc}"
when "arr_push_res"
  t0 = Time.instant
  acc = 0_u64
  50.times do
    xs = Array(Int64).new(200_000)
    i = 0_i64
    while i < 200_000
      xs << i
      i &+= 1
    end
    acc &+= xs.size.to_u64! &+ xs[199_999].to_u64!
  end
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{acc}"
when "arr_sort_rand"
  n = 100_000
  s = 42_u64
  base = Array(Int64).new(n) do
    s = rng_next(s)
    (s & 0x7fffffffffffffff_u64).to_i64!
  end
  t0 = Time.instant
  acc = 0_u64
  10.times do
    xs = base.dup
    xs.sort!
    acc &+= xs[0].to_u64! &+ xs[n // 2].to_u64! &+ xs[n - 1].to_u64!
  end
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{acc}"
when "arr_sort_sorted"
  n = 100_000
  xs = Array(Int64).new(n) { |i| i.to_i64 }
  t0 = Time.instant
  acc = 0_u64
  50.times do
    xs.sort!
    acc &+= xs[n - 1].to_u64!
  end
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{acc}"
when "arr_sort_rev"
  n = 100_000
  base = Array(Int64).new(n) { |i| (n - i).to_i64 }
  t0 = Time.instant
  acc = 0_u64
  50.times do
    xs = base.dup
    xs.sort!
    acc &+= xs[0].to_u64! &+ xs[n - 1].to_u64!
  end
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{acc}"
when "arr_sort_few"
  n = 100_000
  s = 1337_u64
  base = Array(Int64).new(n) do
    s = rng_next(s)
    (s & 7_u64).to_i64!
  end
  t0 = Time.instant
  acc = 0_u64
  20.times do
    xs = base.dup
    xs.sort!
    acc &+= xs[0].to_u64! &+ xs[n // 2].to_u64! &+ xs[n - 1].to_u64!
  end
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{acc}"
when "arr_sum"
  n = 200_000
  xs = Array(Int64).new(n) { |i| i.to_i64 }
  t0 = Time.instant
  acc = 0_u64
  500.times do
    i = 0
    while i < n
      acc &+= xs.unsafe_fetch(i).to_u64!
      i &+= 1
    end
  end
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{acc}"
when "arr_reverse"
  n = 200_000
  xs = Array(Int64).new(n) { |i| i.to_i64 }
  t0 = Time.instant
  acc = 0_u64
  500.times do
    xs.reverse!
    acc &+= xs[0].to_u64!
  end
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{acc}"
when "buf_push_byte"
  t0 = Time.instant
  acc = 0_u64
  50.times do
    b = IO::Memory.new(200_000)
    i = 0
    while i < 200_000
      b.write_byte((i & 255).to_u8!)
      i &+= 1
    end
    acc &+= b.bytesize.to_u64!
  end
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{acc}"
when "buf_push_str"
  chunk = "0123456789abcdef"
  t0 = Time.instant
  acc = 0_u64
  200.times do
    b = IO::Memory.new(16384)
    10_000.times { b << chunk }
    acc &+= b.bytesize.to_u64!
  end
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{acc}"
when "buf_fmt_i64"
  t0 = Time.instant
  acc = 0_u64
  20.times do
    b = IO::Memory.new(65536)
    i = 0_i64
    while i < 50_000
      b << (i &* 1234567) << '\n'
      i &+= 1
    end
    acc &+= b.bytesize.to_u64!
  end
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{acc}"
when "buf_fmt_f64"
  t0 = Time.instant
  acc = 0_u64
  10.times do
    b = IO::Memory.new(65536)
    i = 0_i64
    while i < 50_000
      b << (i.to_f64 * 0.123456789) << '\n'
      i &+= 1
    end
    acc &+= b.bytesize.to_u64!
  end
  dt = (Time.instant - t0).total_milliseconds.to_i64
  puts "ok #{name} #{dt} #{acc}"
else
  STDERR.puts "unknown case: #{name}"
  exit 2
end
