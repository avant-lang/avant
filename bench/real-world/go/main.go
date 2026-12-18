// Real World benchmark suite (Go): goccy/go-json, klauspost/compress, pgzip, pierrec/lz4.
package main

import (
	"bytes"
	"crypto/sha256"
	"encoding/hex"
	"fmt"
	"hash/crc32"
	"io"
	"os"
	"path/filepath"
	"sort"
	"strconv"
	"sync"
	"time"

	json "github.com/goccy/go-json"
	"github.com/klauspost/compress/flate"
	"github.com/klauspost/compress/gzip"
	"github.com/klauspost/pgzip"
	"github.com/pierrec/lz4/v4"
)

type Record struct {
	Dept   string `json:"dept"`
	Active bool   `json:"active"`
	Score  int64  `json:"score"`
}

type Agg struct {
	count int64
	sum   int64
}

func shaHex(b []byte) string {
	h := sha256.Sum256(b)
	return hex.EncodeToString(h[:])
}

func runJsonIngest(dir string) {
	raw, _ := os.ReadFile(filepath.Join(dir, "records.json"))
	t0 := time.Now()
	var recs []Record
	_ = json.Unmarshal(raw, &recs)
	m := make(map[string]*Agg, 16)
	for _, r := range recs {
		if r.Active {
			a := m[r.Dept]
			if a == nil {
				a = &Agg{}
				m[r.Dept] = a
			}
			a.count++
			a.sum += r.Score
		}
	}
	keys := make([]string, 0, len(m))
	for k := range m {
		keys = append(keys, k)
	}
	sort.Strings(keys)
	var out bytes.Buffer
	for _, k := range keys {
		a := m[k]
		fmt.Fprintf(&out, "%s=%d:%d\n", k, a.count, a.sum)
	}
	fmt.Printf("ok json_ingest %d %s\n", time.Since(t0).Milliseconds(), shaHex(out.Bytes()))
}

func runGzipSeq(dir string) {
	data, _ := os.ReadFile(filepath.Join(dir, "corpus.json"))
	t0 := time.Now()
	var buf bytes.Buffer
	buf.Grow(len(data) / 2)
	gw, _ := gzip.NewWriterLevel(&buf, gzip.DefaultCompression)
	_, _ = gw.Write(data)
	_ = gw.Close()
	t1 := time.Now()
	gr, _ := gzip.NewReader(bytes.NewReader(buf.Bytes()))
	back, _ := io.ReadAll(gr)
	_ = gr.Close()
	t2 := time.Now()
	fmt.Printf("ok gzip_seq_comp %d %d\n", t1.Sub(t0).Milliseconds(), buf.Len())
	fmt.Printf("ok gzip_seq_decomp %d %s\n", t2.Sub(t1).Milliseconds(), shaHex(back))
}

func runGzipPar(dir string) {
	data, _ := os.ReadFile(filepath.Join(dir, "corpus.json"))
	t0 := time.Now()
	var buf bytes.Buffer
	buf.Grow(len(data) / 2)
	gw, _ := pgzip.NewWriterLevel(&buf, pgzip.DefaultCompression)
	_ = gw.SetConcurrency(262144, 16)
	_, _ = gw.Write(data)
	_ = gw.Close()
	dt := time.Since(t0).Milliseconds()
	gr, _ := gzip.NewReader(bytes.NewReader(buf.Bytes()))
	back, _ := io.ReadAll(gr)
	_ = gr.Close()
	fmt.Printf("ok gzip_par_comp %d %s\n", dt, shaHex(back))
}

func runDeflateSync(dir string) {
	msg, _ := os.ReadFile(filepath.Join(dir, "ws_msg.json"))
	const rounds = 2000
	var cbuf bytes.Buffer
	fw, _ := flate.NewWriter(&cbuf, flate.DefaultCompression)
	totalC := 0
	var lastC []byte
	t0 := time.Now()
	for i := 0; i < rounds; i++ {
		cbuf.Reset()
		fw.Reset(&cbuf)
		_, _ = fw.Write(msg)
		_ = fw.Flush()
		totalC += cbuf.Len()
		if i == rounds-1 {
			lastC = append([]byte(nil), cbuf.Bytes()...)
		}
	}
	t1 := time.Now()
	var lastD []byte
	for i := 0; i < rounds; i++ {
		fr := flate.NewReader(bytes.NewReader(lastC))
		d := make([]byte, len(msg))
		_, _ = io.ReadFull(fr, d)
		_ = fr.Close()
		lastD = d
	}
	t2 := time.Now()
	fmt.Printf("ok deflate_sync_comp %d %d\n", t1.Sub(t0).Milliseconds(), totalC)
	fmt.Printf("ok deflate_sync_decomp %d %s\n", t2.Sub(t1).Milliseconds(), shaHex(lastD))
}

