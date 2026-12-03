require "socket"
require "openssl"

abort "usage: tls_cr CERT KEY" if ARGV.size < 2
cert_file, key_file = ARGV[0], ARGV[1]
t_total = Time.instant

srv_ctx = OpenSSL::SSL::Context::Server.new
srv_ctx.certificate_chain = cert_file
srv_ctx.private_key = key_file

def make_cli_ctx(ca_file)
  ctx = OpenSSL::SSL::Context::Client.new
  ctx.ca_certificates = ca_file
  ctx
end

# 1. bulk: 128 MiB
server = TCPServer.new("127.0.0.1", 0)
port = server.local_address.port
total_bytes = 128 * 1024 * 1024
ch1 = Channel(Int64).new
t0 = Time.instant
spawn do
  raw = TCPSocket.new("127.0.0.1", port)
  raw.tcp_nodelay = true
  ssl = OpenSSL::SSL::Socket::Client.new(raw, context: make_cli_ctx(cert_file), hostname: "127.0.0.1")
  buf = Bytes.new(65536)
  got = 0_i64
  while got < total_bytes
    n = ssl.read(buf)
    break if n == 0
    got += n
  end
  ssl.close
  raw.close
  ch1.send(got)
end
raw_s = server.accept
raw_s.tcp_nodelay = true
ssl_s = OpenSSL::SSL::Socket::Server.new(raw_s, srv_ctx)
chunk = Bytes.new(16384, 'A'.ord.to_u8)
sent = 0_i64
while sent < total_bytes
  ssl_s.write(chunk)
  sent += chunk.size
end
ssl_s.close
raw_s.close
got_bulk = ch1.receive
t_bulk = (Time.instant - t0).total_milliseconds.to_i64
server.close

# 2. handshakes: 200
server2 = TCPServer.new("127.0.0.1", 0)
port2 = server2.local_address.port
ch2 = Channel(Int32).new
t0 = Time.instant
spawn do
  ok = 0
  buf = Bytes.new(16)
  200.times do
    raw = TCPSocket.new("127.0.0.1", port2)
    raw.tcp_nodelay = true
    ssl = OpenSSL::SSL::Socket::Client.new(raw, context: make_cli_ctx(cert_file), hostname: "127.0.0.1")
    ssl.write("ping".to_slice)
    ssl.flush
    n = ssl.read(buf)
    ok += 1 if n == 4
    ssl.close
    raw.close
  end
  ch2.send(ok)
end
sbuf = Bytes.new(16)
200.times do
  rs = server2.accept
  rs.tcp_nodelay = true
  ss = OpenSSL::SSL::Socket::Server.new(rs, srv_ctx)
  ss.read(sbuf)
  ss.write("pong".to_slice)
  ss.flush
  ss.close
  rs.close
end
ok_hs = ch2.receive
t_hs = (Time.instant - t0).total_milliseconds.to_i64
server2.close

# 3. echo_small: 5,000 64-byte round-trips
server3 = TCPServer.new("127.0.0.1", 0)
port3 = server3.local_address.port
msg = Bytes.new(64, 'X'.ord.to_u8)
ch3 = Channel(Int32).new
t0 = Time.instant
spawn do
  raw = TCPSocket.new("127.0.0.1", port3)
  raw.tcp_nodelay = true
  ssl = OpenSSL::SSL::Socket::Client.new(raw, context: make_cli_ctx(cert_file), hostname: "127.0.0.1")
  buf = Bytes.new(64)
  ok = 0
  5000.times do
    ssl.write(msg)
    ssl.flush
    ssl.read_fully(buf)
    ok += 1
  end
  ssl.close
  raw.close
  ch3.send(ok)
end
rs3 = server3.accept
rs3.tcp_nodelay = true
ss3 = OpenSSL::SSL::Socket::Server.new(rs3, srv_ctx)
rbuf = Bytes.new(64)
5000.times do
  ss3.read_fully(rbuf)
  ss3.write(msg)
  ss3.flush
end
ss3.close
rs3.close
ok_echo = ch3.receive
t_echo = (Time.instant - t0).total_milliseconds.to_i64
server3.close

total = (Time.instant - t_total).total_milliseconds.to_i64
puts "bulk_bytes=#{got_bulk} hs_ok=#{ok_hs} echo_ok=#{ok_echo} bulk_ms=#{t_bulk} hs_ms=#{t_hs} echo_ms=#{t_echo} total_ms=#{total}"
