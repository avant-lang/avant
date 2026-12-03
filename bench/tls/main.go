package main

import (
	"crypto/tls"
	"crypto/x509"
	"fmt"
	"io"
	"os"
	"time"
)

func main() {
	if len(os.Args) < 3 {
		os.Exit(1)
	}
	certFile, keyFile := os.Args[1], os.Args[2]
	tTotal := time.Now()

	cert, err := tls.LoadX509KeyPair(certFile, keyFile)
	if err != nil {
		panic(err)
	}
	caPEM, err := os.ReadFile(certFile)
	if err != nil {
		panic(err)
	}
	pool := x509.NewCertPool()
	pool.AppendCertsFromPEM(caPEM)

	srvCfg := &tls.Config{Certificates: []tls.Certificate{cert}, MinVersion: tls.VersionTLS12}
	cliCfg := &tls.Config{RootCAs: pool, ServerName: "127.0.0.1", MinVersion: tls.VersionTLS12}

	// 1. bulk: 128 MiB
	ln, err := tls.Listen("tcp", "127.0.0.1:0", srvCfg)
	if err != nil {
		panic(err)
	}
	addr := ln.Addr().String()
	totalBytes := 128 * 1024 * 1024
	done1 := make(chan int, 1)
	t0 := time.Now()
	go func() {
		c, err := tls.Dial("tcp", addr, cliCfg)
		if err != nil {
			done1 <- 0
			return
		}
		buf := make([]byte, 65536)
		got := 0
		for got < totalBytes {
			n, err := c.Read(buf)
			got += n
			if err != nil {
				break
			}
		}
		c.Close()
		done1 <- got
	}()
	sc, _ := ln.Accept()
	chunk := make([]byte, 16384)
	for i := range chunk {
		chunk[i] = 'A'
	}
	for sent := 0; sent < totalBytes; {
		n, err := sc.Write(chunk)
		if err != nil {
			break
		}
		sent += n
	}
	sc.Close()
	gotBulk := <-done1
	tBulk := time.Since(t0).Milliseconds()
	ln.Close()

	// 2. handshakes: 200
	ln2, _ := tls.Listen("tcp", "127.0.0.1:0", srvCfg)
	addr2 := ln2.Addr().String()
	done2 := make(chan int, 1)
	t0 = time.Now()
	go func() {
		ok := 0
		buf := make([]byte, 16)
		for i := 0; i < 200; i++ {
			c, err := tls.Dial("tcp", addr2, cliCfg)
			if err != nil {
				continue
			}
			_, _ = c.Write([]byte("ping"))
			n, _ := c.Read(buf)
			if n == 4 {
				ok++
			}
			c.Close()
		}
		done2 <- ok
	}()
	sbuf := make([]byte, 16)
	for i := 0; i < 200; i++ {
		c, err := ln2.Accept()
		if err != nil {
			continue
		}
		_, _ = c.Read(sbuf)
		_, _ = c.Write([]byte("pong"))
		c.Close()
	}
	okHs := <-done2
	tHs := time.Since(t0).Milliseconds()
	ln2.Close()

	// 3. echo_small: 5,000 64-byte round-trips
	ln3, _ := tls.Listen("tcp", "127.0.0.1:0", srvCfg)
	addr3 := ln3.Addr().String()
	msg := make([]byte, 64)
	for i := range msg {
		msg[i] = 'X'
	}
	done3 := make(chan int, 1)
	t0 = time.Now()
	go func() {
		c, _ := tls.Dial("tcp", addr3, cliCfg)
		buf := make([]byte, 64)
		ok := 0
		for i := 0; i < 5000; i++ {
			_, _ = c.Write(msg)
			if _, err := io.ReadFull(c, buf); err == nil {
				ok++
			}
		}
		c.Close()
		done3 <- ok
	}()
	sc3, _ := ln3.Accept()
	rbuf := make([]byte, 64)
	for i := 0; i < 5000; i++ {
		_, _ = io.ReadFull(sc3, rbuf)
		_, _ = sc3.Write(msg)
	}
	sc3.Close()
	okEcho := <-done3
	tEcho := time.Since(t0).Milliseconds()
	ln3.Close()

	total := time.Since(tTotal).Milliseconds()
	fmt.Printf("bulk_bytes=%d hs_ok=%d echo_ok=%d bulk_ms=%d hs_ms=%d echo_ms=%d total_ms=%d\n",
		gotBulk, okHs, okEcho, tBulk, tHs, tEcho, total)
}
