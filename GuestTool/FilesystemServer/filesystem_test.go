// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
package main

import (
	"errors"
	"fmt"
	"io"
	"net"
	"os"
	"path/filepath"
	"runtime"
	"sort"
	"strings"
	"sync"
	"testing"
	"unicode/utf8"

	"github.com/hugelgupf/p9/linux"
	"github.com/hugelgupf/p9/p9"
)

func tempExport(t *testing.T, dir string, writable bool) *export {
	t.Helper()
	e, err := newExport(dir, writable)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { _ = e.root.Close() })
	return e
}

func startP9Client(t *testing.T, a p9.Attacher) (*p9.Client, p9.File) {
	return startP9ClientAt(t, a, "/root")
}

func startP9ClientAt(t *testing.T, a p9.Attacher, attachName string) (*p9.Client, p9.File) {
	t.Helper()
	clientConn, serverConn := net.Pipe()
	server := p9.NewServer(a)
	serverDone := make(chan error, 1)
	go func() { serverDone <- server.Handle(serverConn, serverConn) }()
	cleanupDone := make(chan struct{})
	t.Cleanup(func() {
		_ = clientConn.Close()
		_ = serverConn.Close()
		select {
		case <-serverDone:
		case <-cleanupDone:
		}
	})
	client, err := p9.NewClient(clientConn)
	if err != nil {
		close(cleanupDone)
		t.Fatalf("9P version negotiation: %v", err)
	}
	root, err := client.Attach(attachName)
	if err != nil {
		_ = client.Close()
		close(cleanupDone)
		t.Fatalf("9P attach: %v", err)
	}
	t.Cleanup(func() { _ = root.Close() })
	return client, root
}

func TestRelativeAndAbsoluteAttachNames(t *testing.T) {
	for _, attachName := range []string{"root", "/root"} {
		t.Run(strings.ReplaceAll(attachName, "/", "relative-"), func(t *testing.T) {
			dir := t.TempDir()
			if err := os.WriteFile(filepath.Join(dir, "marker"), []byte("ok"), 0600); err != nil {
				t.Fatal(err)
			}
			e := tempExport(t, dir, false)
			_, root := startP9ClientAt(t, makeAttacher(map[string]*export{"": e}), attachName)
			if got := readWireFile(t, root, "marker"); got != "ok" {
				t.Fatalf("Attach(%q) exposed unexpected root: %q", attachName, got)
			}
		})
	}
}

func startExportClient(t *testing.T, e *export) (*p9.Client, p9.File) {
	t.Helper()
	return startP9Client(t, makeAttacher(map[string]*export{"": e}))
}

func walkFile(t *testing.T, parent p9.File, names ...string) p9.File {
	t.Helper()
	_, child, err := parent.Walk(names)
	if err != nil {
		t.Fatalf("Walk(%q): %v", names, err)
	}
	return child
}

func readWireFile(t *testing.T, root p9.File, names ...string) string {
	t.Helper()
	file := walkFile(t, root, names...)
	if _, _, err := file.Open(p9.ReadOnly); err != nil {
		t.Fatalf("open %q: %v", names, err)
	}
	defer file.Close()
	buffer := make([]byte, 4096)
	n, err := file.ReadAt(buffer, 0)
	if err != nil && !errors.Is(err, io.EOF) {
		t.Fatalf("read %q: %v", names, err)
	}
	return string(buffer[:n])
}

func TestP9HandshakeAndRootTraversal(t *testing.T) {
	base := t.TempDir()
	rootPath := filepath.Join(base, "export")
	outside := filepath.Join(base, "outside")
	if err := os.Mkdir(rootPath, 0700); err != nil {
		t.Fatal(err)
	}
	if err := os.Mkdir(outside, 0700); err != nil {
		t.Fatal(err)
	}
	secret := []byte("outside sentinel")
	if err := os.WriteFile(filepath.Join(outside, "secret.txt"), secret, 0600); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(rootPath, "inside.txt"), []byte("inside"), 0600); err != nil {
		t.Fatal(err)
	}
	e := tempExport(t, rootPath, false)
	client, root := startExportClient(t, e)
	if version := client.Version(); version == 0 {
		t.Fatal("p9.NewClient did not negotiate a protocol version")
	}
	if got := readWireFile(t, root, "inside.txt"); got != "inside" {
		t.Fatalf("unexpected exported contents %q", got)
	}
	if _, _, err := root.Walk([]string{"..", "outside", "secret.txt"}); err == nil {
		t.Fatal("parent traversal unexpectedly succeeded")
	}
	if got, err := os.ReadFile(filepath.Join(outside, "secret.txt")); err != nil || string(got) != string(secret) {
		t.Fatalf("outside sentinel changed: contents=%q err=%v", got, err)
	}
}

