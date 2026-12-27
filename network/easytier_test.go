package main

import (
	"bytes"
	"context"
	"crypto/rand"
	"encoding/hex"
	"io"
	"net"
	"os"
	"strings"
	"testing"
	"time"
)

func TestEasyRouteRequiresAuthentication(t *testing.T) {
	b, p := fixture(t, "one", false), fixture(t, "two", true)
	b.remoteDial = p.serveFixture(t)
	e := newEasy()
	name := easyName(b.self, 35001)
	self := easyPeer{Name: name, IP: easyIP(b.self), Cost: "Local"}
	remote := easyPeer{Name: easyName(p.self, 35002), IP: easyIP(p.self), Cost: "relay(2)"}
	if !b.observeEasy(e, []easyPeer{self, remote}, name) {
		t.Fatal("valid observation rejected")
	}
	deadline := time.Now().Add(3 * time.Second)
	for {
		b.Lock()
		finished := len(b.pending) == 0
		b.Unlock()
		if finished {
			break
		}
		if time.Now().After(deadline) {
			t.Fatal("pairing check timed out")
		}
		time.Sleep(10 * time.Millisecond)
	}
	if len(b.view().Peers) > 0 {
		t.Fatal("network membership is not presence")
	}
	if b.observeEasy(e, []easyPeer{self}, "another-process") {
		t.Fatal("foreign control socket accepted")
	}
	if remote.port() != 35002 {
		t.Fatal("wrong endpoint")
	}
	remote.IP = "127.0.0.1"
	if remote.port() != 0 {
		t.Fatal("forged service address")
	}
	if len(b.view().Peers) > 0 {
		t.Fatal("invalid peer was accepted")
	}
	text := easyConfig(name, self.IP, "opaque", 35001, 35002, easyRelays)
	for _, field := range []string{"no_tun = true", "tcp_whitelist = [\"35001\"]", "udp_whitelist = [\"0\"]", "127.0.0.1:35002"} {
		if !strings.Contains(text, field) {
			t.Fatal("missing restriction", field)
		}
	}
	if strings.Contains(text, "network_secret") || strings.Contains(text, "public.easytier.top") {
		t.Fatal("unexpected config")
	}
}

// Opt-in. The test binary must be beside the two official, unmodified helpers.
func TestEasyPublicBridge(t *testing.T) {
	if os.Getenv("USBLINK_TEST_PUBLIC_EASYTIER") != "1" {
		t.Skip("public network test is opt-in")
	}
	key := make([]byte, 32)
	rand.Read(key)
	ctx, cancel := context.WithTimeout(context.Background(), 55*time.Second)
	group := hex.EncodeToString(key)
	a, b := fixture(t, group, false), fixture(t, group, true)
	server, err := net.ListenTCP("tcp4", &net.TCPAddr{IP: net.ParseIP(alias(b.self[:]))})
	if err != nil {
		t.Fatal(err)
	}
	defer server.Close()
	b.usbTarget = server.Addr().(*net.TCPAddr).Port
	results := make(chan error, 2)
	for _, host := range []*bridge{a, b} {
		host.easy = true
		host.pending = map[endpoint]bool{}
		e := newEasy()
		host.remoteDial = e.dial
		cfg := config{Dir: t.TempDir(), Key: key, Engine: "easytier", Mobile: host.mobile}
		go func() { results <- host.runEasy(ctx, e, cfg) }()
	}
	defer func() {
		cancel()
		for i := 0; i < 2; i++ {
			select {
			case <-results:
			case <-time.After(4 * time.Second):
				t.Error("helper did not stop")
				return
			}
		}
	}()
	for len(a.view().Peers) != 1 || len(b.view().Peers) != 1 {
		select {
		case err := <-results:
			results <- err
			t.Fatalf("helper: %v", err)
		case <-ctx.Done():
			t.Fatalf("no authenticated peer, state %q %q", a.view().Backend, b.view().Backend)
		case <-time.After(250 * time.Millisecond):
		}
	}
	t.Logf("peer paths %s and %s", a.view().Peers[0].Path, b.view().Peers[0].Path)
	c, err := a.dial(endpoint{addr: easyIP(b.self)}, usb, 42711, &b.self)
	if err != nil {
		t.Fatal(err)
	}
	defer c.Close()
	end := time.Now().Add(18 * time.Second)
	c.SetDeadline(end)
	server.SetDeadline(end)
	remote, err := server.AcceptTCP()
	if err != nil {
		t.Fatal(err)
	}
	defer remote.Close()
	remote.SetDeadline(end)
	for _, pair := range [][2]net.Conn{{c, remote}, {remote, c}} {
		data, got := make([]byte, 65536), make([]byte, 65536)
		rand.Read(data)
		if _, err := pair[0].Write(data); err != nil {
			t.Fatal(err)
		}
		if _, err := io.ReadFull(pair[1], got); err != nil || !bytes.Equal(data, got) {
			t.Fatal("payload mismatch", err)
		}
	}
	t.Log("verified two authenticated peers, 64 KiB in each direction")
}
