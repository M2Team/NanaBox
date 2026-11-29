// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
//go:build windows

package main

import (
	"github.com/Microsoft/go-winio"
	"github.com/hugelgupf/p9/p9"
	"golang.org/x/sys/windows"
	"net"
	"os"
	"syscall"
	"time"
)

func terminationSignals() []os.Signal { return []os.Signal{os.Interrupt} }
func extraOpenFlags() int             { return 0 }
func accessTime(fi os.FileInfo) time.Time {
	if s, ok := fi.Sys().(*syscall.Win32FileAttributeData); ok {
		return time.Unix(0, s.LastAccessTime.Nanoseconds())
	}
	return fi.ModTime()
}
func platformAttributes(fi os.FileInfo) p9.Attr {
	out := p9.Attr{NLink: 1, Blocks: uint64((fi.Size() + 511) / 512)}
	apply := func(t time.Time) (uint64, uint64) {
		if t.Unix() < 0 {
			return 0, 0
		}
		return uint64(t.Unix()), uint64(t.Nanosecond())
	}
	out.MTimeSeconds, out.MTimeNanoSeconds = apply(fi.ModTime())
	out.CTimeSeconds, out.CTimeNanoSeconds = out.MTimeSeconds, out.MTimeNanoSeconds
	out.ATimeSeconds, out.ATimeNanoSeconds = apply(accessTime(fi))
	return out
}
func filesystemStats(root *os.Root) (p9.FSStat, error) {
	name, err := windows.UTF16PtrFromString(root.Name())
	if err != nil {
		return p9.FSStat{}, err
	}
	var available, total, free uint64
	if err = windows.GetDiskFreeSpaceEx(name, &available, &total, &free); err != nil {
		return p9.FSStat{}, err
	}
	return p9.FSStat{BlockSize: 4096, Blocks: total / 4096, BlocksFree: free / 4096, BlocksAvailable: available / 4096, NameLength: 255}, nil
}
func guestRoots(writable bool) (map[string]*export, error) {
	roots := make(map[string]*export)
	// Probe only drive roots reported by Windows, not arbitrary UNC endpoints.
	bits, err := windows.GetLogicalDrives()
	if err != nil {
		return nil, err
	}
	for i := 0; i < 26; i++ {
		if bits&(1<<i) == 0 {
			continue
		}
		name := string(rune('A' + i))
		e, err := newExport(name+":\\", writable)
		if err == nil {
			roots[name] = e
		}
	}
	if len(roots) == 0 {
		return nil, os.ErrNotExist
	}
	return roots, nil
}
func parentListener(port uint32) (net.Listener, error) {
	return winio.ListenHvsock(&winio.HvsockAddr{VMID: winio.HvsockGUIDParent(), ServiceID: winio.VsockServiceID(port)})
}

// Binding to the Parent partition restricts the listener in the kernel.
func parentPeer(c net.Conn) bool { return c.RemoteAddr().Network() == "hvsock" }
