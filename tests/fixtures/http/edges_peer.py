# The byte-level peer of tests/cases/test_http_edges.av. Usage:
#
#   edges_peer.py MODE PROGRAM DIR [N] [PRELOAD FAULT]
#
# A server mode starts PROGRAM (tests/fixtures/http/edges_server.av) as
# `PROGRAM MODE DIR/MODE.port`, waits for its port, plays the client and
# stops the server; a client mode (after_close, head) is the server and
# starts PROGRAM (tests/fixtures/http/edges_client.av) as
# `PROGRAM MODE PORT`. Each mode prints one line, MODE=WHAT IT SAW.
import base64
import hashlib
import os
import socket
import struct
import subprocess
import sys
import threading
import time

mode, program, work = sys.argv[1], sys.argv[2], sys.argv[3]
n = int(sys.argv[4]) if len(sys.argv) > 4 else 0
env = dict(os.environ)
CRLF = b"\r\n"
if len(sys.argv) > 6:
    env["LD_PRELOAD"] = sys.argv[5]
    env["AVANT_FAULT"] = sys.argv[6]


def start_server(args=()):
    port_file = os.path.join(work, f"edges-{mode}-{os.getpid()}.port")
    srv = subprocess.Popen([program, mode, port_file] + list(args), env=env,
                           stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    for _ in range(1000):
        try:
            with open(port_file) as f:
                text = f.read()
            if text.endswith("\n"):
                return srv, int(text)
        except OSError:
            pass
        if srv.poll() is not None:
            break
        time.sleep(0.02)
    print(f"{mode}=the server did not start")
    sys.exit(0)


def stop_server(srv):
    srv.kill()
    _, err = srv.communicate(timeout=30)
    return err.decode(errors="replace")


def rss_kb(pid):
    with open(f"/proc/{pid}/status") as f:
        for line in f:
            if line.startswith("VmRSS"):
                return int(line.split()[1])
    return 0


def held(growth_kb):
    return "held little" if growth_kb < 16384 else f"held {growth_kb // 1024} MiB"


def ws_connect(port, path="/ws", rcvbuf=0):
    s = socket.socket()
    if rcvbuf:
        s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, rcvbuf)
    s.connect(("127.0.0.1", port))
    key = base64.b64encode(os.urandom(16)).decode()
    s.sendall((f"GET {path} HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\n"
               f"Connection: Upgrade\r\nSec-WebSocket-Key: {key}\r\n"
               "Sec-WebSocket-Version: 13\r\n\r\n").encode())
    buf = b""
    while b"\r\n\r\n" not in buf:
        d = s.recv(65536)
        if not d:
            raise RuntimeError("no handshake")
        buf += d
    return s, buf.split(b"\r\n\r\n", 1)[1]


def frame(op, data):
    m = os.urandom(4)
    head = bytes([0x80 | op, 0x80 | len(data)])
    return head + m + bytes(b ^ m[i & 3] for i, b in enumerate(data))


def frames_of(buf):
    out = []
    while len(buf) >= 2:
        op = buf[0] & 15
        ln = buf[1] & 127
        hl = 2
        if ln == 126:
            ln = int.from_bytes(buf[2:4], "big")
            hl = 4
        elif ln == 127:
            ln = int.from_bytes(buf[2:10], "big")
            hl = 10
        if len(buf) < hl + ln:
            break
        out.append((op, ln))
        buf = buf[hl + ln:]
    return out


def flood():
    # A frame past max_message fails the connection (1009); the server
    # then read and kept every byte sent after it.
    srv, port = start_server()
    s, _ = ws_connect(port)
    time.sleep(0.2)
    before = rss_kb(srv.pid)
    s.sendall(bytes([0x82, 0x80 | 127]) + (1 << 40).to_bytes(8, "big") + b"\x01\x02\x03\x04")
    s.settimeout(5)
    said = s.recv(4)
    chunk = b"\0" * (1 << 20)
    try:
        for _ in range(n):
            s.sendall(chunk)
    except OSError:
        pass
    time.sleep(0.3)
    growth = rss_kb(srv.pid) - before
    stop_server(srv)
    code = int.from_bytes(said[2:4], "big") if len(said) == 4 and said[0] == 0x88 else -1
    print(f"flood=close {code}; {held(growth)}")


