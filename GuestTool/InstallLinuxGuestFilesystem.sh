#!/bin/sh
# Run inside a Linux guest with systemd, after installing the core GuestTool.
set -eu
if [ "$(id -u)" -ne 0 ]; then echo 'Run as root inside the guest.' >&2; exit 1; fi
source_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
executable="$source_dir/nanabox-guest-files"
case "$(uname -m)" in
    aarch64|arm64)
        if [ -f "$source_dir/linux-arm64/nanabox-guest-files" ]; then
            executable="$source_dir/linux-arm64/nanabox-guest-files"
        fi ;;
esac
write=0
while [ "$#" -gt 0 ]; do
    case "$1" in
        --allow-write) write=1 ;;
        --executable)
            shift
            [ "$#" -gt 0 ] || { echo '--executable requires a path.' >&2; exit 2; }
            executable=$1 ;;
        *) echo "Unknown option: $1" >&2; exit 2 ;;
    esac
    shift
done
command -v systemctl >/dev/null || { echo 'This installer requires systemd.' >&2; exit 1; }
[ -f "$executable" ] && [ ! -L "$executable" ] || {
    echo 'Provide a regular executable guest filesystem server.' >&2; exit 1;
}

assert_directory() {
    [ -d "$1" ] && [ ! -L "$1" ] || { echo "Unsafe directory: $1" >&2; exit 1; }
    [ "$(stat -c %u -- "$1")" = 0 ] || { echo "Directory is not root-owned: $1" >&2; exit 1; }
    mode=$(stat -c %a -- "$1")
    [ $((0$mode & 0022)) -eq 0 ] || { echo "Directory is writable by other users: $1" >&2; exit 1; }
}
for directory in / /opt /opt/nanabox-gns /etc /etc/systemd /etc/systemd/system; do
    assert_directory "$directory"
done
[ -x /opt/nanabox-gns/nanabox-guest-tool ] || { echo 'Install the core GuestTool first.' >&2; exit 1; }
unit=/etc/systemd/system/nanabox-guest-files.service
target=/opt/nanabox-gns/nanabox-guest-files
marker='# Managed by NanaBox Guest Filesystem'
for file in "$unit" "$target"; do
    if [ -L "$file" ] || { [ -e "$file" ] && [ ! -f "$file" ]; }; then
        echo "Unsafe installation destination: $file" >&2; exit 1
    fi
done
if [ -e "$unit" ] && ! grep -Fxq "$marker" "$unit"; then
    echo 'The filesystem service unit belongs to another installation.' >&2; exit 1
fi
# Refuse a differently located service rather than stopping a foreign unit.
fragment=$(systemctl show --property=FragmentPath --value nanabox-guest-files.service 2>/dev/null || true)
if [ -n "$fragment" ] && [ "$fragment" != "$unit" ]; then
    echo 'The filesystem service name is already used by another unit.' >&2; exit 1
fi

staged_binary=
staged_unit=
cleanup() {
    if [ -n "$staged_binary" ]; then rm -f -- "$staged_binary"; fi
    if [ -n "$staged_unit" ]; then rm -f -- "$staged_unit"; fi
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
staged_binary=$(mktemp /opt/nanabox-gns/.guest-files.XXXXXXXX)
install -o root -g root -m 0755 -- "$executable" "$staged_binary"
"$staged_binary" -h >/dev/null 2>&1
staged_unit=$(mktemp /etc/systemd/system/.nanabox-guest-files.XXXXXXXX)
options='-all-roots'
capabilities=CAP_DAC_READ_SEARCH
if [ "$write" -eq 1 ]; then
    options="$options -allow-write"
    capabilities='CAP_DAC_READ_SEARCH CAP_DAC_OVERRIDE CAP_FOWNER'
fi
{
    printf '%s\n' "$marker"
    printf '%s\n' '[Unit]' 'Description=NanaBox Guest Filesystem' 'After=local-fs.target' '' '[Service]' 'Type=simple'
    printf 'ExecStart=/opt/nanabox-gns/nanabox-guest-files %s\n' "$options"
    printf '%s\n' 'User=root' 'Restart=on-failure' 'RestartSec=5' 'TimeoutStopSec=30' 'NoNewPrivileges=true' 'RestrictAddressFamilies=AF_UNIX AF_VSOCK'
    printf 'CapabilityBoundingSet=%s\n' "$capabilities"
    # The read-only service also receives a read-only view of the guest tree.
    if [ "$write" -eq 0 ]; then printf '%s\n' 'ReadOnlyPaths=/'; fi
    printf '%s\n' '' '[Install]' 'WantedBy=multi-user.target'
} > "$staged_unit"
chown root:root "$staged_unit"
chmod 0644 "$staged_unit"
if [ -e "$unit" ]; then systemctl stop nanabox-guest-files.service; fi
# Both moves replace directory entries on the same filesystem, avoiding writes
# through an existing hard link. Do not remove exported guest data on failure.
mv -f -- "$staged_binary" "$target"
staged_binary=
mv -f -- "$staged_unit" "$unit"
staged_unit=
systemctl daemon-reload
systemctl enable --now nanabox-guest-files.service
systemctl is-active --quiet nanabox-guest-files.service
echo 'Guest filesystem service installed. Access is read-only unless explicitly enabled.'
