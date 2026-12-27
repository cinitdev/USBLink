package main

import (
	"bytes"
	"context"
	"crypto/sha256"
	"crypto/tls"
	"encoding/binary"
	"encoding/hex"
	"errors"
	"io"
	"net"
	"net/netip"
	"sort"
	"strconv"
	"sync"
	"time"
	"unicode/utf8"
)

const (
	wirePort = 43243
	usbProxy = 43240 // usbipd-win already owns wildcard TCP 3240.
	presence = 3241
	usb      = 3240
	expiry   = 18 * time.Second
)

type endpoint struct {
	addr string
	lan  bool
	last time.Time
}
type latencySample struct {
	addr, path string
	at         time.Time
	elapsed    time.Duration
}
type peer struct {
	sessions       []*endpoint
	key            [32]byte
	name           string
	direct, remote endpoint
	listeners      []net.Listener
	lanSample      latencySample
	remoteSample   latencySample
}

func (p *peer) sampleFor(r endpoint) *latencySample {
	if r.lan {
		return &p.lanSample
	}
	return &p.remoteSample
}

func (p *peer) route(now time.Time) endpoint {
	if now.Sub(p.direct.last) < expiry {
		return p.direct
	}
	if now.Sub(p.remote.last) < expiry {
		return p.remote
	}
	return endpoint{}
}

type peerView struct {
	ID        string  `json:"id"`
	IP        string  `json:"ip"`
	Name      string  `json:"name"`
	Path      string  `json:"path"`
	LatencyMS float64 `json:"latencyMs,omitempty"`
}
type snapshot struct {
	IP      string `json:"ip"`
	Address string `json:"address"`

	Backend string     `json:"backend"`
	LAN     bool       `json:"lan"`
	Peers   []peerView `json:"peers"`
}
type bridge struct {
	sync.Mutex
	tls           *tls.Config
	self          [32]byte
	name          string
	mobile        bool
	peers         map[string]*peer
	pending       map[endpoint]bool
	paths         map[string]string
	easy          bool
	remoteDial    func(context.Context, string, string) (net.Conn, error)
	usbTarget     int
	presenceProxy int
	state         snapshot
	lanNets       []netip.Prefix
}

func (b *bridge) pathLocked(r endpoint) string {
	if r.lan {
		return "lan"
	}
	if path := b.paths[r.addr]; path != "" {
		return path
	}
	return "unknown"
}

func (b *bridge) view() snapshot {
	b.Lock()
	defer b.Unlock()
	now := time.Now()
	s := b.state
	s.IP = alias(b.self[:])
	s.Peers = []peerView{}
	for ip, p := range b.peers {
		r := p.route(now)
		// A newly discovered LAN path cannot move an existing TCP import.
		// Report the path used by the oldest still-live USB channel.
		if len(p.sessions) > 0 {
			r = *p.sessions[0]
		}
		if r.addr == "" {
			for _, l := range p.listeners {
				l.Close()
			}
			delete(b.peers, ip)
			continue
		}
		v := peerView{ID: hex.EncodeToString(p.key[:]), IP: ip, Name: p.name, Path: b.pathLocked(r)}
		// Sessions pin a route, not its latency. Incoming USB traffic must
		// neither refresh a sample nor borrow one from a different path.
		sample := p.sampleFor(r)
		if sample.addr == r.addr && sample.path == v.Path && now.Sub(sample.at) < 15*time.Second {
			v.LatencyMS = float64(sample.elapsed.Microseconds()) / 1000
		}
		s.Peers = append(s.Peers, v)
	}
	sort.Slice(s.Peers, func(i, j int) bool { return s.Peers[i].IP < s.Peers[j].IP })
	return s
}
func (b *bridge) register(k [32]byte, name string, r endpoint, sample *latencySample) bool {
	b.Lock()
	defer b.Unlock()
	ip := alias(k[:])
	if ip == alias(b.self[:]) || name == "" || !utf8.ValidString(name) {
		return false
	}
	p := b.peers[ip]
	if p == nil {
		p = &peer{key: k}
		ports := []int{b.presenceProxy}
		if !b.mobile {
			ports = append(ports, usbProxy)
		}
		for _, port := range ports {
			l, err := net.Listen("tcp4", address(ip, port))
			if err != nil {
				for _, open := range p.listeners {
					open.Close()
				}
				return false
			}
			p.listeners = append(p.listeners, l)
		}
		b.peers[ip] = p
		for _, l := range p.listeners {
			go accept(l, func(c net.Conn) { b.outgoing(c, p) })
		}
	}
	if p.key != k {
		return false
	}
	p.name = name
	if sample != nil && sample.path != "unknown" && sample.path == b.pathLocked(r) {
		*p.sampleFor(r) = *sample
	}
	r.last = time.Now()
	if r.lan {
		p.direct = r
	} else {
		p.remote = r
	}
	return true
}
func address(host string, port int) string { return net.JoinHostPort(host, strconv.Itoa(port)) }
func accept(l net.Listener, handle func(net.Conn)) {
	for {
		c, err := l.Accept()
		if err != nil {
			return
		}
		go func() { defer c.Close(); handle(c) }()
	}
}