def order():
    # The loop thread's 4 MiB answers and a task's sends by id share one
    # stream: every frame must arrive whole, none inside another. The
    # socket is handed 4 KiB of an answer at a time (the suite's internal
    # variable), so every answer's rest is queued behind its first piece.
    # N answers, asked one at a time as the last one arrives; each ask
    # tells the server's task to send 2,000 one-byte texts by id while the
    # loop thread begins the answer. An answer that meets texts already
    # queued is refused for the queue's bound: the server says so (the
    # text "r") and the peer asks again. The round is that work and ends
    # when every frame of it has come (N answers, 2,000 texts an ask),
    # however long the machine's load makes it; only a stream that stops
    # for 60 s, a frame that is not whole, or 20 N asks end it early. The
    # server's idle pings (nothing is sent while an answer comes) are
    # answered.
    env["AVANT_HTTP_WS_WRITE_CHUNK"] = "4096"
    srv, port = start_server(["--avant-threads=4"])
    s, buf = ws_connect(port)
    expect = bytes(97 + i % 26 for i in range(4194304))
    s.sendall(frame(1, b"start"))
    burst = 2000
    bigs = 0
    texts = 0
    asks = 1
    refused = 0
    bad = None
    s.settimeout(60)
    # The bytes read and the offset of the next frame in them: read at an
    # offset (slicing the rest away at every small frame copied the
    # buffer each time, and a client that slow made the server close the
    # connection for its minimum rate).
    data = bytearray(buf)
    pos = 0
    why = ["the stream ended"]

    def need(k):
        nonlocal data, pos
        if pos > (1 << 22):
            del data[:pos]
            pos = 0
        while len(data) - pos < k:
            try:
                d = s.recv(1 << 22)
            except OSError as e:
                why[0] = f"the stream stopped ({type(e).__name__})"
                return False
            if not d:
                return False
            data += d
        return True

    s.sendall(frame(1, b"big"))
    while bigs < n or texts < burst * asks:
        if not need(2):
            bad = why[0]
            break
        b0, b1 = data[pos], data[pos + 1]
        op = b0 & 15
        ln = b1 & 127
        hl = 2
        if ln == 126:
            if not need(4):
                bad = why[0]
                break
            ln = int.from_bytes(data[pos + 2:pos + 4], "big")
            hl = 4
        elif ln == 127:
            if not need(10):
                bad = why[0]
                break
            ln = int.from_bytes(data[pos + 2:pos + 10], "big")
            hl = 10
        if (b0 & 0x70) or (b1 & 0x80) or op not in (1, 2, 9) or ln > 8 << 20 or op == 9 and (ln > 125 or not b0 & 0x80):
            bad = f"a frame head {b0:#x} {b1:#x} of {ln} bytes"
            break
        if not need(hl + ln):
            bad = why[0]
            break
        start = pos + hl
        pos = start + ln
        if op == 9:
            # The server pings a connection that sent nothing for its idle
            # timeout (a slow round under load): a whole control frame
            # between two others, answered.
            s.sendall(frame(10, bytes(data[start:pos])))
        elif op == 1:
            if ln != 1 or data[start] not in (0x72, 0x74):
                bad = f"a text frame of {ln} bytes"
                break
            if data[start] == 0x72:
                refused += 1
                if asks >= 20 * n:
                    bad = f"{refused} answers refused in {asks} asks"
                    break
                asks += 1
                s.sendall(frame(1, b"big"))
                continue
            texts += 1
            if texts > burst * asks:
                bad = f"{texts} texts for {asks} asks"
                break
        elif data[start:pos] != expect:
            bad = "a binary frame that is not the 4 MiB answer"
            break
        else:
            bigs += 1
            if bigs < n:
                asks += 1
                s.sendall(frame(1, b"big"))
            elif bigs > n:
                bad = f"{bigs} answers for {n} asked"
                break
    stop_server(srv)
    if bad is None and (bigs != n or texts != burst * asks):
        bad = f"{bigs} of {n} answers, {texts} of {burst * asks} texts"
    print(f"order={bad or 'every frame whole'}")


def close_id():
    # A close by id from a task: the close frame comes before the end of
    # the stream, while another connection's task keeps the loop waking.
    srv, port = start_server(["--avant-threads=4"])
    noise, _ = ws_connect(port, "/noise")

    def drain():
        try:
            while noise.recv(1 << 20):
                pass
        except OSError:
            pass

    threading.Thread(target=drain, daemon=True).start()
    noise.sendall(frame(1, b"go"))
    time.sleep(0.2)
    clean = 0
    for _ in range(n):
        s, got = ws_connect(port)
        s.settimeout(10)
        s.sendall(frame(1, b"close-me"))
        try:
            while True:
                d = s.recv(4096)
                if not d:
                    break
                got += d
        except OSError:
            pass
        s.close()
        if len(got) >= 2 and got[0] == 0x88:
            clean += 1
    stop_server(srv)
    print(f"close_id={clean} of {n} with a close frame")


