"""Exercise the guest 9P server through the production WinFsp client.

All exports are private temporary directories. The server only listens on an
ephemeral loopback TCP port selected by its test-only command line option.
"""
import argparse
import ctypes
import hashlib
import json
import os
import pathlib
import signal
import subprocess
import tempfile
import time
import uuid

from WinFspPlan9Integration import kernel

CREATE_NEW_PROCESS_GROUP = 0x00000200
STARTF_USESHOWWINDOW = 0x00000001
SW_HIDE = 0
ACTIVE_SERVERS = []


def hidden_startup():
    startup = subprocess.STARTUPINFO()
    startup.dwFlags |= STARTF_USESHOWWINDOW
    startup.wShowWindow = SW_HIDE
    return startup


def write_initial_export(root):
    root.mkdir(parents=True, exist_ok=True)
    (root / "hello.txt").write_bytes(b"Hello guest 9P")
    (root / "Unicode-世界.txt").write_bytes("UTF-8 世界".encode("utf-8"))
    (root / "comma,semicolon;.txt").write_bytes(b"punctuation")
    (root / "tilde~name.txt").write_bytes(b"escaped tilde")
    nested = root / "existing" / "child"
    nested.mkdir(parents=True)
    (nested / "nested.txt").write_bytes(b"nested file")
    large = os.urandom(8 * 1024 * 1024 + 193)
    (root / "large.bin").write_bytes(large)
    escaped = [("tilde~7Ename.txt", b"escaped tilde")]
    conditional = []
    unavailable = []
    # Windows normally trims trailing spaces/periods. Try the extended path
    # namespace in this disposable export so Linux-style names are covered
    # when the underlying volume permits them.
    for name, visible in (("linux-trailing.", "linux-trailing~2E"),
                          ("linux-space ", "linux-space~20")):
        extended = "\\\\?\\" + str(root).rstrip("\\") + "\\" + name
        try:
            with open(extended, "wb") as stream:
                stream.write(("escaped " + name).encode("utf-8"))
            conditional.append((visible, ("escaped " + name).encode("utf-8")))
        except OSError as error:
            unavailable.append({"name": name, "reason": str(error)})
    return large, escaped, conditional, unavailable


def start_server(executable, root, writable, log_path):
    command = [executable, "-root", str(root), "-test-tcp", "127.0.0.1:0"]
    if writable:
        command.append("-allow-write")
    log = log_path.open("wb")
    process = subprocess.Popen(command, stdin=subprocess.DEVNULL,
                               stdout=subprocess.PIPE, stderr=log, text=True,
                               encoding="utf-8", errors="replace",
                               creationflags=CREATE_NEW_PROCESS_GROUP | 0x00000010,
                               startupinfo=hidden_startup())
    try:
        line = process.stdout.readline()
        if not line:
            raise RuntimeError("Guest server exited before publishing its loopback address")
        ready = json.loads(line)
        if ready.get("Protocol") != "9P2000.L" or ready.get("ReadOnly") != (not writable):
            raise AssertionError(f"Unexpected guest server readiness record: {ready}")
        host, port = ready["Address"].rsplit(":", 1)
        if host != "127.0.0.1" or not 0 < int(port) < 65536:
            raise AssertionError(f"Guest server did not bind an ephemeral IPv4 loopback port: {ready}")
        ACTIVE_SERVERS.append((process, log))
        return process, log, int(port)
    except Exception:
        if process.poll() is None:
            process.kill()
            process.wait(timeout=10)
        log.close()
        raise


def stop_server(process, log):
    if process.poll() is None:
        try:
            # The helper console is created hidden so Go can receive its normal
            # interrupt signal without leaving a visible terminal window.
            kernel.FreeConsole()
            if not kernel.AttachConsole(process.pid):
                raise ctypes.WinError(ctypes.get_last_error())
            kernel.SetConsoleCtrlHandler(None, True)
            try:
                if not kernel.GenerateConsoleCtrlEvent(signal.CTRL_BREAK_EVENT, process.pid):
                    raise ctypes.WinError(ctypes.get_last_error())
            finally:
                kernel.FreeConsole()
                kernel.SetConsoleCtrlHandler(None, False)
            code = process.wait(timeout=15)
        except Exception as error:
            if process.poll() is None:
                process.kill()
                process.wait(timeout=10)
            log.close()
            raise RuntimeError(f"Guest server did not stop cleanly on Ctrl-Break: {error}") from error
    else:
        code = process.returncode
    log.close()
    if process.stdout:
        process.stdout.close()
    ACTIVE_SERVERS[:] = [(p, f) for p, f in ACTIVE_SERVERS if p is not process]
    if code != 0:
        raise AssertionError(f"Guest server exited with {code}")