func TestSymlinkCannotEscapeExportRoot(t *testing.T) {
	base := t.TempDir()
	rootPath, outside := filepath.Join(base, "root"), filepath.Join(base, "outside")
	if err := os.Mkdir(rootPath, 0700); err != nil {
		t.Fatal(err)
	}
	if err := os.Mkdir(outside, 0700); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(outside, "secret.txt"), []byte("sentinel"), 0600); err != nil {
		t.Fatal(err)
	}
	if err := os.Symlink(outside, filepath.Join(rootPath, "escape")); err != nil {
		t.Skipf("host does not permit creating a symlink in this test context: %v", err)
	}
	e := tempExport(t, rootPath, false)
	_, root := startExportClient(t, e)
	if _, _, err := root.Walk([]string{"escape", "secret.txt"}); err == nil {
		t.Fatal("symlink escape unexpectedly succeeded")
	}
	if got, err := os.ReadFile(filepath.Join(outside, "secret.txt")); err != nil || string(got) != "sentinel" {
		t.Fatalf("outside sentinel changed: contents=%q err=%v", got, err)
	}
}

func TestWireNameCanonicalUTF8AndWindowsNames(t *testing.T) {
	cases := []struct {
		name string
		wire string
	}{
		{"plain", "plain"},
		{"世界.txt", "世界.txt"},
		{"CON", "~43ON"},
		{"con.txt", "~63on.txt"},
		{"a:b", "a~3Ab"},
		{"a\\b", "a~5Cb"},
		{"trail.", "trail~2E"},
		{"trail ", "trail~20"},
		{"tilde~name", "tilde~7Ename"},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			wire := wireName(tc.name)
			if wire != tc.wire {
				t.Fatalf("wireName(%q)=%q; want %q", tc.name, wire, tc.wire)
			}
			if !utf8.ValidString(wire) {
				t.Fatalf("wire name is not UTF-8: %q", wire)
			}
			local, err := localName(wire)
			if nativeComponent(tc.name) {
				if err != nil || local != tc.name {
					t.Fatalf("canonical round trip: localName(%q)=(%q,%v)", wire, local, err)
				}
			} else if err == nil {
				t.Fatalf("platform-invalid local component %q accepted as %q", tc.name, local)
			}
		})
	}
	invalidBytes := string([]byte{'b', 0xff, 'd'})
	encoded := wireName(invalidBytes)
	if encoded != "b~FFd" {
		t.Fatalf("invalid guest UTF-8 byte mapping=%q", encoded)
	}
	if got, err := localName(encoded); err != nil || got != invalidBytes {
		t.Fatalf("invalid UTF-8 reversible mapping: %q, %v", got, err)
	}
	for _, alias := range []string{"~41", "a~3a", "a~2F", "a~00", "bad~", "bad~GG"} {
		if _, err := localName(alias); err == nil {
			t.Errorf("noncanonical or unsafe encoded component %q accepted", alias)
		}
	}
	if runtime.GOOS == "windows" {
		if _, err := localName("a~3Ab"); err == nil {
			t.Error("colon decoded into a Windows local path component")
		}
	}
}

func TestReadOnlyP9RejectsAllMutations(t *testing.T) {
	rootPath := t.TempDir()
	seed := filepath.Join(rootPath, "seed.txt")
	if err := os.WriteFile(seed, []byte("read only"), 0640); err != nil {
		t.Fatal(err)
	}
	e := tempExport(t, rootPath, false)
	_, root := startExportClient(t, e)

	if _, _, _, err := root.Create("new.txt", p9.WriteOnly, 0600, 0, 0); !errors.Is(err, linux.EROFS) {
		t.Errorf("Create error=%v; want EROFS", err)
	}
	if _, err := root.Mkdir("new-dir", 0700, 0, 0); !errors.Is(err, linux.EROFS) {
		t.Errorf("Mkdir error=%v; want EROFS", err)
	}
	if err := root.UnlinkAt("seed.txt", 0); !errors.Is(err, linux.EROFS) {
		t.Errorf("UnlinkAt error=%v; want EROFS", err)
	}
	if err := root.RenameAt("seed.txt", root, "renamed.txt"); !errors.Is(err, linux.EROFS) {
		t.Errorf("RenameAt error=%v; want EROFS", err)
	}
	if err := root.SetAttr(p9.SetAttrMask{Permissions: true}, p9.SetAttr{Permissions: 0600}); !errors.Is(err, linux.EROFS) {
		t.Errorf("SetAttr error=%v; want EROFS", err)
	}
	file := walkFile(t, root, "seed.txt")
	if _, _, err := file.Open(p9.ReadWrite); !errors.Is(err, linux.EROFS) {
		t.Errorf("write Open error=%v; want EROFS", err)
	}
	if err := file.SetAttr(p9.SetAttrMask{Size: true}, p9.SetAttr{Size: 0}); !errors.Is(err, linux.EROFS) {
		t.Errorf("file SetAttr error=%v; want EROFS", err)
	}
	if got, err := os.ReadFile(seed); err != nil || string(got) != "read only" {
		t.Fatalf("read-only mutation changed the seed: %q, %v", got, err)
	}
	if _, err := os.Stat(filepath.Join(rootPath, "new.txt")); !errors.Is(err, os.ErrNotExist) {
		t.Fatalf("read-only Create left a file behind: %v", err)
	}
}