def close_full():
    # A close while the send queue is past its bound is queued (a close
    # frame is never refused for the bound) and a second close answers
    # closed.
    srv, port = start_server()
    s, buf = ws_connect(port, rcvbuf=65536)
    s.sendall(frame(1, b"go"))
    time.sleep(1.0)
    s.settimeout(10)
    parts = [buf]
    try:
        while True:
            d = s.recv(1 << 20)
            if not d:
                break
            parts.append(d)
    except OSError:
        pass
    got = frames_of(b"".join(parts))
    said = stop_server(srv).strip().splitlines()
    line = said[0] if said else "the server said nothing"
    print(f"close_full={line}; frames {got}")


def reset():
    # Sends after the peer reset the connection answer closed.
    srv, port = start_server()
    s, _ = ws_connect(port)
    s.sendall(frame(1, b"go"))
    time.sleep(0.05)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
    s.close()
    time.sleep(1.5)
    said = "; ".join(line.strip() for line in stop_server(srv).strip().splitlines())
    print(f"reset={said}")


def evict():
    # At the connection limit the longest idle connection makes room, not
    # one whose request waits for a task's answer.
    srv, port = start_server(["--avant-threads=2"])
    get = lambda p: f"GET {p} HTTP/1.1\r\nHost: x\r\n\r\n".encode()
    conn = lambda: socket.create_connection(("127.0.0.1", port))
    a = conn()
    a.sendall(get("/slow"))
    time.sleep(0.2)
    b = conn()
    b.sendall(get("/"))
    b.recv(4096)
    time.sleep(0.3)
    c = conn()
    c.sendall(get("/"))
    c.recv(4096)
    time.sleep(0.3)
    d = conn()
    d.sendall(get("/"))
    seen = []
    for name, sock, ask in (("D", d, False), ("A", a, False), ("B", b, True), ("C", c, True)):
        if ask:
            try:
                sock.sendall(get("/"))
            except OSError:
                pass
        sock.settimeout(5)
        try:
            got = sock.recv(4096)
            if got:
                lines = got.split(CRLF)
                seen.append(name + " " + lines[0].decode() + " " + lines[-1].decode())
            else:
                seen.append(name + " closed")
        except ConnectionResetError:
            seen.append(name + " closed")
        except OSError as e:
            seen.append(f"{name} {type(e).__name__}")
    stop_server(srv)
    print(f"evict={'; '.join(seen)}")


def loops():
    # A loop whose thread did not start must not keep its listening
    # socket: every connection is answered.
    srv, port = start_server()
    time.sleep(0.5)
    answered = 0
    for _ in range(n):
        try:
            s = socket.create_connection(("127.0.0.1", port), timeout=3)
            s.sendall(b"GET / HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n")
            if s.recv(4096).startswith(b"HTTP/1.1 200"):
                answered += 1
            s.close()
        except OSError:
            pass
    stop_server(srv)
    print(f"loops={answered} of {n} answered")


def ws_server(handler):
    ls = socket.socket()
    ls.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    ls.bind(("127.0.0.1", 0))
    ls.listen(4)
    port = ls.getsockname()[1]
    out = os.path.join(work, f"edges-{mode}-{os.getpid()}.out")
    with open(out, "wb") as f:
        cl = subprocess.Popen([program, mode, str(port)], env=env, stdout=f, stderr=subprocess.DEVNULL)
        ls.settimeout(20)
        try:
            c, _ = ls.accept()
            result = handler(c, cl, port)
        except OSError as e:
            result = type(e).__name__
        cl.wait(timeout=60)
    with open(out) as f:
        said = f.read().strip()
    return said, result