class ClientMount:
    def __init__(self, executable, port, mount, readonly=False, alias=None):
        self.executable = executable
        self.port = port
        self.mount = pathlib.Path(mount)
        self.mount_arg = str(self.mount)
        self.readonly = readonly
        self.alias = alias
        self.event_name = "Local\\NanaBox.GuestFilesystem." + uuid.uuid4().hex
        self.stop_event = kernel.CreateEventW(None, 0, 0, self.event_name)
        self.busy_event = kernel.CreateEventW(None, 0, 0, self.event_name + ".Busy")
        if not self.stop_event or not self.busy_event:
            raise ctypes.WinError(ctypes.get_last_error())
        self.log_path = None
        self.log_file = None
        self.process = None

    def start(self, log_path):
        self.log_path = pathlib.Path(log_path)
        self.log_file = self.log_path.open("wb")
        command = [self.executable, "--test-loopback", str(self.port), "root",
                   self.mount_arg, "--stop-event", self.event_name,
                   "--busy-event", self.event_name + ".Busy"]
        if self.readonly:
            command.append("--read-only")
        if self.alias:
            command.extend(["--volume-prefix", self.alias])
        self.process = subprocess.Popen(command, stdin=subprocess.DEVNULL,
                                        stdout=self.log_file, stderr=subprocess.STDOUT,
                                        creationflags=0x08000000)
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            if self.process.poll() is not None:
                raise RuntimeError(f"WinFsp client exited {self.process.returncode}: {self.read_log()}")
            if (self.mount / "hello.txt").exists():
                return
            time.sleep(0.1)
        raise TimeoutError(f"WinFsp mount did not become ready: {self.read_log()}")

    def read_log(self):
        if self.log_file:
            self.log_file.flush()
        try:
            return self.log_path.read_text(encoding="utf-8", errors="replace")
        except OSError:
            return ""

    def close(self):
        if self.process and self.process.poll() is None:
            kernel.SetEvent(self.stop_event)
            try:
                code = self.process.wait(timeout=25)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait(timeout=10)
                raise AssertionError("WinFsp client did not unmount after its private stop event")
            if code != 0:
                raise AssertionError(f"WinFsp client exit={code}: {self.read_log()}")
        if self.log_file:
            self.log_file.close()
        for handle in (self.stop_event, self.busy_event):
            if handle:
                kernel.CloseHandle(handle)


def free_drive_mountpoint():
    used = kernel.GetLogicalDrives()
    for code in range(ord("Z"), ord("C"), -1):
        if not used & (1 << (code - ord("A"))):
            return code, pathlib.Path(chr(code) + ":\\"), chr(code) + ":"
    raise RuntimeError("No free drive letter for the UNC alias fixture")


def assert_readonly_server(server_exe, client_exe, output, temp_root, state):
    export = temp_root / "readonly-export"
    expected_large, escaped, conditional, unavailable = write_initial_export(export)
    process, log, port = start_server(server_exe, export, False, output / "server-readonly.log")
    mount = temp_root / "readonly-mount"
    client = ClientMount(client_exe, port, mount)
    try:
        client.start(output / "client-readonly.log")
        assert (mount / "hello.txt").read_bytes() == b"Hello guest 9P"
        assert (mount / "Unicode-世界.txt").read_bytes() == (export / "Unicode-世界.txt").read_bytes()
        assert (mount / "comma,semicolon;.txt").read_bytes() == b"punctuation"
        for visible, content in escaped:
            assert (mount / visible).read_bytes() == content
        mounted_names = set(os.listdir(mount))
        conditional_missing = [name for name, _ in conditional if name not in mounted_names]
        for visible, content in conditional:
            if visible in mounted_names:
                assert (mount / visible).read_bytes() == content
        if conditional_missing:
            unavailable.append({"names": conditional_missing,
                                "reason": "Extended Windows names were created in the private export but not exposed by this Windows-hosted server fixture."})
        mounted_large = (mount / "large.bin").read_bytes()
        assert hashlib.sha256(mounted_large).digest() == hashlib.sha256(expected_large).digest()
        assert len(mounted_large) == len(expected_large)
        try:
            (mount / "denied.txt").write_bytes(b"must be denied")
        except OSError:
            pass
        else:
            raise AssertionError("Default read-only guest export accepted create/write")
        assert not (export / "denied.txt").exists()
        try:
            with (mount / "hello.txt").open("r+b") as stream:
                stream.write(b"bad")
        except OSError:
            pass
        else:
            raise AssertionError("Default read-only guest export accepted overwrite")
        assert (export / "hello.txt").read_bytes() == b"Hello guest 9P"
        assert not (export / "existing" / "newdir").exists()
        state["readonly"] = {"initial_files": 5 + len(escaped) + len(conditional), "escaped_names": [x[0] for x in escaped],
                             "conditional_linux_style_names": [x[0] for x in conditional],
                             "escaped_name_unavailable": unavailable,
                             "large_sha256": hashlib.sha256(mounted_large).hexdigest(),
                             "write_create_denied": True, "write_overwrite_denied": True}
    finally:
        client.close()
    deadline = time.monotonic() + 10
    while mount.exists() and time.monotonic() < deadline:
        time.sleep(0.1)
    if mount.exists():
        raise AssertionError("Directory mountpoint remained after WinFsp client unmount")

    # The same live server must accept a fresh client after the previous 9P
    # connection and WinFsp mount have closed.
    remount = temp_root / "readonly-remount"
    second = ClientMount(client_exe, port, remount)
    try:
        second.start(output / "client-readonly-remount.log")
        assert (remount / "large.bin").read_bytes() == expected_large
        state["readonly"]["remount_after_disconnect"] = True
    finally:
        second.close()
    deadline = time.monotonic() + 10
    while remount.exists() and time.monotonic() < deadline:
        time.sleep(0.1)
    if remount.exists():
        raise AssertionError("Second mountpoint remained after unmount")
    stop_server(process, log)
    state["readonly"]["server_shutdown_exit"] = 0


