#!/bin/sh
set -eu
if [ "$(id -u)" -ne 0 ]; then echo 'Run as root.' >&2; exit 1; fi
portable=0
for option do
    case "$option" in --offline-package|--service-backend|--no-start|--profile) portable=1 ;; esac
done
if [ "$portable" = 1 ]; then
    portable_script=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)/InstallLinuxGuestPackage.sh
    [ -f "$portable_script" ] && [ ! -L "$portable_script" ] && [ "$(stat -c %h "$portable_script")" = 1 ] || { echo 'The portable package installer is missing or linked.' >&2; exit 1; }
    portable_path=$portable_script
    while :; do
        [ ! -L "$portable_path" ] && [ "$(stat -c %u "$portable_path")" = 0 ] || { echo 'The elevated portable installer and ancestors must be root-owned and unlinked.' >&2; exit 1; }
        portable_mode=$(stat -c %a "$portable_path")
        [ $((0$portable_mode & 0022)) -eq 0 ] || { echo 'The portable installer path allows untrusted modification.' >&2; exit 1; }
        [ "$portable_path" != / ] || break
        portable_path=$(dirname -- "$portable_path")
    done
    exec /bin/sh "$portable_script" "$@"
fi
if ! command -v systemctl >/dev/null || [ ! -d /run/systemd/system ]; then
    echo 'Use --offline-package DIRECTORY with the portable guest package on this init system.' >&2; exit 1
fi
exchange=0
clock=0
dns=0
loopback=0
bind=0
plan9=1
filesystem=0
filesystem_write=0
checkpoint_quiesce=0
shutdown=0
Gpu_management=0
while [ "$#" -gt 0 ]; do
    case "$1" in
        --enable-file-exchange) exchange=1 ;;
        --allow-clock-set) clock=1 ;;
        --enable-dns-tunnel) dns=1 ;;
        --enable-loopback-routing) loopback=1 ;;
        --enable-bind-coordination) bind=1 ;;
        --disable-plan9) plan9=0 ;;
        --enable-plan9) plan9=1 ;;
        --enable-guest-filesystem) filesystem=1 ;;
        --allow-guest-filesystem-write) filesystem_write=1 ;;
        --allow-checkpoint-quiesce) checkpoint_quiesce=1 ;;
        --allow-shutdown) shutdown=1 ;;
        --allow-gpu-management) Gpu_management=1 ;;
        *) echo "Unknown option: $1" >&2; exit 2 ;;
    esac
    shift
done
source_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
if [ "$filesystem_write" -eq 1 ] && [ "$filesystem" -ne 1 ]; then
    echo '--allow-guest-filesystem-write requires --enable-guest-filesystem.' >&2; exit 2
fi
if [ "$filesystem" -eq 1 ]; then
    filesystem_binary="$source_dir/nanabox-guest-files"
    case "$(uname -m)" in
        aarch64|arm64)
            if [ -f "$source_dir/linux-arm64/nanabox-guest-files" ]; then
                filesystem_binary="$source_dir/linux-arm64/nanabox-guest-files"
            fi ;;
    esac
    [ -f "$source_dir/InstallLinuxGuestFilesystem.sh" ] && [ ! -L "$source_dir/InstallLinuxGuestFilesystem.sh" ] &&
    [ -f "$filesystem_binary" ] && [ ! -L "$filesystem_binary" ] || {
        echo 'The guest filesystem server and installer must be packaged together.' >&2; exit 1;
    }
fi
for path in /opt/nanabox-gns /var/lib/nanabox-gns /var/lib/nanabox-gns/exchange /etc/systemd/system/nanabox-gns.service.d /etc/systemd/system/nanabox-guest-tool.service.d; do
    if [ -L "$path" ]; then echo "Unsafe symbolic link: $path" >&2; exit 1; fi
done
if [ "$bind" -eq 1 ]; then
    command -v cc >/dev/null || { echo 'Install a C compiler for bind coordination.' >&2; exit 1; }
    if [ -e /usr/local/bin/nanabox-bind ] || [ -L /usr/local/bin/nanabox-bind ]; then
        [ "$(readlink /usr/local/bin/nanabox-bind || true)" = /opt/nanabox-gns/nanabox-bind ] || { echo 'nanabox-bind already exists.' >&2; exit 1; }
    fi
fi
if [ -e /usr/local/bin/nanabox-plan9 ] || [ -L /usr/local/bin/nanabox-plan9 ]; then
    case "$(readlink /usr/local/bin/nanabox-plan9 || true)" in
        /opt/nanabox-gns/plan9.py|/opt/nanabox-gns/nanabox-plan9) ;;
        *) echo 'nanabox-plan9 already exists.' >&2; exit 1 ;;
    esac
