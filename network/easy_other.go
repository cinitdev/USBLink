//go:build !android && !windows

package main

import (
	"errors"
	"os/exec"
)

func prepareEasy(cmd *exec.Cmd) error {
	return errors.New("EasyTier is packaged for Windows and Android only")
}
func easyProtected() bool { return false }
func releaseEasy()        {}
