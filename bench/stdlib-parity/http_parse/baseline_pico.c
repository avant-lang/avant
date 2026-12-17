#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "../../../runtime/third_party/picohttpparser/picohttpparser.h"

static const char REQ_SHORT[] =
    "GET / HTTP/1.1\r\n"
    "Host: a\r\n"
    "\r\n";

/* Classic picohttpparser / hparse benchmark request (400+ bytes, 9 headers). */
static const char REQ_TYPICAL[] =
    "GET /cookies HTTP/1.1\r\n"
    "Host: 127.0.0.1:8090\r\n"
    "Connection: keep-alive\r\n"
    "Cache-Control: max-age=0\r\n"
    "Accept: text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8\r\n"
    "User-Agent: Mozilla/5.0 (Windows NT 6.1; WOW64) AppleWebKit/537.17 (KHTML, like Gecko) Chrome/24.0.1312.56 Safari/537.17\r\n"
    "Accept-Encoding: gzip,deflate,sdch\r\n"
    "Accept-Language: en-US,en;q=0.8\r\n"
    "Accept-Charset: ISO-8859-1,utf-8;q=0.7,*;q=0.3\r\n"
    "Cookie: name=wookie\r\n"
    "\r\n";

static const char REQ_LARGE[] =
    "POST /api/v2/workspaces/acme-corp/projects/alpha-01/deployments/2026-12-17?dry_run=false&force=true&region=eu-central-1 HTTP/1.1\r\n"
    "Host: api.example.com:8443\r\n"
    "User-Agent: avant-bench-client/1.0 (Linux x86_64; rv:128.0) Gecko/20100101 Firefox/128.0\r\n"
    "Accept: application/json, application/vnd.api+json;q=0.9, */*;q=0.1\r\n"
    "Accept-Encoding: gzip, deflate, br, zstd\r\n"
    "Accept-Language: en-US,en;q=0.9,pt-BR;q=0.8,de;q=0.7\r\n"
    "Authorization: Bearer eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9.eyJzdWIiOiIxMjM0NTY3ODkwIiwibmFtZSI6IkF2YW50In0.signature\r\n"
    "Content-Type: application/json; charset=utf-8\r\n"
    "Content-Length: 4096\r\n"
    "X-Request-Id: 9b1deb4d-3b7d-4bad-9bdd-2b0d7b3dcb6d\r\n"
    "X-Correlation-Id: 109156be-c4fb-41ea-b1b4-efe1671c5836\r\n"
    "X-Forwarded-For: 203.0.113.195, 70.41.3.18, 150.172.238.178\r\n"
    "X-Forwarded-Proto: https\r\n"
    "X-Trace-Parent: 00-4bf92f3577b34da6a3ce929d0e0e4736-00f067aa0ba902b7-01\r\n"
    "Origin: https://dashboard.example.com\r\n"
    "Referer: https://dashboard.example.com/workspaces/acme-corp/deployments\r\n"
    "Cache-Control: no-cache, no-store, must-revalidate\r\n"
    "Connection: keep-alive\r\n"
    "Cookie: session_id=abcdef0123456789; theme=dark; locale=en-US; csrftoken=xyz987654321\r\n"
    "\r\n";

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void run_case(const char *name, const char *buf, int iters) {
    size_t len = strlen(buf);
    struct phr_header headers[32];
    const char *method;
    const char *path;
    size_t method_len, path_len, num_headers;
    int minor_version;
    volatile uint64_t sink = 0;
    uint64_t acc = 0;

    double t0 = now_sec();
    for (int i = 0; i < iters; i++) {
        num_headers = 32;
        int ret = phr_parse_request(buf, len, &method, &method_len, &path, &path_len,
                                    &minor_version, headers, &num_headers, 0);
        acc += (uint64_t)ret + method_len + path_len + num_headers;
    }
    double dt = now_sec() - t0;
    sink = acc;
    double mb = ((double)len * (double)iters) / (1024.0 * 1024.0);
    printf("%-10s len=%zu iters=%d time=%.4f s throughput=%.1f MB/s checksum=%llu\n",
           name, len, iters, dt, mb / dt, (unsigned long long)sink);
}

int main(void) {
    run_case("short", REQ_SHORT, 10000000);
    run_case("typical", REQ_TYPICAL, 5000000);
    run_case("large", REQ_LARGE, 2000000);
    return 0;
}
