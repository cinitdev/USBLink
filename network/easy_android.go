package main

import (
	"context"
	"errors"
	"net"
	"os/exec"
	"syscall"
	"time"
)

func easyPorts() (int, int, error) {
	// Reject an already-bound port before installing local ownership restrictions.
	for _, port := range []int{easyRPC, easyProxy} {
		ln, err := net.Listen("tcp4", address("127.0.0.1", port))
		if err != nil {
			return 0, 0, err
		}
		ln.Close()
	}
	return easyRPC, easyProxy, nil
}
func easyRule(action string) bool {
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	args := []string{"-w", "2", action, "OUTPUT"}
	if action == "-I" {
		args = append(args, "1")
	}
	args = append(args, "-d", "127.0.0.1/32", "-p", "tcp", "--dport", "15891:15892", "-m", "owner", "!", "--uid-owner", "0", "-m", "comment", "--comment", "usblink-easy-local", "-j", "REJECT")
	return exec.CommandContext(ctx, "/system/bin/iptables", args...).Run() == nil
}
func easyProtected() bool { return easyRule("-C") }
func releaseEasy()        { easyRule("-D") }
func prepareEasy(cmd *exec.Cmd) error {
	cmd.SysProcAttr = &syscall.SysProcAttr{Pdeathsig: syscall.SIGKILL}
	if !easyProtected() && (!easyRule("-I") || !easyProtected()) {
		releaseEasy()
		return errors.New("local network protection unavailable")
	}
	return nil
}
