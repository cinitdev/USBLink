package main

import (
	"context"
	"crypto/sha256"
	"crypto/x509"
	"encoding/json"
	"io"
	"net"
	"testing"
	"time"
)

func fixture(t *testing.T, group string, mobile bool) *bridge {
	t.Helper()
	key := sha256.Sum256([]byte(group))
	cfg, err := credentials(t.TempDir(), key[:])
	if err != nil {
		t.Fatal(err)
	}
	leaf, err := x509.ParseCertificate(cfg.Certificates[0].Certificate[0])
	if err != nil {
		t.Fatal(err)
	}
	// An installed USBLink 0.3.x can already own wildcard 3241 on the host.
	// Isolate the fixture's local listener, retaining the production wire port.
	b := &bridge{name: "USBLink test", mobile: mobile, tls: cfg, presenceProxy: 0, self: sha256.Sum256(leaf.RawSubjectPublicKeyInfo), peers: map[string]*peer{}, pending: map[endpoint]bool{}}
	t.Cleanup(func() {
		b.Lock()
		defer b.Unlock()
		for _, p := range b.peers {
			for _, l := range p.listeners {
				l.Close()
			}
		}
	})
	return b
}
func (b *bridge) serveFixture(t *testing.T) func(context.Context, string, string) (net.Conn, error) {
	t.Helper()
	ln, err := net.Listen("tcp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { ln.Close() })
	go accept(ln, func(c net.Conn) { b.incoming(c, false) })
	return func(ctx context.Context, _, _ string) (net.Conn, error) {
		return (&net.Dialer{}).DialContext(ctx, "tcp4", ln.Addr().String())
	}
}

func TestEncryptedUSBChannel(t *testing.T) {
	client, phone := fixture(t, "paired", false), fixture(t, "paired", true)
	client.remoteDial = phone.serveFixture(t)
	phone.remoteDial = client.serveFixture(t)
	probe, err := client.dial(endpoint{addr: "127.0.0.1"}, 0, 0, nil)
	if err != nil {
		t.Fatal(err)
	}
	probe.Close()
	addr := alias(phone.self[:])
	// The host's usbipd-win may own wildcard 3240. Use an isolated fake
	// phone backend while retaining the real wire port and source tuple.
	ln, err := net.ListenTCP("tcp4", &net.TCPAddr{IP: net.ParseIP(addr)})
	if err != nil {
		t.Fatal(err)
	}
	defer ln.Close()
	phone.usbTarget = ln.Addr().(*net.TCPAddr).Port
	ln.SetDeadline(time.Now().Add(5 * time.Second))
	conn, err := net.DialTimeout("tcp4", address(addr, usbProxy), time.Second)
	if err != nil {
		t.Fatal(err)
	}
	defer conn.Close()
	conn.SetDeadline(time.Now().Add(5 * time.Second))
	conn.Write([]byte("request"))
	remote, err := ln.AcceptTCP()
	if err != nil {
		t.Fatal(err)
	}
	defer remote.Close()
	remote.SetDeadline(time.Now().Add(5 * time.Second))
	if remote.RemoteAddr().(*net.TCPAddr).IP.String() != alias(client.self[:]) ||
		remote.RemoteAddr().(*net.TCPAddr).Port != conn.LocalAddr().(*net.TCPAddr).Port {
		t.Fatal("lost USB endpoint identity")
	}
	buf := make([]byte, 7)
	if _, err = io.ReadFull(remote, buf); err != nil || string(buf) != "request" {
		t.Fatal("request", err)
	}
	remote.Write([]byte("success"))
	if _, err = io.ReadFull(conn, buf); err != nil || string(buf) != "success" {
		t.Fatal("reply", err)
	}
}

func TestUnpairedPeerAndReplay(t *testing.T) {
	a, b := fixture(t, "one", true), fixture(t, "two", false)
	a.remoteDial = b.serveFixture(t)
	if c, err := a.dial(endpoint{addr: "127.0.0.1"}, 0, 0, nil); err == nil {
		c.Close()
		t.Fatal("unpaired peer accepted")
	}
	if len(b.view().Peers) != 0 {
		t.Fatal("unpaired device listed")
	}
	key := []byte("test")
	msg := advertisement(key, 150)
	if !validAdvertisement(key, msg, 151) || validAdvertisement(key, msg, 600) || validAdvertisement([]byte("other"), msg, 151) {
		t.Fatal("invalid LAN discovery freshness/authentication")
	}
}

func TestLANFirstKeepsAnExistingSession(t *testing.T) {
	b := fixture(t, "paired", false)
	peer := fixture(t, "paired", true)
	old := endpoint{addr: "100.66.1.2", last: time.Now()}
	b.paths = map[string]string{old.addr: "internet-relay"}
	if !b.register(peer.self, "phone", old, nil) {
		t.Fatal("no remote")
	}
	release := b.track(peer.self, old)
	if !b.register(peer.self, "phone", endpoint{addr: "192.168.11.2", lan: true}, nil) {
		t.Fatal("no local")
	}
	if got := b.view().Peers; len(got) != 1 || got[0].Path != "internet-relay" {
		t.Fatal("changed an active transport")
	}
	release()
	if got := b.view().Peers; len(got) != 1 || got[0].Path != "lan" {
		t.Fatal("new connections must prefer LAN")
	}
}

func TestMobileProbeLatency(t *testing.T) {
	phone, pc := fixture(t, "paired", true), fixture(t, "paired", false)
	phone.remoteDial = pc.serveFixture(t)
	remote := endpoint{addr: "10.26.0.3"}
	phone.paths = map[string]string{remote.addr: "internet-relay"}
	probe, err := phone.dial(remote, 0, 0, nil)
	if err != nil {
		t.Fatal(err)
	}
	probe.Close()
	latency := func() float64 {
		t.Helper()
		data, err := json.Marshal(phone.view().Peers)
		var peers []struct {
			Latency float64 `json:"latencyMs"`
		}
		if err != nil || json.Unmarshal(data, &peers) != nil || len(peers) != 1 {
			t.Fatalf("invalid peer snapshot: %s", data)
		}
		return peers[0].Latency
	}
	ms := latency()
	if ms <= 0 {
		t.Fatal("authenticated probe has no latency")
	}
	release := phone.track(pc.self, remote)
	lan := endpoint{addr: "192.168.0.3", lan: true}
	phone.register(pc.self, "pc", lan, &latencySample{addr: lan.addr, path: "lan", at: time.Now(), elapsed: 1250 * time.Microsecond})
	if latency() != ms {
		t.Fatal("LAN discovery replaced active relay latency")
	}
	phone.paths[remote.addr] = "internet"
	if latency() != 0 {
		t.Fatal("stale relay measurement on direct route")
	}
	release()
	if latency() != 1.25 {
		t.Fatal("LAN measurement not selected")
	}
	phone.peers[alias(pc.self[:])].lanSample.at = time.Now().Add(-time.Minute)
	phone.register(pc.self, "pc", lan, nil)
	if latency() != 0 {
		t.Fatal("ordinary traffic revived expired measurement")
	}
}
