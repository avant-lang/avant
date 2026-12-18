# Real World benchmark suite (Crystal): JSON::PullParser, Compress::Gzip/Flate,
# Digest::SHA256, Digest::CRC32, liblz4 FFI, Fibers (-Dpreview_mt).
require "compress/deflate"
require "compress/gzip"
require "digest/crc32"
require "digest/sha256"
require "json"

@[Link("lz4")]
lib LibLZ4
  fun compress_bound = LZ4_compressBound(input_size : Int32) : Int32
  fun compress_default = LZ4_compress_default(src : UInt8*, dst : UInt8*, src_size : Int32, dst_cap : Int32) : Int32
  fun decompress_safe = LZ4_decompress_safe(src : UInt8*, dst : UInt8*, comp_size : Int32, dst_cap : Int32) : Int32
end

struct Agg
  property count : Int64
  property sum : Int64
  def initialize(@count = 0_i64, @sum = 0_i64); end
end

def run_json_ingest(dir)
  raw = File.read("#{dir}/records.json")
  t0 = Time.instant
  map = Hash(String, Agg).new
  pull = JSON::PullParser.new(raw)
  pull.read_array do
    dept = ""
    active = false
    score = 0_i64
    pull.read_object do |k|
      case k
      when "dept"   then dept = pull.read_string
      when "active" then active = pull.read_bool
      when "score"  then score = pull.read_int
      else               pull.skip
      end
    end
    if active
      a = map[dept]? || Agg.new
      a.count += 1
      a.sum += score
      map[dept] = a
    end
  end
  res = String.build do |io|
    map.keys.sort!.each do |k|
      a = map[k]
      io << k << '=' << a.count << ':' << a.sum << '\n'
    end
  end
  puts "ok json_ingest #{(Time.instant - t0).total_milliseconds.to_i64} #{Digest::SHA256.hexdigest(res)}"
end

def run_gzip_seq(dir)
  data = File.read("#{dir}/corpus.json").to_slice
  t0 = Time.instant
  io = IO::Memory.new
  Compress::Gzip::Writer.open(io) { |gw| gw.write(data) }
  gz = io.to_slice
  t1 = Time.instant
  back = Compress::Gzip::Reader.open(IO::Memory.new(gz)) { |gr| gr.getb_to_end }
  t2 = Time.instant
  puts "ok gzip_seq_comp #{(t1 - t0).total_milliseconds.to_i64} #{gz.size}"
  puts "ok gzip_seq_decomp #{(t2 - t1).total_milliseconds.to_i64} #{Digest::SHA256.hexdigest(back)}"
end

def run_deflate_sync(dir)
  msg = File.read("#{dir}/ws_msg.json").to_slice
  rounds = 2000
  total_c = 0
  last_c = Bytes.empty
  io = IO::Memory.new
  t0 = Time.instant
  rounds.times do |i|
    io.clear
    fw = Compress::Deflate::Writer.new(io, sync_close: false)
    fw.write(msg)
    fw.flush
    fw.close
    total_c += io.pos
    last_c = io.to_slice.dup if i == rounds - 1
  end
  t1 = Time.instant
  last_d = Bytes.new(msg.size)
  rounds.times do
    fr = Compress::Deflate::Reader.new(IO::Memory.new(last_c))
    fr.read_fully(last_d)
  end
  t2 = Time.instant
  puts "ok deflate_sync_comp #{(t1 - t0).total_milliseconds.to_i64} #{total_c}"
  puts "ok deflate_sync_decomp #{(t2 - t1).total_milliseconds.to_i64} #{Digest::SHA256.hexdigest(last_d)}"
end

def run_lz4_block(dir)
  data = File.read("#{dir}/corpus.json").to_slice
  bound = LibLZ4.compress_bound(data.size)
  comp = Bytes.new(bound)
  back = Bytes.new(data.size)
  t0 = Time.instant
  cn = LibLZ4.compress_default(data.to_unsafe, comp.to_unsafe, data.size, bound)
  t1 = Time.instant
  dn = LibLZ4.decompress_safe(comp.to_unsafe, back.to_unsafe, cn, data.size)
  t2 = Time.instant
  puts "ok lz4_comp #{(t1 - t0).total_milliseconds.to_i64} #{cn}"
  puts "ok lz4_decomp #{(t2 - t1).total_milliseconds.to_i64} #{Digest::SHA256.hexdigest(back[0, dn])}"
end

def run_log_etl(dir)
  raw = File.read("#{dir}/access.log")
  t0 = Time.instant
  map = Hash(String, Agg).new
  raw.each_line do |line|
    next if line.empty?
    parts = line.split('|')
    if parts.size >= 6 && parts[3] == "200"
      path = parts[2]
      nb = parts[4].to_i64
      a = map[path]? || Agg.new
      a.count += 1
      a.sum += nb
      map[path] = a
    end
  end
  res = String.build do |io|
    map.keys.sort!.each do |k|
      a = map[k]
      io << k << '=' << a.count << ':' << a.sum << '\n'
    end
  end
  puts "ok log_etl #{(Time.instant - t0).total_milliseconds.to_i64} #{Digest::SHA256.hexdigest(res)}"
end

def run_parallel_crc(dir)
  data = File.read("#{dir}/records_bin.dat").to_slice
  t0 = Time.instant
  w = 16
  ch = Channel(UInt64).new(w)
  chunk_recs = (data.size // 256) // w
  w.times do |wi|
    spawn do
      st = wi * chunk_recs * 256
      en = wi == w - 1 ? data.size : (wi + 1) * chunk_recs * 256
      acc = 0_u64
      i = st
      while i < en
        acc ^= Digest::CRC32.checksum(data[i, 256]).to_u64
        i += 256
      end
      ch.send(acc)
    end
  end
  total = 0_u64
  w.times { total ^= ch.receive }
  puts "ok parallel_crc #{(Time.instant - t0).total_milliseconds.to_i64} #{sprintf("%016x", total)}"
end

name = ARGV[0]? || "noop"
dir = ARGV[1]? || "."
case name
when "noop"         then puts "ok noop 0 0"
when "json_ingest"  then run_json_ingest(dir)
when "gzip_seq"     then run_gzip_seq(dir)
when "deflate_sync" then run_deflate_sync(dir)
when "lz4_block"    then run_lz4_block(dir)
when "log_etl"      then run_log_etl(dir)
when "parallel_crc" then run_parallel_crc(dir)
else                     STDERR.puts "unknown case: #{name}"
end