def assert_rw_server(server_exe, client_exe, output, temp_root, state):
    export = temp_root / "rw-export"
    expected_large, escaped, conditional, unavailable = write_initial_export(export)
    process, log, port = start_server(server_exe, export, True, output / "server-rw.log")
    mount = temp_root / "rw-mount"
    client = ClientMount(client_exe, port, mount)
    try:
        client.start(output / "client-rw.log")
        large = mount / "large.bin"
        assert hashlib.sha256(large.read_bytes()).digest() == hashlib.sha256(expected_large).digest()
        for visible, content in escaped:
            assert (mount / visible).read_bytes() == content
        mounted_names = set(os.listdir(mount))
        conditional_missing = [name for name, _ in conditional if name not in mounted_names]
        for visible, content in conditional:
            if visible in mounted_names:
                assert (mount / visible).read_bytes() == content
        if conditional_missing:
            unavailable.append({"names": conditional_missing,
                                "reason": "Extended Windows names were created in the private export but not exposed by this Windows-hosted server fixture."})
        patched = bytearray(expected_large)
        with large.open("r+b") as stream:
            for offset, data in ((317, b"offset-zero-ish"), (1024 * 1024 + 7, bytes(range(251))),
                                 (len(patched) - 900, b"tail-check")):
                stream.seek(offset)
                stream.write(data)
                patched[offset:offset + len(data)] = data
            stream.flush()
            os.fsync(stream.fileno())
            target_size = 5 * 1024 * 1024 + 29
            stream.truncate(target_size)
            del patched[target_size:]
        assert hashlib.sha256(large.read_bytes()).digest() == hashlib.sha256(patched).digest()
        assert hashlib.sha256((export / "large.bin").read_bytes()).digest() == hashlib.sha256(patched).digest()

        folder = mount / "created"
        folder.mkdir()
        file = folder / "é-世界.txt"
        file.write_bytes(b"created through WinFsp")
        renamed = folder / "renamed.txt"
        file.rename(renamed)
        assert renamed.read_bytes() == b"created through WinFsp"
        assert (export / "created" / "renamed.txt").read_bytes() == b"created through WinFsp"
        renamed.unlink()
        folder.rmdir()
        empty_dir_removed = not (export / "created").exists()
        if not empty_dir_removed:
            state.setdefault("issues", []).append({
                "case": "empty directory removal",
                "export_path": str(export / "created"),
                "remains_after_rmdir": True,
                "remaining_entries": [p.name for p in (export / "created").iterdir()],
            })

        truncate = mount / "truncate-me.bin"
        truncate.write_bytes(b"0123456789" * 100)
        with truncate.open("r+b") as stream:
            stream.seek(13)
            stream.write(b"XYZ")
            stream.truncate(29)
        expected = bytearray(b"0123456789" * 100)
        expected[13:16] = b"XYZ"
        del expected[29:]
        assert truncate.read_bytes() == expected
        assert (export / "truncate-me.bin").read_bytes() == expected
        truncate.unlink()
        assert not (export / "truncate-me.bin").exists()
        state["rw"] = {"large_bytes": len(patched), "large_sha256": hashlib.sha256(patched).hexdigest(),
                       "random_offset_writes": 3, "truncate": True, "mkdir_rename_delete": True,
                       "unicode_filename": True, "escaped_names": [x[0] for x in escaped],
                       "conditional_linux_style_names": [x[0] for x in conditional],
                       "escaped_name_unavailable": unavailable,
                       "empty_directory_removed": empty_dir_removed}
    finally:
        client.close()
    deadline = time.monotonic() + 10
    while mount.exists() and time.monotonic() < deadline:
        time.sleep(0.1)
    if mount.exists():
        raise AssertionError("Writable mountpoint remained after unmount")
    stop_server(process, log)
    state["rw"]["server_shutdown_exit"] = 0