def after_close():
    # The client drops what a server sends after its close frame.
    def handler(c, cl, port):
        req = b""
        while b"\r\n\r\n" not in req:
            req += c.recv(4096)
        key = [l.split(b":", 1)[1].strip() for l in req.split(b"\r\n")
               if l.lower().startswith(b"sec-websocket-key")][0]
        acc = base64.b64encode(hashlib.sha1(key + b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11").digest())
        c.sendall(b"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
                  b"Connection: Upgrade\r\nSec-WebSocket-Accept: " + acc + b"\r\n\r\n")
        time.sleep(0.3)
        before = rss_kb(cl.pid)
        c.sendall(b"\x88\x02\x03\xe8")
        time.sleep(0.3)
        chunk = b"\x82" * (1 << 20)
        c.settimeout(10)
        try:
            for _ in range(n):
                c.sendall(chunk)
        except OSError:
            pass
        time.sleep(0.3)
        return held(rss_kb(cl.pid) - before)

    said, result = ws_server(handler)
    print(f"after_close={said}; {result}")


def head():
    # A response head that never ends: the client stops at the bound.
    def handler(c, cl, port):
        req = b""
        while b"\r\n\r\n" not in req:
            req += c.recv(4096)
        c.settimeout(30)
        try:
            c.sendall(b"HTTP/1.1 200 OK\r\nX-Long: ")
            chunk = b"a" * (1 << 20)
            for _ in range(n):
                c.sendall(chunk)
        except OSError:
            pass
        return port

    said, port = ws_server(handler)
    print(f"head={said.replace(str(port), 'PORT')}")


def cork_chunk():
    # Two coalesced frames whose corked replies (2 * 3004 B = 6008 B) exceed
    # AVANT_HTTP_WS_WRITE_CHUNK=4096: both frames must arrive without stalling.
    env["AVANT_HTTP_WS_WRITE_CHUNK"] = "4096"
    srv, port = start_server()
    try:
        s, buf = ws_connect(port)
        s.settimeout(5)
        s.sendall(frame(1, b"a") + frame(1, b"b"))
        want = 2 * (4 + 3000)
        while len(buf) < want:
            d = s.recv(65536)
            if not d:
                break
            buf += d
        s.close()
        print(f"cork_chunk=frames {frames_of(buf)}")
    finally:
        stop_server(srv)


def cork_trap():
    # Two coalesced frames where the first sends "ok" (corked) and traps:
    # the server must still send the 1011 close frame promptly instead of hanging.
    srv, port = start_server()
    try:
        s, buf = ws_connect(port)
        s.settimeout(5)
        s.sendall(frame(1, b"boom") + frame(1, b"after"))
        try:
            while len(buf) < 8:
                d = s.recv(4096)
                if not d:
                    break
                buf += d
        except socket.timeout:
            print("cork_trap=timeout")
            return
        finally:
            s.close()
        # Locate close frame (opcode 8) and extract its 16-bit status code.
        code = None
        i = 0
        while i + 2 <= len(buf):
            op = buf[i] & 15
            ln = buf[i + 1] & 127
            if op == 8 and ln >= 2 and i + 4 <= len(buf):
                code = int.from_bytes(buf[i + 2:i + 4], "big")
            i += 2 + ln
        print(f"cork_trap=close {code}")
    finally:
        stop_server(srv)


def utf8_failfast():
    # Non-final text fragment starting with an invalid 2-byte sequence (\xe0\x80):
    # incremental UTF-8 validation must close with 1007 before FIN is sent.
    srv, port = start_server()
    try:
        s, buf = ws_connect(port)
        s.settimeout(5)
        m = b"\x11\x22\x33\x44"
        raw = b"\xe0\x80"
        frag = bytes([0x01, 0x80 | len(raw)]) + m + bytes(b ^ m[i & 3] for i, b in enumerate(raw))
        s.sendall(frag)
        while len(buf) < 4:
            d = s.recv(4096)
            if not d:
                break
            buf += d
        s.close()
        code = int.from_bytes(buf[2:4], "big") if len(buf) >= 4 and (buf[0] & 15) == 8 else None
        print(f"utf8_failfast=close {code}")
    finally:
        stop_server(srv)


def many_frags():
    # 1,025 fragments of 64 bytes (65,600 B total) on a 1 MiB server must
    # succeed (previously rejected by the hardcoded 1,024-fragment cap).
    srv, port = start_server()
    try:
        s, buf = ws_connect(port)
        s.settimeout(10)
        m = b"\x01\x02\x03\x04"
        chunk = b"a" * 64
        masked = bytes(b ^ m[i & 3] for i, b in enumerate(chunk))
        parts = []
        for idx in range(1025):
            if idx == 0:
                b0 = 0x01
            elif idx == 1024:
                b0 = 0x80
            else:
                b0 = 0x00
            parts.append(bytes([b0, 0x80 | 64]) + m + masked)
        s.sendall(b"".join(parts))
        want = 10 + 1025 * 64
        while len(buf) < want:
            d = s.recv(65536)
            if not d:
                break
            buf += d
        s.close()
        print(f"many_frags=frames {frames_of(buf)}")
    finally:
        stop_server(srv)


{"flood": flood, "order": order, "close_id": close_id, "close_full": close_full,
 "reset": reset, "evict": evict, "loops": loops, "after_close": after_close,
 "head": head, "cork_chunk": cork_chunk, "cork_trap": cork_trap,
 "utf8_failfast": utf8_failfast, "many_frags": many_frags}[mode]()