func TestWritableP9CreateReadWriteTruncateRenameDeleteAndDirectories(t *testing.T) {
	rootPath := t.TempDir()
	e := tempExport(t, rootPath, true)
	_, root := startExportClient(t, e)

	workingRoot := walkFile(t, root)
	created, _, _, err := workingRoot.Create("first.txt", p9.ReadWrite, 0600, 0, 0)
	if err != nil {
		t.Fatal(err)
	}
	if n, err := created.WriteAt([]byte("abcdef"), 0); err != nil || n != 6 {
		t.Fatalf("Create WriteAt=(%d,%v)", n, err)
	}
	if err := created.FSync(); err != nil {
		t.Fatalf("FSync: %v", err)
	}
	if err := created.Close(); err != nil {
		t.Fatalf("close created file: %v", err)
	}
	file := walkFile(t, root, "first.txt")
	if _, _, err := file.Open(p9.ReadWrite); err != nil {
		t.Fatal(err)
	}
	buf := make([]byte, 8)
	n, err := file.ReadAt(buf, 0)
	if err != nil && !errors.Is(err, io.EOF) {
		t.Fatalf("ReadAt: %v", err)
	}
	if string(buf[:n]) != "abcdef" {
		t.Fatalf("readback=%q", buf[:n])
	}
	if err := file.SetAttr(p9.SetAttrMask{Size: true}, p9.SetAttr{Size: 3}); err != nil {
		t.Fatalf("truncate via SetAttr: %v", err)
	}
	if err := file.Close(); err != nil {
		t.Fatal(err)
	}
	if err := root.RenameAt("first.txt", root, "renamed.txt"); err != nil {
		t.Fatalf("RenameAt: %v", err)
	}
	if got := readWireFile(t, root, "renamed.txt"); got != "abc" {
		t.Fatalf("post-truncate/rename content=%q", got)
	}
	if err := root.UnlinkAt("renamed.txt", 0); err != nil {
		t.Fatalf("unlink file: %v", err)
	}
	if _, _, err := root.Walk([]string{"renamed.txt"}); err == nil {
		t.Fatal("deleted file is still reachable")
	}
	if _, err := root.Mkdir("nested", 0700, 0, 0); err != nil {
		t.Fatalf("Mkdir: %v", err)
	}
	if err := root.UnlinkAt("nested", 0x200); err != nil {
		t.Fatalf("rmdir: %v", err)
	}
	if _, err := root.Mkdir("nested", 0700, 0, 0); err != nil {
		t.Fatalf("directory location was not released after rmdir: %v", err)
	}
}

func TestFidCloneAndPerSessionIsolation(t *testing.T) {
	rootPath := t.TempDir()
	if err := os.WriteFile(filepath.Join(rootPath, "shared.txt"), []byte("session-local fid"), 0600); err != nil {
		t.Fatal(err)
	}
	e := tempExport(t, rootPath, false)
	clientA, rootA := startExportClient(t, e)
	clientB, rootB := startExportClient(t, e)
	_ = clientA
	_ = clientB

	clone := walkFile(t, rootA) // Empty walk must allocate a separate FID.
	if err := clone.Close(); err != nil {
		t.Fatalf("close cloned FID: %v", err)
	}
	if got := readWireFile(t, rootA, "shared.txt"); got != "session-local fid" {
		t.Fatalf("closing a clone invalidated its source FID: %q", got)
	}
	fileA := walkFile(t, rootA, "shared.txt")
	fileB := walkFile(t, rootB, "shared.txt")
	if _, _, err := fileA.Open(p9.ReadOnly); err != nil {
		t.Fatal(err)
	}
	if _, _, err := fileB.Open(p9.ReadOnly); err != nil {
		t.Fatal(err)
	}
	if err := fileA.Close(); err != nil {
		t.Fatal(err)
	}
	buf := make([]byte, 64)
	n, err := fileB.ReadAt(buf, 0)
	if err != nil && !errors.Is(err, io.EOF) {
		t.Fatalf("other session FID was affected by Close: %v", err)
	}
	if string(buf[:n]) != "session-local fid" {
		t.Fatalf("other session read=%q", buf[:n])
	}
	if _, _, _, err := fileA.GetAttr(p9.AttrMask{Mode: true}); !errors.Is(err, linux.EBADF) {
		t.Fatalf("closed FID GetAttr error=%v; want EBADF", err)
	}
}