def assert_unc_alias(server_exe, client_exe, output, temp_root, state, writable):
    label = "unc-rw" if writable else "unc-readonly"
    export = temp_root / (label + "-export")
    write_initial_export(export)
    process, log, port = start_server(server_exe, export, writable, output / (label + "-server.log"))
    code, mount, mount_arg = free_drive_mountpoint()
    client = ClientMount(client_exe, port, mount, alias="UniqueAlias")
    # ClientMount normally passes its mount path. The network provider requires
    # the bare drive letter while Python accesses the corresponding drive root.
    client.mount_arg = mount_arg
    try:
        client.start(output / (label + "-client.log"))
        share = pathlib.Path("\\\\vm$\\UniqueAlias")
        assert (share / "hello.txt").read_bytes() == (mount / "hello.txt").read_bytes()
        assert (share / "Unicode-世界.txt").read_bytes() == (mount / "Unicode-世界.txt").read_bytes()
        if writable:
            from_unc = share / "from-unc.txt"
            from_unc.write_bytes(b"UNC to drive")
            assert (mount / "from-unc.txt").read_bytes() == b"UNC to drive"
            from_drive = mount / "from-drive.txt"
            from_drive.write_bytes(b"drive to UNC")
            assert (share / "from-drive.txt").read_bytes() == b"drive to UNC"
            assert (export / "from-unc.txt").read_bytes() == b"UNC to drive"
            assert (export / "from-drive.txt").read_bytes() == b"drive to UNC"
        else:
            try:
                (share / "denied-by-unc.txt").write_bytes(b"must be denied")
            except OSError:
                pass
            else:
                raise AssertionError("Default read-only guest server accepted a UNC write")
            assert not (export / "denied-by-unc.txt").exists()
            assert (mount / "hello.txt").read_bytes() == b"Hello guest 9P"
        state[label] = {"mount_drive": chr(code), "unc": "\\\\vm$\\UniqueAlias",
                        "bidirectional_visibility": writable, "readonly_write_denied": not writable}
    finally:
        client.close()
    stop_server(process, log)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("server")
    parser.add_argument("client")
    parser.add_argument("--output-directory", required=True)
    args = parser.parse_args()
    server_exe = str(pathlib.Path(args.server).resolve())
    client_exe = str(pathlib.Path(args.client).resolve())
    output = pathlib.Path(args.output_directory).resolve()
    output.mkdir(parents=True, exist_ok=True)
    state = {"server": server_exe, "client": client_exe, "safety": "temporary export roots; loopback only; no VM", "success": False}
    temp_root = pathlib.Path(tempfile.mkdtemp(prefix="NanaBoxGuest9P-", dir=output))
    state["temporary_export_root"] = str(temp_root)
    try:
        assert_readonly_server(server_exe, client_exe, output, temp_root, state)
        assert_rw_server(server_exe, client_exe, output, temp_root, state)
        assert_unc_alias(server_exe, client_exe, output, temp_root, state, False)
        assert_unc_alias(server_exe, client_exe, output, temp_root, state, True)
        state["success"] = not state.get("issues")
    finally:
        cleanup_errors = []
        for process, log in reversed(ACTIVE_SERVERS[:]):
            try:
                stop_server(process, log)
            except Exception as error:
                cleanup_errors.append(str(error))
        if cleanup_errors:
            state["server_cleanup_errors"] = cleanup_errors
        report = output / "guest-filesystem-loopback.json"
        report.write_text(json.dumps(state, indent=2), encoding="utf-8")
        print(json.dumps(state, indent=2))
    if not state["success"]:
        raise AssertionError("Guest filesystem integration completed with product issues; see report")


if __name__ == "__main__":
    main()
