package main

import (
	"os/exec"
	"syscall"
)

const vntProgram = "usblink-vnt.exe"

func configureHelper(cmd *exec.Cmd) {
	cmd.SysProcAttr = &syscall.SysProcAttr{HideWindow: true, CreationFlags: 0x08000000}
}
