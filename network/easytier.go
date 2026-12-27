package main

import (
	"context"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"net/netip"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strconv"
	"strings"
	"sync"
	"time"
)

var easyRelays = []string{"tcp://183.230.36.171:11010", "tcp://107.172.5.203:11010"}

const easyRPC = 15891
const easyProxy = 15892

type easyLink struct {
	sync.RWMutex
	proxy string
	ports map[string]uint16
}

func newEasy() *easyLink { return &easyLink{ports: map[string]uint16{}} }

// Only the 10/8 user-space network sees these addresses. No system route is installed.
func easyIP(id [32]byte) string {
	return fmt.Sprintf("10.%d.%d.%d", 1+id[0]%254, id[1], 1+id[2]%254)
}
func easyName(id [32]byte, port int) string {
	return fmt.Sprintf("ubl2-%x-%d", id[:8], port)
}

type easyPeer struct {
	Name     string `json:"hostname"`
	IP       string `json:"ipv4"`
	Cost     string `json:"cost"`
	Protocol string `json:"tunnel_proto"`
}

func (p easyPeer) port() uint16 {
	parts := strings.Split(p.Name, "-")
	if len(parts) != 3 || parts[0] != "ubl2" || len(parts[1]) != 16 {
		return 0
	}
	id, err := hex.DecodeString(parts[1])
	if err != nil {
		return 0
	}
	var key [32]byte
	copy(key[:], id)
	n, err := strconv.ParseUint(parts[2], 10, 16)
	if err != nil || n < 1024 || easyIP(key) != p.IP || p.Name != easyName(key, int(n)) {
		return 0
	}
	return uint16(n)
}

func (e *easyLink) dial(ctx context.Context, network, addr string) (net.Conn, error) {
	host, wire, err := net.SplitHostPort(addr)
	ip, parseErr := netip.ParseAddr(host)
	e.RLock()
	port := e.ports[host]
	proxy := e.proxy
	e.RUnlock()
	if err != nil || parseErr != nil || !ip.Is4() || port == 0 || wire != strconv.Itoa(wirePort) {
		return nil, errors.New("unknown EasyTier peer")
	}
	// SOCKS is the unmodified core's local entry to its user-space network.
	// Only request a discovered numeric endpoint, never DNS or a user-supplied service.
	c, err := (&net.Dialer{}).DialContext(ctx, "tcp4", proxy)
	if err != nil {
		return nil, err
	}
	ok := false
	defer func() {
		if !ok {
			c.Close()
		}
	}()
	if end, has := ctx.Deadline(); has {
		c.SetDeadline(end)
	}
	if _, err = c.Write([]byte{5, 1, 0}); err != nil {
		return nil, err
	}
	var buf [10]byte
	if _, err = io.ReadFull(c, buf[:2]); err != nil || buf[0] != 5 || buf[1] != 0 {
		return nil, errors.New("EasyTier handshake failed")
	}
	buf = [10]byte{5, 1, 0, 1}
	copy(buf[4:], ip.AsSlice())
	binary.BigEndian.PutUint16(buf[8:], port)
	if _, err = c.Write(buf[:]); err != nil {
		return nil, err
	}
	if _, err = io.ReadFull(c, buf[:]); err != nil || buf[0] != 5 || buf[1] != 0 || buf[3] != 1 {
		return nil, errors.New("EasyTier connection failed")
	}
	c.SetDeadline(time.Time{})
	ok = true
	return c, nil
}

func (b *bridge) observeEasy(e *easyLink, rows []easyPeer, self string) bool {
	local, online := false, false
	ports := make(map[string]uint16)
	paths := make(map[string]string)
	for _, p := range rows {
		if strings.EqualFold(p.Cost, "local") {
			if p.IP != easyIP(b.self) || p.Name != self {
				return false
			}
			local = true
			continue
		}
		if p.IP == "" && strings.EqualFold(p.Cost, "p2p") && p.Protocol != "" && p.Protocol != "-" {
			online = true
		}
		if p.IP == easyIP(b.self) {
			continue
		}
		port := p.port()
		if port == 0 {
			continue
		}
		if _, found := ports[p.IP]; found {
			ports[p.IP] = 0
			delete(paths, p.IP)
			continue
		}
		ports[p.IP] = port
		cost := strings.ToLower(p.Cost)
		switch {
		case cost == "p2p":
			paths[p.IP] = "internet"
		case strings.HasPrefix(cost, "relay(") || cost == "relay":
			paths[p.IP] = "internet-relay"
		default:
			paths[p.IP] = "unknown"
		}
	}
	if !local {
		return false
	}
	e.Lock()
	e.ports = ports
	e.Unlock()
	b.Lock()
	b.state.Address = easyIP(b.self)
	b.state.Backend = "Unavailable"
	if online || len(paths) > 0 {
		b.state.Backend = "Running"
	}
	b.paths = paths
	b.Unlock()
	for ip := range paths {
		b.probe(endpoint{addr: ip})
	}
	return true
}
func easyEnv() []string {
	var clean []string
	for _, entry := range os.Environ() {
		if !strings.HasPrefix(strings.ToUpper(entry), "ET_") {
			clean = append(clean, entry)
		}
	}
	return clean
}

