// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
package main

import (
	"context"
	"errors"
	"net"
	"os"
	"path/filepath"
	"reflect"
	"sync"
	"testing"
	"time"

	"github.com/hugelgupf/p9/linux"
	"github.com/hugelgupf/p9/p9"
)

func endpointListener(t *testing.T) net.Listener {
	t.Helper()
	listener, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { _ = listener.Close() })
	return listener
}

func startEndpointService(t *testing.T, endpoints []filesystemEndpoint) (context.CancelFunc, <-chan error, <-chan struct{}) {
	t.Helper()
	ctx, cancel := context.WithCancel(context.Background())
	done := make(chan error, 1)
	ready := make(chan struct{})
	var once sync.Once
	go func() {
		done <- serveFilesystemEndpoints(ctx, endpoints, func() { once.Do(func() { close(ready) }) })
		close(done)
	}()
	t.Cleanup(func() {
		cancel()
		select {
		case <-done:
		case <-time.After(5 * time.Second):
			t.Error("filesystem endpoint service did not stop within 5 seconds")
		}
	})
	select {
	case <-ready:
	case err := <-done:
		t.Fatalf("filesystem endpoints failed before ready: %v", err)
	case <-time.After(5 * time.Second):
		t.Fatal("filesystem endpoints did not become ready")
	}
	return cancel, done, ready
}

func endpointP9Client(t *testing.T, address string) (*p9.Client, p9.File, net.Conn) {
	t.Helper()
	conn, err := net.DialTimeout("tcp", address, 3*time.Second)
	if err != nil {
		t.Fatalf("dial endpoint: %v", err)
	}
	if err := conn.SetDeadline(time.Now().Add(3 * time.Second)); err != nil {
		conn.Close()
		t.Fatal(err)
	}
	client, err := p9.NewClient(conn)
	if err != nil {
		conn.Close()
		t.Fatalf("9P version negotiation: %v", err)
	}
	root, err := client.Attach("root")
	if err != nil {
		conn.Close()
		t.Fatalf("9P attach: %v", err)
	}
	if err := conn.SetDeadline(time.Time{}); err != nil {
		conn.Close()
		t.Fatal(err)
	}
	t.Cleanup(func() { _ = conn.Close() })
	return client, root, conn
}

