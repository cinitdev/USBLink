package main

import (
	"crypto/hmac"
	"crypto/sha256"
	"encoding/binary"
	"net"
	"net/netip"
	"strings"
	"time"
)

const discovery = 43242

func (b *bridge) onLink(host string) string {
	addr, err := netip.ParseAddr(host)
	if err != nil || !addr.Is4() || !addr.IsPrivate() {
		return ""
	}
	b.Lock()
	defer b.Unlock()
	for _, p := range b.lanNets {
		if p.Contains(addr) && p.Addr() != addr {
			return p.Addr().String()
		}
	}
	return ""
}

func adapters(mobile bool) []netip.Prefix {
	var out []netip.Prefix
	interfaces, _ := net.Interfaces()
	for _, i := range interfaces {
		n := strings.ToLower(i.Name)
		if i.Flags&net.FlagUp == 0 || i.Flags&net.FlagLoopback != 0 || i.Flags&net.FlagBroadcast == 0 {
			continue
		}
		if mobile && !strings.HasPrefix(n, "wlan") && !strings.HasPrefix(n, "ap") && !strings.HasPrefix(n, "swlan") && !strings.HasPrefix(n, "eth") && !strings.HasPrefix(n, "softap") {
			continue
		}
		if strings.Contains(n, "vpn") || strings.Contains(n, "vethernet") || strings.Contains(n, "virtual") || strings.Contains(n, "tailscale") || strings.Contains(n, "easytier") {
			continue
		}
		addrs, _ := i.Addrs()
		for _, a := range addrs {
			p, err := netip.ParsePrefix(a.String())
			if err == nil && p.Addr().Is4() && p.Addr().IsPrivate() && p.Bits() >= 8 && p.Bits() <= 30 {
				out = append(out, p)
			}
		}
	}
	return out
}

func advertisement(key []byte, when int64) []byte {
	var data [8]byte
	binary.BigEndian.PutUint64(data[:], uint64(when))
	mac := hmac.New(sha256.New, key)
	mac.Write(data[:])
	return mac.Sum(data[:])
}
func validAdvertisement(key, data []byte, now int64) bool {
	if len(data) != 40 {
		return false
	}
	when := int64(binary.BigEndian.Uint64(data[:8]))
	return when >= now-90 && when <= now+90 && hmac.Equal(data, advertisement(key, when))
}
func (b *bridge) receive(sock *net.UDPConn, key []byte) {
	var buf [128]byte
	for {
		n, src, err := sock.ReadFromUDP(buf[:])
		if err != nil {
			return
		}
		if !validAdvertisement(key, buf[:n], time.Now().Unix()) {
			continue
		}
		host := src.IP.String()
		if b.onLink(host) != "" {
			b.probe(endpoint{addr: host, lan: true})
		}
	}
}
func (b *bridge) discover(key []byte) {
	listeners := map[string]net.Listener{}
	var sock *net.UDPConn
	for {
		if sock == nil {
			sock, _ = net.ListenUDP("udp4", &net.UDPAddr{Port: discovery})
			if sock != nil {
				go b.receive(sock, key)
			}
		}
		nets := adapters(b.mobile)
		b.Lock()
		b.lanNets = nets
		b.Unlock()
		keep := map[string]bool{}
		for _, p := range nets {
			host := p.Addr().String()
			keep[host] = true
			if listeners[host] == nil {
				l, err := net.Listen("tcp4", address(host, wirePort))
				if err != nil {
					continue
				}
				listeners[host] = l
				go accept(l, func(c net.Conn) { b.incoming(c, true) })
			}
			ip := p.Addr().As4()
			dst := binary.BigEndian.Uint32(ip[:]) | (^uint32(0) >> p.Bits())
			var broadcast [4]byte
			binary.BigEndian.PutUint32(broadcast[:], dst)
			conn, err := net.DialUDP("udp4", &net.UDPAddr{IP: ip[:]}, &net.UDPAddr{IP: broadcast[:], Port: discovery})
			if err == nil {
				conn.Write(advertisement(key, time.Now().Unix()))
				conn.Close()
			}
		}
		for host, l := range listeners {
			if !keep[host] {
				l.Close()
				delete(listeners, host)
			}
		}
		b.Lock()
		b.state.LAN = sock != nil && len(listeners) > 0
		b.Unlock()
		time.Sleep(4 * time.Second)
	}
}
