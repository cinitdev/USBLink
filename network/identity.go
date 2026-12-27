package main

import (
	"crypto/ed25519"
	"crypto/hmac"
	"crypto/rand"
	"crypto/sha256"
	"crypto/tls"
	"crypto/x509"
	"crypto/x509/pkix"
	"errors"
	"math/big"
	"net"
	"os"
	"path/filepath"
	"time"
)

const serverName = "bridge.usblink.invalid"

func derive(key []byte, label string) []byte {
	m := hmac.New(sha256.New, key)
	m.Write([]byte("USBLink network v2\x00" + label))
	return m.Sum(nil)
}

func deviceKey(dir string) (ed25519.PrivateKey, error) {
	path := filepath.Join(dir, "bridge.key")
	seed, err := os.ReadFile(path)
	if os.IsNotExist(err) {
		seed = make([]byte, ed25519.SeedSize)
		if _, err = rand.Read(seed); err != nil {
			return nil, err
		}
		if err = os.WriteFile(path+".new", seed, 0600); err != nil {
			return nil, err
		}
		if err = os.Rename(path+".new", path); err != nil {
			return nil, err
		}
	} else if err != nil {
		return nil, err
	}
	if len(seed) != ed25519.SeedSize {
		return nil, errors.New("invalid node identity")
	}
	return ed25519.NewKeyFromSeed(seed), nil
}

// Each paired group has its own trust root. The per-device key is independent
// of the pairing code and of the Windows approval key checked by Android.
func credentials(dir string, group []byte) (*tls.Config, error) {
	if len(group) != 32 {
		return nil, errors.New("invalid pairing")
	}
	key, err := deviceKey(dir)
	if err != nil {
		return nil, err
	}
	issuer := ed25519.NewKeyFromSeed(derive(group, "pairing CA"))
	root := &x509.Certificate{SerialNumber: big.NewInt(1), Subject: pkix.Name{CommonName: "USBLink pairing"},
		NotBefore: time.Date(2020, 1, 1, 0, 0, 0, 0, time.UTC), NotAfter: time.Date(2120, 1, 1, 0, 0, 0, 0, time.UTC),
		IsCA: true, BasicConstraintsValid: true, KeyUsage: x509.KeyUsageCertSign}
	der, err := x509.CreateCertificate(rand.Reader, root, root, issuer.Public(), issuer)
	if err != nil {
		return nil, err
	}
	ca, err := x509.ParseCertificate(der)
	if err != nil {
		return nil, err
	}
	pool := x509.NewCertPool()
	pool.AddCert(ca)
	hash := sha256.Sum256(key.Public().(ed25519.PublicKey))
	node := &x509.Certificate{SerialNumber: new(big.Int).SetBytes(hash[:16]), DNSNames: []string{serverName},
		NotBefore: root.NotBefore, NotAfter: root.NotAfter, KeyUsage: x509.KeyUsageDigitalSignature,
		ExtKeyUsage: []x509.ExtKeyUsage{x509.ExtKeyUsageServerAuth, x509.ExtKeyUsageClientAuth}}
	leaf, err := x509.CreateCertificate(rand.Reader, node, ca, key.Public(), issuer)
	if err != nil {
		return nil, err
	}
	return &tls.Config{MinVersion: tls.VersionTLS13, RootCAs: pool, ClientCAs: pool, ServerName: serverName,
		ClientAuth: tls.RequireAndVerifyClientCert, Certificates: []tls.Certificate{{Certificate: [][]byte{leaf}, PrivateKey: key}},
		NextProtos: []string{"usblink/2"}}, nil
}

// A stable, loopback-only endpoint for usbip-win2. Never use it as proof
// of ownership. The full certificate identity is checked on every channel.
func alias(key []byte) string {
	return net.IPv4(127, 32+key[0]%192, key[1], key[2]).String()
}
