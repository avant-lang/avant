/* The HTTP and WebSocket parsing of runtime/avant_http.c, called on a
 * buffer with no socket: the functions the server and the clients read
 * their bytes with, wrapped for the parser's tests (seam.c includes
 * avant_http.c itself, so these call its static functions). Nothing here
 * allocates in the collector's heap: a program that calls them needs no
 * runtime start. */
#ifndef AVANT_HTTP_SEAM_H
#define AVANT_HTTP_SEAM_H

#include <stddef.h>

/* seam_request's verdicts besides a refusing status (400, 411, 413): the
 * request is whole and would be dispatched; its head has not all
 * arrived; its head is whole and its body waits for bytes. */
#define SEAM_OK 0
#define SEAM_PARTIAL_HEAD (-2)
#define SEAM_PARTIAL_BODY (-3)

typedef struct SeamRequest {
  int verdict;
  size_t head_len;  /* where the body begins (a whole head) */
  size_t body_len;  /* its Content-Length, 0 without one */
  size_t total;     /* head_len + body_len: where the next request begins */
  int minor_version;
  int has_cl;
  int keep_alive;   /* the connection stays open after the answer */
  int upgrade;      /* a well-formed WebSocket handshake */
  size_t num_headers;
} SeamRequest;

/* The request at the start of buf as the server reads it, with its body
 * limit max_body and its memory ceiling not passed. Returns o->verdict. */
int seam_request(const char *buf, size_t len, long max_body, SeamRequest *o);

/* The requests of one connection's bytes, in order, as the server's loop
 * takes them (each answered before the next is read): the count of
 * requests dispatched, *end where the bytes stopped being read, *last the
 * verdict that stopped it (SEAM_OK when the connection ends after a
 * request: Connection: close, HTTP/1.0, or an upgrade, whose rest is
 * WebSocket frames; a partial verdict when the bytes ran out). */
size_t seam_stream(const char *buf, size_t len, long max_body, size_t *end,
                   int *last);

/* What the server makes of a client's WebSocket frames, buf (len bytes,
 * unmasked in place, as the server does): each message, ping, pong and
 * close the server would act on is given to on_event (kind 1 a message,
 * is_text for text; 2 a close, with its code; 3 a ping; 4 a pong; data
 * and n its payload). Returns 0 when the bytes ran out with every whole
 * frame read, -1 after a close frame (the connection ends), or the close
 * code the server fails the connection with (1002, 1007, 1009); *used is
 * the bytes taken. max_message is the server's message limit. */
typedef void (*SeamWsEvent)(void *ctx, int kind, int is_text,
                            const unsigned char *data, size_t n, int code);
int seam_ws_server(unsigned char *buf, size_t len, size_t max_message,
                   SeamWsEvent on_event, void *ctx, size_t *used);

/* The WebSocket client's reading of what a server sent (its own
 * ws_client_take, on a client with no socket), the bytes given in two
 * reads split at `split`: with_handshake, the server's answer to the
 * handshake first (the client's key is SEAM_WS_KEY), else frames from the
 * start; max_message the client's message limit. Each message and the
 * close the client takes go to on_event (kind 1 and 2, as
 * seam_ws_server's); pings answered are counted. */
#define SEAM_WS_KEY "dGhlIHNhbXBsZSBub25jZQ=="
#define SEAM_WS_ACCEPT "s3pPLMBiTxaQ9kYGzzhZRbK+xOo="
typedef struct SeamWsClient {
  int handshake;   /* 1 accepted, -1 refused, 0 not all arrived */
  int fail_code;   /* the close code of the frame the client failed the
                      connection with, 0 when it did not */
  int closed;      /* the server's close frame was read */
  int close_code;  /* its code (1005 when it named none) */
  int close_answered; /* the client queued a close in answer to it */
  size_t pongs;    /* pongs queued in answer to pings */
  size_t left;     /* bytes held unread (a frame not all arrived) */
} SeamWsClient;
void seam_ws_client(const unsigned char *buf, size_t len, size_t split,
                    int with_handshake, size_t max_message,
                    SeamWsEvent on_event, void *ctx, SeamWsClient *o);

/* The client's framings (fetch_complete): not complete until the close,
 * by Content-Length, chunked, no body. */
#define SEAM_FETCH_UNTIL_CLOSE 1
#define SEAM_FETCH_LENGTH 2
#define SEAM_FETCH_CHUNKED 3
#define SEAM_FETCH_NO_BODY 4

/* The client's reading of a response to a request whose method is HEAD
 * when is_head: whether it is complete when the bytes are given whole
 * (1) and when they arrive in two reads split at `split` (the same
 * answer is required of both), its status, and the body
 * avant_http_resp_body takes from it: *body_status 0 (with *body_len) or
 * 3 (invalid) or 4 (no memory). */
typedef struct SeamResponse {
  int complete;
  int complete_split;
  size_t complete_at;  /* the bytes read when the split reading ended */
  int framing;         /* the client's framing of the response */
  size_t want;         /* its Content-Length, under that framing */
  size_t head_end;     /* where the final answer's head ends */
  int status;
  int body_status;
  size_t body_len;
  int folded;          /* the head has a folded line */
  int unfold_ok;       /* joined, every field has a name and lies in buf */
} SeamResponse;
void seam_response(const char *buf, size_t len, int is_head, size_t split,
                   SeamResponse *o);

#endif
