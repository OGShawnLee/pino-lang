package main

import (
	"encoding/json"
	"flag"
	"io"
	"log"
	"net/http"
)

type payment struct {
	Amount *int64 `json:"amountCents"`
}

type receipt struct {
	Store  string `json:"store"`
	Amount int64  `json:"amountCents"`
	Tax    int64  `json:"taxCents"`
	Total  int64  `json:"totalCents"`
}

func text(w http.ResponseWriter, status int, body string) {
	w.Header().Set("Content-Type", "text/plain; charset=utf-8")
	w.WriteHeader(status)
	io.WriteString(w, body)
}

func issue(w http.ResponseWriter, r *http.Request) {
	var p payment
	body, err := io.ReadAll(r.Body)
	if err != nil || json.Unmarshal(body, &p) != nil || p.Amount == nil {
		text(w, 400, "Invalid payment.")
		return
	}
	amount := *p.Amount
	if amount <= 0 {
		text(w, 422, "Expected a positive amount.")
		return
	}
	tax := amount * 8 / 100
	data, err := json.Marshal(receipt{r.PathValue("store"), amount, tax, amount + tax})
	if err != nil {
		text(w, 500, "Internal Server Error")
		return
	}
	w.Header().Set("Content-Type", "application/json")
	w.WriteHeader(http.StatusCreated)
	w.Write(data)
}

func main() {
	port := flag.String("port", "8080", "loopback port")
	flag.Parse()
	mux := http.NewServeMux()
	mux.HandleFunc("GET /text", func(w http.ResponseWriter, r *http.Request) { text(w, 200, "ok") })
	mux.HandleFunc("POST /api/v1/receipts/{store}", issue)
	log.Fatal(http.ListenAndServe("127.0.0.1:"+*port, http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.Header()["Date"] = nil
		w.Header().Set("Connection", "keep-alive")
		mux.ServeHTTP(w, r)
	})))
}
