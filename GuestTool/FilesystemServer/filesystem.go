// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
package main

import (
	"errors"
	"io"
	"io/fs"
	"math"
	"os"
	"path"
	"runtime"
	"strings"
	"sync"
	"sync/atomic"
	"time"
	"unicode/utf8"

	"github.com/hugelgupf/p9/fsimpl/templatefs"
	"github.com/hugelgupf/p9/linux"
	"github.com/hugelgupf/p9/p9"
)

// The protocol implementation is supplied by p9. All local filesystem access
// stays in the guest and uses os.Root, including mutations and symlink checks.
// Peer names never become host-side paths or commands.
var nextIdentity atomic.Uint64

type export struct {
	root     *os.Root
	writable bool
	mu       sync.Mutex
	ids      map[string]uint64
}

func newExport(dir string, writable bool) (*export, error) {
	root, err := os.OpenRoot(dir)
	if err != nil {
		return nil, err
	}
	return &export{root: root, writable: writable, ids: make(map[string]uint64)}, nil
}
func (e *export) id(name string) (uint64, error) {
	e.mu.Lock()
	defer e.mu.Unlock()
	if id, ok := e.ids[name]; ok {
		return id, nil
	}
	if len(e.ids) >= 1000000 {
		return 0, linux.ENOSPC
	}
	id := nextIdentity.Add(1)
	e.ids[name] = id
	return id, nil
}
func nativeComponent(name string) bool {
	return name != "" && name != "." && name != ".." && len(name) <= 4096 &&
		!strings.ContainsAny(name, "/\x00") && (runtime.GOOS != "windows" || !strings.ContainsAny(name, "\\:"))
}

// Windows cannot represent every guest filename. Escape the incompatible bytes
// reversibly instead of dropping files or allowing two aliases for one name.
func wireName(name string) string {
	var out strings.Builder
	valid := utf8.ValidString(name)
	const hex = "0123456789ABCDEF"
	reserved := strings.ToUpper(strings.SplitN(name, ".", 2)[0])
	device := reserved == "CON" || reserved == "PRN" || reserved == "AUX" || reserved == "NUL" || reserved == "CONIN$" || reserved == "CONOUT$" || reserved == "CLOCK$" ||
		(len(reserved) == 4 && (strings.HasPrefix(reserved, "COM") || strings.HasPrefix(reserved, "LPT")) && reserved[3] >= '1' && reserved[3] <= '9')
	for i := 0; i < len(name); i++ {
		b := name[i]
		escape := b < 32 || b == 127 || strings.ContainsRune("~<>:\"/\\|?*", rune(b)) ||
			(!valid && b >= 128) || ((b == '.' || b == ' ') && i == len(name)-1) || (device && i == 0)
		if escape {
			out.WriteByte('~')
			out.WriteByte(hex[b>>4])
			out.WriteByte(hex[b&15])
		} else {
			out.WriteByte(b)
		}
	}
	return out.String()
}
func localName(name string) (string, error) {
	if !utf8.ValidString(name) || len(name) > 12288 {
		return "", linux.EINVAL
	}
	decoded := make([]byte, 0, len(name))
	unhex := func(b byte) int {
		if b >= '0' && b <= '9' {
			return int(b - '0')
		}
		if b >= 'A' && b <= 'F' {
			return int(b-'A') + 10
		}
		return -1
	}
	for i := 0; i < len(name); i++ {
		if name[i] != '~' {
			decoded = append(decoded, name[i])
			continue
		}
		if i+2 >= len(name) {
			return "", linux.EINVAL
		}
		a, b := unhex(name[i+1]), unhex(name[i+2])
		if a < 0 || b < 0 {
			return "", linux.EINVAL
		}
		decoded = append(decoded, byte(a*16+b))
		i += 2
	}
	value := string(decoded)
	if !nativeComponent(value) || wireName(value) != name {
		return "", linux.EINVAL
	}
	return value, nil
}

type node struct {
	templatefs.NoopFile
	owner    *export
	name     string           // Relative to owner.root, never a host path.
	children map[string]*node // Synthetic attach/Windows drive roots only.
	qid      p9.QID
	mu       sync.Mutex
	file     *os.File
	writing  bool
	entries  p9.Dirents
	loaded   bool
}

var _ p9.File = (*node)(nil)

