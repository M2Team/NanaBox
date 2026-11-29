// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
package main

import (
	"context"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"github.com/hugelgupf/p9/p9"
	"net"
	"os"
	"os/signal"
	"sort"
	"sync"
	"time"
)

const filesystemPort = 27458

func sortEntries(entries p9.Dirents) {
	sort.Slice(entries, func(i, j int) bool { return entries[i].Name < entries[j].Name })
}
func synthetic(children map[string]*node) *node {
	return &node{children: children, qid: p9.QID{Type: p9.TypeDir, Path: nextIdentity.Add(1)}}
}
func makeAttacher(roots map[string]*export) *attacher {
	children := make(map[string]*node)
	for name, e := range roots {
		children[name] = &node{owner: e, name: "."}
	}
	var root *node
	if e, ok := children[""]; ok && len(children) == 1 {
		root = e
	} else {
		root = synthetic(children)
	}
	// p9.Attach aname "root" walks this explicit synthetic export name.
	return &attacher{root: synthetic(map[string]*node{"root": root})}
}
func run(ctx context.Context, root string, allRoots, writable bool, testTCP string, ready func()) error {
	var roots map[string]*export
	var err error
	if allRoots {
		roots, err = guestRoots(writable)
	} else {
		var e *export
		e, err = newExport(root, writable)
		if err == nil {
			roots = map[string]*export{"": e}
		}
	}
	if err != nil {
		return err
	}
	defer func() {
		for _, e := range roots {
			e.root.Close()
		}
	}()
	var listener net.Listener
	if testTCP != "" {
		host, _, e := net.SplitHostPort(testTCP)
		if e != nil || net.ParseIP(host) == nil || !net.ParseIP(host).IsLoopback() {
			return errors.New("test TCP listener must use a literal loopback address")
		}
		listener, err = net.Listen("tcp", testTCP)
	} else {
		listener, err = parentListener(filesystemPort)
	}
	if err != nil {
		return err
	}
	defer listener.Close()
	conns := make(map[net.Conn]struct{})
	var mu sync.Mutex
	var done sync.WaitGroup
	stop := make(chan struct{})
	defer close(stop)
	go func() {
		select {
		case <-ctx.Done():
			listener.Close()
			mu.Lock()
			for c := range conns {
				c.Close()
			}
			mu.Unlock()
		case <-stop:
		}
	}()
	if ready != nil {
		ready()
	}
	if testTCP != "" {
		_ = json.NewEncoder(os.Stdout).Encode(map[string]any{"Address": listener.Addr().String(), "ReadOnly": !writable, "Protocol": "9P2000.L"})
	} else {
		// Emit readiness only after binding succeeds, without logging guest
		// root paths, filenames or credentials. A forked PID is not readiness.
		_ = json.NewEncoder(os.Stdout).Encode(map[string]any{"GuestFilesystem": "Ready", "Port": filesystemPort, "ReadOnly": !writable, "Protocol": "9P2000.L"})
	}
	server := p9.NewServer(makeAttacher(roots))
	defer func() {
		listener.Close()
		mu.Lock()
		for c := range conns {
			c.Close()
		}
		mu.Unlock()
		done.Wait()
	}()
	for {
		c, e := listener.Accept()
		if e != nil {
			if ctx.Err() != nil {
				return nil
			}
			return e
		}
		if testTCP == "" && !parentPeer(c) {
			c.Close()
			continue
		}
		mu.Lock()
		if len(conns) >= 32 {
			mu.Unlock()
			c.Close()
			continue
		}
		conns[c] = struct{}{}
		mu.Unlock()
		done.Add(1)
		go func() {
			defer done.Done()
			defer c.Close()
			defer func() { mu.Lock(); delete(conns, c); mu.Unlock() }()
			// Deadlines bound idle peers. Wrap each transfer so an active file
			// copy does not inherit an absolute lifetime limit.
			wire := &timedConn{Conn: c}
			_ = server.Handle(wire, wire)
		}()
	}
}

type timedConn struct{ net.Conn }

func (c *timedConn) Read(p []byte) (int, error) {
	_ = c.SetReadDeadline(time.Now().Add(30 * time.Second))
	return c.Conn.Read(p)
}
func (c *timedConn) Write(p []byte) (int, error) {
	_ = c.SetWriteDeadline(time.Now().Add(30 * time.Second))
	return c.Conn.Write(p)
}

type serviceRun func(context.Context, func()) error

func main() {
	root := flag.String("root", "", "explicit guest directory to export")
	all := flag.Bool("all-roots", false, "export guest Linux root or Windows drive roots")
	write := flag.Bool("allow-write", false, "allow filesystem mutations (default read-only)")
	testTCP := flag.String("test-tcp", "", "test-only literal loopback listener; no TCP fallback")
	service := flag.Bool("service", false, "run under Windows Service Control Manager")
	serviceName := flag.String("service-name", "NanaBoxGuestFiles", "Windows service name")
	flag.Parse()
	if flag.NArg() != 0 || (*all == (*root != "")) {
		fmt.Fprintln(os.Stderr, "select exactly one of -root or -all-roots")
		os.Exit(2)
	}
	var err error
	if *service {
		if *testTCP != "" || !validServiceName(*serviceName) {
			fmt.Fprintln(os.Stderr, "service mode requires a valid service name and the parent-only transport")
			os.Exit(2)
		}
		err = platformService(*serviceName, func(ctx context.Context, ready func()) error {
			return run(ctx, *root, *all, *write, "", ready)
		})
	} else {
		if *serviceName != "NanaBoxGuestFiles" {
			fmt.Fprintln(os.Stderr, "service-name requires service mode")
			os.Exit(2)
		}
		ctx, cancel := signal.NotifyContext(context.Background(), terminationSignals()...)
		defer cancel()
		err = run(ctx, *root, *all, *write, *testTCP, nil)
	}
	if err != nil {
		fmt.Fprintln(os.Stderr, "guest filesystem server:", err)
		os.Exit(1)
	}
}

func validServiceName(name string) bool {
	if len(name) == 0 || len(name) > 128 {
		return false
	}
	for _, c := range name {
		if !((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_') {
			return false
		}
	}
	return true
}
