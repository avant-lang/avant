use std::ffi::{c_char, c_int, c_long, c_void, CString};
use std::net::{TcpListener, TcpStream};
use std::os::unix::io::AsRawFd;
use std::thread;
use std::time::Instant;

const SSL_VERIFY_PEER: c_int = 0x01;
const SSL_FILETYPE_PEM: c_int = 1;
const SSL_CTRL_SET_TLSEXT_HOSTNAME: c_int = 55;
const TLSEXT_NAMETYPE_HOST_NAME: c_long = 0;

extern "C" {
    fn TLS_server_method() -> *const c_void;
    fn TLS_client_method() -> *const c_void;
    fn SSL_CTX_new(method: *const c_void) -> *mut c_void;
    fn SSL_CTX_free(ctx: *mut c_void);
    fn SSL_CTX_use_certificate_chain_file(ctx: *mut c_void, file: *const c_char) -> c_int;
    fn SSL_CTX_use_PrivateKey_file(ctx: *mut c_void, file: *const c_char, typ: c_int) -> c_int;
    fn SSL_CTX_set_verify(ctx: *mut c_void, mode: c_int, cb: *const c_void);
    fn SSL_CTX_load_verify_locations(ctx: *mut c_void, cafile: *const c_char, capath: *const c_char) -> c_int;
    fn SSL_new(ctx: *mut c_void) -> *mut c_void;
    fn SSL_free(ssl: *mut c_void);
    fn SSL_set_fd(ssl: *mut c_void, fd: c_int) -> c_int;
    fn SSL_ctrl(ssl: *mut c_void, cmd: c_int, larg: c_long, parg: *mut c_void) -> c_long;
    fn SSL_set1_host(ssl: *mut c_void, hostname: *const c_char) -> c_int;
    fn SSL_connect(ssl: *mut c_void) -> c_int;
    fn SSL_accept(ssl: *mut c_void) -> c_int;
    fn SSL_read(ssl: *mut c_void, buf: *mut c_void, num: c_int) -> c_int;
    fn SSL_write(ssl: *mut c_void, buf: *const c_void, num: c_int) -> c_int;
    fn SSL_shutdown(ssl: *mut c_void) -> c_int;
}

unsafe fn make_server_ctx(cert: &str, key: &str) -> *mut c_void {
    let ctx = SSL_CTX_new(TLS_server_method());
    let cc = CString::new(cert).unwrap();
    let ck = CString::new(key).unwrap();
    assert_eq!(SSL_CTX_use_certificate_chain_file(ctx, cc.as_ptr()), 1);
    assert_eq!(SSL_CTX_use_PrivateKey_file(ctx, ck.as_ptr(), SSL_FILETYPE_PEM), 1);
    ctx
}

