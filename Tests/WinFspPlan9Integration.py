"""Integration test: mount a disposable in-memory 9P2000.L server through WinFsp."""
import ctypes
import mmap
import os
import pathlib
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import traceback
import time
import uuid

P = lambda fmt, *values: struct.pack("<" + fmt, *values)
S = lambda text: P("H", len(text.encode("utf-8"))) + text.encode("utf-8")

class Message:
    def __init__(self, data):
        self.data = data
        self.pos = 0
    def get(self, fmt):
        size = struct.calcsize("<" + fmt)
        result = struct.unpack_from("<" + fmt, self.data, self.pos)
        self.pos += size
        return result[0] if len(result) == 1 else result
    def raw(self, count):
        result = self.data[self.pos:self.pos+count]
        assert len(result) == count
        self.pos += count
        return result
    def string(self):
        return self.raw(self.get("H")).decode("utf-8")
    def end(self):
        assert self.pos == len(self.data), (self.pos, len(self.data))

class Node:
    counter = 0
    def __init__(self, directory=False, contents=b""):
        Node.counter += 1
        self.id = Node.counter
        self.directory = directory
        self.children = {}
        self.data = bytearray(contents)
        self.mode = (0o040000 if directory else 0o100000) | 0o777
    def qid(self):
        return P("BIQ", 128 if self.directory else 0, 0, self.id)

