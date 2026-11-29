"""Exercise installer failures without changing services or system files."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest


class FilesystemInstallerSandbox:
    """Run copied installers with every system path remapped into a temp root."""

    def __init__(self, parent, name):
        self.root = Path(parent) / name
        self.root.mkdir(parents=True)
        self.system = self.root / "system"
        self.source = self.root / "source"
        self.bin = self.root / "mock-bin"
        self.log = self.root / "calls.log"
        self.state = self.root / "active-services"
        self.windows_shell = os.name != "posix" and bool(os.environ.get("NANABOX_INSTALL_TEST_SHELL"))
        for path in (
            self.system / "opt/nanabox-gns",
            self.system / "etc/systemd/system",
            self.system / "var/lib/nanabox-gns/exchange",
            self.system / "usr/local/bin",
            self.system / "run/nanabox-gns",
            self.system / "tmp",
            self.source,
            self.bin,
        ):
            path.mkdir(parents=True, exist_ok=True)
        guest_tool = Path(__file__).resolve().parents[1] / "GuestTool"
        for name in ("InstallLinuxGuest.sh", "InstallLinuxGuestFilesystem.sh", "UninstallLinuxGuest.sh"):
            original = (guest_tool / name).read_text(encoding="utf-8")
            replacements = {
                "/etc/systemd/system": self.posix_path(self.system / "etc/systemd/system"),
                "/etc/systemd": self.posix_path(self.system / "etc/systemd"),
                "/etc": self.posix_path(self.system / "etc"),
                "/opt/nanabox-gns": self.posix_path(self.system / "opt/nanabox-gns"),
                "/opt": self.posix_path(self.system / "opt"),
                "/var/lib/nanabox-gns": self.posix_path(self.system / "var/lib/nanabox-gns"),
                "/var": self.posix_path(self.system / "var"),
                "/usr/local/bin": self.posix_path(self.system / "usr/local/bin"),
                "/run/nanabox-gns": self.posix_path(self.system / "run/nanabox-gns"),
            }
            roots = re.compile(r"/(?:etc/systemd/system|etc/systemd|etc|opt/nanabox-gns|opt|var/lib/nanabox-gns|var|usr/local/bin|run/nanabox-gns)(?=/|\s|$|[\"'])")
            original = roots.sub(lambda match: replacements[match.group(0)], original)
            copied = self.source / name
            with copied.open("w", encoding="utf-8", newline="\n") as stream:
                stream.write(original)
            copied.chmod(0o755)

        self.file_server = self.source / "nanabox-guest-files"
        self.file_server.write_text("#!/bin/sh\nprintf 'default-server\\n'\n", encoding="utf-8")
        self.file_server.chmod(0o644)  # ZIP packages need not preserve executable mode.
        arm64 = self.source / "linux-arm64/nanabox-guest-files"
        arm64.parent.mkdir()
        arm64.write_text("#!/bin/sh\nprintf 'arm64-server\\n'\n", encoding="utf-8")
        arm64.chmod(0o644)
        core = self.source / "nanabox-guest-tool"
        core.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
        core.chmod(0o755)
        installed_core = self.system / "opt/nanabox-gns/nanabox-guest-tool"
        installed_core.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
        installed_core.chmod(0o755)
        (self.source / "nanabox-guest-tool.service").write_text("[Service]\n", encoding="utf-8")
        (self.source / "nanabox-gns.service").write_text("[Service]\n", encoding="utf-8")

        self._mock("id", "printf '%s\\n' \"${INSTALL_TEST_UID:-0}\"\n")
        self._mock("uname", "printf '%s\\n' \"${INSTALL_TEST_ARCH:-x86_64}\"\n")
        self._mock("stat", r'''
format=$2; shift 2
[ "$1" = -- ] && shift
path=$1
if [ "$format" = %u ] && [ "${INSTALL_TEST_UID_PATH:-}" = "$path" ]; then
    printf '%s\n' "${INSTALL_TEST_PATH_UID:-1000}"
elif [ "$format" = %a ] && [ "${INSTALL_TEST_MODE_PATH:-}" = "$path" ]; then
    printf '%s\n' "${INSTALL_TEST_PATH_MODE:-777}"
elif [ "$format" = %u ]; then printf '0\n'
else printf '755\n'; fi
''')
        self._mock("systemctl", r'''
printf 'systemctl %s\n' "$*" >> "$INSTALL_TEST_CALLS"
case "$1" in
    cat)
        case " ${INSTALL_TEST_SERVICES:-} " in *" $2 "*) exit 0 ;; *) exit 1 ;; esac ;;
    show)
        [ -n "${INSTALL_TEST_FRAGMENT:-}" ] && printf '%s\n' "$INSTALL_TEST_FRAGMENT"
        exit 0 ;;
    is-active)
        [ -f "$INSTALL_TEST_ACTIVE_FILE" ] || exit 1
        while IFS= read -r service; do [ "$service" = "$3" ] && exit 0; done < "$INSTALL_TEST_ACTIVE_FILE"
        exit 1 ;;
    enable)
        last=
        for last do :; done
        printf '%s\n' "$last" >> "$INSTALL_TEST_ACTIVE_FILE"
        exit 0 ;;
    stop|disable|restart) exit "${INSTALL_TEST_SYSTEMCTL_FAIL:-0}" ;;
    *) exit "${INSTALL_TEST_SYSTEMCTL_FAIL:-0}" ;;
esac
''')
        self._mock("mktemp", r'''
printf 'mktemp %s\n' "$*" >> "$INSTALL_TEST_CALLS"
if [ "$1" = -d ]; then
    exec /usr/bin/mktemp -d "$INSTALL_TEST_SANDBOX/tmp/build.XXXXXXXX"
fi
case "$1" in "$INSTALL_TEST_SANDBOX"/*) exec /usr/bin/mktemp "$1" ;; *) exit 92 ;; esac
''')
        self._mock("install", r'''
printf 'install %s\n' "$*" >> "$INSTALL_TEST_CALLS"
directory=0; mode=0755
while [ "$#" -gt 0 ]; do
    case "$1" in
        -d) directory=1; shift ;;
        -o|-g) shift 2 ;;
        -m) mode=$2; shift 2 ;;
        --) shift; break ;;
        *) break ;;
    esac
done
if [ "$directory" -eq 1 ]; then
    for target do case "$target" in "$INSTALL_TEST_SANDBOX"/*) mkdir -p "$target" ;; *) exit 93 ;; esac; done
else
    source=$1; target=$2
    case "$target" in "$INSTALL_TEST_SANDBOX"/*) cp "$source" "$target"; /bin/chmod "$mode" "$target" ;; *) exit 93 ;; esac
fi
''')
        self._mock("mv", r'''
printf 'mv %s\n' "$*" >> "$INSTALL_TEST_CALLS"
count=0; [ -f "$INSTALL_TEST_MV_COUNT" ] && read -r count < "$INSTALL_TEST_MV_COUNT"
count=$((count + 1)); printf '%s\n' "$count" > "$INSTALL_TEST_MV_COUNT"
[ "${INSTALL_TEST_FAIL_MV_AT:-0}" = "$count" ] && exit 94
for path do case "$path" in -*) ;; "$INSTALL_TEST_SANDBOX"/*) ;; *) exit 95 ;; esac; done
exec /bin/mv "$@"
''')
        self._mock("chown", r'''
printf 'chown %s\n' "$*" >> "$INSTALL_TEST_CALLS"
for path do case "$path" in root:root|-*) ;; "$INSTALL_TEST_SANDBOX"/*) ;; *) exit 96 ;; esac; done
exit 0
''')
        self._mock("chmod", r'''
printf 'chmod %s\n' "$*" >> "$INSTALL_TEST_CALLS"
for path do case "$path" in 0[0-7][0-7][0-7]|-*) ;; "$INSTALL_TEST_SANDBOX"/*) ;; *) exit 97 ;; esac; done
exec /bin/chmod "$@"
''')
        self._mock("grep", r'''
printf 'grep %s\n' "$*" >> "$INSTALL_TEST_CALLS"
for path do case "$path" in "$INSTALL_TEST_SANDBOX"/*|-*) ;; *) ;; esac; done
exec /usr/bin/grep "$@"
''')
        self._mock("rm", r'''
printf 'rm %s\n' "$*" >> "$INSTALL_TEST_CALLS"
for path do case "$path" in -*) ;; "$INSTALL_TEST_SANDBOX"/*) ;; *) exit 98 ;; esac; done
exec /bin/rm "$@"
''')
        self._mock("rmdir", r'''
printf 'rmdir %s\n' "$*" >> "$INSTALL_TEST_CALLS"
for path do case "$path" in -*) ;; "$INSTALL_TEST_SANDBOX"/*) ;; *) exit 99 ;; esac; done
exec /bin/rmdir "$@"
''')
        self._mock("readlink", r'''
printf 'readlink %s\n' "$*" >> "$INSTALL_TEST_CALLS"
for path do case "$path" in "$INSTALL_TEST_SANDBOX"/*) ;; *) exit 100 ;; esac; done
exec /usr/bin/readlink "$@"
''')
        self._mock("sh", r'''
printf 'sh %s\n' "$*" >> "$INSTALL_TEST_CALLS"
case "$1" in "$INSTALL_TEST_SOURCE"/*) exec /bin/sh "$@" ;; *) exit 101 ;; esac
''')

    def _mock(self, name, body):
        path = self.bin / name
        with path.open("w", encoding="utf-8", newline="\n") as stream:
            stream.write("#!/bin/sh\nset -eu\n" + body)
        path.chmod(0o755)

    def posix_path(self, path):
        if not self.windows_shell:
            return str(path)
        shell = Path(os.environ["NANABOX_INSTALL_TEST_SHELL"])
        cygpath = shell.with_name("cygpath.exe")
        result = subprocess.run([str(cygpath), "-u", str(path)], capture_output=True, text=True, check=True)
        return result.stdout.strip()

    def env(self, **extra):
        env = dict(os.environ)
        env.update({
            "PATH": (self.posix_path(self.bin) + ":/usr/bin:/bin") if self.windows_shell else
                    str(self.bin) + os.pathsep + env.get("PATH", "/usr/bin:/bin"),
            "INSTALL_TEST_ROOT": self.posix_path(self.root),
            "INSTALL_TEST_SANDBOX": self.posix_path(self.system),
            "INSTALL_TEST_SOURCE": self.posix_path(self.source),
            "INSTALL_TEST_CALLS": self.posix_path(self.log),
            "INSTALL_TEST_ACTIVE_FILE": self.posix_path(self.state),
            "INSTALL_TEST_MV_COUNT": self.posix_path(self.root / "mv-count"),
            "MSYS": "winsymlinks:nativestrict",
        })
        for key, value in extra.items():
            if self.windows_shell and key in ("INSTALL_TEST_UID_PATH", "INSTALL_TEST_MODE_PATH", "INSTALL_TEST_FRAGMENT"):
                value = self.posix_path(value)
            env[key] = str(value)
        return env

    def run(self, script, *args, **extra_env):
        path = self.source / script
        shell = os.environ.get("NANABOX_INSTALL_TEST_SHELL", "/bin/sh")
        script_path = self.posix_path(path) if self.windows_shell else str(path)
        return subprocess.run([shell, script_path, *args], cwd=self.source, env=self.env(**extra_env),
                              capture_output=True, text=True, timeout=30)

    def calls(self):
        return self.log.read_text(encoding="utf-8").splitlines() if self.log.exists() else []

    def system_path(self, path):
        return self.system / path


@unittest.skipUnless(os.name == "posix", "Requires a POSIX shell")
class InstallLinuxGuestTests(unittest.TestCase):
    def run_installer(self, options):
        source = Path(__file__).resolve().parents[1] / "GuestTool" / "InstallLinuxGuest.sh"
        with tempfile.TemporaryDirectory(prefix="nanabox-install-test-") as directory:
            root = Path(directory)
            installer = root / "InstallLinuxGuest.sh"
            shutil.copyfile(source, installer)
            commands = root / "bin"
            commands.mkdir()
            calls = root / "calls"

            def executable(path, text):
                path.write_text("#!/bin/sh\nset -eu\n" + text, encoding="utf-8")
                path.chmod(0o755)

            executable(commands / "id", "printf '0\\n'\n")
            executable(root / "nanabox-guest-tool", '''
case "$1" in --self-test|--check-bind-support) exit 0 ;; *) exit 98 ;; esac
''')
            executable(commands / "cc", "echo 'Injected C compiler failure' >&2\nexit 97\n")
            executable(commands / "systemctl", '''
printf '%s\\n' "$*" >> "$INSTALL_TEST_CALLS"
if [ "$*" = 'is-active --quiet systemd-resolved.service' ]; then exit 1; fi
exit 0
''')
            executable(commands / "install", '''
printf 'MUTATION install\\n' >> "$INSTALL_TEST_CALLS"
exit 99
''')
            environment = dict(os.environ, PATH=str(commands) + os.pathsep + os.environ["PATH"],
                               INSTALL_TEST_CALLS=str(calls))
            result = subprocess.run(["/bin/sh", str(installer), "--disable-plan9", *options],
                                    env=environment, capture_output=True, text=True, timeout=30)
            return result, calls.read_text().splitlines() if calls.exists() else []

    def test_missing_resolver_does_not_stop_services(self):
        result, calls = self.run_installer(["--enable-dns-tunnel"])
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("DNS tunneling requires active systemd-resolved.", result.stderr)
        self.assertEqual(calls, ["is-active --quiet systemd-resolved.service"])

    def test_compile_failure_does_not_stop_services(self):
        result, calls = self.run_installer(["--enable-bind-coordination"])
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Injected C compiler failure", result.stderr)
        self.assertEqual(calls, [])


@unittest.skipUnless(os.name == "posix" or os.environ.get("NANABOX_INSTALL_TEST_SHELL"), "Requires a POSIX shell")
class InstallLinuxGuestFilesystemTests(unittest.TestCase):
    def setUp(self):
        base = os.environ.get("NANABOX_LINUX_INSTALL_TEST_ROOT")
        self.temp = tempfile.TemporaryDirectory(prefix="nanabox-fs-install-", dir=base)
        self.parent = Path(self.temp.name)

    def tearDown(self):
        self.temp.cleanup()

    def sandbox(self, name):
        return FilesystemInstallerSandbox(self.parent, name)

    def assert_no_system_mutations(self, case):
        mutating = ("install ", "mv ", "chown ", "chmod ", "mktemp ", "rm ",
                    "systemctl stop ", "systemctl disable ", "systemctl enable ",
                    "systemctl daemon-reload")
        for call in case.calls():
            self.assertFalse(call.startswith(mutating), f"unexpected mutation during rejected preflight: {call}")

    def assert_native_symlink_fixture(self, path):
        self.assertTrue(path.is_symlink(), "fixture is not a native symlink")
        if os.name == "nt":
            attributes = os.lstat(path).st_file_attributes
            self.assertTrue(attributes & 0x400, "fixture lacks FILE_ATTRIBUTE_REPARSE_POINT")

    def test_shell_syntax_for_installers(self):
        case = self.sandbox("syntax")
        shell = os.environ.get("NANABOX_INSTALL_TEST_SHELL", "/bin/sh")
        for name in ("InstallLinuxGuest.sh", "InstallLinuxGuestFilesystem.sh", "UninstallLinuxGuest.sh"):
            result = subprocess.run([shell, "-n", case.posix_path(case.source / name) if case.windows_shell else str(case.source / name)],
                                    cwd=case.source, env=case.env(), capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)

    def test_standalone_default_readonly_and_explicit_write_units(self):
        for name, args, writable in (
            ("readonly", (), False),
            ("write", ("--allow-write",), True),
        ):
            with self.subTest(mode=name):
                case = self.sandbox(name)
                result = case.run("InstallLinuxGuestFilesystem.sh", *args)
                self.assertEqual(result.returncode, 0, result.stderr)
                target = case.system_path("opt/nanabox-gns/nanabox-guest-files")
                unit = case.system_path("etc/systemd/system/nanabox-guest-files.service")
                self.assertEqual(target.read_text(encoding="utf-8"), "#!/bin/sh\nprintf 'default-server\\n'\n")
                text = unit.read_text(encoding="utf-8")
                self.assertIn("RestrictAddressFamilies=AF_UNIX AF_VSOCK", text)
                if writable:
                    self.assertIn("ExecStart=" + case.posix_path(target) + " -all-roots -allow-write", text)
                    self.assertIn("CapabilityBoundingSet=CAP_DAC_READ_SEARCH CAP_DAC_OVERRIDE CAP_FOWNER", text)
                    self.assertNotIn("ReadOnlyPaths=/", text)
                else:
                    self.assertIn("ExecStart=" + case.posix_path(target) + " -all-roots\n", text)
                    self.assertIn("CapabilityBoundingSet=CAP_DAC_READ_SEARCH\n", text)
                    self.assertIn("ReadOnlyPaths=/", text)
                self.assertEqual(sum(line.startswith("mv ") for line in case.calls()), 2)
                self.assertTrue(any(line.startswith("chown root:root ") for line in case.calls()))
                self.assertTrue(any(line.startswith("chmod 0644 ") for line in case.calls()))

    def test_standalone_rejects_bad_arguments_without_writes(self):
        for name, args, expected in (
            ("unknown", ("--unknown",), 2),
            ("missing-executable", ("--executable",), 2),
        ):
            with self.subTest(name=name):
                case = self.sandbox(name)
                result = case.run("InstallLinuxGuestFilesystem.sh", *args)
                self.assertEqual(result.returncode, expected)
                self.assert_no_system_mutations(case)

        case = self.sandbox("wrapper-write-needs-enable")
        result = case.run("InstallLinuxGuest.sh", "--allow-guest-filesystem-write")
        self.assertEqual(result.returncode, 2)
        self.assertIn("requires --enable-guest-filesystem", result.stderr)
        self.assert_no_system_mutations(case)

    def test_standalone_rejects_untrusted_directories_and_units(self):
        cases = (
            ("wrong-owner", {"INSTALL_TEST_UID_PATH": None, "INSTALL_TEST_PATH_UID": "1000"}),
            ("writable-mode", {"INSTALL_TEST_MODE_PATH": None, "INSTALL_TEST_PATH_MODE": "777"}),
        )
        for name, overrides in cases:
            with self.subTest(name=name):
                case = self.sandbox(name)
                path = str(case.system_path("opt")) if name == "wrong-owner" else str(case.system_path("etc"))
                overrides = dict(overrides)
                key = "INSTALL_TEST_UID_PATH" if name == "wrong-owner" else "INSTALL_TEST_MODE_PATH"
                overrides[key] = path
                result = case.run("InstallLinuxGuestFilesystem.sh", **overrides)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("root-owned" if name == "wrong-owner" else "writable by other users", result.stderr)
                self.assert_no_system_mutations(case)

    def test_standalone_rejects_symlinked_install_directory(self):
        case = self.sandbox("symlinked-directory")
        shutil.rmtree(case.system / "opt/nanabox-gns")
        outside = case.system / "safe-alternate"
        outside.mkdir()
        try:
            os.symlink(outside, case.system / "opt/nanabox-gns", target_is_directory=True)
        except OSError as error:
            self.skipTest(f"test filesystem does not permit private symlink creation: {error}")
        self.assert_native_symlink_fixture(case.system / "opt/nanabox-gns")
        result = case.run("InstallLinuxGuestFilesystem.sh")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Unsafe directory", result.stderr)
        self.assert_no_system_mutations(case)

    def test_standalone_rejects_foreign_unit_and_foreign_fragment(self):
        case = self.sandbox("foreign-unit")
        unit = case.system_path("etc/systemd/system/nanabox-guest-files.service")
        unit.write_text("# owned by somebody else\n", encoding="utf-8")
        result = case.run("InstallLinuxGuestFilesystem.sh",
                          INSTALL_TEST_FRAGMENT=str(unit))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("belongs to another installation", result.stderr)
        self.assertEqual(unit.read_text(encoding="utf-8"), "# owned by somebody else\n")
        self.assert_no_system_mutations(case)

        case = self.sandbox("foreign-fragment")
        result = case.run("InstallLinuxGuestFilesystem.sh",
                          INSTALL_TEST_FRAGMENT=str(case.system_path("etc/systemd/system/other.service")))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("already used by another unit", result.stderr)
        self.assert_no_system_mutations(case)

    def test_failed_second_staged_rename_preserves_exported_data(self):
        case = self.sandbox("rename-failure")
        unit = case.system_path("etc/systemd/system/nanabox-guest-files.service")
        target = case.system_path("opt/nanabox-gns/nanabox-guest-files")
        unit.write_text("# Managed by NanaBox Guest Filesystem\nold-unit\n", encoding="utf-8")
        target.write_text("old-server\n", encoding="utf-8")
        exchange = case.system_path("var/lib/nanabox-gns/exchange")
        exchange.mkdir(parents=True, exist_ok=True)
        exported = exchange / "must-survive.img"
        exported.write_bytes(b"guest data sentinel")
        result = case.run("InstallLinuxGuestFilesystem.sh", INSTALL_TEST_FAIL_MV_AT="2",
                          INSTALL_TEST_FRAGMENT=str(unit), INSTALL_TEST_ACTIVE="nanabox-guest-files.service")
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(unit.read_text(encoding="utf-8"), "# Managed by NanaBox Guest Filesystem\nold-unit\n")
        self.assertEqual(target.read_text(encoding="utf-8"), "#!/bin/sh\nprintf 'default-server\\n'\n")
        self.assertEqual(exported.read_bytes(), b"guest data sentinel")
        self.assertFalse(list(unit.parent.glob(".nanabox-guest-files.*")))

    def test_core_wrapper_preflight_arch_selection_and_write_optin(self):
        for name, arch, args, expected_binary, writable in (
            ("core-default", "x86_64", ("--enable-guest-filesystem",), "default-server", False),
            ("core-arm64-write", "aarch64", ("--enable-guest-filesystem", "--allow-guest-filesystem-write"), "arm64-server", True),
        ):
            with self.subTest(name=name):
                case = self.sandbox(name)
                result = case.run("InstallLinuxGuest.sh", "--disable-plan9", *args, INSTALL_TEST_ARCH=arch)
                self.assertEqual(result.returncode, 0, result.stderr)
                target = case.system_path("opt/nanabox-gns/nanabox-guest-files")
                unit = case.system_path("etc/systemd/system/nanabox-guest-files.service")
                self.assertIn(expected_binary, target.read_text(encoding="utf-8"))
                text = unit.read_text(encoding="utf-8")
                self.assertIn("-all-roots", text)
                self.assertEqual("-allow-write" in text, writable)
                self.assertEqual("ReadOnlyPaths=/" in text, not writable)
                self.assertTrue(any(line.startswith("systemctl enable --now nanabox-guest-files.service") for line in case.calls()))
                selected = (case.source / "linux-arm64/nanabox-guest-files") if arch == "aarch64" else case.file_server
                expected = "sh " + case.posix_path(case.source / "InstallLinuxGuestFilesystem.sh") + " --executable " + case.posix_path(selected)
                if writable:
                    expected += " --allow-write"
                self.assertIn(expected, case.calls())

        case = self.sandbox("core-missing-package")
        (case.source / "InstallLinuxGuestFilesystem.sh").unlink()
        result = case.run("InstallLinuxGuest.sh", "--disable-plan9", "--enable-guest-filesystem")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("must be packaged together", result.stderr)
        self.assert_no_system_mutations(case)

    def test_uninstaller_does_not_treat_missing_service_as_installed(self):
        case = self.sandbox("uninstall-missing")
        unit = case.system_path("etc/systemd/system/nanabox-guest-files.service")
        binary = case.system_path("opt/nanabox-gns/nanabox-guest-files")
        unit.write_text("# Managed by NanaBox Guest Filesystem\n", encoding="utf-8")
        binary.write_bytes(b"installed guest server")
        exported = case.system_path("var/lib/nanabox-gns/exchange/export.img")
        exported.write_bytes(b"keep this guest data")
        result = case.run("UninstallLinuxGuest.sh")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(any(line == "systemctl disable --now nanabox-guest-files.service" for line in case.calls()))
        self.assertTrue(unit.exists(), "uninstaller removed an on-disk unit absent from systemd")
        self.assertTrue(binary.exists(), "uninstaller removed binary for an unregistered service")
        self.assertEqual(exported.read_bytes(), b"keep this guest data")

    def test_uninstaller_rejects_untrusted_directories_before_removal(self):
        for name, key, path, value_key, value, reason in (
            ("owner", "INSTALL_TEST_UID_PATH", "etc", "INSTALL_TEST_PATH_UID", "1000", "Unsafe guest filesystem installation directory"),
            ("mode", "INSTALL_TEST_MODE_PATH", "etc/systemd", "INSTALL_TEST_PATH_MODE", "777", "permits untrusted writes"),
        ):
            with self.subTest(name=name):
                case = self.sandbox("uninstall-unsafe-" + name)
                unit = case.system_path("etc/systemd/system/nanabox-guest-files.service")
                binary = case.system_path("opt/nanabox-gns/nanabox-guest-files")
                unit.write_text("# Managed by NanaBox Guest Filesystem\n", encoding="utf-8")
                binary.write_bytes(b"must survive preflight")
                env = {key: str(case.system_path(path)), value_key: value}
                env["INSTALL_TEST_SERVICES"] = "nanabox-guest-files.service"
                result = case.run("UninstallLinuxGuest.sh", **env)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(reason, result.stderr)
                self.assert_no_system_mutations(case)
                self.assertTrue(unit.exists())
                self.assertEqual(binary.read_bytes(), b"must survive preflight")

    def test_uninstaller_rejects_symlinked_directory(self):
        case = self.sandbox("uninstall-symlink")
        systemd = case.system / "etc/systemd"
        shutil.rmtree(systemd)
        alternate = case.system / "alternate-systemd"
        alternate.mkdir()
        try:
            os.symlink(alternate, systemd, target_is_directory=True)
        except OSError as error:
            self.skipTest(f"test filesystem does not permit private symlink creation: {error}")
        self.assert_native_symlink_fixture(systemd)
        result = case.run("UninstallLinuxGuest.sh", INSTALL_TEST_SERVICES="nanabox-guest-files.service")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Unsafe guest filesystem installation directory", result.stderr)
        self.assert_no_system_mutations(case)

    def test_uninstaller_removes_only_recognized_service_and_keeps_exports(self):
        case = self.sandbox("uninstall-owned")
        unit = case.system_path("etc/systemd/system/nanabox-guest-files.service")
        binary = case.system_path("opt/nanabox-gns/nanabox-guest-files")
        unit.write_text("# Managed by NanaBox Guest Filesystem\n", encoding="utf-8")
        binary.write_bytes(b"installed guest server")
        exported = case.system_path("var/lib/nanabox-gns/exchange/export.img")
        exported.write_bytes(b"keep this guest data")
        result = case.run("UninstallLinuxGuest.sh", INSTALL_TEST_SERVICES="nanabox-guest-files.service",
                          INSTALL_TEST_FRAGMENT=str(unit))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(unit.exists())
        self.assertFalse(binary.exists())
        self.assertEqual(exported.read_bytes(), b"keep this guest data")
        self.assertTrue(any(line == "systemctl disable --now nanabox-guest-files.service" for line in case.calls()))

        case = self.sandbox("uninstall-foreign-fragment")
        unit = case.system_path("etc/systemd/system/nanabox-guest-files.service")
        binary = case.system_path("opt/nanabox-gns/nanabox-guest-files")
        unit.write_text("# Managed by NanaBox Guest Filesystem\n", encoding="utf-8")
        binary.write_bytes(b"preserve foreign service")
        exported = case.system_path("var/lib/nanabox-gns/exchange/export.img")
        exported.write_bytes(b"keep this guest data")
        result = case.run("UninstallLinuxGuest.sh", INSTALL_TEST_SERVICES="nanabox-guest-files.service",
                          INSTALL_TEST_FRAGMENT=str(case.system_path("etc/systemd/system/foreign.service")))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Foreign guest filesystem service unit", result.stderr)
        self.assertTrue(unit.exists())
        self.assertEqual(binary.read_bytes(), b"preserve foreign service")
        self.assertEqual(exported.read_bytes(), b"keep this guest data")
        self.assertFalse(any(line == "systemctl disable --now nanabox-guest-files.service" for line in case.calls()))


if __name__ == "__main__":
    unittest.main()