fi
build_dir=$(mktemp -d)
trap 'rm -rf "$build_dir"' EXIT
trap 'exit 1' HUP INT TERM
native_core="$source_dir/nanabox-guest-tool"
if [ ! -x "$native_core" ]; then
    command -v g++ >/dev/null || { echo 'Install a C++17 compiler, nlohmann-json and OpenSSL development headers, or use the prebuilt GuestTool package.' >&2; exit 1; }
    native_core="$build_dir/nanabox-guest-tool"
    g++ -std=c++17 -O2 -pthread "$source_dir/GuestTool.cpp" -lcrypto -o "$native_core"
fi
"$native_core" --self-test
if [ "$bind" -eq 1 ]; then "$native_core" --check-bind-support; fi
native_plan9="$source_dir/nanabox-plan9"
if [ "$plan9" -eq 1 ] && [ ! -x "$native_plan9" ]; then
    command -v g++ >/dev/null || { echo 'Install a C++17 compiler and Boost.JSON headers, or use the prebuilt GuestTool package.' >&2; exit 1; }
    native_plan9="$build_dir/nanabox-plan9"
    g++ -std=c++17 -O2 -pthread "$source_dir/Plan9.cpp" -o "$native_plan9"
fi
# Compile optional components before replacing files or stopping working services.
if [ "$bind" -eq 1 ]; then
    temporary_library="$build_dir/libnanabox-bind.so"
    cc -std=gnu11 -O2 -Wall -Wextra -Werror -shared -fPIC "$source_dir/bind_coord.c" -o "$temporary_library"
    chmod 0755 "$temporary_library"
    chown root:root "$temporary_library"
fi
# Validate resolver ownership and optional features before stopping working services.
resolver_dir=/etc/systemd/resolved.conf.d
resolver_file=$resolver_dir/90-nanabox-dns-tunnel.conf
marker='# Managed by NanaBox DNS Tunnel'
if [ -L "$resolver_dir" ] || [ -L "$resolver_file" ]; then echo 'Unsafe resolver configuration path.' >&2; exit 1; fi
if [ -e "$resolver_file" ] && ! grep -Fxq "$marker" "$resolver_file"; then
    echo "Resolver configuration is owned by another application: $resolver_file" >&2; exit 1
fi
if [ "$dns" -eq 1 ]; then
    if ! systemctl is-active --quiet systemd-resolved.service; then echo 'DNS tunneling requires active systemd-resolved.' >&2; exit 1; fi
fi
if systemctl is-active --quiet nanabox-guest-tool.service; then
    systemctl stop nanabox-guest-tool.service
fi
if systemctl is-active --quiet nanabox-plan9.service; then
    systemctl stop nanabox-plan9.service
fi
if systemctl is-active --quiet nanabox-gns.service; then
    systemctl stop nanabox-gns.service
fi
install -d -o root -g root -m 0755 /opt/nanabox-gns /etc/systemd/system/nanabox-gns.service.d /etc/systemd/system/nanabox-guest-tool.service.d
install -o root -g root -m 0755 "$native_core" /opt/nanabox-gns/nanabox-guest-tool
install -o root -g root -m 0644 "$source_dir/nanabox-guest-tool.service" /etc/systemd/system/nanabox-guest-tool.service
install -d -o root -g root -m 0700 /var/lib/nanabox-gns
rm -f /opt/nanabox-gns/gns.py
install -o root -g root -m 0644 "$source_dir/nanabox-gns.service" /etc/systemd/system/nanabox-gns.service
options=
caps=CAP_NET_ADMIN
tool_options=
tool_caps=
if [ "$exchange" -eq 1 ]; then
    install -d -o root -g root -m 0700 /var/lib/nanabox-gns/exchange
    tool_options=' --exchange-root /var/lib/nanabox-gns/exchange'
fi
if [ "$clock" -eq 1 ]; then
    tool_options="$tool_options --allow-clock-set"
    tool_caps=CAP_SYS_TIME
fi
if [ "$checkpoint_quiesce" -eq 1 ]; then
    tool_options="$tool_options --allow-checkpoint-quiesce"
    tool_caps="$tool_caps CAP_SYS_ADMIN"
fi
if [ "$shutdown" -eq 1 ]; then tool_options="$tool_options --allow-shutdown"; fi
if [ "$Gpu_management" -eq 1 ]; then tool_options="$tool_options --allow-gpu-management"; fi
printf '[Service]\nExecStart=\nExecStart=/opt/nanabox-gns/nanabox-guest-tool --serve%s\nCapabilityBoundingSet=\nCapabilityBoundingSet=%s\n' "$tool_options" "$tool_caps" > "$build_dir/tool-options.conf"
if [ "$checkpoint_quiesce" -eq 1 ]; then
    # The guest freeze supervisor uses only inherited mount descriptors and
    # memory pipes. It must see the actual writable guest mounts, rather than
    # systemd's read-only service view. Keep its independent helper alive during
    # service stop so parent EOF can always trigger its normal reverse thaw.
    printf 'ProtectSystem=false\nProtectHome=false\nKillMode=process\nTimeoutStopSec=45\n' >> "$build_dir/tool-options.conf"