func (n *node) clone() *node {
	return &node{owner: n.owner, name: n.name, children: n.children, qid: n.qid}
}
func (n *node) info() (p9.QID, os.FileInfo, error) {
	if n.children != nil {
		return n.qid, nil, nil
	}
	var fi os.FileInfo
	var err error
	if n.file != nil {
		fi, err = n.file.Stat()
	} else {
		fi, err = n.owner.root.Stat(n.name)
	}
	if err != nil {
		return p9.QID{}, nil, err
	}
	if !fi.IsDir() && !fi.Mode().IsRegular() {
		return p9.QID{}, nil, linux.EOPNOTSUPP
	}
	id, err := n.owner.id(n.name)
	if err != nil {
		return p9.QID{}, nil, err
	}
	return p9.QID{Type: p9.ModeFromOS(fi.Mode()).QIDType(), Path: id}, fi, nil
}
func (n *node) Walk(names []string) ([]p9.QID, p9.File, error) {
	current := n.clone()
	qids := make([]p9.QID, 0, len(names))
	for _, name := range names {
		_, fi, err := current.info()
		if err != nil {
			return nil, nil, err
		}
		if current.children == nil && !fi.IsDir() {
			return nil, nil, linux.ENOTDIR
		}
		if current.children != nil {
			child, ok := current.children[name]
			if !ok {
				return nil, nil, linux.ENOENT
			}
			current = child.clone()
		} else {
			part, err := localName(name)
			if err != nil {
				return nil, nil, err
			}
			current = &node{owner: current.owner, name: path.Join(current.name, part)}
		}
		qid, _, err := current.info()
		if err != nil {
			return nil, nil, err
		}
		qids = append(qids, qid)
	}
	return qids, current, nil
}
func (n *node) GetAttr(req p9.AttrMask) (p9.QID, p9.AttrMask, p9.Attr, error) {
	n.mu.Lock()
	defer n.mu.Unlock()
	q, fi, err := n.info()
	if err != nil {
		return q, p9.AttrMask{}, p9.Attr{}, err
	}
	valid := p9.AttrMask{Mode: true, NLink: true, Size: true, UID: true, GID: true, MTime: true, CTime: true, ATime: true, Blocks: true, INo: true}
	if fi == nil {
		return q, valid, p9.Attr{Mode: p9.ModeDirectory | 0555, NLink: 1, BlockSize: 4096}, nil
	}
	attr := platformAttributes(fi)
	attr.Mode = p9.ModeFromOS(fi.Mode())
	attr.Size = uint64(fi.Size())
	attr.BlockSize = 4096
	if !n.owner.writable {
		attr.Mode = attr.Mode &^ 0222
	}
	return q, valid, attr, nil
}
func (n *node) Open(mode p9.OpenFlags) (p9.QID, uint32, error) {
	n.mu.Lock()
	defer n.mu.Unlock()
	if n.file != nil {
		return p9.QID{}, 0, linux.EBUSY
	}
	raw := uint32(mode)
	access := raw & 3
	// Flags are Linux protocol values. Translate explicitly for each Go OS.
	if access == 3 || raw & ^uint32(3|0x200|0x400|0x10000|0x20000|0x80000|0x8000) != 0 {
		return p9.QID{}, 0, linux.EINVAL
	}
	write := access != 0 || raw&(0x200|0x400) != 0
	if write && (n.owner == nil || !n.owner.writable) {
		return p9.QID{}, 0, linux.EROFS
	}
	q, fi, err := n.info()
	if err != nil {
		return q, 0, err
	}
	if n.children != nil {
		if write {
			return q, 0, linux.EISDIR
		}
		return q, 0, nil
	}
	if fi.IsDir() && write {
		return q, 0, linux.EISDIR
	}
	flags := os.O_RDONLY
	if access == 1 {
		flags = os.O_WRONLY
	}
	if access == 2 {
		flags = os.O_RDWR
	}
	if raw&0x200 != 0 {
		flags |= os.O_TRUNC
	}
	if raw&0x400 != 0 {
		flags |= os.O_APPEND
	}
	f, err := n.owner.root.OpenFile(n.name, flags|extraOpenFlags(), 0)
	if err != nil {
		return q, 0, err
	}
	actual, err := f.Stat()
	if err != nil {
		f.Close()
		return q, 0, err
	}
	if !actual.IsDir() && !actual.Mode().IsRegular() {
		f.Close()
		return q, 0, linux.EOPNOTSUPP
	}
	n.file = f
	n.writing = write
	return q, 0, nil
}
func (n *node) Close() error {
	n.mu.Lock()
	defer n.mu.Unlock()
	n.entries = nil
	if n.file != nil {
		err := n.file.Close()
		n.file = nil
		return err
	}
	return nil
}
func (n *node) ReadAt(p []byte, offset int64) (int, error) {
	n.mu.Lock()
	defer n.mu.Unlock()
	if n.file == nil {
		return 0, linux.EBADF
	}
	if offset < 0 || len(p) > 1<<20 {
		return 0, linux.EINVAL
	}
	return n.file.ReadAt(p, offset)
}
func (n *node) WriteAt(p []byte, offset int64) (int, error) {
	n.mu.Lock()
	defer n.mu.Unlock()
	if n.owner == nil || !n.owner.writable {
		return 0, linux.EROFS
	}
	if n.file == nil || !n.writing {
		return 0, linux.EBADF
	}
	if offset < 0 || len(p) > 1<<20 {
		return 0, linux.EINVAL
	}
	return n.file.WriteAt(p, offset)
}
func (n *node) FSync() error {
	n.mu.Lock()
	defer n.mu.Unlock()
	if n.file == nil {
		return nil
	}
	if !n.writing {
		return nil
	}
	return n.file.Sync()
}
func (n *node) Readdir(offset uint64, count uint32) (p9.Dirents, error) {
	n.mu.Lock()
	defer n.mu.Unlock()
	if !n.loaded {
		if n.children != nil {
			for name, child := range n.children {
				q, _, err := child.info()
				if err != nil {
					continue
				}
				n.entries = append(n.entries, p9.Dirent{QID: q, Type: q.Type, Name: name})
			}
		} else {
			if n.file == nil {
				return nil, linux.EBADF
			}
			for {
				batch, err := n.file.ReadDir(256)
				for _, entry := range batch {
					if len(n.entries) >= 262144 {
						return nil, linux.EOVERFLOW
					}
					child := &node{owner: n.owner, name: path.Join(n.name, entry.Name())}
					q, _, e := child.info()
					if e != nil {
						continue
					}
					n.entries = append(n.entries, p9.Dirent{QID: q, Type: q.Type, Name: wireName(entry.Name())})
				}
				if errors.Is(err, io.EOF) {
					break
				}
				if err != nil {
					return nil, err
				}
			}
		}
		sortEntries(n.entries)
		for i := range n.entries {
			n.entries[i].Offset = uint64(i + 1)
		}
		n.loaded = true
	}
	if count > 4096 {
		count = 4096
	}
	if offset >= uint64(len(n.entries)) {
		return nil, nil
	}
	end := offset + uint64(count)
	if end > uint64(len(n.entries)) {
		end = uint64(len(n.entries))
	}
	return append(p9.Dirents(nil), n.entries[offset:end]...), nil
}
func (n *node) mutable() error {
	if n.owner == nil || !n.owner.writable {
		return linux.EROFS
	}
	return nil
}
func (n *node) childName(name string) (string, error) {
	part, err := localName(name)
	if err != nil {
		return "", err
	}
	if n.children != nil {
		return "", linux.EROFS
	}
	return path.Join(n.name, part), nil
}
func (n *node) Create(name string, mode p9.OpenFlags, perm p9.FileMode, _ p9.UID, _ p9.GID) (p9.File, p9.QID, uint32, error) {
	if err := n.mutable(); err != nil {
		return nil, p9.QID{}, 0, err
	}
	child, err := n.childName(name)
	if err != nil {
		return nil, p9.QID{}, 0, err
	}
	access := uint32(mode) & 3
	if access == 3 || uint32(mode)&^uint32(3|0x40|0x80|0x200|0x400|0x80000|0x8000) != 0 {
		return nil, p9.QID{}, 0, linux.EINVAL
	}
	flags := os.O_CREATE | os.O_EXCL
	if access == 0 {
		flags |= os.O_RDONLY
	} else if access == 1 {
		flags |= os.O_WRONLY
	} else {
		flags |= os.O_RDWR
	}
	f, err := n.owner.root.OpenFile(child, flags, fs.FileMode(perm)&0777)
	if err != nil {
		return nil, p9.QID{}, 0, err
	}
	out := &node{owner: n.owner, name: child, file: f, writing: access != 0}
	q, _, err := out.info()
	if err != nil {
		out.Close()
		return nil, p9.QID{}, 0, err
	}
	return out, q, 0, nil
}
func (n *node) Mkdir(name string, perm p9.FileMode, _ p9.UID, _ p9.GID) (p9.QID, error) {
	if err := n.mutable(); err != nil {
		return p9.QID{}, err
	}
	child, err := n.childName(name)
	if err != nil {
		return p9.QID{}, err
	}
	if err = n.owner.root.Mkdir(child, fs.FileMode(perm)&0777); err != nil {
		return p9.QID{}, err
	}
	out := &node{owner: n.owner, name: child}
	q, _, err := out.info()
	return q, err
}
func (n *node) UnlinkAt(name string, flags uint32) error {
	if err := n.mutable(); err != nil {
		return err
	}
	if flags != 0 && flags != 0x200 {
		return linux.EINVAL
	}
	child, err := n.childName(name)
	if err != nil {
		return err
	}
	fi, err := n.owner.root.Lstat(child)
	if err != nil {
		return err
	}
	if fi.IsDir() != (flags == 0x200) {
		if fi.IsDir() {
			return linux.EISDIR
		}
		return linux.ENOTDIR
	}
	return n.owner.root.Remove(child)
}
func (n *node) RenameAt(old string, target p9.File, new string) error {
	if err := n.mutable(); err != nil {
		return err
	}
	other, ok := target.(*node)
	if !ok || other.owner != n.owner {
		return linux.EXDEV
	}
	a, err := n.childName(old)
	if err != nil {
		return err
	}
	b, err := other.childName(new)
	if err != nil {
		return err
	}
	return n.owner.root.Rename(a, b)
}
func (n *node) Renamed(parent p9.File, name string) {
	other, ok := parent.(*node)
	if !ok || other.owner != n.owner {
		return
	}
	value, err := other.childName(name)
	if err != nil {
		return
	}
	n.mu.Lock()
	n.name = value
	n.mu.Unlock()
}
func (n *node) SetAttr(mask p9.SetAttrMask, attr p9.SetAttr) error {
	if err := n.mutable(); err != nil {
		return err
	}
	if mask.UID || mask.GID {
		return linux.EOPNOTSUPP
	}
	if attr.Size > math.MaxInt64 || attr.ATimeSeconds > math.MaxInt64 || attr.MTimeSeconds > math.MaxInt64 || attr.ATimeNanoSeconds >= 1e9 || attr.MTimeNanoSeconds >= 1e9 {
		return linux.EINVAL
	}
	n.mu.Lock()
	defer n.mu.Unlock()
	if mask.Size {
		var f *os.File
		var err error
		if n.file != nil && n.writing {
			f = n.file
		} else {
			f, err = n.owner.root.OpenFile(n.name, os.O_WRONLY|extraOpenFlags(), 0)
			if err != nil {
				return err
			}
			defer f.Close()
		}
		if err = f.Truncate(int64(attr.Size)); err != nil {
			return err
		}
	}
	if mask.Permissions {
		if err := n.owner.root.Chmod(n.name, fs.FileMode(attr.Permissions)&0777); err != nil {
			return err
		}
	}
	if mask.ATime || mask.MTime {
		fi, err := n.owner.root.Stat(n.name)
		if err != nil {
			return err
		}
		at, mt := accessTime(fi), fi.ModTime()
		now := time.Now()
		if mask.ATime {
			at = now
			if mask.ATimeNotSystemTime {
				at = time.Unix(int64(attr.ATimeSeconds), int64(attr.ATimeNanoSeconds))
			}
		}
		if mask.MTime {
			mt = now
			if mask.MTimeNotSystemTime {
				mt = time.Unix(int64(attr.MTimeSeconds), int64(attr.MTimeNanoSeconds))
			}
		}
		return n.owner.root.Chtimes(n.name, at, mt)
	}
	return nil
}
func (n *node) StatFS() (p9.FSStat, error) {
	if n.owner == nil {
		return p9.FSStat{BlockSize: 4096, NameLength: 255}, nil
	}
	return filesystemStats(n.owner.root)
}

type attacher struct{ root *node }

func (a *attacher) Attach() (p9.File, error) { return a.root.clone(), nil }

func (n *node) Remove() error {
	if err := n.mutable(); err != nil {
		return err
	}
	if n.name == "." {
		return linux.EPERM
	}
	return n.owner.root.Remove(n.name)
}
