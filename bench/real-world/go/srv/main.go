// Real World HTTP JSON routing API server (Go: fasthttp + goccy/go-json).
package main

import (
	"bytes"
	"fmt"
	"net"
	"os"
	"strconv"

	json "github.com/goccy/go-json"
	"github.com/valyala/fasthttp"
)

type UserResp struct {
	ID     int64  `json:"id"`
	Name   string `json:"name"`
	Active bool   `json:"active"`
	Score  int64  `json:"score"`
}

type SumReq struct {
	A int64 `json:"a"`
	B int64 `json:"b"`
}

type SumResp struct {
	Sum int64 `json:"sum"`
}

func main() {
	port := "18404"
	if len(os.Args) > 1 {
		port = os.Args[1]
	}
	ln, err := net.Listen("tcp4", "127.0.0.1:"+port)
	if err != nil {
		panic(err)
	}
	var srv fasthttp.Server
	srv.Handler = func(ctx *fasthttp.RequestCtx) {
		p := ctx.Path()
		if bytes.Equal(p, []byte("/health")) {
			ctx.SetContentType("application/json")
			ctx.SetBodyString(`{"status":"ok"}`)
		} else if bytes.HasPrefix(p, []byte("/users/")) {
			id, _ := strconv.ParseInt(string(p[7:]), 10, 64)
			b, _ := json.Marshal(&UserResp{ID: id, Name: fmt.Sprintf("user_%d", id), Active: true, Score: 985})
			ctx.SetContentType("application/json")
			ctx.SetBody(b)
		} else if bytes.Equal(p, []byte("/sum")) && ctx.IsPost() {
			var r SumReq
			_ = json.Unmarshal(ctx.PostBody(), &r)
			b, _ := json.Marshal(&SumResp{Sum: r.A + r.B})
			ctx.SetContentType("application/json")
			ctx.SetBody(b)
		} else if bytes.Equal(p, []byte("/quit")) {
			ctx.SetBodyString("bye")
			go func() { _ = srv.Shutdown() }()
		} else {
			ctx.SetStatusCode(404)
			ctx.SetBodyString("not found")
		}
	}
	_ = srv.Serve(ln)
}