fi
install -o root -g root -m 0644 "$build_dir/tool-options.conf" /etc/systemd/system/nanabox-guest-tool.service.d/50-options.conf
if [ "$dns" -eq 1 ]; then
    options="$options --dns-tunnel"
    caps="$caps CAP_NET_BIND_SERVICE"
fi
if [ "$loopback" -eq 1 ]; then
    options="$options --loopback-state /run/nanabox-gns/loopback.json"
fi
runtime_mode=0700
extra_groups=
if [ "$bind" -eq 1 ]; then
    getent group nanabox-bind >/dev/null || groupadd --system nanabox-bind
    mv -f "$temporary_library" /opt/nanabox-gns/libnanabox-bind.so
    rm -f "$temporary_library"
    install -o root -g root -m 0755 "$source_dir/nanabox-bind.sh" /opt/nanabox-gns/nanabox-bind
    ln -sfn /opt/nanabox-gns/nanabox-bind /usr/local/bin/nanabox-bind
    options="$options --bind-coordination"
    runtime_mode=0755
    extra_groups='SupplementaryGroups=nanabox-bind'
else
    if [ "$(readlink /usr/local/bin/nanabox-bind || true)" = /opt/nanabox-gns/nanabox-bind ]; then rm -f /usr/local/bin/nanabox-bind; fi
    rm -f /opt/nanabox-gns/libnanabox-bind.so /opt/nanabox-gns/nanabox-bind
fi
temporary="$build_dir/network-options.conf"
network_command="/opt/nanabox-gns/nanabox-guest-tool --serve --network$options"
cleanup_command=
if [ "$loopback" -eq 1 ]; then
    cleanup_command="/opt/nanabox-gns/nanabox-guest-tool --clear-loopback /run/nanabox-gns/loopback.json"
fi
printf '[Service]\nExecStart=\nExecStart=%s\nExecStopPost=\n%s\nCapabilityBoundingSet=\nCapabilityBoundingSet=%s\nRuntimeDirectoryMode=%s\n%s\nEnvironment=LC_ALL=C\nEnvironment=PATH=/usr/sbin:/usr/bin:/sbin:/bin\n' "$network_command" "$(if [ -n "$cleanup_command" ]; then printf 'ExecStopPost=%s' "$cleanup_command"; fi)" "$caps" "$runtime_mode" "$extra_groups" > "$temporary"
chmod 0644 "$temporary"
mv -f "$temporary" /etc/systemd/system/nanabox-gns.service.d/50-options.conf
if [ "$plan9" -eq 1 ]; then
    install -o root -g root -m 0755 "$native_plan9" /opt/nanabox-gns/nanabox-plan9
    rm -f /opt/nanabox-gns/plan9.py
    install -o root -g root -m 0644 "$source_dir/nanabox-plan9.service" /etc/systemd/system/nanabox-plan9.service
    ln -sfn /opt/nanabox-gns/nanabox-plan9 /usr/local/bin/nanabox-plan9
else
    if systemctl cat nanabox-plan9.service >/dev/null 2>&1; then systemctl disable --now nanabox-plan9.service; fi
    case "$(readlink /usr/local/bin/nanabox-plan9 || true)" in
        /opt/nanabox-gns/plan9.py|/opt/nanabox-gns/nanabox-plan9) rm -f /usr/local/bin/nanabox-plan9 ;;
    esac
    rm -f /etc/systemd/system/nanabox-plan9.service /opt/nanabox-gns/plan9.py /opt/nanabox-gns/nanabox-plan9
fi
systemctl daemon-reload
systemctl enable --now nanabox-gns.service
systemctl enable --now nanabox-guest-tool.service
systemctl is-active --quiet nanabox-guest-tool.service
if [ "$plan9" -eq 1 ]; then
    systemctl enable --now nanabox-plan9.service
    systemctl is-active --quiet nanabox-plan9.service
fi
systemctl is-active --quiet nanabox-gns.service
if [ "$dns" -eq 1 ]; then
    install -d -o root -g root -m 0755 "$resolver_dir"
    resolver_tmp=$(mktemp "$resolver_dir/.nanabox-dns.XXXXXXXX")
    printf '%s\n[Resolve]\nDNS=\nDNS=127.0.0.1\nDomains=~.\nFallbackDNS=\n' "$marker" > "$resolver_tmp"
    chmod 0644 "$resolver_tmp"
    mv -f "$resolver_tmp" "$resolver_file"
    if ! systemctl restart systemd-resolved.service; then
        rm -f "$resolver_file"
        systemctl restart systemd-resolved.service || true
        exit 1
    fi
elif [ -f "$resolver_file" ]; then
    rm -f "$resolver_file"
    systemctl restart systemd-resolved.service
fi
if [ "$filesystem" -eq 1 ]; then
    if [ "$filesystem_write" -eq 1 ]; then
        sh "$source_dir/InstallLinuxGuestFilesystem.sh" --executable "$filesystem_binary" --allow-write
    else
        sh "$source_dir/InstallLinuxGuestFilesystem.sh" --executable "$filesystem_binary"
    fi
fi
