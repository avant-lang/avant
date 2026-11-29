# Raw-socket client for tests/cases/test_std_http_safety.av: what a test
# needs to say byte by byte and std.http's own client cannot (pipelined
# requests in one write, a close with answers unread, a reader that
# stalls, repeated headers). Usage: raw_client.py PORT MODE [ARG]
# Prints one line, MODE=RESULT; the test compares it.
import os
import select
import socket
import sys
import time

port = int(sys.argv[1])
mode = sys.argv[2]
arg = sys.argv[3] if len(sys.argv) > 3 else ""


def guard(seconds):
    """A wait that only guards against a hang (the server never answers, never
    closes): `seconds` on an idle machine, longer as the machine's one-minute
    load per CPU rises (one plus the load per CPU, at most 20 times). A server
    behind a long run queue answers late, not never, and a wait cut short reads
    as the server's fault: a connection that never got its answer, an
    "open" that was a closing not yet seen. A lower bound on a time (not before
    a deadline) is never scaled."""
    try:
        f = 1 + int(os.getloadavg()[0] / (os.cpu_count() or 1))
    except OSError:
        f = 1
    return seconds * min(f, 20)


def connect():
    return socket.create_connection(("127.0.0.1", port), timeout=guard(10))


def get(path, extra=""):
    return ("GET %s HTTP/1.1\r\nHost: x\r\n%s\r\n" % (path, extra)).encode()


def read_answers(s, want):
    """Reads `want` answers framed by Content-Length; returns their
    (status, body) pairs, fewer when the server closes first."""
    return read_answers_rest(s, want)[0]


def read_answers_rest(s, want):
    """read_answers, and the bytes read past the last answer (what the
    server sent behind them, which may have come in the same read)."""
    buf = b""
    out = []
    while len(out) < want:
        end = buf.find(b"\r\n\r\n")
        if end >= 0:
            head = buf[:end].decode("latin1").split("\r\n")
            length = 0
            for line in head[1:]:
                name, _, value = line.partition(":")
                if name.strip().lower() == "content-length":
                    length = int(value.strip())
            if len(buf) >= end + 4 + length:
                out.append((int(head[0].split(" ")[1]), buf[end + 4:end + 4 + length]))
                buf = buf[end + 4 + length:]
                continue
        try:
            chunk = s.recv(65536)
        except OSError:
            break
        if not chunk:
            break
        buf += chunk
    return out, buf


def ping_ok():
    """A new connection gets its answer: the server is still there."""
    try:
        s = connect()
        s.sendall(get("/ping"))
        got = read_answers(s, 1)
        s.close()
        return got == [(200, b"pong")]
    except OSError:
        return False


def close_unread(count):
    # `count` pipelined requests in one write, then the client
    # closes without reading one answer. The first answer meets a closed
    # socket and is reset; the next write on that connection must fail
    # quietly instead of raising SIGPIPE.
    s = connect()
    s.sendall(get("/ping") * count)
    s.close()
    time.sleep(0.1)
    return "alive" if ping_ok() else "gone"


def pipeline_mix():
    # Pipelined answers are gathered and written together: they must
    # still come whole and in order, a large one among them included, a
    # WebSocket upgrade behind them must come after them (its 101 is
    # written by the upgrade itself), and a request with Connection:
    # close must end the connection after its answer.
    s = connect()
    s.settimeout(guard(5))
    batch = get("/ping") * 3 + get("/echo-size?70000") + get("/ping") * 12
    up = b"GET /ws HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n"
    s.sendall(batch + up)
    got, buf = read_answers_rest(s, 16)
    want = [(200, b"pong")] * 3 + [(200, b"x" * 70000)] + [(200, b"pong")] * 12
    if got != want:
        return "answers %r" % [(st, len(b)) for st, b in got]
    while b"\r\n\r\n" not in buf:
        chunk = s.recv(4096)
        if not chunk:
            return "no 101"
        buf += chunk
    head, buf = buf.split(b"\r\n\r\n", 1)
    if b" 101 " not in head.split(b"\r\n")[0]:
        return "not 101: %r" % head[:40]
    ws_frame(s, 1, b"hi")
    op, payload, buf = ws_read_frame(s, buf)
    s.close()
    if payload != b"hi":
        return "echo %r" % payload
    t = connect()
    t.settimeout(guard(5))
    t.sendall(get("/ping") * 2 + get("/ping", "Connection: close\r\n") + get("/ping"))
    got = read_answers(t, 3)
    closed = wait_closed(t, 2)
    return "16 in order,101,echo,%d then %s" % (len(got), "closed" if closed else "open")


BIG = 8 * 1024 * 1024


