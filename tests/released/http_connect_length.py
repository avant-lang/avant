# The client of http_connect_length.av: usage `http_connect_length.py BIN
# WORK`. It starts BIN with a port file in WORK and sends, in one write,
# a CONNECT with `Content-Length: 5`, five bytes, and GET /hidden (what a
# proxy would pass on as the tunnel's bytes). It prints the statuses of
# the answers it reads before the server closes or a few seconds pass,
# and whether /hidden's answer was among them. The server is stopped by
# its own process object.
import os
import socket
import subprocess
import sys
import time

binary, work = sys.argv[1], sys.argv[2]
port_file = os.path.join(work, "http_connect_length.port")
try:
    os.unlink(port_file)
except OSError:
    pass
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
    hidden = b"GET /hidden HTTP/1.1\r\nHost: x\r\n\r\n"
    s.sendall(b"CONNECT x:80 HTTP/1.1\r\nHost: x:80\r\nContent-Length: 5\r\n\r\n"
              + b"hello" + hidden)
    buf = b""
    statuses = []
    bodies = []
    deadline = time.time() + 4
    while time.time() < deadline:
        end = buf.find(b"\r\n\r\n")
        if end >= 0:
            head = buf[:end].decode("latin1").split("\r\n")
            length = 0
            for line in head[1:]:
                name, _, value = line.partition(":")
                if name.strip().lower() == "content-length":
                    length = int(value.strip())
            if len(buf) >= end + 4 + length:
                statuses.append(head[0].split(" ")[1])
                bodies.append(buf[end + 4:end + 4 + length])
                buf = buf[end + 4 + length:]
                continue
        try:
            s.settimeout(max(0.1, deadline - time.time()))
            chunk = s.recv(65536)
        except OSError:
            break
        if not chunk:
            break
        buf += chunk
    s.close()
    print("answers: " + (" ".join(statuses) if statuses else "none"))
    print("the hidden request was answered: %s" % (b"hidden" in bodies))
finally:
    srv.kill()
    srv.wait(timeout=10)
