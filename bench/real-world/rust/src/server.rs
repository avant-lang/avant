// Real World HTTP JSON routing API server (Rust: hyper 1 + tokio + serde_json).
use http_body_util::{BodyExt, Full};
use hyper::body::{Bytes, Incoming};
use hyper::server::conn::http1;
use hyper::service::service_fn;
use hyper::{Method, Request, Response, StatusCode};
use hyper_util::rt::TokioIo;
use serde::{Deserialize, Serialize};
use std::env;
use std::net::SocketAddr;
use std::sync::Arc;
use tokio::net::TcpListener;
use tokio::sync::Notify;

#[derive(Serialize)]
struct UserResp {
    id: i64,
    name: String,
    active: bool,
    score: i64,
}

#[derive(Deserialize)]
struct SumReq {
    a: i64,
    b: i64,
}

#[derive(Serialize)]
struct SumResp {
    sum: i64,
}

#[tokio::main]
async fn main() {
    let port: u16 = env::args().nth(1).and_then(|s| s.parse().ok()).unwrap_or(18403);
    let addr = SocketAddr::from(([127, 0, 0, 1], port));
    let listener = TcpListener::bind(addr).await.unwrap();
    let quit = Arc::new(Notify::new());
    loop {
        tokio::select! {
            _ = quit.notified() => break,
            res = listener.accept() => {
                let (stream, _) = match res { Ok(x) => x, Err(_) => continue };
                let _ = stream.set_nodelay(true);
                let io = TokioIo::new(stream);
                let q = quit.clone();
                tokio::spawn(async move {
                    let _ = http1::Builder::new()
                        .serve_connection(io, service_fn(move |req: Request<Incoming>| {
                            let q = q.clone();
                            async move {
                                let path = req.uri().path();
                                if path == "/health" {
                                    Ok::<_, hyper::Error>(Response::builder()
                                        .header("Content-Type", "application/json")
                                        .body(Full::new(Bytes::from_static(b"{\"status\":\"ok\"}")))
                                        .unwrap())
                                } else if let Some(rest) = path.strip_prefix("/users/") {
                                    let id: i64 = rest.parse().unwrap_or(0);
                                    let body = serde_json::to_vec(&UserResp {
                                        id, name: format!("user_{id}"), active: true, score: 985,
                                    }).unwrap();
                                    Ok(Response::builder()
                                        .header("Content-Type", "application/json")
                                        .body(Full::new(Bytes::from(body)))
                                        .unwrap())
                                } else if path == "/sum" && req.method() == Method::POST {
                                    let bytes = req.into_body().collect().await.unwrap().to_bytes();
                                    let r: SumReq = serde_json::from_slice(&bytes).unwrap_or(SumReq { a: 0, b: 0 });
                                    let body = serde_json::to_vec(&SumResp { sum: r.a + r.b }).unwrap();
                                    Ok(Response::builder()
                                        .header("Content-Type", "application/json")
                                        .body(Full::new(Bytes::from(body)))
                                        .unwrap())
                                } else if path == "/quit" {
                                    q.notify_one();
                                    Ok(Response::new(Full::new(Bytes::from_static(b"bye"))))
                                } else {
                                    Ok(Response::builder().status(StatusCode::NOT_FOUND)
                                        .body(Full::new(Bytes::from_static(b"not found"))).unwrap())
                                }
                            }
                        }))
                        .await;
                });
            }
        }
    }
}