func TestReadOnlyAndWriteEndpointsShareOpenedRoot(t *testing.T) {
	dir := t.TempDir()
	seed := filepath.Join(dir, "seed.txt")
	if err := os.WriteFile(seed, []byte("seed"), 0600); err != nil {
		t.Fatal(err)
	}
	opened := tempExport(t, dir, true)
	readonly := readOnlyExports(map[string]*export{"": opened})
	if readonly[""].root != opened.root {
		t.Fatal("read-only export reopened the path instead of sharing the pinned root")
	}
	roListener, rwListener := endpointListener(t), endpointListener(t)
	_, _, _ = startEndpointService(t, []filesystemEndpoint{
		{listener: roListener, roots: readonly},
		{listener: rwListener, roots: map[string]*export{"": opened}},
	})
	_, roRoot, _ := endpointP9Client(t, roListener.Addr().String())
	_, rwRoot, _ := endpointP9Client(t, rwListener.Addr().String())

	if _, _, _, err := roRoot.Create("should-not-exist.txt", p9.ReadWrite, 0600, 0, 0); !errors.Is(err, linux.EROFS) {
		t.Fatalf("read-only endpoint Create error=%v, want EROFS", err)
	}
	if _, err := roRoot.Mkdir("should-not-exist-dir", 0700, 0, 0); !errors.Is(err, linux.EROFS) {
		t.Fatalf("read-only endpoint Mkdir error=%v, want EROFS", err)
	}
	if err := roRoot.RenameAt("seed.txt", roRoot, "renamed.txt"); !errors.Is(err, linux.EROFS) {
		t.Fatalf("read-only endpoint RenameAt error=%v, want EROFS", err)
	}
	if err := roRoot.SetAttr(p9.SetAttrMask{Permissions: true}, p9.SetAttr{Permissions: 0600}); !errors.Is(err, linux.EROFS) {
		t.Fatalf("read-only endpoint root SetAttr error=%v, want EROFS", err)
	}
	roFile := walkFile(t, roRoot, "seed.txt")
	if _, _, err := roFile.Open(p9.ReadWrite); !errors.Is(err, linux.EROFS) {
		t.Fatalf("read-only endpoint write Open error=%v, want EROFS", err)
	}
	if err := roFile.SetAttr(p9.SetAttrMask{Size: true}, p9.SetAttr{Size: 0}); !errors.Is(err, linux.EROFS) {
		t.Fatalf("read-only endpoint file SetAttr error=%v, want EROFS", err)
	}
	if _, _, err := roRoot.Walk([]string{"seed.txt"}); err != nil {
		t.Fatalf("read-only endpoint cannot inspect existing file: %v", err)
	}
	created, _, _, err := rwRoot.Create("from-write-endpoint.txt", p9.ReadWrite, 0600, 0, 0)
	if err != nil {
		t.Fatalf("write endpoint Create: %v", err)
	}
	if n, err := created.WriteAt([]byte("shared-root"), 0); err != nil || n != len("shared-root") {
		t.Fatalf("write endpoint WriteAt=(%d,%v)", n, err)
	}
	if err := created.Close(); err != nil {
		t.Fatal(err)
	}
	if got := readWireFile(t, roRoot, "from-write-endpoint.txt"); got != "shared-root" {
		t.Fatalf("read-only endpoint did not observe write endpoint file: %q", got)
	}
	if err := roRoot.UnlinkAt("from-write-endpoint.txt", 0); !errors.Is(err, linux.EROFS) {
		t.Fatalf("read-only endpoint UnlinkAt error=%v, want EROFS", err)
	}
	if got, err := os.ReadFile(filepath.Join(dir, "from-write-endpoint.txt")); err != nil || string(got) != "shared-root" {
		t.Fatalf("read-only endpoint changed writer data: %q, %v", got, err)
	}
}

func TestEndpointShutdownClosesListenersAndActiveConnections(t *testing.T) {
	dir := t.TempDir()
	e := tempExport(t, dir, false)
	listeners := []net.Listener{endpointListener(t), endpointListener(t)}
	endpoints := []filesystemEndpoint{
		{listener: listeners[0], roots: readOnlyExports(map[string]*export{"": e})},
		{listener: listeners[1], roots: readOnlyExports(map[string]*export{"": e})},
	}
	cancel, done, _ := startEndpointService(t, endpoints)
	_, _, connA := endpointP9Client(t, listeners[0].Addr().String())
	_, _, connB := endpointP9Client(t, listeners[1].Addr().String())
	cancel()
	select {
	case err := <-done:
		if err != nil {
			t.Fatalf("service returned error on context shutdown: %v", err)
		}
	case <-time.After(5 * time.Second):
		t.Fatal("service did not drain listeners and connections")
	}
	for _, conn := range []net.Conn{connA, connB} {
		_ = conn.SetReadDeadline(time.Now().Add(time.Second))
		var one [1]byte
		if _, err := conn.Read(one[:]); err == nil {
			t.Fatal("client connection remained open after service shutdown")
		} else if timeout, ok := err.(net.Error); ok && timeout.Timeout() {
			t.Fatal("client connection timed out instead of closing after service shutdown")
		}
	}
	for _, listener := range listeners {
		if conn, err := net.DialTimeout("tcp", listener.Addr().String(), 100*time.Millisecond); err == nil {
			conn.Close()
			t.Fatal("listener accepted a connection after shutdown")
		}
	}
}