unsafe fn client_connect(port: u16, ca: &str) -> (TcpStream, *mut c_void, *mut c_void) {
    let stream = TcpStream::connect(("127.0.0.1", port)).unwrap();
    stream.set_nodelay(true).unwrap();
    let ctx = SSL_CTX_new(TLS_client_method());
    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, std::ptr::null());
    let cca = CString::new(ca).unwrap();
    assert_eq!(SSL_CTX_load_verify_locations(ctx, cca.as_ptr(), std::ptr::null()), 1);
    let ssl = SSL_new(ctx);
    let host = CString::new("127.0.0.1").unwrap();
    SSL_ctrl(ssl, SSL_CTRL_SET_TLSEXT_HOSTNAME, TLSEXT_NAMETYPE_HOST_NAME, host.as_ptr() as *mut c_void);
    SSL_set1_host(ssl, host.as_ptr());
    SSL_set_fd(ssl, stream.as_raw_fd());
    assert_eq!(SSL_connect(ssl), 1);
    (stream, ctx, ssl)
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    if args.len() < 3 {
        std::process::exit(1);
    }
    let cert = args[1].clone();
    let key = args[2].clone();
    let t_total = Instant::now();

    unsafe {
        // 1. bulk: 128 MiB
        let lst = TcpListener::bind("127.0.0.1:0").unwrap();
        let port = lst.local_addr().unwrap().port();
        let sctx = make_server_ctx(&cert, &key);
        let cert1 = cert.clone();
        let t0 = Instant::now();
        let h1 = thread::spawn(move || {
            let (_s, ctx, ssl) = client_connect(port, &cert1);
            let mut buf = vec![0u8; 65536];
            let total = 128usize * 1024 * 1024;
            let mut got = 0usize;
            while got < total {
                let r = SSL_read(ssl, buf.as_mut_ptr() as *mut c_void, buf.len() as c_int);
                if r <= 0 {
                    break;
                }
                got += r as usize;
            }
            SSL_shutdown(ssl);
            SSL_free(ssl);
            SSL_CTX_free(ctx);
            got
        });
        let (sc, _) = lst.accept().unwrap();
        sc.set_nodelay(true).unwrap();
        let ssl = SSL_new(sctx);
        SSL_set_fd(ssl, sc.as_raw_fd());
        assert_eq!(SSL_accept(ssl), 1);
        let chunk = vec![b'A'; 16384];
        let total_bytes = 128usize * 1024 * 1024;
        let mut sent = 0usize;
        while sent < total_bytes {
            let w = SSL_write(ssl, chunk.as_ptr() as *const c_void, chunk.len() as c_int);
            if w <= 0 {
                break;
            }
            sent += w as usize;
        }
        SSL_shutdown(ssl);
        SSL_free(ssl);
        drop(sc);
        let got_bulk = h1.join().unwrap();
        let t_bulk = t0.elapsed().as_millis();
        SSL_CTX_free(sctx);
        drop(lst);

        // 2. handshakes: 200
        let lst2 = TcpListener::bind("127.0.0.1:0").unwrap();
        let port2 = lst2.local_addr().unwrap().port();
        let sctx2 = make_server_ctx(&cert, &key);
        let cert2 = cert.clone();
        let t0 = Instant::now();
        let h2 = thread::spawn(move || {
            let mut ok = 0;
            let mut buf = [0u8; 16];
            for _ in 0..200 {
                let (_s, ctx, ssl) = client_connect(port2, &cert2);
                SSL_write(ssl, b"ping".as_ptr() as *const c_void, 4);
                let r = SSL_read(ssl, buf.as_mut_ptr() as *mut c_void, buf.len() as c_int);
                if r == 4 {
                    ok += 1;
                }
                SSL_shutdown(ssl);
                SSL_free(ssl);
                SSL_CTX_free(ctx);
            }
            ok
        });
        let mut sbuf = [0u8; 16];
        for _ in 0..200 {
            let (sc, _) = lst2.accept().unwrap();
            sc.set_nodelay(true).unwrap();
            let ssl = SSL_new(sctx2);
            SSL_set_fd(ssl, sc.as_raw_fd());
            assert_eq!(SSL_accept(ssl), 1);
            SSL_read(ssl, sbuf.as_mut_ptr() as *mut c_void, sbuf.len() as c_int);
            SSL_write(ssl, b"pong".as_ptr() as *const c_void, 4);
            SSL_shutdown(ssl);
            SSL_free(ssl);
        }
        let ok_hs = h2.join().unwrap();
        let t_hs = t0.elapsed().as_millis();
        SSL_CTX_free(sctx2);
        drop(lst2);

        // 3. echo_small: 5,000 64-byte round-trips
        let lst3 = TcpListener::bind("127.0.0.1:0").unwrap();
        let port3 = lst3.local_addr().unwrap().port();
        let sctx3 = make_server_ctx(&cert, &key);
        let cert3 = cert.clone();
        let t0 = Instant::now();
        let h3 = thread::spawn(move || {
            let (_s, ctx, ssl) = client_connect(port3, &cert3);
            let msg = [b'X'; 64];
            let mut buf = [0u8; 64];
            let mut ok = 0;
            for _ in 0..5000 {
                SSL_write(ssl, msg.as_ptr() as *const c_void, 64);
                let mut got = 0usize;
                while got < 64 {
                    let r = SSL_read(ssl, buf[got..].as_mut_ptr() as *mut c_void, (64 - got) as c_int);
                    if r <= 0 {
                        break;
                    }
                    got += r as usize;
                }
                if got == 64 {
                    ok += 1;
                }
            }
            SSL_shutdown(ssl);
            SSL_free(ssl);
            SSL_CTX_free(ctx);
            ok
        });
        let (sc3, _) = lst3.accept().unwrap();
        sc3.set_nodelay(true).unwrap();
        let ssl3 = SSL_new(sctx3);
        SSL_set_fd(ssl3, sc3.as_raw_fd());
        assert_eq!(SSL_accept(ssl3), 1);
        let msg = [b'X'; 64];
        let mut rbuf = [0u8; 64];
        for _ in 0..5000 {
            let mut got = 0usize;
            while got < 64 {
                let r = SSL_read(ssl3, rbuf[got..].as_mut_ptr() as *mut c_void, (64 - got) as c_int);
                if r <= 0 {
                    break;
                }
                got += r as usize;
            }
            SSL_write(ssl3, msg.as_ptr() as *const c_void, 64);
        }
        SSL_shutdown(ssl3);
        SSL_free(ssl3);
        drop(sc3);
        let ok_echo = h3.join().unwrap();
        let t_echo = t0.elapsed().as_millis();
        SSL_CTX_free(sctx3);
        drop(lst3);

        let total = t_total.elapsed().as_millis();
        println!(
            "bulk_bytes={} hs_ok={} echo_ok={} bulk_ms={} hs_ms={} echo_ms={} total_ms={}",
            got_bulk, ok_hs, ok_echo, t_bulk, t_hs, t_echo, total
        );
    }
}
