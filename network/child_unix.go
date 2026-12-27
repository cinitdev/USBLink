//go:build !windows

package main

import "os/exec"

const vntProgram = "usblink-vnt"

func configureHelper(cmd *exec.Cmd) {}
