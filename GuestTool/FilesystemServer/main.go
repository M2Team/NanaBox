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

const (
	filesystemPort      uint32 = 27458
	filesystemWritePort uint32 = 27459
)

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
	return runWithParentListener(ctx, root, allRoots, writable, testTCP, ready, parentListener)
}

type filesystemEndpoint struct {
	listener   net.Listener
	roots      map[string]*export
	parentOnly bool
}

func readOnlyExports(roots map[string]*export) map[string]*export {
	views := make(map[string]*export, len(roots))
	for name, source := range roots {
		// Share the already opened root, never a second pathname lookup. The
		// original root owner closes it after both servers have drained.
		views[name] = &export{root: source.root, writable: false, ids: make(map[string]uint64)}
	}
	return views
}

func runWithParentListener(ctx context.Context, root string, allRoots, writable bool, testTCP string, ready func(), listenParent func(uint32) (net.Listener, error)) error {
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
	var endpoints []filesystemEndpoint
	defer func() {
		for _, endpoint := range endpoints {
			endpoint.listener.Close()
		}
	}()
	if testTCP != "" {
		host, _, e := net.SplitHostPort(testTCP)
		if e != nil || net.ParseIP(host) == nil || !net.ParseIP(host).IsLoopback() {
			return errors.New("test TCP listener must use a literal loopback address")
		}
		listener, listenError := net.Listen("tcp", testTCP)
		if listenError != nil {
			return listenError
		}
		// A single explicitly test-only endpoint retains its requested mode.
		endpoints = append(endpoints, filesystemEndpoint{listener: listener, roots: roots})
	} else {
		listener, listenError := listenParent(filesystemPort)
		if listenError != nil {
			return listenError
		}
		endpoints = append(endpoints, filesystemEndpoint{listener: listener, roots: readOnlyExports(roots), parentOnly: true})
		if writable {
			writer, listenError := listenParent(filesystemWritePort)
			if listenError != nil {
				return listenError
			}
			endpoints = append(endpoints, filesystemEndpoint{listener: writer, roots: roots, parentOnly: true})
		}
	}
	return serveFilesystemEndpoints(ctx, endpoints, func() {
		if ready != nil {
			ready()
		}
		if testTCP != "" {
			_ = json.NewEncoder(os.Stdout).Encode(map[string]any{"Address": endpoints[0].listener.Addr().String(), "ReadOnly": !writable, "Protocol": "9P2000.L"})
		} else {
			// The primary production endpoint always enforces read-only access,
			// including when the separate write endpoint was explicitly enabled.
			state := map[string]any{"GuestFilesystem": "Ready", "Port": filesystemPort, "ReadOnly": true, "Protocol": "9P2000.L"}
			if writable {
				state["WritePort"] = filesystemWritePort
			}
			_ = json.NewEncoder(os.Stdout).Encode(state)
		}
	})
}

func serveFilesystemEndpoints(ctx context.Context, endpoints []filesystemEndpoint, ready func()) error {
	if len(endpoints) == 0 {
		return errors.New("a filesystem listener is required")
	}
	conns := make(map[net.Conn]struct{})
	var mu sync.Mutex
	var accepting, handlers sync.WaitGroup
	stopping := false
	finished := make(chan struct{})
	defer close(finished)
	cleanup := func() {
		mu.Lock()
		stopping = true
		for _, endpoint := range endpoints {
			endpoint.listener.Close()
		}
		for c := range conns {
			c.Close()
		}
		mu.Unlock()
	}
	defer func() { cleanup(); accepting.Wait(); handlers.Wait() }()
	go func() {
		select {
		case <-ctx.Done():
			cleanup()
		case <-finished:
		}
	}()
	errors := make(chan error, len(endpoints))
	for _, endpoint := range endpoints {
		server := p9.NewServer(makeAttacher(endpoint.roots))
		accepting.Add(1)
		go func(endpoint filesystemEndpoint, server *p9.Server) {
			defer accepting.Done()
			for {
				c, err := endpoint.listener.Accept()
				if err != nil {
					errors <- err
					return
				}
				if endpoint.parentOnly && !parentPeer(c) {
					c.Close()
					continue
				}
				mu.Lock()
				if stopping || len(conns) >= 32 {
					mu.Unlock()
					c.Close()
					continue
				}
				conns[c] = struct{}{}
				handlers.Add(1)
				mu.Unlock()
				go func(c net.Conn) {
					defer handlers.Done()
					defer c.Close()
					defer func() { mu.Lock(); delete(conns, c); mu.Unlock() }()
					wire := &timedConn{Conn: c}
					_ = server.Handle(wire, wire)
				}(c)
			}
		}(endpoint, server)
	}
	if ctx.Err() == nil && ready != nil {
		ready()
	}
	select {
	case <-ctx.Done():
		return nil
	case err := <-errors:
		if ctx.Err() != nil {
			return nil
		}
		return err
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
	write := flag.Bool("allow-write", false, "enable a separate read/write endpoint; the primary endpoint stays read-only")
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
