"""Exercise installer failures without changing services or system files."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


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


if __name__ == "__main__":
    unittest.main()
