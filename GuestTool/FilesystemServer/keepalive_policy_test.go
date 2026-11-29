// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
package main

import (
	"context"
	"net"
	"os"
	"path/filepath"
	"sync/atomic"
	"testing"
	"time"

	"github.com/hugelgupf/p9/p9"
)

func startTimedPipeP9(t *testing.T) (*p9.Client, p9.File, func()) {
	t.Helper()
	dir := t.TempDir()
	if err := os.WriteFile(filepath.Join(dir, "seed"), []byte("synthetic"), 0600); err != nil {
		t.Fatal(err)
	}
	e, err := newExport(dir, false)
	if err != nil {
		t.Fatal(err)
	}
	clientConn, serverConn := net.Pipe()
	serverDone := make(chan error, 1)
	server := p9.NewServer(makeAttacher(map[string]*export{"": e}))
	go func() {
		defer serverConn.Close()
		wire := &timedConn{Conn: serverConn}
		serverDone <- server.Handle(wire, wire)
	}()
	client, err := p9.NewClient(clientConn)
	if err != nil {
		_ = clientConn.Close()
		<-serverDone
		_ = e.root.Close()
		t.Fatalf("9P version negotiation: %v", err)
	}
	root, err := client.Attach("root")
	if err != nil {
		_ = client.Close()
		<-serverDone
		_ = e.root.Close()
		t.Fatalf("9P attach: %v", err)
	}
	cleanup := func() {
		_ = root.Close()
		_ = client.Close()
		<-serverDone
		_ = e.root.Close()
	}
	return client, root, cleanup
}

func TestTimedConnIdleDeadlineAndKeepaliveCancellation(t *testing.T) {
	// p9 v0.4.1 has internal mutex waiters that keep a synctest bubble from
	// advancing its fake clock. Run the two policy cases concurrently so this
	// test uses one bounded real 31-second interval rather than two timeouts.
	_, idleRoot, cleanupIdle := startTimedPipeP9(t)
	defer cleanupIdle()
	_, keepaliveRoot, cleanupKeepalive := startTimedPipeP9(t)
	defer cleanupKeepalive()

	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	var keepalives atomic.Int32
	workerDone := make(chan error, 1)
	go func() {
		ticker := time.NewTicker(10 * time.Second)
		defer ticker.Stop()
		for {
			select {
			case <-ctx.Done():
				workerDone <- nil
				return
			case <-ticker.C:
				_, walked, err := keepaliveRoot.Walk(nil)
				if err == nil {
					_, _, _, err = walked.GetAttr(p9.AttrMaskAll)
					_ = walked.Close()
				}
				if err != nil {
					workerDone <- err
					return
				}
				keepalives.Add(1)
			}
		}
	}()

	// Keep the baseline connection entirely idle while issuing root metadata
	// requests every 10s on the second connection.
	time.Sleep(31 * time.Second)
	if got := keepalives.Load(); got < 3 {
		t.Fatalf("keepalive cycles=%d; want at least 3", got)
	}
	if _, _, err := idleRoot.Walk(nil); err == nil {
		t.Fatal("idle Walk unexpectedly succeeded after the 30-second read deadline")
	}
	if _, _, _, err := keepaliveRoot.GetAttr(p9.AttrMaskAll); err != nil {
		t.Fatalf("keepalive connection GetAttr after 31 seconds: %v", err)
	}

	cancel()
	select {
	case err := <-workerDone:
		if err != nil {
			t.Fatalf("keepalive worker: %v", err)
		}
	case <-time.After(time.Second):
		t.Fatal("keepalive worker did not stop promptly after cancellation")
	}
}
