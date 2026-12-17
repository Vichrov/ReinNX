package main

import (
	"bytes"
	"errors"
	"fmt"
	"lunar-tear/server/internal/service"
	"net/http"
	"strings"
)

type page struct {
	header   http.Header
	code     int
	body     bytes.Buffer
	overflow bool
}

func (p *page) Header() http.Header { return p.header }
func (p *page) WriteHeader(code int) {
	if p.code == 0 {
		p.code = code
	}
}
func (p *page) Write(b []byte) (int, error) {
	if p.body.Len()+len(b) > 4<<20 {
		p.overflow = true
		return 0, errors.New("page limit")
	}
	p.WriteHeader(200)
	return p.body.Write(b)
}
func (e *engine) web(body []byte) ([]byte, string, error) {
	parts := bytes.SplitN(body, []byte{0}, 3)
	if len(parts) != 3 {
		return nil, "", errors.New("web frame")
	}
	verb, target := string(parts[0]), string(parts[1])
	if !(verb == "GET" || verb == "POST") || !strings.HasPrefix(target, "/") || strings.HasPrefix(target, "//") {
		return nil, "", errors.New("web address")
	}
	req, err := http.NewRequest(verb, "http://127.0.0.1"+target, bytes.NewReader(parts[2]))
	if err != nil {
		return nil, "", err
	}
	req.Header.Set("Content-Type", "application/x-www-form-urlencoded")
	if strings.Contains(target, "/api/wm/") {
		req.Header.Set("Content-Type", "application/json")
	}
	w := &page{header: make(http.Header)}
	service.ServeNXWeb(w, req, e.db.u.UserId)
	loc := w.header.Get("Location")
	typ := w.header.Get("Content-Type")
	if typ == "" {
		typ = "text/plain"
	}
	if w.overflow || w.code == 0 || strings.ContainsAny(typ+loc, "\r\n") || len(typ)+len(loc) > 4096 ||
		(loc != "" && (!strings.HasPrefix(loc, "/") || strings.HasPrefix(loc, "//"))) {
		return nil, "", errors.New("web response")
	}
	return w.body.Bytes(), fmt.Sprintf("%d\n%s\n%s", w.code, typ, loc), nil
}
