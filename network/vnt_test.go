package main

import (
	"context"
	"encoding/binary"
	"io"
	"net"
	"testing"
	"time"
)

func TestVntHandoffBindsRequestAndPeer(t *testing.T) {
	b := fixture(t, "pair", true)
	v := newVntLink()
	defer close(v.done)
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	result := make(chan net.Conn, 1)
	go func() {
		c, _ := v.dial(ctx, "tcp", "10.26.0.3:43243")
		result <- c
	}()
	cmd := <-v.commands
	if cmd.IP != "10.26.0.3" || cmd.ID == 0 {
		t.Fatal("invalid dial")
	}
	issue := func(peer byte, valid bool) net.Conn {
		app, core := net.Pipe()
		go v.receive(app, b)
		var header [44]byte
		if valid {
			copy(header[:32], v.ticket[:])
		}
		copy(header[32:36], []byte{10, 26, 0, peer})
		binary.BigEndian.PutUint64(header[36:], cmd.ID)
		core.SetDeadline(time.Now().Add(time.Second))
		if _, err := core.Write(header[:]); err != nil {
			t.Fatal(err)
		}
		return core
	}
	for _, c := range []net.Conn{issue(3, false), issue(4, true)} {
		if _, err := c.Read(make([]byte, 1)); err != io.EOF {
			t.Fatalf("invalid handoff was not closed: %v", err)
		}
		c.Close()
	}
	core := issue(3, true)
	defer core.Close()
	accepted := <-result
	if accepted == nil || accepted.RemoteAddr().String() != "10.26.0.3:43243" {
		t.Fatal("missing verified peer")
	}
	accepted.Close()
}
func TestVntDiscoveryRequiresPairing(t *testing.T) {
	b := fixture(t, "local", true)
	peer := fixture(t, "other", false)
	b.observeVnt(vntStatus{Online: true, IP: "10.26.0.2", Peers: map[string]string{"10.26.0.3": "internet-relay"}}, false)
	if len(b.view().Peers) != 0 {
		t.Fatal("unverified node shown as paired")
	}
	b.remoteDial = peer.serveFixture(t)
	if c, err := b.dial(endpoint{addr: "10.26.0.3"}, 0, 0, nil); err == nil {
		c.Close()
		t.Fatal("accepted wrong pairing")
	}
	if len(b.view().Peers) != 0 {
		t.Fatal("failed authentication published a device")
	}
}