func TestBothEndpointsShareThirtyTwoConnectionLimit(t *testing.T) {
	e := tempExport(t, t.TempDir(), false)
	listeners := []net.Listener{endpointListener(t), endpointListener(t)}
	endpoints := []filesystemEndpoint{
		{listener: listeners[0], roots: readOnlyExports(map[string]*export{"": e})},
		{listener: listeners[1], roots: readOnlyExports(map[string]*export{"": e})},
	}
	_, _, _ = startEndpointService(t, endpoints)
	connections := make([]net.Conn, 0, 32)
	for i := 0; i < 32; i++ {
		listener := listeners[i%len(listeners)]
		_, _, conn := endpointP9Client(t, listener.Addr().String())
		connections = append(connections, conn)
	}
	rejected, err := net.DialTimeout("tcp", listeners[0].Addr().String(), time.Second)
	if err != nil {
		t.Fatalf("connect over-limit probe: %v", err)
	}
	_ = rejected.SetDeadline(time.Now().Add(2 * time.Second))
	if _, err := p9.NewClient(rejected); err == nil {
		rejected.Close()
		t.Fatal("33rd cross-endpoint session completed 9P negotiation despite shared 32-connection limit")
	}
	_ = rejected.Close()
}

func TestRunWithParentListenerUsesOneOrTwoPortsByWriteOptIn(t *testing.T) {
	for _, tc := range []struct {
		name      string
		writable  bool
		wantPorts []uint32
	}{
		{name: "default read-only", wantPorts: []uint32{filesystemPort}},
		{name: "explicit write endpoint", writable: true, wantPorts: []uint32{filesystemPort, filesystemWritePort}},
	} {
		t.Run(tc.name, func(t *testing.T) {
			ctx, cancel := context.WithCancel(context.Background())
			defer cancel()
			root := t.TempDir()
			var mu sync.Mutex
			var ports []uint32
			listeners := make(map[uint32]net.Listener)
			listen := func(port uint32) (net.Listener, error) {
				listener := endpointListener(t)
				mu.Lock()
				ports = append(ports, port)
				listeners[port] = listener
				mu.Unlock()
				return listener, nil
			}
			ready := make(chan struct{})
			done := make(chan error, 1)
			go func() {
				done <- runWithParentListener(ctx, root, false, tc.writable, "", func() { close(ready) }, listen)
			}()
			select {
			case <-ready:
			case err := <-done:
				t.Fatalf("run failed before ready: %v", err)
			case <-time.After(5 * time.Second):
				t.Fatal("run did not become ready")
			}
			cancel()
			select {
			case err := <-done:
				if err != nil {
					t.Fatalf("run returned %v on cancellation", err)
				}
			case <-time.After(5 * time.Second):
				t.Fatal("run did not stop after cancellation")
			}
			mu.Lock()
			got := append([]uint32(nil), ports...)
			mu.Unlock()
			if !reflect.DeepEqual(got, tc.wantPorts) {
				t.Fatalf("listener ports=%v; want %v", got, tc.wantPorts)
			}
			for _, listener := range listeners {
				if conn, err := net.DialTimeout("tcp", listener.Addr().String(), 100*time.Millisecond); err == nil {
					conn.Close()
					t.Fatal("listener remained open after run returned")
				}
			}
		})
	}
}

func TestWriteEndpointBindFailureClosesReadOnlyListenerAndNeverReadies(t *testing.T) {
	dir := t.TempDir()
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	var called []uint32
	var first net.Listener
	wantErr := errors.New("injected secondary listener failure")
	ready := false
	err := runWithParentListener(ctx, dir, false, true, "", func() { ready = true }, func(port uint32) (net.Listener, error) {
		called = append(called, port)
		if port == filesystemPort {
			var err error
			first, err = net.Listen("tcp", "127.0.0.1:0")
			return first, err
		}
		return nil, wantErr
	})
	if !errors.Is(err, wantErr) {
		t.Fatalf("run error=%v; want injected listener error", err)
	}
	if ready {
		t.Fatal("ready callback ran after secondary listener failure")
	}
	if !reflect.DeepEqual(called, []uint32{filesystemPort, filesystemWritePort}) {
		t.Fatalf("listener requests=%v", called)
	}
	if first == nil {
		t.Fatal("primary listener was not created before injected write-listener failure")
	}
	address := first.Addr().String()
	replacement, bindErr := net.Listen("tcp", address)
	if bindErr != nil {
		t.Fatalf("primary listener was not released on secondary bind failure: %v", bindErr)
	}
	_ = replacement.Close()
}