// Bound only unauthenticated handshake work. An established USB import
// must not occupy a slot needed for discovery or another device.
var handshakes = make(chan struct{}, 64)

func (b *bridge) hello(c *tls.Conn, port, source int, sample *latencySample) ([32]byte, string, int, int, error) {
	var id [32]byte
	select {
	case handshakes <- struct{}{}:
		defer func() { <-handshakes }()
	default:
		return id, "", 0, 0, errors.New("handshake capacity busy")
	}
	// Time the existing TLS 1.3 client handshake across the actual tunnel.
	// Local proxy setup and the subsequent USBLink hello are not part of it.
	if sample != nil {
		sample.at = time.Now()
	}
	if err := c.Handshake(); err != nil {
		return id, "", 0, 0, err
	}
	if sample != nil {
		sample.elapsed = time.Since(sample.at)
	}
	st := c.ConnectionState()
	if st.NegotiatedProtocol != "usblink/2" || len(st.VerifiedChains) == 0 {
		return id, "", 0, 0, errors.New("pairing required")
	}
	id = sha256.Sum256(st.PeerCertificates[0].RawSubjectPublicKeyInfo)
	var buf [132]byte
	binary.BigEndian.PutUint16(buf[:], uint16(port))
	binary.BigEndian.PutUint16(buf[2:], uint16(source))
	copy(buf[4:], b.name)
	if _, err := c.Write(buf[:]); err != nil {
		return id, "", 0, 0, err
	}
	if _, err := io.ReadFull(c, buf[:]); err != nil {
		return id, "", 0, 0, err
	}
	return id, string(bytes.TrimRight(buf[4:], "\x00")), int(binary.BigEndian.Uint16(buf[:])), int(binary.BigEndian.Uint16(buf[2:])), nil
}
func (b *bridge) dial(r endpoint, port, source int, expected *[32]byte) (*tls.Conn, error) {
	ctx, cancel := context.WithTimeout(context.Background(), 4*time.Second)
	defer cancel()
	var raw net.Conn
	var err error
	if r.lan {
		local := b.onLink(r.addr)
		if local == "" {
			return nil, errors.New("not on link")
		}
		d := net.Dialer{LocalAddr: &net.TCPAddr{IP: net.ParseIP(local)}}
		raw, err = d.DialContext(ctx, "tcp4", address(r.addr, wirePort))
	} else {
		raw, err = b.remoteDial(ctx, "tcp", address(r.addr, wirePort))
	}
	if err != nil {
		return nil, err
	}
	raw.SetDeadline(time.Now().Add(4 * time.Second))
	c := tls.Client(raw, b.tls)
	var sample *latencySample
	if b.mobile && port == 0 {
		b.Lock()
		sample = &latencySample{addr: r.addr, path: b.pathLocked(r)}
		b.Unlock()
	}
	id, name, _, _, err := b.hello(c, port, source, sample)
	if err != nil || expected != nil && id != *expected || !b.register(id, name, r, sample) {
		raw.Close()
		return nil, errors.New("unconfirmed peer")
	}
	c.SetDeadline(time.Time{})
	return c, nil
}
func (b *bridge) probe(r endpoint) {
	b.Lock()
	if b.pending[r] {
		b.Unlock()
		return
	}
	b.pending[r] = true
	b.Unlock()
	go func() {
		defer func() { b.Lock(); delete(b.pending, r); b.Unlock() }()
		if c, err := b.dial(r, 0, 0, nil); err == nil {
			c.Close()
		}
	}()
}
func (b *bridge) track(key [32]byte, via endpoint) func() {
	b.Lock()
	p := b.peers[alias(key[:])]
	if p == nil || p.key != key {
		b.Unlock()
		return nil
	}
	p.sessions = append(p.sessions, &via)
	b.Unlock()
	return func() {
		b.Lock()
		defer b.Unlock()
		for i, r := range p.sessions {
			if r == &via {
				p.sessions = append(p.sessions[:i], p.sessions[i+1:]...)
				break
			}
		}
	}
}
func (b *bridge) outgoing(local net.Conn, p *peer) {
	src := local.RemoteAddr().(*net.TCPAddr)
	if !src.IP.IsLoopback() {
		return
	}
	b.Lock()
	r := p.route(time.Now())
	b.Unlock()
	if r.addr == "" {
		return
	}
	port := local.LocalAddr().(*net.TCPAddr).Port
	if port == usbProxy {
		port = usb
	} else {
		port = presence
	}
	remote, err := b.dial(r, port, src.Port, &p.key)
	if err != nil {
		return
	}
	defer remote.Close()
	if port == usb {
		untrack := b.track(p.key, r)
		if untrack == nil {
			return
		}
		defer untrack()
	}
	pipe(local, remote)
}
func (b *bridge) incoming(raw net.Conn, lan bool) {
	host, _, err := net.SplitHostPort(raw.RemoteAddr().String())
	if err != nil || lan && b.onLink(host) == "" {
		return
	}
	raw.SetDeadline(time.Now().Add(4 * time.Second))
	c := tls.Server(raw, b.tls)
	id, name, port, source, err := b.hello(c, 0, 0, nil)
	if err != nil || (port != 0 && port != presence && port != usb) {
		return
	}
	// EasyTier's no-TUN proxy connects from loopback. Recover the virtual
	// source from the authenticated peer key, never the proxy's address.
	if b.easy && !lan {
		host = easyIP(id)
	}
	via := endpoint{addr: host, lan: lan}
	if !b.register(id, name, via, nil) || port == 0 {
		return
	}
	if port == usb {
		untrack := b.track(id, via)
		if untrack == nil {
			return
		}
		defer untrack()
	}
	target := "127.0.0.1"
	if b.mobile {
		target = alias(b.self[:])
	}
	// The phone's signed transport probe needs the original usbip-win2
	// source port. Control requests use independent ephemeral sockets.
	if port != usb || !b.mobile {
		source = 0
	} else if source < 1024 {
		return
	}
	d := net.Dialer{LocalAddr: &net.TCPAddr{IP: net.ParseIP(alias(id[:])), Port: source}, Timeout: 2 * time.Second}
	if port == usb {
		port = b.usbTarget
	}
	local, err := d.Dial("tcp4", address(target, port))
	if err != nil {
		return
	}
	defer local.Close()
	c.SetDeadline(time.Time{})
	pipe(c, local)
}
func pipe(a, b net.Conn) {
	done := make(chan struct{}, 2)
	copyTo := func(dst, src net.Conn) {
		io.Copy(dst, src)
		if w, ok := dst.(interface{ CloseWrite() error }); ok {
			w.CloseWrite()
		}
		done <- struct{}{}
	}
	go copyTo(a, b)
	go copyTo(b, a)
	<-done
	// Let a final response drain without retaining a dead peer indefinitely.
	end := time.Now().Add(2 * time.Second)
	a.SetDeadline(end)
	b.SetDeadline(end)
	<-done
}
