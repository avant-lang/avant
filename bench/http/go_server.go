// net/http hello-world server for the five-language harness
// (bench/http/run.sh). Body "hello". GET /quit answers "bye" and the
// process exits once that answer is written: the handler starts a graceful
// Shutdown, which closes the listener and waits for every connection, the
// /quit one included, to finish its response; main returns after it. (An
// os.Exit started beside the handler raced with the handler's own write and
// lost under load: the client read nothing.)
package main

import (
	"context"
	"fmt"
	"net/http"
	"os"
)

func main() {
	port := "18301"
	if len(os.Args) > 1 {
		port = os.Args[1]
	}
	mux := http.NewServeMux()
	srv := &http.Server{Addr: "127.0.0.1:" + port, Handler: mux}
	done := make(chan struct{})
	mux.HandleFunc("/quit", func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Content-Type", "text/plain; charset=utf-8")
		w.Header().Set("Connection", "close")
		fmt.Fprint(w, "bye")
		go func() {
			srv.Shutdown(context.Background())
			close(done)
		}()
	})
	mux.HandleFunc("/", func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Content-Type", "text/plain; charset=utf-8")
		fmt.Fprint(w, "hello")
	})
	if err := srv.ListenAndServe(); err != http.ErrServerClosed {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
	<-done
}
