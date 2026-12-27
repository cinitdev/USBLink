package main

import (
	"golang.org/x/sys/windows"
	"os/exec"
	"unsafe"
)

// Keep a non-inheritable handle in the bridge. When Windows terminates the
// bridge or an upgrade closes it, the linked core cannot remain online.
func prepareEasy(cmd *exec.Cmd) error {
	job, err := windows.CreateJobObject(nil, nil)
	if err != nil {
		return err
	}
	var info windows.JOBOBJECT_EXTENDED_LIMIT_INFORMATION
	info.BasicLimitInformation.LimitFlags = windows.JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
	if _, err = windows.SetInformationJobObject(job, windows.JobObjectExtendedLimitInformation, uintptr(unsafe.Pointer(&info)), uint32(unsafe.Sizeof(info))); err == nil {
		err = windows.AssignProcessToJobObject(job, windows.CurrentProcess())
	}
	if err != nil {
		windows.CloseHandle(job)
	}
	return err
}
func easyProtected() bool { return true }
func releaseEasy()        {} // The OS closes the job handle as the bridge exits.
