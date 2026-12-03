# A WebSocket server that answers the handshake, or sends frames, the
# client must refuse, for tests/cases/test_std_http_safety.av. Usage:
# ws_bad_server.py PORT_FILE COUNT. Each connection's request target names
# its mode (/MODE). The handshake modes answer a handshake that is not a
# valid acceptance; the frame modes accept, send their frames, and then
# read what the client sends until it closes. One line per connection,
# "MODE: WHAT": "answered" for a handshake mode, else the close frame's
# code ("close 1002"), or "no close" when none came. Ends after COUNT
# connections, or after 30 s without one.
import base64
import hashlib
import os
import socket
import struct
import sys
import threading
import time

pf, count = sys.argv[1], int(sys.argv[2])
srv = socket.socket()
srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
srv.bind(("127.0.0.1", 0))
srv.listen(32)
srv.settimeout(30)
with open(pf + ".tmp", "w") as f:
    f.write("%d\n" % srv.getsockname()[1])
os.rename(pf + ".tmp", pf)


def frame(first, payload):
    n = len(payload)
    if n < 126:
        return bytes([first, n]) + payload
    if n < 65536:
        return bytes([first, 126]) + struct.pack("!H", n) + payload
    return bytes([first, 127]) + struct.pack("!Q", n) + payload


def serve(c):
    c.settimeout(10)
    buf = b""
    while b"\r\n\r\n" not in buf:
        chunk = c.recv(65536)
        if not chunk:
            return "?", "handshake cut"
        buf += chunk
    head = buf.split(b"\r\n\r\n", 1)[0]
    lines = head.split(b"\r\n")
    mode = lines[0].split(b" ")[1].decode("latin1").lstrip("/")
    key = [l.split(b":", 1)[1].strip() for l in lines if l.lower().startswith(b"sec-websocket-key:")][0]
    acc = base64.b64encode(hashlib.sha1(key + b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11").digest())
    ok = b"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " + acc + b"\r\n"
    HANDSHAKES = {
        # " 101 " in another line than the status line, the accept value right.
        "status-elsewhere": b"HTTP/1.1 400 Bad Request\r\nX-Note: 101 \r\nSec-WebSocket-Accept: " + acc + b"\r\n\r\n",
        # The accept value in another field.
        "accept-elsewhere": b"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nX-Accept: " + acc + b"\r\n\r\n",
        "accept-wrong": b"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " + acc[:-2] + b"x=\r\n\r\n",
        "no-upgrade": b"HTTP/1.1 101 Switching Protocols\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " + acc + b"\r\n\r\n",
        "extension": ok + b"Sec-WebSocket-Extensions: permessage-deflate\r\n\r\n",
        # Valid: a folded accept field, joined.
        "accept-folded": b"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: upgrade\r\nSec-WebSocket-Accept:\r\n " + acc + b"\r\n\r\n",
    }
    FRAMES = {
        "rsv": frame(0xC1, b"hi"),
        "opcode": frame(0x83, b""),
        "masked": bytes([0x81, 0x82]) + b"abcd" + b"\x09\x0b",
        "control-long": frame(0x89, b"p" * 126),
        "control-cut": frame(0x09, b"p"),
        "continuation": frame(0x80, b"x"),
        "utf8": frame(0x81, b"\xff\xfe"),
        "close-bad": frame(0x88, b"\x03\xed"),
        # The client's limit is 1000 bytes: two fragments of 600.
        "fragments-over": frame(0x01, b"a" * 600) + frame(0x80, b"b" * 600),
        "single-over": frame(0x82, b"c" * 2000),
        # Within the limit: a message of 900 bytes in three fragments, a ping
        # between them, then the server's close.
        "fragments-ok": frame(0x01, b"a" * 300) + frame(0x89, b"p") + frame(0x00, b"b" * 300) + frame(0x80, b"c" * 300) + frame(0x88, b"\x03\xe8bye"),
        "close": frame(0x88, b"\x03\xe8bye"),
    }
    if mode in HANDSHAKES:
        c.sendall(HANDSHAKES[mode])
        if mode != "accept-folded":
            return mode, "answered"
        FRAMES[mode] = frame(0x88, b"\x03\xe8")
    else:
        c.sendall(ok + b"\r\n")
    c.sendall(FRAMES[mode])
    got = b""
    seen = []
    deadline = time.time() + 8
    try:
        while time.time() < deadline:
            chunk = c.recv(65536)
            if not chunk:
                break
            got += chunk
            while len(got) >= 2:
                n = got[1] & 127
                h = 2
                if n == 126:
                    if len(got) < 4:
                        break
                    n = struct.unpack("!H", got[2:4])[0]
                    h = 4
                elif n == 127:
                    if len(got) < 10:
                        break
                    n = struct.unpack("!Q", got[2:10])[0]
                    h = 10
                if len(got) < h + 4 + n:
                    break
                mask = got[h:h + 4]
                payload = bytes(x ^ mask[i & 3] for i, x in enumerate(got[h + 4:h + 4 + n]))
                op = got[0] & 15
                got = got[h + 4 + n:]
                if op == 8:
                    seen.append("close %d" % struct.unpack("!H", payload[:2])[0] if len(payload) >= 2 else "close")
                elif op == 10:
                    seen.append("pong")
                else:
                    seen.append("op %d" % op)
    except socket.timeout:
        seen.append("timeout")
    except OSError:
        pass
    return mode, ",".join(seen) if seen else "no close"


def one(c):
    try:
        mode, what = serve(c)
    except (OSError, IndexError, KeyError) as e:
        mode, what = "?", "error %r" % e
    finally:
        c.close()
    out = "%s: %s\n" % (mode, what)
    sys.stdout.write(out)
    sys.stdout.flush()


threads = []
for _ in range(count):
    try:
        c, _ = srv.accept()
    except socket.timeout:
        break
    t = threading.Thread(target=one, args=(c,))
    t.start()
    threads.append(t)
for t in threads:
    t.join()
