package main

import (
	"bufio"
	"context"
	"crypto/rand"
	"crypto/subtle"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"errors"
	"io"
	"net"
	"net/netip"
	"os"
	"os/exec"
	"path/filepath"
	"sync"
	"time"
)

// The helper's only TCP destination is this ephemeral loopback listener.
// A private ticket binds stream handoffs to this process and pairing generation.
// Every stream must still complete the normal USBLink mutual TLS handshake.
type vntLink struct {
	sync.Mutex
	ticket   [32]byte
	next     uint64
	pending  map[uint64]handoff
	commands chan dialRequest
	done     chan struct{}
}
type dialRequest struct {
	ID uint64 `json:"id"`
	IP string `json:"ip"`
}
type handoff struct {
	ip string
	ch chan net.Conn
}
type vntStatus struct {
	Online bool              `json:"online"`
	IP     string            `json:"ip"`
	Peers  map[string]string `json:"peers"`
}
type peerConn struct {
	net.Conn
	addr *net.TCPAddr
}

func (c *peerConn) RemoteAddr() net.Addr { return c.addr }
func newVntLink() *vntLink {
	v := &vntLink{pending: map[uint64]handoff{}, commands: make(chan dialRequest, 128), done: make(chan struct{})}
	rand.Read(v.ticket[:])
	return v
}
func (v *vntLink) dial(ctx context.Context, network, addr string) (net.Conn, error) {
	host, _, err := net.SplitHostPort(addr)
	if err != nil {
		return nil, err
	}
	reply := make(chan net.Conn)
	v.Lock()
	v.next++
	id := v.next
	v.pending[id] = handoff{host, reply}
	v.Unlock()
	defer func() { v.Lock(); delete(v.pending, id); v.Unlock() }()
	select {
	case v.commands <- dialRequest{id, host}:
	case <-ctx.Done():
		return nil, ctx.Err()
	case <-v.done:
		return nil, net.ErrClosed
	}
	select {
	case conn := <-reply:
		return conn, nil
	case <-ctx.Done():
		return nil, ctx.Err()
	case <-v.done:
		return nil, net.ErrClosed
	}
}
func (v *vntLink) receive(c net.Conn, b *bridge) {
	defer func() {
		if c != nil {
			c.Close()
		}
	}()
	c.SetReadDeadline(time.Now().Add(2 * time.Second))
	var header [44]byte
	if _, err := io.ReadFull(c, header[:]); err != nil || subtle.ConstantTimeCompare(header[:32], v.ticket[:]) != 1 {
		return
	}
	ip := netip.AddrFrom4([4]byte(header[32:36]))
	id := binary.BigEndian.Uint64(header[36:])
	c.SetReadDeadline(time.Time{})
	wrapped := &peerConn{c, &net.TCPAddr{IP: net.IP(ip.AsSlice()), Port: wirePort}}
	if id == 0 {
		b.incoming(wrapped, false)
		return
	}
	v.Lock()
	pending, ok := v.pending[id]
	v.Unlock()
	if !ok || pending.ip != ip.String() {
		return
	}
	select {
	case pending.ch <- wrapped:
		c = nil
	case <-v.done:
	case <-time.After(time.Second):
	}
}

func (b *bridge) observeVnt(s vntStatus, probe bool) {
	paths := map[string]string{}
	for ip, path := range s.Peers {
		addr, err := netip.ParseAddr(ip)
		if err == nil && addr.Is4() && ip != s.IP && (path == "internet" || path == "internet-relay") {
			paths[ip] = path
		}
	}
	b.Lock()
	b.paths = paths
	b.state.Backend = "Unavailable"
	b.state.Address = s.IP
	if s.Online && s.IP != "" {
		b.state.Backend = "Running"
	}
	b.Unlock()
	if probe {
		for host := range paths {
			b.probe(endpoint{addr: host})
		}
	}
}

func (b *bridge) runVnt(ctx context.Context, v *vntLink, key []byte, relayOnly bool) error {
	defer close(v.done)
	path, err := os.Executable()
	if err != nil {
		return err
	}
	cmd := exec.Command(filepath.Join(filepath.Dir(path), vntProgram))
	configureHelper(cmd)
	listener, err := net.Listen("tcp4", "127.0.0.1:0")
	if err != nil {
		return err
	}
	defer listener.Close()
	input, err := cmd.StdinPipe()
	if err != nil {
		return err
	}
	defer input.Close()
	output, err := cmd.StdoutPipe()
	if err != nil {
		return err
	}
	defer output.Close()
	if err = cmd.Start(); err != nil {
		return err
	}
	defer func() { input.Close(); cmd.Process.Kill(); cmd.Wait() }()
	enc := json.NewEncoder(input)
	if err = enc.Encode(map[string]any{
		"port": listener.Addr().(*net.TCPAddr).Port, "ticket": hex.EncodeToString(v.ticket[:]),
		"node":     hex.EncodeToString(b.self[:16]),
		"group":    hex.EncodeToString(derive(key, "VNT discovery")[:16]),
		"password": hex.EncodeToString(derive(key, "VNT channel")),
		"relay":    relayOnly,
	}); err != nil {
		return err
	}
	go func() {
		for {
			c, err := listener.Accept()
			if err != nil {
				return
			}
			go v.receive(c, b)
		}
	}()
	go func() {
		for {
			select {
			case <-v.done:
				return
			case cmd := <-v.commands:
				if enc.Encode(cmd) != nil {
					return
				}
			}
		}
	}()
	reports := make(chan vntStatus, 1)
	go func() {
		defer close(reports)
		stream := bufio.NewScanner(output)
		stream.Buffer(make([]byte, 4096), 4<<20)
		for stream.Scan() {
			var report vntStatus
			if json.Unmarshal(stream.Bytes(), &report) != nil {
				return
			}
			select {
			case reports <- report:
			case <-v.done:
				return
			}
		}
	}()
	watchdog := time.NewTimer(12 * time.Second)
	defer watchdog.Stop()
	var last time.Time
	for {
		select {
		case <-ctx.Done():
			return ctx.Err()
		case report, ok := <-reports:
			if !ok {
				return errors.New("VNT process ended")
			}
			watchdog.Reset(8 * time.Second)
			probe := time.Since(last) >= 5*time.Second
			if probe && len(report.Peers) > 0 {
				last = time.Now()
			}
			b.observeVnt(report, probe)
		case <-watchdog.C:
			b.observeVnt(vntStatus{}, false)
			last = time.Time{}
		}
	}
}
