// Closed-loop HTTP/1.1 driver for the two fixed Content-Length responses.
package main

import (
	"bufio"
	"bytes"
	"encoding/json"
	"fmt"
	"io"
	"log"
	"net"
	"os"
	"slices"
	"strconv"
	"strings"
	"sync"
	"syscall"
	"time"
	"unsafe"
)

const (
	connections = 4
	warmup      = 1000
	requests    = 20000
)

func check(err error) {
	if err != nil {
		log.Fatal(err)
	}
}

func line(r *bufio.Reader) []byte {
	b, err := r.ReadSlice('\n')
	check(err)
	return bytes.TrimSpace(b)
}

// time.Now can return the same Windows clock tick across a whole request.
func query(proc *syscall.LazyProc) int64 {
	var value int64
	ok, _, err := proc.Call(uintptr(unsafe.Pointer(&value)))
	if ok == 0 {
		log.Fatal(err)
	}
	return value
}

func main() {
	kernel := syscall.NewLazyDLL("kernel32.dll")
	counter := kernel.NewProc("QueryPerformanceCounter")
	frequency := float64(query(kernel.NewProc("QueryPerformanceFrequency")))
	addr, method := os.Args[1], os.Args[2]
	path, body, status, want := "/text", "", "HTTP/1.1 200 ", "ok"
	headers := "Host: " + addr + "\r\nConnection: keep-alive\r\n"
	switch method {
	case "POST":
		path, body, status = "/api/v1/receipts/shop", `{"amountCents":1250}`, "HTTP/1.1 201 "
		want = `{"store":"shop","amountCents":1250,"taxCents":100,"totalCents":1350}`
		headers += fmt.Sprintf("Content-Type: application/json\r\nContent-Length: %d\r\n", len(body))
	case "GET":
	default:
		log.Fatal("expected GET or POST")
	}
	request := []byte(method + " " + path + " HTTP/1.1\r\n" + headers + "\r\n" + body)
	samples := make([]int64, requests)
	start := make(chan struct{})
	var ready, done sync.WaitGroup
	ready.Add(connections)
	done.Add(connections)
	for i := range connections {
		go func() {
			conn, err := net.DialTimeout("tcp", addr, 3*time.Second)
			check(err)
			defer conn.Close()
			check(conn.SetDeadline(time.Now().Add(30 * time.Second)))
			reader := bufio.NewReader(conn)
			data := make([]byte, len(want))
			exchange := func() {
				_, err := conn.Write(request)
				check(err)
				if got := line(reader); !bytes.HasPrefix(got, []byte(status)) {
					log.Fatalf("unexpected status %q", got)
				}
				length := -1
				for {
					header := line(reader)
					if len(header) == 0 {
						break
					}
					key, value, _ := bytes.Cut(header, []byte(":"))
					if strings.EqualFold(string(key), "Content-Length") {
						length, err = strconv.Atoi(string(bytes.TrimSpace(value)))
						check(err)
					}
				}
				if length != len(data) {
					log.Fatalf("unexpected body length %d", length)
				}
				_, err = io.ReadFull(reader, data)
				check(err)
				if string(data) != want {
					log.Fatalf("unexpected body %q", data)
				}
			}
			for range warmup / connections {
				exchange()
			}
			ready.Done()
			<-start
			for j := range requests / connections {
				t := query(counter)
				exchange()
				samples[i*(requests/connections)+j] = query(counter) - t
			}
			done.Done()
		}()
	}
	ready.Wait()
	t := query(counter)
	close(start)
	done.Wait()
	elapsed := query(counter) - t
	slices.Sort(samples)
	check(json.NewEncoder(os.Stdout).Encode(map[string]float64{
		"rps": requests * frequency / float64(elapsed),
		"p50": float64(samples[requests/2-1]) * 1000 / frequency,
		"p99": float64(samples[requests*99/100-1]) * 1000 / frequency,
	}))
}