func runLz4Block(dir string) {
	data, _ := os.ReadFile(filepath.Join(dir, "corpus.json"))
	comp := make([]byte, lz4.CompressBlockBound(len(data)))
	back := make([]byte, len(data))
	var c lz4.Compressor
	t0 := time.Now()
	cn, _ := c.CompressBlock(data, comp)
	t1 := time.Now()
	dn, _ := lz4.UncompressBlock(comp[:cn], back)
	t2 := time.Now()
	fmt.Printf("ok lz4_comp %d %d\n", t1.Sub(t0).Milliseconds(), cn)
	fmt.Printf("ok lz4_decomp %d %s\n", t2.Sub(t1).Milliseconds(), shaHex(back[:dn]))
}

func runLogEtl(dir string) {
	raw, _ := os.ReadFile(filepath.Join(dir, "access.log"))
	t0 := time.Now()
	m := make(map[string]*Agg, 64)
	lines := bytes.Split(raw, []byte{'\n'})
	for _, line := range lines {
		if len(line) == 0 {
			continue
		}
		f1 := bytes.IndexByte(line, '|')
		if f1 < 0 { continue }
		r1 := line[f1+1:]
		f2 := bytes.IndexByte(r1, '|')
		if f2 < 0 { continue }
		r2 := r1[f2+1:]
		f3 := bytes.IndexByte(r2, '|')
		if f3 < 0 { continue }
		path := r2[:f3]
		r3 := r2[f3+1:]
		f4 := bytes.IndexByte(r3, '|')
		if f4 < 0 || !bytes.Equal(r3[:f4], []byte("200")) { continue }
		r4 := r3[f4+1:]
		f5 := bytes.IndexByte(r4, '|')
		if f5 < 0 { continue }
		nb, _ := strconv.ParseInt(string(r4[:f5]), 10, 64)
		a := m[string(path)]
		if a == nil {
			a = &Agg{}
			m[string(path)] = a
		}
		a.count++
		a.sum += nb
	}
	keys := make([]string, 0, len(m))
	for k := range m {
		keys = append(keys, k)
	}
	sort.Strings(keys)
	var out bytes.Buffer
	for _, k := range keys {
		a := m[k]
		fmt.Fprintf(&out, "%s=%d:%d\n", k, a.count, a.sum)
	}
	fmt.Printf("ok log_etl %d %s\n", time.Since(t0).Milliseconds(), shaHex(out.Bytes()))
}

func runParallelCrc(dir string) {
	data, _ := os.ReadFile(filepath.Join(dir, "records_bin.dat"))
	t0 := time.Now()
	const W = 16
	res := make([]uint64, W)
	chunkRecs := (len(data) / 256) / W
	var wg sync.WaitGroup
	wg.Add(W)
	for wi := 0; wi < W; wi++ {
		go func(idx int) {
			defer wg.Done()
			st := idx * chunkRecs * 256
			en := (idx + 1) * chunkRecs * 256
			if idx == W-1 {
				en = len(data)
			}
			var acc uint64
			for i := st; i < en; i += 256 {
				acc ^= uint64(crc32.ChecksumIEEE(data[i : i+256]))
			}
			res[idx] = acc
		}(wi)
	}
	wg.Wait()
	var total uint64
	for _, v := range res {
		total ^= v
	}
	fmt.Printf("ok parallel_crc %d %016x\n", time.Since(t0).Milliseconds(), total)
}

func main() {
	if len(os.Args) < 2 || os.Args[1] == "noop" {
		fmt.Println("ok noop 0 0")
		return
	}
	dir := "."
	if len(os.Args) > 2 {
		dir = os.Args[2]
	}
	switch os.Args[1] {
	case "json_ingest":
		runJsonIngest(dir)
	case "gzip_seq":
		runGzipSeq(dir)
	case "gzip_par":
		runGzipPar(dir)
	case "deflate_sync":
		runDeflateSync(dir)
	case "lz4_block":
		runLz4Block(dir)
	case "log_etl":
		runLogEtl(dir)
	case "parallel_crc":
		runParallelCrc(dir)
	default:
		fmt.Fprintf(os.Stderr, "unknown case: %s\n", os.Args[1])
	}
}