def big_body():
    letters = bytes(range(97, 123))
    return (letters * (BIG // 26 + 1))[:BIG]


def small_rcvbuf():
    # A small receive buffer, so that the kernel cannot hold a whole
    # large answer for a client that is not reading: the server's write
    # comes back short and its output queue is what is tested.
    s = socket.socket()
    s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 65536)
    s.settimeout(guard(20))
    s.connect(("127.0.0.1", port))
    return s


def slow_big():
    # An 8 MiB answer to a client that starts reading late. Every
    # byte arrives, and the connection still answers the next request.
    s = small_rcvbuf()
    s.sendall(get("/big"))
    time.sleep(0.1)
    got = read_answers(s, 1)
    if got != [(200, big_body())]:
        return "cut:%s" % [(st, len(b)) for st, b in got]
    s.sendall(get("/ping"))
    after = read_answers(s, 1)
    s.close()
    return "whole,then pong" if after == [(200, b"pong")] else "whole,then %r" % after[:1]


def drain(pause=0):
    # The 8 MiB answer to a client that takes it at about 600 KB/s through
    # a 64 KiB receive buffer, then asks again on the same connection: the
    # server's kernel takes most of the answer at once (its send buffer
    # grows to 8 MiB here) and holds it, so the server's queue empties
    # seconds before the client has read it, and the idle timeout (4 to
    # 8 s) passed while the kernel still sent. The close came after the
    # last byte (a close sends what the kernel holds first), so the answer
    # was whole and the next request found the connection closed. A
    # client still taking its answer is not idle.
    s = small_rcvbuf()
    s.settimeout(guard(30))
    s.sendall(get("/big"))
    data = b""
    start = time.time()
    want = None
    while True:
        try:
            chunk = s.recv(60000)
        except OSError:
            break
        if not chunk:
            break
        data += chunk
        if want is None and b"\r\n\r\n" in data:
            head = data.split(b"\r\n\r\n", 1)[0]
            want = len(head) + 4 + BIG
        if want is not None and len(data) >= want:
            break
        # About 600 KB/s: 60,000 bytes every 0.1 s.
        time.sleep(0.1)
    took = time.time() - start
    if want is None or len(data) < want or not data.endswith(big_body()[-1000:]):
        s.close()
        return "cut at %d of %s after %.0f s" % (len(data), want, took)
    # With a pause, the client asks again a while after its last byte, less
    # than the idle timeout: the idle clock counts from the last byte the
    # client took, not from the server's last reading of the kernel.
    time.sleep(pause)
    try:
        s.sendall(get("/ping"))
        after = read_answers(s, 1)
    except OSError:
        after = []
    s.close()
    return "whole,then pong" if after == [(200, b"pong")] else "whole after %.0f s,then %r" % (took, after[:1])


def drain_stop():
    # A 4 MiB answer, which the server's kernel takes whole, to a client
    # that reads 120 KB of it and then stops: the server holds nothing,
    # the kernel holds the rest, and the client takes none of it. The idle
    # timeout must still close it, at its timeout counted from the last
    # byte the client took (4 to 12 s): within 20 s.
    s = small_rcvbuf()
    s.sendall(get("/half"))
    got = 0
    s.settimeout(guard(10))
    while got < 120000:
        chunk = s.recv(60000)
        if not chunk:
            return "closed early"
        got += len(chunk)
    time.sleep(20)
    s.settimeout(2)
    try:
        while True:
            chunk = s.recv(1 << 20)
            if not chunk:
                return "closed"
    except socket.timeout:
        return "still open after 20 s"
    except OSError:
        return "closed"


def pile():
    # 64 pipelined requests for 64 KiB answers, each filled with
    # its own digit, and a last small one; nothing is read for a while.
    # Every answer arrives whole and in request order.
    s = small_rcvbuf()
    n = 64
    s.sendall(b"".join(get("/n?%d" % k) for k in range(n)) + get("/ping"))
    time.sleep(0.2)
    got = read_answers(s, n + 1)
    s.close()
    want = [(200, bytes([48 + k % 10]) * 65536) for k in range(n)] + [(200, b"pong")]
    if got == want:
        return "65 whole,in order"
    for k in range(len(want)):
        if k >= len(got) or got[k] != want[k]:
            return "answer %d of %d wrong (%d received)" % (k, n + 1, len(got))


def close_big():
    # Connection: close with an answer larger than the socket
    # takes at once: the connection closes after the whole answer.
    s = small_rcvbuf()
    s.sendall(get("/big", "Connection: close\r\n"))
    time.sleep(0.1)
    got = read_answers(s, 1)
    if got != [(200, big_body())]:
        return "cut:%s" % [(st, len(b)) for st, b in got]
    rest = s.recv(16)
    s.close()
    return "whole,then eof" if rest == b"" else "whole,then %r" % rest


def half_close():
    # Two pipelined large requests, then the client shuts down its
    # sending side and reads: both answers arrive whole, then the end.
    s = small_rcvbuf()
    s.sendall(get("/big") * 2)
    s.shutdown(socket.SHUT_WR)
    time.sleep(0.1)
    got = read_answers(s, 2)
    if got != [(200, big_body())] * 2:
        return "cut:%s" % [(st, len(b)) for st, b in got]
    rest = s.recv(16)
    s.close()
    return "2 whole,then eof" if rest == b"" else "2 whole,then %r" % rest


def end_queued():
    # More than the server reads at once (512 KiB) of pipelined requests,
    # the first a large answer the socket takes only in part, then the
    # client shuts down its sending side before reading anything: the
    # server sees the end of the requests while answers are still
    # queued. Every request is answered whole and in order, then the
    # server closes.
    s = small_rcvbuf()
    pings = 20000
    data = get("/big") + get("/ping") * pings
    assert len(data) > 512 * 1024
    s.sendall(data)
    s.shutdown(socket.SHUT_WR)
    time.sleep(0.2)
    got = read_answers(s, 1 + pings)
    if got[:1] != [(200, big_body())] or got[1:] != [(200, b"pong")] * pings:
        return "cut:%d answers" % len(got)
    rest = s.recv(16)
    s.close()
    return "%d whole,then eof" % len(got) if rest == b"" else "%d whole,then %r" % (len(got), rest)


def end_later():
    # A request answered later by a task (Response.later), then one
    # pipelined behind it, then the client shuts down its sending side:
    # the server sees the end of the requests while the first answer is
    # still to come. The answer comes whole, then the one behind it, then
    # the server closes.
    s = small_rcvbuf()
    s.sendall(get("/later_big") + get("/ping"))
    s.shutdown(socket.SHUT_WR)
    got, rest = read_answers_rest(s, 2)
    shown = "|".join("%d %s" % (st, "big" if b == big_body() else b.decode("latin1")[:16]) for st, b in got)
    if rest == b"":
        rest = s.recv(16)
    s.close()
    return "%s,then eof" % shown if rest == b"" else "%s,then %r" % (shown, rest)


def flood():
    # Memory: a client that sends requests for 64 KiB answers as
    # fast as it can and reads nothing. The server stops taking requests
    # from it and stops reading it, so the client's own writes stop
    # being accepted long before 64 MiB of requests have gone out.
    s = small_rcvbuf()
    s.setblocking(False)
    chunk = get("/f") * 4096
    limit = 64 * 1024 * 1024
    sent = 0
    stalled = None
    while sent < limit:
        try:
            sent += s.send(chunk)
            stalled = None
        except BlockingIOError:
            now = time.time()
            if stalled is None:
                stalled = now
            elif now - stalled > 0.5:
                break
            time.sleep(0.01)
        except OSError:
            break
    s.close()
    time.sleep(0.1)
    if not ping_ok():
        return "gone"
    return "held back" if sent < limit // 2 else "the server took %d bytes of requests" % sent


def wait_closed(s, limit, from_last=False):
    """True when the server closes the connection (end or reset) within
    `limit` seconds; what arrives before that is thrown away. With
    from_last the window counts from the last byte read (at most 60 s in
    all): a connection the server closed with megabytes still queued for
    a client that reads slowly is closed when they are read, however
    slowly the client drains them."""
    s.settimeout(0.25)
    limit = guard(limit)
    start = time.time()
    end = start + limit
    while time.time() < end:
        try:
            got = s.recv(65536)
            if got == b"":
                return True
            if from_last:
                end = min(time.time() + limit, start + guard(60))
        except socket.timeout:
            continue
        except OSError:
            return True
    return False


def idle():
    # The server's timeout is an idle timeout. The test's server
    # runs with it shortened to 4000 ms (two of uSockets' 4-second ticks,
    # so a connection is closed between 4 and 8 s after its last activity).
    # Four connections, opened together: `busy` sends a request every
    # 0.4 s; `quiet` never sends; `once` sends one request and reads its
    # answer; `stalled` asks for 8 MiB and never reads. The server must
    # close `quiet`, `once` and `stalled` (idle, idle after activity,
    # stalled with output queued) while `busy` goes on being answered:
    # with a timeout armed once at accept all four die in the same sweep.
    busy = connect()
    quiet = connect()
    once = connect()
    stalled = small_rcvbuf()
    once.sendall(get("/ping"))
    if read_answers(once, 1) != [(200, b"pong")]:
        return "once: no answer"
    stalled.sendall(get("/big"))
    quiet.settimeout(0.4)
    start = time.time()
    closed = False
    while time.time() - start < guard(12):
        busy.sendall(get("/ping"))
        if read_answers(busy, 1) != [(200, b"pong")]:
            return "busy closed after %.0f s" % (time.time() - start)
        try:
            if quiet.recv(16) == b"":
                closed = True
                break
        except socket.timeout:
            pass
        except OSError:
            closed = True
            break
    if not closed:
        return "quiet still open after 12 s"
    waited = time.time() - start
    # The sweep that closed `quiet` has run: `busy` must have survived it.
    time.sleep(0.2)
    try:
        busy.sendall(get("/ping"))
        alive = read_answers(busy, 1) == [(200, b"pong")]
    except OSError:
        alive = False
    if not alive:
        return "busy closed with the idle ones after %.0f s" % waited
    # `once` and `stalled` were last active just before or after `quiet`
    # was accepted: the same sweep or the next one (4 s later) closes them.
    if not wait_closed(once, 6):
        return "once still open"
    if not wait_closed(stalled, 6, True):
        return "stalled still open"
    busy.close()
    return "idle closed,busy alive"


def exchange(raw):
    """Sends raw on a new connection; returns (status of the first
    answer or 0, everything received until the server closes or 1 s
    passes, whether the server closed)."""
    s = connect()
    s.sendall(raw)
    s.settimeout(guard(1))
    data = b""
    closed = False
    try:
        while True:
            chunk = s.recv(65536)
            if not chunk:
                closed = True
                break
            data += chunk
    except socket.timeout:
        pass
    except OSError:
        closed = True
    s.close()
    status = int(data.split(b" ", 2)[1]) if data.startswith(b"HTTP/1.1 ") else 0
    return status, data, closed


def lengths():
    # Content-Length lines that disagree are two readings of where
    # the body ends (request smuggling): 400 and close, the body's tail
    # never runs as a request. Repeats are refused too, identical or not,
    # in both spellings of the list.
    hidden = get("/hidden")
    post = b"POST /echo HTTP/1.1\r\nHost: x\r\n"
    out = []

    def case(name, headers, body, want_status, want_closed):
        status, data, closed = exchange(post + headers + b"\r\n" + body)
        ok = status == want_status and closed == want_closed and b"smuggled" not in data
        out.append("%s:%s" % (name, status if ok else "BAD(%d,%s,%r)" % (status, closed, data[-40:])))

    tail = b"abc" + hidden
    case("differ", b"Content-Length: 3\r\nContent-Length: %d\r\n" % len(tail), tail, 400, True)
    case("differ-reversed", b"Content-Length: %d\r\nContent-Length: 3\r\n" % len(tail), tail, 400, True)
    case("third-differs", b"Content-Length: 3\r\nContent-Length: 3\r\nContent-Length: %d\r\n" % len(tail), tail, 400, True)
    case("case", b"content-length: 3\r\nCONTENT-LENGTH: %d\r\n" % len(tail), tail, 400, True)
    case("folded", b"Content-Length: 3\r\n 7\r\n", tail, 400, True)
    case("list", b"Content-Length: 3, 3\r\n", b"abc", 400, True)
    case("same", b"Content-Length: 3\r\nContent-Length: 3\r\n", tail, 400, True)
    case("same-list", b"Content-Length: %d, %d\r\n" % (len(tail), len(tail)), tail, 400, True)
    s = connect()
    s.sendall(post + b"Content-Length: 3\r\n\r\nabc" + get("/ping"))
    got = read_answers(s, 2)
    s.close()
    out.append("one:%s" % (200 if got == [(200, b"abc"), (200, b"pong")] else "BAD(%r)" % got))
    return ",".join(out)


def hosts():
    # RFC 9112 3.2: an HTTP/1.1 request without Host, and a
    # request of any version with two Host lines (identical or not, in
    # any case) or a folded one, are answered 400 and the connection is
    # closed: a request behind it is never answered. HTTP/1.0 may omit
    # Host; an empty Host is valid.
    hidden = get("/hidden")
    out = []

    def case(name, raw, want_status, want_closed):
        status, data, closed = exchange(raw)
        ok = status == want_status and closed == want_closed and b"smuggled" not in data
        out.append("%s:%s" % (name, status if ok else "BAD(%d,%s,%r)" % (status, closed, data[-40:])))

    case("none", b"GET /ping HTTP/1.1\r\n\r\n" + hidden, 400, True)
    case("two", b"GET /ping HTTP/1.1\r\nHost: a\r\nHost: b\r\n\r\n" + hidden, 400, True)
    case("same", b"GET /ping HTTP/1.1\r\nHost: x\r\nHost: x\r\n\r\n" + hidden, 400, True)
    case("case", b"GET /ping HTTP/1.1\r\nhost: x\r\nHOST: y\r\n\r\n" + hidden, 400, True)
    case("folded", b"GET /ping HTTP/1.1\r\nHost: x\r\n y\r\n\r\n" + hidden, 400, True)
    case("ws-none", b"GET /ping HTTP/1.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n", 400, True)
    case("1.0-two", b"GET /ping HTTP/1.0\r\nHost: a\r\nHost: b\r\n\r\n", 400, True)
    case("1.0-none", b"GET /ping HTTP/1.0\r\n\r\n", 200, True)
    case("empty", b"GET /ping HTTP/1.1\r\nHost:\r\nConnection: close\r\n\r\n", 200, True)
    # The value is uri-host [ ":" port ] (RFC
    # 9112 3.2, RFC 3986): anything else is 400 and close.
    for name, value in [("space", b"a b"), ("at", b"user@a"), ("path", b"a/b"), ("query", b"a?b"),
                        ("colons", b"a:1:2"), ("port-alpha", b"a:8x"), ("pct-bad", b"a%4"),
                        ("pct-hex", b"a%zz"), ("v6-open", b"[::1"), ("v6-empty", b"[]"),
                        ("v6-tail", b"[::1]x"), ("v6-space", b"[::1 ]"), ("quote", b"a\"b"),
                        ("high", b"\xc3\xa9.example")]:
        case("bad-" + name, b"GET /ping HTTP/1.1\r\nHost: " + value + b"\r\n\r\n" + hidden, 400, True)
    for name, value in [("name", b"example.com"), ("port", b"example.com:8080"), ("v4", b"127.0.0.1:80"),
                        ("v6", b"[::1]:8080"), ("v6-bare", b"[2001:db8::7]"), ("pct", b"a%41b"),
                        ("subdelims", b"a!$&'()*+,;=-._~b"), ("port-empty", b"a:")]:
        case("ok-" + name, b"GET /ping HTTP/1.1\r\nHost: " + value + b"\r\nConnection: close\r\n\r\n", 200, True)
    s = connect()
    s.sendall(get("/ping") + get("/ping"))
    got = read_answers(s, 2)
    s.close()
    out.append("one:%s" % (200 if got == [(200, b"pong"), (200, b"pong")] else "BAD(%r)" % got))
    return ",".join(out)


def lines():
    # The head's lines beyond Content-Length and Host: a line continued
    # on the next (obs-fold) is 400 and close on any header (RFC 9112
    # 5.2), as is a head over the 16 KiB limit that arrives in one read;
    # the Connection list is read by its tokens, from every line; a
    # CONNECT with a Content-Length is 400 (it has no content, RFC 9110
    # 9.3.6, so a proxy finds the next request where its body was read).
    hidden = get("/hidden")
    out = []

    def case(name, raw, want_status, want_closed):
        status, data, closed = exchange(raw)
        ok = status == want_status and closed == want_closed and b"smuggled" not in data
        out.append("%s:%s" % (name, status if ok else "BAD(%d,%s,%r)" % (status, closed, data[-40:])))

    case("fold", b"GET /ping HTTP/1.1\r\nHost: x\r\nX-A: a\r\n b\r\n\r\n" + hidden, 400, True)
    big = b"GET /ping HTTP/1.1\r\nHost: x\r\nConnection: close\r\nX: "
    # The whole head is the limit at most: line, Host, Connection, X and
    # the blank line.
    room = 16384 - len(big) - 4
    case("head-at-limit", big + b"a" * room + b"\r\n\r\n", 200, True)
    case("head-over-limit", big + b"a" * (room + 1) + b"\r\n\r\n" + hidden, 400, True)
    case("connect-length", b"CONNECT x:80 HTTP/1.1\r\nHost: x:80\r\nContent-Length: 5\r\n\r\n" + hidden, 400, True)
    case("second-close", b"GET /ping HTTP/1.1\r\nHost: x\r\nConnection: keep-alive\r\nConnection: close\r\n\r\n" + hidden, 200, True)
    s = connect()
    s.sendall(b"GET /ping HTTP/1.1\r\nHost: x\r\nConnection: closed\r\n\r\n" + get("/ping"))
    got = read_answers(s, 2)
    s.close()
    out.append("closed-is-not-close:%s" % (200 if got == [(200, b"pong"), (200, b"pong")] else "BAD(%r)" % got))
    # The protocol's defaults: a Content-Length past 2^31-1 is a length
    # too large (413), not an invalid one; HTTP/1.2 to 1.9 are read as
    # 1.1, so the connection stays open and the next request is answered;
    # the authority form is CONNECT's only (RFC 9112 3.2.3).
    case("length-past-2^31", b"POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 4294967301\r\n\r\n" + hidden, 413, True)
    s = connect()
    s.sendall(b"GET /ping HTTP/1.2\r\nHost: x\r\n\r\n" + get("/ping"))
    got = read_answers(s, 2)
    s.close()
    out.append("version-12-keeps:%s" % (200 if got == [(200, b"pong"), (200, b"pong")] else "BAD(%r)" % got))
    case("authority-form", b"GET x:80 HTTP/1.1\r\nHost: x\r\n\r\n" + hidden, 400, True)
    # The asterisk form is OPTIONS's only (RFC 9112 3.2.4).
    case("asterisk-get", b"GET * HTTP/1.1\r\nHost: x\r\n\r\n" + hidden, 400, True)
    return ",".join(out)


def header_split(port_file):
    # tests/fixtures/http/header_split.av writes its port to
    # port_file and answers GET /h with a header its handler sets. What
    # reaches the wire: "nothing" when the server sent no byte, else the
    # answers' count, the first one's status and its header lines.
    global port
    deadline = time.time() + guard(20)
    while time.time() < deadline:
        try:
            text = open(port_file).read()
            if text.endswith("\n"):
                port = int(text)
                break
        except OSError:
            pass
        time.sleep(0.02)
    else:
        return "no port"
    s = connect()
    s.sendall(b"GET /h HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n")
    s.settimeout(guard(5))
    data = b""
    try:
        while True:
            chunk = s.recv(65536)
            if not chunk:
                break
            data += chunk
    except OSError:
        pass
    s.close()
    if not data:
        return "nothing"
    answers = data.count(b"HTTP/1.1 ")
    lines = data.split(b"\r\n\r\n", 1)[0].split(b"\r\n")
    status = lines[0].split(b" ")[1].decode("latin1") if b" " in lines[0] else "?"
    head = lines[1:]
    try:
        s = connect()
        s.sendall(get("/__stop"))
        read_answers(s, 1)
        s.close()
    except OSError:
        pass
    # Each header line with a byte that is not printable ASCII escaped.
    return "%d answer(s) %s %s" % (answers, status, "|".join(h.decode("latin1").encode("unicode_escape").decode("ascii") for h in head))


def ws_frame(s, op, payload):
    # One masked client frame.
    import struct
    m = b"\x01\x02\x03\x04"
    n = len(payload)
    if n < 126:
        head = struct.pack("!BB", 0x80 | op, 0x80 | n)
    elif n <= 65535:
        head = struct.pack("!BBH", 0x80 | op, 0x80 | 126, n)
    else:
        head = struct.pack("!BBQ", 0x80 | op, 0x80 | 127, n)
    s.sendall(head + m + bytes(x ^ m[i & 3] for i, x in enumerate(payload)))


def ws_read_frame(s, buf):
    # One server frame: (opcode, payload, the bytes after it).
    import struct

    def need(n):
        nonlocal buf
        while len(buf) < n:
            chunk = s.recv(1 << 20)
            if not chunk:
                raise EOFError("closed after %d of %d bytes" % (len(buf), n))
            buf += chunk

    need(2)
    op, n, off = buf[0] & 15, buf[1] & 127, 2
    if n == 126:
        need(4)
        n, off = struct.unpack("!H", buf[2:4])[0], 4
    elif n == 127:
        need(10)
        n, off = struct.unpack("!Q", buf[2:10])[0], 10
    need(off + n)
    return op, buf[off:off + n], buf[off + n:]


def budget():
    # The test's server has a body budget of 1000 bytes. A body of 600
    # waiting for its bytes holds 600 of it; a second one of 600 is
    # answered 503 and closed; once the first is complete (200) a third
    # of 600 fits again.
    post = b"POST /len HTTP/1.1\r\nHost: x\r\nContent-Length: 600\r\n\r\n"
    first = connect()
    first.sendall(post + b"a" * 100)
    time.sleep(0.2)
    status, data, closed = exchange(post + b"b" * 100)
    second = "%d %s" % (status, "closed" if closed else "open")
    first.sendall(b"a" * 500)
    got = read_answers(first, 1)
    first.close()
    third = connect()
    third.sendall(post)
    time.sleep(0.2)
    third.sendall(b"c" * 600)
    got3 = read_answers(third, 1)
    third.close()
    return "second:%s,first:%s,third:%s" % (
        second, got[0][0] if got else 0, got3[0][0] if got3 else 0)


def ceiling(port_file):
    # tests/fixtures/http/handler_trap.av with a memory ceiling of 1
    # byte: once its sweep has read the memory (within a second), every
    # new request is answered 503 and closed.
    if not wait_port(port_file):
        return "no port"
    time.sleep(1.5)
    status, data, closed = exchange(get("/ping"))
    return "%d %s" % (status, "closed" if closed else "open")


def conn_limit():
    # The test's server keeps 3 connections. a, b and c each have an
    # answer and wait idle; a fourth, d, closes the longest idle (a,
    # the oldest of equals) and is answered, as b and c still are.
    # Then b, c and d each hold half a head (busy, not idle): a fifth is
    # closed at once.
    def one(sock):
        sock.sendall(get("/ping"))
        got = read_answers(sock, 1)
        return got == [(200, b"pong")]
    conns = []
    for _ in range(3):
        c = connect()
        if not one(c):
            return "no answer"
        conns.append(c)
        time.sleep(0.05)
    d = connect()
    d_ok = one(d)
    a_closed = wait_closed(conns[0], 2)
    b_ok, c_ok = one(conns[1]), one(conns[2])
    for c in (conns[1], conns[2], d):
        c.sendall(b"GET /ping HTTP/1.1\r\n")
    time.sleep(0.1)
    e = connect()
    e_closed = wait_closed(e, 2)
    return "d:%s,a closed:%s,b:%s,c:%s,e closed:%s" % (d_ok, a_closed, b_ok, c_ok, e_closed)


def ws_silent():
    # A WebSocket client that never answers the server's close frame and
    # never closes its end: the server's close waits for it until its
    # shutdown deadline. It reads until the server's end, then holds the
    # socket 3 s more.
    s, buf = ws_open("/ws")
    s.settimeout(guard(10))
    start = time.time()
    ended = False
    try:
        while not ended and time.time() - start < guard(10):
            ended = not s.recv(4096)
    except OSError:
        ended = True
    if not ended:
        return "still open"
    time.sleep(3)
    s.close()
    return "the server ended its side"


def ws_silent_probe(port_file):
    # ws_silent against a fixture that wrote its port to port_file, with
    # the wall clock of the server's end printed (a probe's mode).
    if not wait_port(port_file):
        return "no port"
    r = ws_silent()
    return "%s at %d" % (r, int(time.time() * 1000))


def wait_port(port_file):
    """Reads the port a fixture server wrote to port_file (20 s at most)."""
    global port
    deadline = time.time() + guard(20)
    while time.time() < deadline:
        try:
            text = open(port_file).read()
            if text.endswith("\n"):
                port = int(text)
                return True
        except OSError:
            pass
        time.sleep(0.02)
    return False


def ws_open(path):
    """A WebSocket connection to path: (socket, bytes after the 101)."""
    s = connect()
    s.sendall(b"GET %s HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n" % path.encode())
    buf = b""
    while b"\r\n\r\n" not in buf:
        chunk = s.recv(4096)
        if not chunk:
            raise EOFError("no handshake")
        buf += chunk
    head, buf = buf.split(b"\r\n\r\n", 1)
    if b" 101 " not in head.split(b"\r\n")[0]:
        raise EOFError("handshake %r" % head.split(b"\r\n")[0])
    return s, buf


def handler_trap(port_file):
    # tests/fixtures/http/handler_trap.av: each route traps its own way.
    # Each trap is answered 500 on a kept-alive connection, and the next
    # request on it is answered; a trap in a request that closes (or an
    # HTTP/1.0 one) is answered 500 and closed; a trap in a WebSocket
    # message handler closes that connection with 1011, and a new one
    # echoes. A panic does the same as each trap. Then the server is
    # stopped.
    if not wait_port(port_file):
        return "no port"
    out = []
    s = connect()
    s.settimeout(guard(5))

    def ask(path):
        s.sendall(get(path))
        got = read_answers(s, 1)
        return (got[0][0], got[0][1].decode("latin1")) if got else (0, "")

    for name in ["bounds", "divide", "grow", "grow-hash", "status", "header", "route", "panic", "panic-or", "fb-panic"]:
        st, _ = ask("/" + name)
        st2, body = ask("/ok")
        out.append("%s:%d,ok:%d %s" % (name, st, st2, body))
    out.append("late:%d" % ask("/late")[0])
    out.append("mutex:%d" % ask("/mutex")[0])
    out.append("mutex-again:%d" % ask("/mutex-again")[0])
    out.append("mutex-state:%d %s" % ask("/mutex-state"))
    out.append("pin:%d" % ask("/pin")[0])
    out.append("pins:%d %s" % ask("/pins"))
    s.close()
    for name, raw in [("close", get("/bounds", "Connection: close\r\n")),
                      ("1.0", b"GET /bounds HTTP/1.0\r\n\r\n")]:
        status, data, closed = exchange(raw)
        if data.startswith(b"HTTP/1.0 "):
            status = int(data.split(b" ", 2)[1])
        out.append("%s:%d %s" % (name, status, "closed" if closed else "open"))
    w, buf = ws_open("/ws")
    w.settimeout(guard(5))
    ws_frame(w, 1, b"hi")
    op, payload, buf = ws_read_frame(w, buf)
    out.append("ws:%d %s" % (op, payload.decode("latin1")))
    ws_frame(w, 1, b"trap")
    op, payload, buf = ws_read_frame(w, buf)
    code = (payload[0] << 8 | payload[1]) if op == 8 and len(payload) >= 2 else -1
    out.append("ws-trap:%d %d" % (op, code))
    w.close()
    w, buf = ws_open("/ws")
    w.settimeout(guard(5))
    ws_frame(w, 1, b"panic")
    op, payload, buf = ws_read_frame(w, buf)
    code = (payload[0] << 8 | payload[1]) if op == 8 and len(payload) >= 2 else -1
    out.append("ws-panic:%d %d" % (op, code))
    w.close()
    w, buf = ws_open("/ws")
    w.settimeout(guard(5))
    ws_frame(w, 1, b"again")
    op, payload, buf = ws_read_frame(w, buf)
    out.append("ws-after:%d %s" % (op, payload.decode("latin1")))
    w.close()
    status, data, closed = exchange(get("/__stop"))
    out.append("stop:%d" % status)
    return ",".join(out)


def later():
    # Requests answered later (req.reply, Response.later): pipelined
    # behind a slow one, a fast one waits, so answers keep their order;
    # an answer the handler sends itself before returning later; one
    # that never comes is answered 503 at the reply timeout; later
    # without a reply is the handler's trap (500); a request that closes
    # is answered later and closed. The connection goes on after each.
    s = connect()
    s.settimeout(guard(5))
    s.sendall(get("/slow?who=a") + get("/fast") + get("/slow?who=b") + get("/inline"))
    got = read_answers(s, 4)
    out = ["%d %s" % (st, body.decode("latin1")) for st, body in got]
    t0 = time.time()
    s.sendall(get("/expire"))
    got = read_answers(s, 1)
    waited = time.time() - t0
    out += ["%d %s %s" % (st, body.decode("latin1"), "in time" if 0.25 <= waited < 2.5 * guard(1) else "after %.2f s" % waited) for st, body in got]
    s.sendall(get("/bare-later") + get("/fast"))
    out += ["%d %s" % (st, body.decode("latin1")) for st, body in read_answers(s, 2)]
    s.close()
    status, data, closed = exchange(get("/slow?who=c", "Connection: close\r\n"))
    out.append("%d %s %s" % (status, data.split(b"\r\n\r\n", 1)[-1].decode("latin1"), "closed" if closed else "open"))
    return "|".join(out)


def callback_trap(port_file):
    # A trap in a C callback the handler made ends the program: the
    # request is never answered.
    if not wait_port(port_file):
        return "no port"
    status, data, closed = exchange(get("/callback"))
    return "%d %s" % (status, "closed" if closed else "open")


def ws_big(size):
    # A WebSocket message larger than the socket takes at once, sent
    # from the handler to a client that reads late: the frame must
    # arrive whole (the rest of a frame already begun was refused by the
    # send queue's 1 MiB bound, leaving half a frame on the wire, whose
    # length then swallowed the next frames), and the connection must
    # still carry the next message.
    s = small_rcvbuf()
    s.sendall(b"GET /ws-big HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n")
    buf = b""
    while b"\r\n\r\n" not in buf:
        chunk = s.recv(4096)
        if not chunk:
            return "no handshake"
        buf += chunk
    head, buf = buf.split(b"\r\n\r\n", 1)
    if b" 101 " not in head.split(b"\r\n")[0]:
        return "handshake %r" % head.split(b"\r\n")[0]
    ws_frame(s, 1, b"big %d" % size)
    time.sleep(0.3)
    try:
        op, payload, buf = ws_read_frame(s, buf)
    except (EOFError, OSError) as e:
        return "cut:%s" % e
    want = bytes(range(97, 123)) * (size // 26 + 1)
    if op != 1 or payload != want[:size]:
        return "wrong:op %d, %d bytes" % (op, len(payload))
    ws_frame(s, 1, b"next")
    try:
        op, payload, buf = ws_read_frame(s, buf)
    except (EOFError, OSError) as e:
        return "whole,then %s" % e
    s.close()
    return "whole,then %s" % payload.decode("latin1")


def ws_cut(port_file):
    # tests/fixtures/http/ws_cut.av under the malloc_fail shim: a frame of
    # 8 MiB to a client that does not read for 0.3 s, whose rest the
    # server cannot copy. The connection must end before the frame does
    # (it stayed open, the next frame's bytes read as this one's
    # payload); a second connection then reads what the sends returned.
    if not wait_port(port_file):
        return "no port"
    s = small_rcvbuf()
    s.sendall(b"GET /ws HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n")
    buf = b""
    while b"\r\n\r\n" not in buf:
        chunk = s.recv(4096)
        if not chunk:
            return "no handshake"
        buf += chunk
    buf = buf.split(b"\r\n\r\n", 1)[1]
    ws_frame(s, 1, b"big 8388608")
    time.sleep(0.3)
    s.settimeout(guard(3))
    try:
        op, payload, buf = ws_read_frame(s, buf)
        first = "a whole frame of %d bytes" % len(payload)
    except EOFError:
        first = "closed mid-frame"
    except OSError as e:
        first = "still open mid-frame (%s)" % e
    s.close()
    time.sleep(0.2)
    t, buf = ws_open("/ws")
    ws_frame(t, 1, b"said")
    op, payload, buf = ws_read_frame(t, buf)
    t.close()
    return "%s; %s" % (first, payload.decode("latin1"))


def emfile(port_file):
    # tests/fixtures/http/emfile.av: a connection made while the server
    # has no descriptor left waits in the backlog; it is accepted and
    # answered once the server gives its descriptors back (about 1.3 s
    # later), then the server is stopped.
    if not wait_port(port_file):
        return "no port"
    start = time.time()
    s = connect()
    s.sendall(get("/ping"))
    data = b""
    try:
        while not data.endswith(b"pong") and time.time() - start < guard(8):
            chunk = s.recv(65536)
            if not chunk:
                break
            data += chunk
    except OSError:
        pass
    s.close()
    exchange(get("/__stop"))
    return "answered" if data.endswith(b"pong") else "not answered (%r)" % data[:40]


def ws_live():
    # A WebSocket connection had no deadline at all. Against a server
    # with websocket_idle_timeout(4000) and min_rate(1000, 500), four
    # clients at once: `quiet` connects and then neither sends nor
    # answers pings (a peer gone without a FIN): pinged 4 to 8 s later
    # and closed 4 to 8 s after that; `ponger` answers each ping (with
    # the pong the RFC asks for) and stays open past that; `trickle`
    # sends a frame a byte every 0.2 s, under the rate: closed; `stuck`
    # asks for more than the kernel and its queue hold and never reads:
    # closed (by the rate once the queue holds bytes the client does not
    # take, or by the ping it cannot answer).
    import threading
    import struct
    out = {}

    def ended(s, limit):
        # (seconds until the server ended the connection or None, pings seen)
        s.settimeout(0.1)
        start = time.time()
        buf = b""
        pings = 0
        limit = guard(limit)
        while time.time() - start < limit:
            try:
                chunk = s.recv(65536)
            except socket.timeout:
                continue
            except OSError:
                return time.time() - start, pings
            if not chunk:
                return time.time() - start, pings
            buf += chunk
            while len(buf) >= 2 and len(buf) >= 2 + (buf[1] & 127):
                n = buf[1] & 127
                if n >= 126:
                    break
                if buf[0] & 15 == 9:
                    pings += 1
                buf = buf[2 + n:]
        return None, pings

    def quiet():
        s, _ = ws_open("/ws")
        took, pings = ended(s, 20)
        out["quiet"] = "closed" if took is not None and 7 < took < 17 * guard(1) and pings == 1 else "took %s, %d pings" % (took, pings)

    def ponger():
        s, buf = ws_open("/ws")
        s.settimeout(0.1)
        start = time.time()
        pings = 0
        while time.time() - start < guard(18):
            try:
                chunk = s.recv(65536)
            except socket.timeout:
                continue
            except OSError:
                chunk = b""
            if not chunk:
                out["ponger"] = "closed after %.0f s" % (time.time() - start)
                return
            buf += chunk
            while len(buf) >= 2 and buf[0] & 15 == 9:
                n = buf[1] & 127
                pings += 1
                ws_frame(s, 10, buf[2:2 + n])
                buf = buf[2 + n:]
        s.close()
        out["ponger"] = "open, pinged" if pings >= 2 else "open, %d pings" % pings

    def trickle():
        s, _ = ws_open("/ws")
        m = b"\x01\x02\x03\x04"
        frame = struct.pack("!BB", 0x81, 0x80 | 100) + m + bytes(x ^ m[i & 3] for i, x in enumerate(b"x" * 100))
        start = time.time()
        for b in frame:
            try:
                s.sendall(bytes([b]))
            except OSError:
                break
            time.sleep(0.2)
            if time.time() - start > guard(15):
                break
        took = time.time() - start
        s.settimeout(guard(1))
        try:
            closed = s.recv(1) == b""
        except socket.timeout:
            closed = False
        except OSError:
            closed = True
        out["trickle"] = "closed" if closed and took < 6 * guard(1) else "took %.0f s, closed %s" % (took, closed)

    def stuck():
        # Asks for more than its queue holds and never reads; the
        # server's close handler of /ws-stuck notes the close, read
        # through GET /stuck.
        s = small_rcvbuf()
        s.sendall(b"GET /ws-stuck HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n")
        buf = b""
        while b"\r\n\r\n" not in buf:
            buf += s.recv(4096)
        ws_frame(s, 1, b"flood")
        start = time.time()
        said = b""
        while time.time() - start < guard(20):
            time.sleep(0.5)
            status, said, _ = exchange(get("/stuck", "Connection: close\r\n"))
            if said.endswith(b"closed"):
                break
        s.close()
        out["stuck"] = "closed" if said.endswith(b"closed") else "open"

    threads = [threading.Thread(target=f) for f in (quiet, ponger, trickle, stuck)]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    return ",".join("%s:%s" % (k, out.get(k, "?")) for k in ("quiet", "ponger", "trickle", "stuck"))


def until_closed(s, limit):
    """Reads until the server ends the connection; returns what came and
    the seconds that took (None when it was still open after `limit`)."""
    s.settimeout(0.05)
    limit = guard(limit)
    start = time.time()
    data = b""
    while time.time() - start < limit:
        try:
            chunk = s.recv(65536)
        except socket.timeout:
            continue
        except OSError:
            return data, time.time() - start
        if not chunk:
            return data, time.time() - start
        data += chunk
    return data, None


def trickle_head():
    # A request head sent a byte every 0.1 s, never finished. The idle
    # timeout started again at every byte, so such a client held the
    # connection for good; the test's server gives a head 1 s: it is
    # answered 408 and closed then.
    s = connect()
    head = b"GET /ping HTTP/1.1\r\nHost: x\r\nX-Pad: " + b"a" * 200
    s.settimeout(0.1)
    start = time.time()
    data = b""
    answered_at = None  # the byte of the head the client was at when the answer came
    for i in range(len(head)):
        try:
            s.send(head[i:i + 1])
            chunk = s.recv(4096)
        except socket.timeout:
            continue
        except OSError:
            break
        if not chunk:
            break
        data += chunk
        answered_at = i
        break
    rest, _ = until_closed(s, 5)
    took = time.time() - start
    data += rest
    s.close()
    if not data.startswith(b"HTTP/1.1 408 "):
        return "no 408 after %.1f s: %r" % (took, data[:40])
    # In time: not before the head's second, and within 3 s of it (scaled by the
    # machine's load per CPU, see guard: a loaded machine delays the answer,
    # never brings it early). And while the head was still being trickled (a byte
    # every 0.1 s, 20 s of head): a timeout that started again at every byte would
    # answer only after the head's last byte.
    if answered_at is None or answered_at >= len(head) - 1:
        return "408 after the whole head was sent (%.1f s)" % took
    return "408 in time" if 0.9 <= took < 3.0 * guard(1) else "408 after %.1f s" % took


def body_at(rate_per_tenth, total):
    """POSTs a body of `total` bytes at `rate_per_tenth` bytes every
    0.1 s; returns (status, seconds) of the answer, status 0 if none."""
    s = connect()
    s.sendall(b"POST /len HTTP/1.1\r\nHost: x\r\nContent-Length: %d\r\n\r\n" % total)
    start = time.time()
    sent = 0
    try:
        while sent < total:
            n = min(rate_per_tenth, total - sent)
            s.sendall(b"a" * n)
            sent += n
            # An answer before the body is complete ends the sending.
            if select.select([s], [], [], 0.1)[0]:
                break
    except OSError:
        pass
    got = read_answers(s, 1)
    took = time.time() - start
    s.close()
    return (got[0][0] if got else 0), took, (got[0][1] if got else b""), sent


def slow_body():
    # A body sent at 200 bytes a second: the test's server wants 1000
    # a second once 0.5 s has passed, so it is answered 408 soon after.
    status, took, _, sent = body_at(20, 100000)
    if status != 408:
        return "answered %d after %.1f s" % (status, took)
    # Answered within 3 s (scaled by the machine's load per CPU, see guard) and
    # while the body was far from complete (it would take 500 s at this rate):
    # the server cut a body under its rate, not at the end of it.
    return "408 in time" if took < 3.0 * guard(1) and sent < 100000 else "408 after %.1f s" % took


def fast_body():
    # A body at 40000 bytes a second takes a second, past the grace,
    # and is answered whole.
    status, took, body, _ = body_at(4000, 40000)
    return "answered %d: %s" % (status, body.decode("latin1"))


def slow_read():
    # A 32 MiB answer (more than the kernel's buffers hold, so the
    # server queues a tail) the client does not read for 2 s: the tail
    # leaves under the test's rate (1000 bytes a second after 0.5 s), so
    # the server closes the connection; what reaches the client is cut.
    s = small_rcvbuf()
    s.sendall(get("/huge"))
    time.sleep(2)
    data, took = until_closed(s, 10)
    s.close()
    if took is None:
        return "still open"
    return "cut" if len(data) < 4 * BIG else "whole"


try:
    if mode == "close_unread":
        result = close_unread(int(arg))
    elif mode == "slow_big":
        result = slow_big()
    elif mode == "pile":
        result = pile()
    elif mode == "close_big":
        result = close_big()
    elif mode == "half_close":
        result = half_close()
    elif mode == "end_queued":
        result = end_queued()
    elif mode == "end_later":
        result = end_later()
    elif mode == "flood":
        result = flood()
    elif mode == "idle":
        result = idle()
    elif mode == "drain":
        result = drain()
    elif mode == "drain_pause":
        result = drain(2)
    elif mode == "drain_stop":
        result = drain_stop()
    elif mode == "lengths":
        result = lengths()
    elif mode == "hosts":
        result = hosts()
    elif mode == "lines":
        result = lines()
    elif mode == "header_split":
        result = header_split(arg)
    elif mode == "trickle_head":
        result = trickle_head()
    elif mode == "slow_body":
        result = slow_body()
    elif mode == "fast_body":
        result = fast_body()
    elif mode == "slow_read":
        result = slow_read()
    elif mode == "budget":
        result = budget()
    elif mode == "ceiling":
        result = ceiling(arg)
    elif mode == "conn_limit":
        result = conn_limit()
    elif mode == "ws_silent":
        result = ws_silent()
    elif mode == "ws_silent_probe":
        result = ws_silent_probe(arg)
    elif mode == "handler_trap":
        result = handler_trap(arg)
    elif mode == "callback_trap":
        result = callback_trap(arg)
    elif mode == "pipeline_mix":
        result = pipeline_mix()
    elif mode == "ws_live":
        result = ws_live()
    elif mode == "emfile":
        result = emfile(arg)
    elif mode == "ws_cut":
        result = ws_cut(arg)
    elif mode == "later":
        result = later()
    elif mode == "ws_big":
        result = ws_big(int(arg))
    else:
        result = "unknown mode"
except Exception as e:  # a failure is a result the test prints
    result = "BAD:%s:%s" % (type(e).__name__, e)
print("%s=%s" % (mode, result))