func easyExecutable(name string) (string, error) {
	path, err := os.Executable()
	if err != nil {
		return "", err
	}
	if runtime.GOOS == "windows" {
		name += ".exe"
	}
	return filepath.Join(filepath.Dir(path), name), nil
}
func easyConfig(name, ip, group string, service, proxy int, relays []string) string {
	var text strings.Builder
	fmt.Fprintf(&text, `instance_name = "usblink"
hostname = "%s"
ipv4 = "%s/8"
dhcp = false
listeners = []
socks5_proxy = "socks5://127.0.0.1:%d"
tcp_whitelist = ["%d"]
udp_whitelist = ["0"]
`, name, ip, proxy, service)
	for _, relay := range relays {
		fmt.Fprintf(&text, "[[peer]]\nuri = %q\n", relay)
	}
	fmt.Fprintf(&text, `[flags]
no_tun = true
use_smoltcp = true
disable_upnp = true
relay_network_whitelist = "%s"
`, group)
	return text.String()
}

func (b *bridge) runEasy(ctx context.Context, e *easyLink, cfg config) error {
	core, err := easyExecutable("easytier-core")
	if err != nil {
		return err
	}
	cli, err := easyExecutable("easytier-cli")
	if err != nil {
		return err
	}
	addr := "127.0.0.1:0"
	ln, err := net.Listen("tcp4", addr)
	if err != nil {
		return err
	}
	defer ln.Close()
	rpcPort, socksPort, err := easyPorts()
	if err != nil {
		return err
	}
	service := ln.Addr().(*net.TCPAddr).Port
	e.Lock()
	e.proxy = address("127.0.0.1", socksPort)
	e.Unlock()
	rpc := address("127.0.0.1", rpcPort)
	name := easyName(b.self, service)
	group := "ubl2-" + hex.EncodeToString(derive(cfg.Key, "EasyTier discovery")[:12])
	secret := hex.EncodeToString(derive(cfg.Key, "EasyTier channel"))
	// No pairing secret in the command line, configuration, CLI output or logs.
	file := filepath.Join(cfg.Dir, "transport.toml")
	if err := os.WriteFile(file, []byte(easyConfig(name, easyIP(b.self), group, service, socksPort, easyRelays)), 0600); err != nil {
		return err
	}
	defer os.Remove(file)
	cmd := exec.Command(core, "-c", file, "--rpc-portal", rpc, "--rpc-portal-whitelist", "127.0.0.1/32", "--no-tun", "--no-listener")
	cmd.Dir = cfg.Dir
	cmd.Env = append(easyEnv(), "ET_NETWORK_NAME="+group, "ET_NETWORK_SECRET="+secret)
	configureHelper(cmd)
	runtime.LockOSThread()
	defer runtime.UnlockOSThread()
	if err := prepareEasy(cmd); err != nil {
		return err
	}
	defer releaseEasy()
	if err := cmd.Start(); err != nil {
		return err
	}
	exited := make(chan struct{})
	go func() { cmd.Wait(); close(exited) }()
	defer func() { cmd.Process.Kill(); <-exited }()
	go accept(ln, func(c net.Conn) { b.incoming(c, false) })
	started := time.Now()
	last := started
	for {
		delay := 4 * time.Second
		if time.Since(started) < 10*time.Second {
			delay = time.Second
		}
		select {
		case <-ctx.Done():
			return ctx.Err()
		case <-exited:
			return errors.New("EasyTier stopped")
		case <-time.After(delay):
		}
		if !easyProtected() {
			return errors.New("EasyTier local control protection unavailable")
		}
		queryCtx, cancel := context.WithTimeout(ctx, 2400*time.Millisecond)
		q := exec.CommandContext(queryCtx, cli, "-p", rpc, "-o", "json", "peer", "list")
		q.Env = easyEnv()
		configureHelper(q)
		data, err := q.Output()
		cancel()
		var peers []easyPeer
		if err == nil && json.Unmarshal(data, &peers) == nil && b.observeEasy(e, peers, name) {
			last = time.Now()
			continue
		}
		if time.Since(last) > 8*time.Second {
			b.Lock()
			b.state.Backend = "Unavailable"
			b.paths = map[string]string{}
			b.state.Address = ""
			b.Unlock()
			e.Lock()
			e.ports = map[string]uint16{}
			e.Unlock()
		}
	}
}
