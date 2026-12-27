package main

import (
	"bufio"
	"context"
	"crypto/sha256"
	"crypto/x509"
	"encoding/json"
	"io"
	"log"
	"os"
	"os/signal"
	"path/filepath"
	"syscall"
	"time"
)

type config struct {
	Engine  string
	Dir     string
	Name    string
	Key     []byte
	Mobile  bool
	LanOnly bool
}

func main() {
	log.SetOutput(io.Discard)
	input := bufio.NewReader(os.Stdin)
	line, err := input.ReadSlice('\n')
	var cfg config
	if err != nil || json.Unmarshal(line, &cfg) != nil || !filepath.IsAbs(cfg.Dir) || len(cfg.Name) > 128 || cfg.Name == "" || len(cfg.Key) != 32 {
		os.Exit(2)
	}
	if cfg.Engine == "" {
		cfg.Engine = "vnt"
	}
	if cfg.Engine != "easytier" && cfg.Engine != "vnt" {
		os.Exit(2)
	}
	if os.MkdirAll(cfg.Dir, 0700) != nil {
		os.Exit(3)
	}
	cert, err := credentials(cfg.Dir, cfg.Key)
	if err != nil {
		os.Exit(4)
	}
	leaf, err := x509.ParseCertificate(cert.Certificates[0].Certificate[0])
	if err != nil {
		os.Exit(4)
	}
	b := &bridge{tls: cert, self: sha256.Sum256(leaf.RawSubjectPublicKeyInfo), name: cfg.Name, mobile: cfg.Mobile, usbTarget: usb, presenceProxy: presence,
		peers: map[string]*peer{}, pending: map[endpoint]bool{}, paths: map[string]string{}}
	ctx, cancel := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	done := make(chan struct{})
	defer func() {
		cancel()
		select {
		case <-done:
		case <-time.After(1400 * time.Millisecond):
		}
	}()
	go func() { io.Copy(io.Discard, input); cancel() }()
	b.state.Backend = "LAN"
	if cfg.LanOnly {
		close(done)
	} else {
		b.state.Backend = "Starting"
		var run func() error
		if cfg.Engine == "easytier" {
			easy := newEasy()
			b.easy = true
			b.remoteDial = easy.dial
			run = func() error { return b.runEasy(ctx, easy, cfg) }
		} else {
			v := newVntLink()
			b.remoteDial = v.dial
			run = func() error { return b.runVnt(ctx, v, cfg.Key, false) }
		}
		go func() {
			defer close(done)
			if run() != nil && ctx.Err() == nil {
				b.Lock()
				b.state.Backend = "Error"
				b.state.Address = ""
				b.paths = map[string]string{}
				b.Unlock()
			}
		}()
	}
	go b.discover(derive(cfg.Key, "lan discovery"))
	encoder := json.NewEncoder(os.Stdout)
	ticker := time.NewTicker(time.Second)
	defer ticker.Stop()
	for {
		if encoder.Encode(b.view()) != nil {
			return
		}
		select {
		case <-ctx.Done():
			return
		case <-ticker.C:
		}
	}
}
