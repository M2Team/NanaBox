// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
//go:build linux

package main

import (
	"github.com/hugelgupf/p9/p9"
	"github.com/mdlayher/vsock"
	"golang.org/x/sys/unix"
	"net"
	"os"
	"syscall"
	"time"
)

func terminationSignals() []os.Signal { return []os.Signal{os.Interrupt, syscall.SIGTERM} }
func extraOpenFlags() int             { return syscall.O_NONBLOCK }
func accessTime(fi os.FileInfo) time.Time {
	if s, ok := fi.Sys().(*syscall.Stat_t); ok {
		return time.Unix(s.Atim.Sec, s.Atim.Nsec)
	}
	return fi.ModTime()
}
func platformAttributes(fi os.FileInfo) p9.Attr {
	out := p9.Attr{NLink: 1}
	if s, ok := fi.Sys().(*syscall.Stat_t); ok {
		out.UID = p9.UID(s.Uid)
		out.GID = p9.GID(s.Gid)
		out.NLink = p9.NLink(s.Nlink)
		out.Blocks = uint64(s.Blocks)
		if s.Atim.Sec >= 0 {
			out.ATimeSeconds = uint64(s.Atim.Sec)
			out.ATimeNanoSeconds = uint64(s.Atim.Nsec)
		}
		if s.Mtim.Sec >= 0 {
			out.MTimeSeconds = uint64(s.Mtim.Sec)
			out.MTimeNanoSeconds = uint64(s.Mtim.Nsec)
		}
		if s.Ctim.Sec >= 0 {
			out.CTimeSeconds = uint64(s.Ctim.Sec)
			out.CTimeNanoSeconds = uint64(s.Ctim.Nsec)
		}
	}
	return out
}
func filesystemStats(root *os.Root) (p9.FSStat, error) {
	f, err := root.Open(".")
	if err != nil {
		return p9.FSStat{}, err
	}
	defer f.Close()
	var s unix.Statfs_t
	if err = unix.Fstatfs(int(f.Fd()), &s); err != nil {
		return p9.FSStat{}, err
	}
	return p9.FSStat{Type: uint32(s.Type), BlockSize: uint32(s.Bsize), Blocks: s.Blocks, BlocksFree: s.Bfree, BlocksAvailable: s.Bavail, Files: s.Files, FilesFree: s.Ffree, NameLength: uint32(s.Namelen)}, nil
}
func guestRoots(writable bool) (map[string]*export, error) {
	e, err := newExport("/", writable)
	if err != nil {
		return nil, err
	}
	return map[string]*export{"": e}, nil
}
func parentListener(port uint32) (net.Listener, error) { return vsock.Listen(port, nil) }
func parentPeer(c net.Conn) bool {
	a, ok := c.RemoteAddr().(*vsock.Addr)
	return ok && a.ContextID == vsock.Host
}