func TestSyntheticWindowsDriveRootsUseOnlyProvidedExports(t *testing.T) {
	driveC, driveD := t.TempDir(), t.TempDir()
	if err := os.WriteFile(filepath.Join(driveC, "c.txt"), []byte("C-root"), 0600); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(driveD, "d.txt"), []byte("D-root"), 0600); err != nil {
		t.Fatal(err)
	}
	eC, eD := tempExport(t, driveC, false), tempExport(t, driveD, false)
	_, root := startP9Client(t, makeAttacher(map[string]*export{"C": eC, "D": eD}))
	if _, _, err := root.Open(p9.ReadOnly); err != nil {
		t.Fatal(err)
	}
	entries, err := root.Readdir(0, 4096)
	if err != nil {
		t.Fatal(err)
	}
	if len(entries) != 2 {
		t.Fatalf("synthetic roots returned %d entries, want 2: %v", len(entries), entries)
	}
	names := []string{entries[0].Name, entries[1].Name}
	sort.Strings(names)
	if fmt.Sprint(names) != "[C D]" {
		t.Fatalf("synthetic roots=%v", names)
	}
	if got := readWireFile(t, root, "C", "c.txt"); got != "C-root" {
		t.Fatalf("C synthetic root mapped to wrong export: %q", got)
	}
	if got := readWireFile(t, root, "D", "d.txt"); got != "D-root" {
		t.Fatalf("D synthetic root mapped to wrong export: %q", got)
	}
}

func TestDirectoryOffsetsAreStableAndConcurrent(t *testing.T) {
	rootPath := t.TempDir()
	const entryCount = 48
	for i := 0; i < entryCount; i++ {
		name := fmt.Sprintf("entry-%03d.txt", i)
		if err := os.WriteFile(filepath.Join(rootPath, name), []byte(name), 0600); err != nil {
			t.Fatal(err)
		}
	}
	e := tempExport(t, rootPath, false)
	_, root := startExportClient(t, e)

	readPage := func(dir p9.File) []p9.Dirent {
		t.Helper()
		if _, _, err := dir.Open(p9.ReadOnly); err != nil {
			t.Fatal(err)
		}
		defer dir.Close()
		var result []p9.Dirent
		var offset uint64
		seen := make(map[string]bool)
		for {
			page, err := dir.Readdir(offset, 256)
			if err != nil {
				t.Fatalf("Readdir(%d): %v", offset, err)
			}
			if len(page) == 0 {
				break
			}
			for _, entry := range page {
				if seen[entry.Name] {
					t.Fatalf("duplicate directory entry %q at offset %d", entry.Name, entry.Offset)
				}
				seen[entry.Name] = true
				result = append(result, entry)
				offset = entry.Offset
			}
		}
		return result
	}

	first := walkFile(t, root)
	if _, _, err := first.Open(p9.ReadOnly); err != nil {
		t.Fatal(err)
	}
	pageA, err := first.Readdir(0, 256)
	if err != nil {
		t.Fatal(err)
	}
	pageB, err := first.Readdir(0, 256)
	if err != nil {
		t.Fatal(err)
	}
	if fmt.Sprint(pageA) != fmt.Sprint(pageB) {
		t.Fatalf("repeated offset changed page: first=%v second=%v", pageA, pageB)
	}
	_ = first.Close()

	all := readPage(walkFile(t, root))
	if len(all) != entryCount {
		t.Fatalf("directory enumeration returned %d entries; want %d", len(all), entryCount)
	}
	wg := sync.WaitGroup{}
	errCh := make(chan error, 12)
	for worker := 0; worker < 12; worker++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			dir := walkFile(t, root)
			if _, _, err := dir.Open(p9.ReadOnly); err != nil {
				errCh <- err
				return
			}
			defer dir.Close()
			seen := make(map[string]bool)
			var offset uint64
			for {
				page, err := dir.Readdir(offset, 256)
				if err != nil {
					errCh <- err
					return
				}
				if len(page) == 0 {
					break
				}
				for _, entry := range page {
					if seen[entry.Name] {
						errCh <- fmt.Errorf("duplicate concurrent entry %q", entry.Name)
						return
					}
					seen[entry.Name] = true
					offset = entry.Offset
				}
			}
			if len(seen) != entryCount {
				errCh <- fmt.Errorf("concurrent reader saw %d entries; want %d", len(seen), entryCount)
			}
		}()
	}
	wg.Wait()
	close(errCh)
	for err := range errCh {
		if err != nil {
			t.Error(err)
		}
	}
}
