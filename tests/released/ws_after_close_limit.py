# The peer of ws_after_close_limit.av: usage `ws_after_close_limit.py BIN
# WORK`. It starts BIN with a port file in WORK, opens a WebSocket on
# /ws, announces a frame of 2^40 bytes (past the server's 64 KiB
# max_message), reads the server's close frame, then sends up to 64 MiB
# more in 1 MiB writes for at most three seconds, and reads the server's
# resident memory from /proc before and after. It prints the close code
# and whether the server held what was sent (16 MiB or more of growth).
# The server is stopped by its own process object.
import base64
import os
import socket
import subprocess
import sys
import time

binary, work = sys.argv[1], sys.argv[2]
port_file = os.path.join(work, "ws_after_close_limit.port")
try:
    os.unlink(port_file)
except OSError:
    pass


def rss_kb(pid):
    with open(f"/proc/{pid}/status") as f:
        for line in f:
            if line.startswith("VmRSS"):
                return int(line.split()[1])
    return 0


srv = subprocess.Popen([binary, port_file], stdin=subprocess.DEVNULL,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
try:
    port = 0
    deadline = time.time() + 10
    while time.time() < deadline and srv.poll() is None:
        try:
            with open(port_file) as f:
                text = f.read()
            if text.endswith("\n"):
                port = int(text)
                break
        except OSError:
            pass
        time.sleep(0.02)
    if not port:
        print("the server did not start")
        sys.exit(0)
    s = socket.create_connection(("127.0.0.1", port), timeout=5)
    key = base64.b64encode(os.urandom(16)).decode()
    s.sendall((f"GET /ws HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\n"
               f"Connection: Upgrade\r\nSec-WebSocket-Key: {key}\r\n"
               "Sec-WebSocket-Version: 13\r\n\r\n").encode())
    buf = b""
    while b"\r\n\r\n" not in buf:
        d = s.recv(65536)
        if not d:
            break
        buf += d
    time.sleep(0.2)
    before = rss_kb(srv.pid)
    s.sendall(bytes([0x82, 0x80 | 127]) + (1 << 40).to_bytes(8, "big") + b"\x01\x02\x03\x04")
    said = buf.split(b"\r\n\r\n", 1)[1] if b"\r\n\r\n" in buf else b""
    while len(said) < 4:
        d = s.recv(4 - len(said))
        if not d:
            break
        said += d
    code = int.from_bytes(said[2:4], "big") if len(said) >= 4 and said[0] == 0x88 else -1
    chunk = b"\0" * (1 << 20)
    stop = time.time() + 3
    s.settimeout(1)
    try:
        for _ in range(64):
            if time.time() > stop:
                break
            s.sendall(chunk)
    except OSError:
        pass
    time.sleep(0.3)
    growth = rss_kb(srv.pid) - before
    s.close()
    print(f"close code {code}")
    print("the server held what was sent after it: %s" % (growth >= 16384))
finally:
    srv.kill()
    srv.wait(timeout=10)