class Server:
    def __init__(self, pause_after_version=False):
        self.root = Node(True)
        self.root.children["hello.txt"] = Node(contents=b"Hello 9P")
        self.root.children["comma,semicolon;.txt"] = Node(contents=b"valid punctuation")
        self.root.children["Unicode-\u4e16\u754c.txt"] = Node(contents=b"UTF-8")
        self.fids = {}
        self.error = None
        self.calls = []
        self.pause_after_version = pause_after_version
        self.version_seen = threading.Event()
        self.release_version = threading.Event()
        self.listener = socket.socket()
        self.listener.bind(("127.0.0.1", 0))
        self.listener.listen(1)
        self.port = self.listener.getsockname()[1]
        self.listener.settimeout(30)
        self.thread = threading.Thread(target=self.serve, daemon=True)
        self.thread.start()
    def node(self, fid):
        if fid not in self.fids:
            raise OSError(9, "Unknown fid")
        return self.fids[fid]
    def call(self, typ, r):
        self.calls.append(typ)
        if typ == 100:
            assert r.get("I") >= 4096 and r.string() == "9P2000.L"
            return P("I", 8192) + S("9P2000.L")
        if typ == 104:
            fid, afid = r.get("II")
            assert afid == 0xffffffff and r.string() == "" and r.string() == "TestShare"
            assert r.get("I") == 0xffffffff
            self.fids[fid] = self.root
            return self.root.qid()
        if typ == 110:
            fid, new, count = r.get("IIH")
            node = self.node(fid)
            names = [r.string() for _ in range(count)]
            result = []
            for name in names:
                if not node.directory or name not in node.children:
                    if not result:
                        raise OSError(2, "Missing path")
                    break
                node = node.children[name]
                result.append(node.qid())
            self.fids[new] = node
            return P("H", len(result)) + b"".join(result)
        if typ == 24:
            node = self.node(r.get("I")); r.get("Q")
            size = 0 if node.directory else len(node.data)
            return P("Q", 0x3fff) + node.qid() + P("III", node.mode, 0, 0) + P("QQQQQ", 1, 0, size, 4096, (size+511)//512) + P("QQQQQQQQQQ", 1700000000,0,1700000000,0,1700000000,0,1700000000,0,0,0)
        if typ == 8:
            self.node(r.get("I"))
            return P("IIQQQQQQI", 0,4096,100000,80000,80000,10000,9900,1,255)
        if typ == 12:
            node=self.node(r.get("I"));flags=r.get("I")
            if flags & 0x200:node.data.clear()
            return node.qid()+P("I",4096)
        if typ == 14:
            fid=r.get("I");name=r.string();flags,mode,gid=r.get("III")
            parent=self.node(fid)
            if name in parent.children:raise OSError(17,"Exists")
            node=Node();node.mode=0o100000|mode
            parent.children[name]=node;self.fids[fid]=node
            return node.qid()+P("I",4096)
        if typ in (116,118):
            fid,offset,count=r.get("IQI");node=self.node(fid)
            if typ==116:
                data=node.data[offset:offset+count]
                return P("I",len(data))+data
            data=r.raw(count);end=offset+count
            if end>len(node.data):node.data.extend(b"\0"*(end-len(node.data)))
            node.data[offset:end]=data
            return P("I",count)
        if typ==40:
            fid,offset,count=r.get("IQI");node=self.node(fid)
            names=list(node.children.items())
            result=bytearray()
            for index,(name,child) in enumerate(names[offset:],offset+1):
                entry=child.qid()+P("QB",index,4 if child.directory else 8)+S(name)
                if len(result)+len(entry)>count:break
                result+=entry
            return P("I",len(result))+result
        if typ==26:
            node=self.node(r.get("I"));valid,mode,uid,gid=r.get("IIII")
            size,at,an,mt,mn=r.get("QQQQQ")
            if valid&1:node.mode=(node.mode&0o170000)|(mode&0o777)
            if valid&8:
                if size>len(node.data):node.data.extend(b"\0"*(size-len(node.data)))
                else:del node.data[size:]
            return b""
        if typ==50:
            self.node(r.get("I"));r.get("I");return b""
        if typ==72:
            parent=self.node(r.get("I"));name=r.string();mode,gid=r.get("II")
            if name in parent.children:raise OSError(17,"Exists")
            child=Node(True);child.mode=0o040000|mode;parent.children[name]=child
            return child.qid()
        if typ==74:
            parent=self.node(r.get("I"));old=r.string();dest=self.node(r.get("I"));new=r.string()
            if old not in parent.children:raise OSError(2,"Missing")
            dest.children[new]=parent.children.pop(old);return b""
        if typ==76:
            parent=self.node(r.get("I"));name=r.string();flags=r.get("I")
            if flags not in (0,0x200):raise OSError(22,"Invalid unlink flags")
            if not parent.directory:raise OSError(20,"Not a directory")
            if name not in parent.children:raise OSError(2,"Missing")
            child=parent.children[name]
            if child.directory!=(flags==0x200):raise OSError(21 if child.directory else 20,"Wrong file type")
            if child.directory and child.children:raise OSError(39,"Not empty")
            del parent.children[name]
            return b""
        if typ==122:
            fid=r.get("I");node=self.node(fid);del self.fids[fid]
            def remove(parent):
                for name,child in list(parent.children.items()):
                    if child is node:
                        if child.directory and child.children:raise OSError(39,"Not empty")
                        del parent.children[name];return True
                    if child.directory and remove(child):return True
                return False
            if not remove(self.root):raise OSError(2,"Missing")
            return b""
        raise AssertionError("Unexpected 9P operation "+str(typ))
    @staticmethod
    def receive(connection,count):
        result=bytearray()
        while len(result)<count:
            part=connection.recv(count-len(result))
            if not part:
                if not result:return None
                raise RuntimeError("Truncated request")
            result+=part
        return bytes(result)
    def serve(self):
        try:
            with self.listener.accept()[0] as connection:
                connection.settimeout(30)
                connection.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                while True:
                    header=self.receive(connection,4)
                    if header is None:break
                    size=struct.unpack("<I",header)[0]
                    assert 7<=size<=1024*1024
                    r=Message(self.receive(connection,size-4))
                    typ,tag=r.get("BH")
                    if typ==100 and self.pause_after_version:
                        self.version_seen.set()
                        if not self.release_version.wait(20):
                            raise TimeoutError("Timed out waiting to release the gated 9P version reply")
                    try:
                        if typ==120:
                            fid=r.get("I");self.node(fid);del self.fids[fid];body=b""
                        else:body=self.call(typ,r)
                        r.end();reply=typ+1
                    except OSError as error:
                        body=P("I",error.errno);reply=7
                    # Split the header and body to exercise partial socket reads.
                    connection.sendall(P("I",7+len(body)))
                    connection.sendall(P("BH",reply,tag)+body)
        except Exception as error:
            self.error=error
            traceback.print_exc()
            print('9P server last requests:', self.calls[-40:], file=sys.stderr, flush=True)
        finally:self.listener.close()

kernel=ctypes.WinDLL("kernel32",use_last_error=True)
kernel.GetLogicalDrives.restype=ctypes.c_uint32
kernel.CreateEventW.argtypes=[ctypes.c_void_p,ctypes.c_int,ctypes.c_int,ctypes.c_wchar_p]
kernel.CreateEventW.restype=ctypes.c_void_p
kernel.SetEvent.argtypes=[ctypes.c_void_p]
kernel.WaitForSingleObject.argtypes=[ctypes.c_void_p,ctypes.c_uint32]
kernel.WaitForSingleObject.restype=ctypes.c_uint32
kernel.CloseHandle.argtypes=[ctypes.c_void_p]
kernel.CreateFileW.argtypes=[ctypes.c_wchar_p,ctypes.c_uint32,ctypes.c_uint32,
    ctypes.c_void_p,ctypes.c_uint32,ctypes.c_uint32,ctypes.c_void_p]
kernel.CreateFileW.restype=ctypes.c_void_p
kernel.CreateFileMappingW.argtypes=[ctypes.c_void_p,ctypes.c_void_p,ctypes.c_uint32,
    ctypes.c_uint32,ctypes.c_uint32,ctypes.c_wchar_p]
kernel.CreateFileMappingW.restype=ctypes.c_void_p
kernel.MapViewOfFile.argtypes=[ctypes.c_void_p,ctypes.c_uint32,ctypes.c_uint32,ctypes.c_uint32,ctypes.c_size_t]
kernel.MapViewOfFile.restype=ctypes.c_void_p
kernel.UnmapViewOfFile.argtypes=[ctypes.c_void_p]

def check_image_section(path):
    # Map the test client's own PE image through the filesystem; do not execute it.
    handle=kernel.CreateFileW(str(path),0x80000000,7,None,3,0,None)
    if handle==ctypes.c_void_p(-1).value:raise ctypes.WinError(ctypes.get_last_error())
    try:
        mapping=kernel.CreateFileMappingW(handle,None,0x01000002,0,0,None) # SEC_IMAGE | PAGE_READONLY
        if not mapping:raise ctypes.WinError(ctypes.get_last_error())
        try:
            view=kernel.MapViewOfFile(mapping,4,0,0,0) # FILE_MAP_READ
            if not view:raise ctypes.WinError(ctypes.get_last_error())
            try:assert ctypes.string_at(view,2)==b"MZ"
            finally:kernel.UnmapViewOfFile(view)
        finally:kernel.CloseHandle(mapping)
    finally:kernel.CloseHandle(handle)

def run(exe, readonly, mappings=False, volume_alias=None):
    server=Server()
    if mappings:
        server.root.children["image.exe"]=Node(contents=pathlib.Path(exe).read_bytes())
    event_name="Local\\NanaBox.Plan9.Test."+uuid.uuid4().hex
    event=kernel.CreateEventW(None,0,0,event_name)
    busy=kernel.CreateEventW(None,0,0,event_name+".Busy")
    assert event and busy
    with tempfile.TemporaryDirectory(prefix="NanaBox9P-") as temp:
        if volume_alias is None:
            mount=pathlib.Path(temp)/"mount"
            mount_arg=str(mount)
        else:
            # Network-mode WinFsp filesystems use a UNC prefix and require a
            # drive-letter or automatic mount point, not a directory mount.
            used=kernel.GetLogicalDrives()
            letters=[chr(code) for code in range(ord("Z"),ord("C"),-1) if not used&(1<<(code-ord("A")))]
            if not letters:raise RuntimeError("No free drive letter for the per-share UNC test")
            mount=pathlib.Path(letters[0]+":\\")
            mount_arg=letters[0]+":"
        log=pathlib.Path(temp)/"client.log"
        command=[exe,"--test-loopback",str(server.port),"TestShare",mount_arg,"--stop-event",event_name,"--busy-event",event_name+".Busy"]
        if readonly:command.append("--read-only")
        if volume_alias is not None:command.extend(["--volume-prefix",volume_alias])
        with log.open("wb") as output:
            process=subprocess.Popen(command,stdout=output,stderr=subprocess.STDOUT)
            try:
                deadline=time.monotonic()+25
                while not (mount/"hello.txt").exists():
                    if process.poll() is not None or time.monotonic()>deadline:
                        raise RuntimeError("9P mount did not become ready")
                    time.sleep(.1)
                assert (mount/"hello.txt").read_bytes()==b"Hello 9P"
                assert (mount/"Unicode-\u4e16\u754c.txt").read_bytes()==b"UTF-8"
                assert "hello.txt" in os.listdir(mount)
                assert (mount/"comma,semicolon;.txt").read_bytes()==b"valid punctuation"
                if volume_alias is not None:
                    # Validate the advertised per-share alias directly. Root
                    # enumeration on the reserved host UNC is not part of the contract.
                    share_unc=pathlib.Path("\\\\vm$\\"+volume_alias)
                    assert (share_unc/"hello.txt").read_bytes()==(mount/"hello.txt").read_bytes()
                    assert (share_unc/"Unicode-\u4e16\u754c.txt").read_bytes()==(mount/"Unicode-\u4e16\u754c.txt").read_bytes()
                    assert set(os.listdir(share_unc))==set(os.listdir(mount))
                    try:
                        (share_unc/"hello.txt").write_bytes(b"must remain read-only")
                    except OSError:
                        pass
                    else:
                        raise AssertionError("Read-only volume alias accepted a write")
                    assert (mount/"hello.txt").read_bytes()==b"Hello 9P"
                if mappings:
                    # Windows page faults and mmap APIs may hold the Python GIL.
                    # Keep the 9P server independent of the mapping process.
                    subprocess.run([sys.executable,__file__,"--check-read-maps",str(mount)],
                                   check=True,timeout=60)
                if readonly:
                    try:
                        (mount/"hello.txt").write_bytes(b"changed")
                    except OSError:pass
                    else:raise AssertionError("Read-only mount accepted write")
                    assert (mount/"hello.txt").read_bytes()==b"Hello 9P"
                else:
                    data=bytes(range(251))*1000
                    child=mount/"folder";child.mkdir()
                    file=child/"data.bin"
                    with file.open("w+b") as stream:
                        stream.write(data);stream.flush();os.fsync(stream.fileno())
                        stream.seek(17003);assert stream.read(119)==data[17003:17122]
                        stream.seek(80003);stream.write(b"XYZ");stream.flush()
                        stream.truncate(120003)
                    expected=data[:80003]+b"XYZ"+data[80006:120003]
                    assert file.read_bytes()==expected
                    if mappings:
                        subprocess.run([sys.executable,__file__,"--check-write-map",str(file)],
                                       check=True,timeout=60)
                        expected=expected[:30001]+b"MAP"+expected[30004:]
                        assert file.read_bytes()==expected
                    renamed=mount/"renamed.bin";file.rename(renamed)
                    assert renamed.read_bytes()==expected
                    renamed.unlink();child.rmdir()
                    assert not renamed.exists() and not child.exists()
                with (mount/"hello.txt").open("rb") as held:
                    assert kernel.SetEvent(event)
                    assert kernel.WaitForSingleObject(busy,5000)==0, "Busy mount was not protected"
                    assert process.poll() is None and held.read()==b"Hello 9P"
                assert kernel.SetEvent(event)
                cached_section=False
                if mappings:
                    # A Windows image control area can retain the file object after
                    # every user mapping and handle has closed. Preserve the normal
                    # busy response; terminate only this disposable test fixture.
                    result=kernel.WaitForSingleObject(busy,2000)
                    assert result in (0,258)
                    if result==0:
                        assert process.poll() is None
                        cached_section=True
                        process.kill()
                        process.wait(timeout=20)
                if not cached_section:
                    assert process.wait(timeout=20)==0
                server.thread.join(10)
                assert not server.thread.is_alive()
                if cached_section:
                    assert server.error is None or isinstance(server.error,ConnectionResetError),server.error
                else:
                    assert server.error is None,server.error
                    assert not server.fids,server.fids
                deadline=time.monotonic()+10
                while mount.exists() and time.monotonic()<deadline:time.sleep(.1)
                assert not mount.exists()
                if mappings:
                    print("Mapped data and PE image tests passed; cached section retained:",cached_section)
                if readonly:assert not any(t in server.calls for t in (14,118,122,26,72,74))
                else:assert all(t in server.calls for t in (14,118,116,76,26,72,74,50))
            except Exception:
                print('Server error:', repr(server.error), 'last requests:', server.calls[-40:], flush=True)
                raise
            finally:
                kernel.SetEvent(event)
                if process.poll() is None:
                    try:process.wait(timeout=10)
                    except subprocess.TimeoutExpired:process.kill();process.wait()
                kernel.CloseHandle(event)
                kernel.CloseHandle(busy)
                output.flush()
                print(log.read_text(encoding="utf-8",errors="replace"))
    print("WinFsp 9P mount passed:", "read-only" if readonly else "read-write")

def run_cli_rejections(exe):
    with tempfile.TemporaryDirectory(prefix="NanaBox9P-cli-") as temp:
        mount=str(pathlib.Path(temp)/"mount")
        invalid=[
            ("missing guest arguments",["--guest"]),
            ("malformed runtime GUID",["--guest","not-a-guid","1","TestShare",mount]),
            ("nil runtime GUID",["--guest","00000000-0000-0000-0000-000000000000","1","TestShare",mount]),
            ("parent runtime GUID",["--guest","a42e7cda-d03f-480c-9cc2-a4de20abb878","1","TestShare",mount]),
            ("any runtime GUID",["--guest","ffffffff-ffff-ffff-ffff-ffffffffffff","1","TestShare",mount]),
            ("missing volume alias",["--test-loopback","1","TestShare",mount,"--volume-prefix"]),
            ("comma in volume alias",["--test-loopback","1","TestShare",mount,"--volume-prefix","Bad,Alias"]),
            ("semicolon in volume alias",["--test-loopback","1","TestShare",mount,"--volume-prefix","Bad;Alias"]),
            ("slash in volume alias",["--test-loopback","1","TestShare",mount,"--volume-prefix","Bad/Alias"]),
            ("backslash in volume alias",["--test-loopback","1","TestShare",mount,"--volume-prefix","Bad\\Alias"]),
            ("empty ready event",["--test-loopback","1","TestShare",mount,"--ready-event",""]),
            ("duplicate ready event",["--test-loopback","1","TestShare",mount,"--ready-event","NanaBox.Test.Ready.One","--ready-event","NanaBox.Test.Ready.Two"]),
        ]
        for label,args in invalid:
            result=subprocess.run([exe,*args],capture_output=True,text=True,timeout=15)
            if result.returncode==0:
                raise AssertionError(f"Invalid CLI case was accepted: {label}")
            if pathlib.Path(mount).exists():
                raise AssertionError(f"Invalid CLI case created a mount point: {label}")
            print("Rejected invalid CLI case:",label)

        # Broker-backed guest mounts must only run under the confined decoder
        # token. Use a normal, unelevated process token and a valid endpoint
        # name; the client must reject before loading WinFsp, contacting RPC,
        # or creating the mount point.
        import ctypes
        advapi=ctypes.WinDLL("advapi32",use_last_error=True)
        kernel32=ctypes.WinDLL("kernel32",use_last_error=True)
        kernel32.GetCurrentProcess.restype=ctypes.c_void_p
        kernel32.CloseHandle.argtypes=[ctypes.c_void_p]
        advapi.OpenProcessToken.argtypes=[ctypes.c_void_p,ctypes.c_uint32,ctypes.POINTER(ctypes.c_void_p)]
        advapi.GetTokenInformation.argtypes=[ctypes.c_void_p,ctypes.c_int,ctypes.c_void_p,
                                             ctypes.c_uint32,ctypes.POINTER(ctypes.c_uint32)]
        token=ctypes.c_void_p()
        if not advapi.OpenProcessToken(kernel32.GetCurrentProcess(),0x0008,ctypes.byref(token)):
            raise ctypes.WinError(ctypes.get_last_error())
        try:
            elevation=ctypes.c_uint32()
            returned=ctypes.c_uint32()
            if not advapi.GetTokenInformation(token,20,ctypes.byref(elevation),ctypes.sizeof(elevation),ctypes.byref(returned)):
                raise ctypes.WinError(ctypes.get_last_error())
            if elevation.value:
                raise RuntimeError("Broker ordinary-token rejection test requires a non-elevated caller")
            needed=ctypes.c_uint32()
            advapi.GetTokenInformation(token,11,None,0,ctypes.byref(needed))
            if not needed.value:
                raise ctypes.WinError(ctypes.get_last_error())
            restricted=ctypes.create_string_buffer(needed.value)
            if not advapi.GetTokenInformation(token,11,restricted,needed.value,ctypes.byref(needed)):
                raise ctypes.WinError(ctypes.get_last_error())
            if ctypes.c_uint32.from_buffer(restricted).value:
                raise RuntimeError("Broker ordinary-token rejection test requires an unrestricted caller token")
        finally:
            kernel32.CloseHandle(token)

        broker_args=["--guest","f731ac48-403a-4c16-9c20-85cb29dbd3a7","27458","root","*",
                     "--volume-prefix","BrokerDenied","--broker-endpoint","NanaBox.GuestFilesystem.DeniedProbe"]
        result=subprocess.run([exe,*broker_args],capture_output=True,text=True,timeout=15)
        output_text=(result.stdout or "")+(result.stderr or "")
        if result.returncode!=5:
            raise AssertionError(f"Ordinary token was not rejected by the confined decoder gate: exit={result.returncode}; output={output_text!r}")
        print("Rejected broker mount under ordinary unrestricted token before RPC or mount")

        # Brokered filesystems are NET/UNC volumes; a drive target is not a
        # supported option. Reject it before decoder-token/WinFsp/RPC setup
        # instead of silently ignoring the caller's requested X: target.
        drive_args=["--guest","f731ac48-403a-4c16-9c20-85cb29dbd3a7","27458","root","X:",
                    "--volume-prefix","BrokerDriveDenied","--broker-endpoint","NanaBox.GuestFilesystem.DeniedProbe"]
        result=subprocess.run([exe,*drive_args],capture_output=True,text=True,timeout=15)
        output_text=(result.stdout or "")+(result.stderr or "")
        if result.returncode==0 or "requires '*' as its mount target" not in output_text:
            raise AssertionError(f"Brokered drive-letter target was not explicitly rejected: exit={result.returncode}; output={output_text!r}")
        print("Rejected brokered X: target explicitly before RPC or mount")

def run_ready_event(exe):
    """Require readiness to remain unset until filesystem init completes."""
    server=Server(pause_after_version=True)
    event_name="Local\\NanaBox.Plan9.Ready."+uuid.uuid4().hex
    stop_name="Local\\NanaBox.Plan9.Stop."+uuid.uuid4().hex
    busy_name=stop_name+".Busy"
    ready=kernel.CreateEventW(None,0,0,event_name)
    stop=kernel.CreateEventW(None,0,0,stop_name)
    busy=kernel.CreateEventW(None,0,0,busy_name)
    if not ready or not stop or not busy:
        raise ctypes.WinError(ctypes.get_last_error())
    with tempfile.TemporaryDirectory(prefix="NanaBox9P-ready-") as temp:
        mount=pathlib.Path(temp)/"mount"
        log=pathlib.Path(temp)/"client.log"
        command=[exe,"--test-loopback",str(server.port),"TestShare",str(mount),
                 "--stop-event",stop_name,"--busy-event",busy_name,"--ready-event",event_name]
        process=None
        try:
            with log.open("wb") as output:
                process=subprocess.Popen(command,stdout=output,stderr=subprocess.STDOUT)
                if not server.version_seen.wait(10):
                    raise TimeoutError("Client did not reach gated 9P version negotiation")
                if kernel.WaitForSingleObject(ready,0)!=258:
                    raise AssertionError("Readiness event signaled before 9P initialization was allowed to continue")
                server.release_version.set()
                if kernel.WaitForSingleObject(ready,25000)!=0:
                    raise TimeoutError("Readiness event was not signaled after filesystem initialization")
                if not all(typ in server.calls for typ in (100,104,110,24)):
                    raise AssertionError(f"Ready event preceded 9P root initialization: {server.calls}")
                mount_deadline=time.monotonic()+10
                while not (mount/"hello.txt").exists() and process.poll() is None and time.monotonic()<mount_deadline:
                    time.sleep(.05)
                if not (mount/"hello.txt").exists() or (mount/"hello.txt").read_bytes()!=b"Hello 9P":
                    details=log.read_text(encoding="utf-8",errors="replace")
                    raise AssertionError(f"Filesystem did not become usable after ready event; process={process.poll()}; calls={server.calls}; log={details!r}")
                if not kernel.SetEvent(stop):
                    raise ctypes.WinError(ctypes.get_last_error())
                if process.wait(timeout=20)!=0:
                    raise AssertionError(f"Ready-event test client exited {process.returncode}: {log.read_text(encoding='utf-8',errors='replace')}")
                server.thread.join(10)
                if server.thread.is_alive() or server.error:
                    raise AssertionError(f"Ready-event 9P server did not close cleanly: {server.error!r}")
                deadline=time.monotonic()+10
                while mount.exists() and time.monotonic()<deadline:time.sleep(.1)
                if mount.exists():
                    raise AssertionError("Ready-event test mount remained after stop")
        finally:
            server.release_version.set()
            if process and process.poll() is None:
                kernel.SetEvent(stop)
                try:process.wait(timeout=10)
                except subprocess.TimeoutExpired:process.kill();process.wait()
            for handle in (ready,stop,busy):
                if handle:kernel.CloseHandle(handle)
    print("Readiness event remained unset before 9P initialization and signaled after mount init")

def run_invalid_ready_event(exe):
    server=Server()
    missing="Local\\NanaBox.Plan9.Ready.Missing."+uuid.uuid4().hex
    with tempfile.TemporaryDirectory(prefix="NanaBox9P-ready-invalid-") as temp:
        mount=pathlib.Path(temp)/"mount"
        command=[exe,"--test-loopback",str(server.port),"TestShare",str(mount),"--ready-event",missing]
        result=subprocess.run(command,capture_output=True,text=True,timeout=15)
        if result.returncode==0 or "Cannot open mount control events" not in (result.stdout+result.stderr):
            raise AssertionError(f"Invalid readiness event was not rejected cleanly: exit={result.returncode}; out={result.stdout!r}; err={result.stderr!r}")
        if mount.exists():
            raise AssertionError("Invalid readiness event created a mount point")
        server.thread.join(10)
        if server.thread.is_alive() or server.error or server.calls:
            raise AssertionError(f"Invalid readiness event did not clean up before 9P mount: {server.error!r}; calls={server.calls}")
    print("Invalid readiness event exited without 9P initialization or mount")

if __name__=="__main__":
    if len(sys.argv)==3 and sys.argv[1]=="--check-read-maps":
        mount=pathlib.Path(sys.argv[2])
        with (mount/"hello.txt").open("rb") as source:
            with mmap.mmap(source.fileno(),0,access=mmap.ACCESS_READ) as mapped:
                assert mapped[:]==b"Hello 9P"
        check_image_section(mount/"image.exe")
    elif len(sys.argv)==3 and sys.argv[1]=="--check-write-map":
        with pathlib.Path(sys.argv[2]).open("r+b") as stream:
            with mmap.mmap(stream.fileno(),0,access=mmap.ACCESS_WRITE) as mapped:
                assert mapped[17003:17122]==(bytes(range(251))*1000)[17003:17122]
                mapped[30001:30004]=b"MAP"
                mapped.flush()
            os.fsync(stream.fileno())
    else:
        binary=str(pathlib.Path(sys.argv[1]).resolve())
        run_cli_rejections(binary)
        run_ready_event(binary)
        run_invalid_ready_event(binary)
        run(binary,False)
        run(binary,True)
        run(binary,False,mappings=True)
        run(binary,True,mappings=True)
        run(binary,True,volume_alias="UniqueAlias")
