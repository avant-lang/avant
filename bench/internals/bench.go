// Core Internals benchmark suite (Go stdlib baseline; Go 1.24+ map uses SwissTable).
// Usage: bench_go <case_name>
package main

import (
	"bytes"
	"fmt"
	"os"
	"slices"
	"strconv"
	"strings"
	"time"
)

func rngNext(s uint64) uint64 {
	return s*6364136223846793005 + 1442695040888963407
}

func makeKeysStr(n, pad int) []string {
	prefix := "k_"
	if len(prefix) < pad {
		prefix += strings.Repeat("x", pad-len(prefix))
	}
	out := make([]string, n)
	for i := 0; i < n; i++ {
		out[i] = prefix + "_" + strconv.Itoa(i)
	}
	return out
}

func main() {
	if len(os.Args) < 2 {
		fmt.Fprintln(os.Stderr, "usage: bench_go <case>")
		os.Exit(2)
	}
	name := os.Args[1]
	switch name {
	case "hash_int_insert":
		t0 := time.Now()
		m := make(map[int64]int64)
		for i := int64(0); i < 200000; i++ {
			k := int64((uint64(i) * 2654435761) & 0x7fffffff)
			m[k] = i + 1
		}
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), len(m))
	case "hash_int_hit":
		const n = 100000
		m := make(map[int64]int64)
		for i := int64(0); i < n; i++ {
			m[i] = i*3 + 7
		}
		t0 := time.Now()
		var acc uint64
		s := uint64(12345)
		for i := 0; i < 2000000; i++ {
			s = rngNext(s)
			k := int64((s >> 16) % n)
			acc += uint64(m[k])
		}
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), acc)
	case "hash_int_miss":
		const n = 100000
		m := make(map[int64]int64)
		for i := int64(0); i < n; i++ {
			m[i*2] = i
		}
		t0 := time.Now()
		var acc uint64
		s := uint64(54321)
		for i := 0; i < 2000000; i++ {
			s = rngNext(s)
			k := int64(((s>>16)%n)*2 + 1)
			if v, ok := m[k]; ok {
				acc += uint64(v)
			} else {
				acc += 1
			}
		}
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), acc)
	case "hash_int_update":
		const n = 100000
		m := make(map[int64]int64)
		for i := int64(0); i < n; i++ {
			m[i] = 0
		}
		t0 := time.Now()
		s := uint64(99991)
		for i := int64(0); i < 2000000; i++ {
			s = rngNext(s)
			k := int64((s >> 16) % n)
			m[k] = i
		}
		acc := uint64(m[0]) + uint64(m[n-1]) + uint64(len(m))
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), acc)
	case "hash_int_churn":
		const n = 100000
		m := make(map[int64]int64)
		for i := int64(0); i < n; i++ {
			m[i] = i
		}
		t0 := time.Now()
		for i := int64(0); i < 500000; i++ {
			delete(m, i)
			m[n+i] = i
		}
		acc := uint64(len(m)) + uint64(m[n+499999])
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), acc)
	case "hash_int_iter":
		const n = 100000
		m := make(map[int64]int64)
		for i := int64(0); i < n; i++ {
			m[i] = i * 2
		}
		t0 := time.Now()
		var acc uint64
		for r := 0; r < 200; r++ {
			for k, v := range m {
				acc += uint64(k) + uint64(v)
			}
		}
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), acc)
	case "hash_str_short_insert":
		keys := makeKeysStr(100000, 6)
		t0 := time.Now()
		m := make(map[string]int64)
		for i, k := range keys {
			m[k] = int64(i)
		}
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), len(m))
	case "hash_str_short_hit":
		const n = 50000
		keys := makeKeysStr(n, 6)
		m := make(map[string]int64)
		for i, k := range keys {
			m[k] = int64(i + 1)
		}
		t0 := time.Now()
		var acc uint64
		s := uint64(77777)
		for i := 0; i < 1000000; i++ {
			s = rngNext(s)
			idx := int((s >> 16) % n)
			acc += uint64(m[keys[idx]])
		}
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), acc)
	case "hash_str_long_hit":
		const n = 20000
		keys := makeKeysStr(n, 88)
		m := make(map[string]int64)
		for i, k := range keys {
			m[k] = int64(i + 1)
		}
		t0 := time.Now()
		var acc uint64
		s := uint64(88888)
		for i := 0; i < 500000; i++ {
			s = rngNext(s)
			idx := int((s >> 16) % n)
			acc += uint64(m[keys[idx]])
		}
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), acc)
	case "str_find":
		hay := strings.Repeat("abcdefghij", 400) + "NEEDLE_HERE" + "klmnop"
		t0 := time.Now()
		var acc uint64
		for i := 0; i < 500000; i++ {
			if p := strings.Index(hay, "NEEDLE_HERE"); p >= 0 {
				acc += uint64(p)
			}
		}
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), acc)
	case "str_split":
		line := strings.Repeat("field,", 99) + "last"
		t0 := time.Now()
		var acc uint64
		for i := 0; i < 20000; i++ {
			parts := strings.Split(line, ",")
			acc += uint64(len(parts))
		}
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), acc)
	case "str_replace":
		src := strings.Repeat("hello foo world foo! ", 48)
		t0 := time.Now()
		var acc uint64
		for i := 0; i < 50000; i++ {
			out := strings.ReplaceAll(src, "foo", "barbaz")
			acc += uint64(len(out))
		}
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), acc)
	case "str_trim":
		src := "   \t  hello_world_payload_123456  \r\n  "
		t0 := time.Now()
		var acc uint64
		for i := 0; i < 2000000; i++ {
			acc += uint64(len(strings.TrimSpace(src)))
		}
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), acc)
	case "str_lower":
		src := strings.Repeat("TheQuickBrownFoxJumpsOverTheLazyDog0123456789!@#", 5)
		t0 := time.Now()
		var acc uint64
		for i := 0; i < 200000; i++ {
			acc += uint64(len(strings.ToLower(src)))
		}
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), acc)
	case "str_join":
		parts := makeKeysStr(64, 4)
		t0 := time.Now()
		var acc uint64
		for i := 0; i < 50000; i++ {
			acc += uint64(len(strings.Join(parts, ",")))
		}
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), acc)
	case "str_starts_ends":
		src := "https://example.com/api/v1/resources/items/12345/details.json"
		t0 := time.Now()
		var acc uint64
		for i := 0; i < 5000000; i++ {
			if strings.HasPrefix(src, "https://") {
				acc++
			}
			if strings.HasSuffix(src, ".json") {
				acc++
			}
		}
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), acc)
	case "arr_push_grow":
		t0 := time.Now()
		var acc uint64
		for r := 0; r < 50; r++ {
			var xs []int64
			for i := int64(0); i < 200000; i++ {
				xs = append(xs, i)
			}
			acc += uint64(len(xs)) + uint64(xs[199999])
		}
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), acc)
	case "arr_push_res":
		t0 := time.Now()
		var acc uint64
		for r := 0; r < 50; r++ {
			xs := make([]int64, 0, 200000)
			for i := int64(0); i < 200000; i++ {
				xs = append(xs, i)
			}
			acc += uint64(len(xs)) + uint64(xs[199999])
		}
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), acc)
	case "arr_sort_rand":
		const n = 100000
		base := make([]int64, n)
		s := uint64(42)
		for i := 0; i < n; i++ {
			s = rngNext(s)
			base[i] = int64(s & 0x7fffffffffffffff)
		}
		t0 := time.Now()
		var acc uint64
		for r := 0; r < 10; r++ {
			xs := slices.Clone(base)
			slices.SortStableFunc(xs, func(a, b int64) int {
				if a < b { return -1 }
				if a > b { return 1 }
				return 0
			})
			acc += uint64(xs[0]) + uint64(xs[n/2]) + uint64(xs[n-1])
		}
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), acc)
	case "arr_sort_sorted":
		const n = 100000
		xs := make([]int64, n)
		for i := int64(0); i < n; i++ {
			xs[i] = i
		}
		t0 := time.Now()
		var acc uint64
		for r := 0; r < 50; r++ {
			slices.SortStableFunc(xs, func(a, b int64) int {
				if a < b { return -1 }
				if a > b { return 1 }
				return 0
			})
			acc += uint64(xs[n-1])
		}
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), acc)
	case "arr_sort_rev":
		const n = 100000
		base := make([]int64, n)
		for i := int64(0); i < n; i++ {
			base[i] = n - i
		}
		t0 := time.Now()
		var acc uint64
		for r := 0; r < 50; r++ {
			xs := slices.Clone(base)
			slices.SortStableFunc(xs, func(a, b int64) int {
				if a < b { return -1 }
				if a > b { return 1 }
				return 0
			})
			acc += uint64(xs[0]) + uint64(xs[n-1])
		}
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), acc)
	case "arr_sort_few":
		const n = 100000
		base := make([]int64, n)
		s := uint64(1337)
		for i := 0; i < n; i++ {
			s = rngNext(s)
			base[i] = int64(s & 7)
		}
		t0 := time.Now()
		var acc uint64
		for r := 0; r < 20; r++ {
			xs := slices.Clone(base)
			slices.SortStableFunc(xs, func(a, b int64) int {
				if a < b { return -1 }
				if a > b { return 1 }
				return 0
			})
			acc += uint64(xs[0]) + uint64(xs[n/2]) + uint64(xs[n-1])
		}
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), acc)
	case "arr_sum":
		const n = 200000
		xs := make([]int64, n)
		for i := int64(0); i < n; i++ {
			xs[i] = i
		}
		t0 := time.Now()
		var acc uint64
		for r := 0; r < 500; r++ {
			for _, v := range xs {
				acc += uint64(v)
			}
		}
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), acc)
	case "arr_reverse":
		const n = 200000
		xs := make([]int64, n)
		for i := int64(0); i < n; i++ {
			xs[i] = i
		}
		t0 := time.Now()
		var acc uint64
		for r := 0; r < 500; r++ {
			slices.Reverse(xs)
			acc += uint64(xs[0])
		}
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), acc)
	case "buf_push_byte":
		t0 := time.Now()
		var acc uint64
		for r := 0; r < 50; r++ {
			b := make([]byte, 0, 200000)
			for i := 0; i < 200000; i++ {
				b = append(b, byte(i&255))
			}
			acc += uint64(len(b))
		}
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), acc)
	case "buf_push_str":
		chunk := "0123456789abcdef"
		t0 := time.Now()
		var acc uint64
		for r := 0; r < 200; r++ {
			var b bytes.Buffer
			b.Grow(16384)
			for i := 0; i < 10000; i++ {
				b.WriteString(chunk)
			}
			acc += uint64(b.Len())
		}
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), acc)
	case "buf_fmt_i64":
		t0 := time.Now()
		var acc uint64
		for r := 0; r < 20; r++ {
			b := make([]byte, 0, 65536)
			for i := int64(0); i < 50000; i++ {
				b = strconv.AppendInt(b, i*1234567, 10)
				b = append(b, '\n')
			}
			acc += uint64(len(b))
		}
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), acc)
	case "buf_fmt_f64":
		t0 := time.Now()
		var acc uint64
		for r := 0; r < 10; r++ {
			b := make([]byte, 0, 65536)
			for i := int64(0); i < 50000; i++ {
				b = strconv.AppendFloat(b, float64(i)*0.123456789, 'g', -1, 64)
				b = append(b, '\n')
			}
			acc += uint64(len(b))
		}
		fmt.Printf("ok %s %d %d\n", name, time.Since(t0).Milliseconds(), acc)
	default:
		fmt.Fprintf(os.Stderr, "unknown case: %s\n", name)
		os.Exit(2)
	}
}
