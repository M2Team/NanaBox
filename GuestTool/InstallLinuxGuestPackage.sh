#!/bin/sh
# Install an already built, offline package inside a Linux guest.
set -eu
PATH=/usr/sbin:/usr/bin:/sbin:/bin
export PATH
umask 077
[ "$(id -u)" = 0 ] || { echo 'Run the guest package installer as root.' >&2; exit 1; }
package=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
backend=auto
start=1
files=false
write=false
network=false
plan9=false
exchange=false
clock=false
checkpoint=false
shutdown=false
Gpumanagement=false
profile=
explicit_settings=false
while [ "$#" -gt 0 ]; do
    case "$1" in
        --package|--offline-package) shift; [ "$#" -gt 0 ] || exit 2; package=$1 ;;
        --profile) shift; [ "$#" -gt 0 ] && [ -z "$profile" ] || exit 2; profile=$1 ;;
        --backend|--service-backend) shift; [ "$#" -gt 0 ] || exit 2; backend=$1; explicit_settings=true ;;
        --no-start) start=0; explicit_settings=true ;;
        --enable-guest-filesystem) files=true; explicit_settings=true ;;
        --allow-guest-filesystem-write) write=true; explicit_settings=true ;;
        --enable-network) network=true; explicit_settings=true ;;
        --enable-plan9) plan9=true; explicit_settings=true ;;
        --disable-plan9) plan9=false; explicit_settings=true ;;
        --enable-file-exchange) exchange=true; explicit_settings=true ;;
        --allow-clock-set) clock=true; explicit_settings=true ;;
        --allow-checkpoint-quiesce) checkpoint=true; explicit_settings=true ;;
        --allow-shutdown) shutdown=true; explicit_settings=true ;;
        --allow-gpu-management) Gpumanagement=true; explicit_settings=true ;;
        --enable-dns-tunnel|--enable-loopback-routing|--enable-bind-coordination)
            echo 'This portable service backend does not yet configure resolver, loopback or bind interception; use the dedicated supported backend.' >&2; exit 2 ;;
        *) echo "Unknown guest package option: $1" >&2; exit 2 ;;
    esac
    shift
done
[ -z "$profile" ] || [ "$explicit_settings" = false ] || { echo 'Use a complete profile or individual service options, not both.' >&2; exit 2; }
[ "$write" = false ] || [ "$files" = true ] || { echo 'Writable guest files require --enable-guest-filesystem.' >&2; exit 2; }
for tool in stat sha256sum awk grep uname cp mv mkdir chmod chown cmp head tail rm cat dirname mktemp; do command -v "$tool" >/dev/null || { echo "Missing installation tool: $tool" >&2; exit 1; }; done
protected() {
    path=$1
    while [ -n "$path" ]; do
        [ ! -L "$path" ] && [ -e "$path" ] || { echo "Linked or missing installation path: $path" >&2; exit 1; }
        [ "$(stat -c %u "$path")" = 0 ] || { echo 'Installation inputs and ancestors must be root-owned.' >&2; exit 1; }
        mode=$(stat -c %a "$path")
        case "$mode" in ''|*[!0-7]*) echo 'Invalid installation mode.' >&2; exit 1 ;; esac
        [ $((0$mode & 0022)) -eq 0 ] || { echo 'Installation inputs and ancestors permit untrusted modification.' >&2; exit 1; }
        [ "$path" != / ] || break
        path=$(dirname -- "$path")
    done
}
regular() {
    [ -f "$1" ] && [ ! -L "$1" ] && [ "$(stat -c %h "$1")" = 1 ] || { echo 'A regular, singly linked package file is required.' >&2; exit 1; }
    protected "$1"
}
package=$(CDPATH= cd -- "$package" && pwd)
protected "$package"
regular "$package/SHA256SUMS"
case "$(uname -m)" in x86_64|amd64) architecture=amd64 ;; aarch64|arm64) architecture=arm64 ;; *) echo 'Unsupported package architecture.' >&2; exit 1 ;; esac
regular "$package/architecture.txt"
[ "$(cat "$package/architecture.txt")" = "$architecture" ] || { echo 'The package architecture does not match this guest.' >&2; exit 1; }
# Validate every manifest name before allowing sha256sum to open it.
while read -r checksum name; do
    [ "${#checksum}" = 64 ] || { echo 'Invalid package digest.' >&2; exit 1; }
    case "$checksum" in *[!a-fA-F0-9]*) echo 'Invalid package digest.' >&2; exit 1 ;; esac
    case "/$name/" in *'/../'*|*'/./'*|*'//'*) echo 'Invalid package path.' >&2; exit 1 ;; esac
    case "$name" in
        architecture.txt|package.json|License.md|LinuxGuestCompatibility.md|LinuxGuestLifecycle.md|GpuGuestDeployment.md|LinuxGuestInstallation.example.json|InstallLinuxGuestPackage.sh|UninstallLinuxGuestPackage.sh|GuestGpuEnvironmentCompatibility.sh|nanabox-guest-service.sh|bin/nanabox-guest-tool|bin/nanabox-guest-supervisor|bin/nanabox-plan9|bin/nanabox-guest-files) ;;
        licenses/*) case "${name#licenses/}" in ''|*/*|*[!A-Za-z0-9._@-]*) echo 'Invalid notice filename.' >&2; exit 1 ;; esac ;;
        *) echo 'The package contains an unexpected manifest entry.' >&2; exit 1 ;;
    esac
    regular "$package/$name"
done < "$package/SHA256SUMS"
(cd "$package" && sha256sum -c SHA256SUMS >/dev/null)
for binary in nanabox-guest-tool nanabox-guest-supervisor nanabox-guest-files nanabox-plan9; do
    regular "$package/bin/$binary"
    grep -Eq "^[a-fA-F0-9]{64}  bin/$binary\$" "$package/SHA256SUMS" || { echo 'A required executable is absent from the manifest.' >&2; exit 1; }
done
for name in architecture.txt package.json License.md LinuxGuestCompatibility.md LinuxGuestLifecycle.md GpuGuestDeployment.md LinuxGuestInstallation.example.json InstallLinuxGuestPackage.sh UninstallLinuxGuestPackage.sh GuestGpuEnvironmentCompatibility.sh nanabox-guest-service.sh; do
    regular "$package/$name"
    grep -Eq "^[a-fA-F0-9]{64}  $name\$" "$package/SHA256SUMS" || { echo 'A required package component is absent from the manifest.' >&2; exit 1; }
done
if [ -n "$profile" ]; then
    # The verified native tool reads only a protected root-owned regular file
    # and emits fixed names/Boolean literals. Never source/eval profile content.
    values=$("$package/bin/nanabox-guest-tool" --print-install-profile "$profile")
    while IFS='=' read -r name value; do
        case "$name:$value" in
            backend:auto|backend:systemd|backend:openrc|backend:sysv|backend:manual) backend=$value ;;
            start:true) start=1 ;; start:false) start=0 ;;
            files:true|files:false) files=$value ;;
            write:true|write:false) write=$value ;;
            network:true|network:false) network=$value ;;
            plan9:true|plan9:false) plan9=$value ;;
            exchange:true|exchange:false) exchange=$value ;;
            clock:true|clock:false) clock=$value ;;
            checkpoint:true|checkpoint:false) checkpoint=$value ;;
            shutdown:true|shutdown:false) shutdown=$value ;;
            gpumanagement:true|gpumanagement:false) Gpumanagement=$value ;;
            *) echo 'The verified profile result has an unexpected field.' >&2; exit 1 ;;
        esac
    done <<EOF
$values
EOF
fi
"$package/bin/nanabox-guest-tool" --diagnose-platform
"$package/bin/nanabox-guest-supervisor" --diagnose-platform >/dev/null
if [ "$backend" = auto ]; then
    if command -v systemctl >/dev/null && [ -d /run/systemd/system ]; then backend=systemd
    elif command -v rc-service >/dev/null && command -v rc-update >/dev/null && [ -x /sbin/openrc-run ]; then backend=openrc
    elif [ -d /etc/init.d ] && { command -v update-rc.d >/dev/null || command -v chkconfig >/dev/null; }; then backend=sysv
    else backend=manual
    fi
fi
case "$backend" in systemd|openrc|sysv|manual) ;; *) echo 'Choose systemd, openrc, sysv or manual.' >&2; exit 2 ;; esac
if [ "$backend" = systemd ]; then command -v systemctl >/dev/null && [ -d /run/systemd/system ] || { echo 'A running systemd manager is required.' >&2; exit 1; }; fi
if [ "$backend" = openrc ]; then command -v rc-update >/dev/null && [ -x /sbin/openrc-run ] || { echo 'OpenRC is unavailable.' >&2; exit 1; }; fi
if [ "$backend" = sysv ]; then command -v update-rc.d >/dev/null || command -v chkconfig >/dev/null || { echo 'No supported SysV startup registrar is available; choose manual explicitly.' >&2; exit 1; }; fi
for directory in /etc /var; do
    protected "$directory"
    [ -d "$directory" ] || { echo 'A standard configuration/state parent is not a directory.' >&2; exit 1; }
done
# Minimal appliances may not ship /opt or /var/lib. Create only these fixed
# standard directories below already trusted parents; existing links, foreign
# owners and writable ancestors still fail the same protection checks.
for directory in /opt /var/lib; do
    if [ ! -e "$directory" ] && [ ! -L "$directory" ]; then
        protected "$(dirname -- "$directory")"
        mkdir -m 0755 "$directory"
    fi
    protected "$directory"
    [ -d "$directory" ] || { echo 'A standard installation directory is not a directory.' >&2; exit 1; }
done
for directory in /opt/nanabox-gns /etc/nanabox-guest /var/lib/nanabox-gns; do
    if [ ! -e "$directory" ]; then mkdir "$directory"; chmod 0700 "$directory"; fi
    protected "$directory"
done
owner=/etc/nanabox-guest/owner
for metadata in "$owner" /etc/nanabox-guest/services.json /etc/nanabox-guest/backend /etc/nanabox-guest/install-state.json; do
    if [ -e "$metadata" ] || [ -L "$metadata" ]; then regular "$metadata"; fi
done
if [ -e "$owner" ]; then regular "$owner"; [ "$(cat "$owner")" = 'NanaBox.GuestServices.v1' ] || { echo 'A foreign installation owns the guest service configuration.' >&2; exit 1; }
elif [ -e /opt/nanabox-gns/nanabox-guest-supervisor ] || [ -e /etc/nanabox-guest/services.json ]; then echo 'Refusing to adopt an unowned guest service installation.' >&2; exit 1
fi
if [ ! -f "$owner" ]; then
    for component in nanabox-guest-tool nanabox-guest-supervisor nanabox-guest-files nanabox-plan9 nanabox-guest-service uninstall-guest-package; do
        [ ! -e "/opt/nanabox-gns/$component" ] && [ ! -L "/opt/nanabox-gns/$component" ] || { echo 'Remove or explicitly migrate the previous unowned component layout first.' >&2; exit 1; }
    done
fi
unit=/etc/systemd/system/nanabox-guest-bundle.service
init=/etc/init.d/nanabox-guest
for service in "$unit" "$init"; do
    if [ -e "$service" ]; then regular "$service"; grep -Fxq '# Managed by NanaBox Guest Services v1' "$service" || { echo 'A foreign startup service uses this name.' >&2; exit 1; }; fi
done
if [ -e "$unit" ] && command -v systemctl >/dev/null && [ -d /run/systemd/system ]; then
    fragment=$(systemctl show --property=FragmentPath --value nanabox-guest-bundle.service 2>/dev/null || true)
    [ -z "$fragment" ] || [ "$fragment" = "$unit" ] || { echo 'The startup service name resolves to another unit.' >&2; exit 1; }
    dropins=$(systemctl show --property=DropInPaths --value nanabox-guest-bundle.service 2>/dev/null || true)
    [ -z "$dropins" ] || { echo 'Preserve the customized startup drop-ins; resolve them before replacing this bundle.' >&2; exit 1; }
fi
if [ -e /run/nanabox-guest/state.json ] || [ -e /run/nanabox-guest/supervisor.lock ]; then
    regular /opt/nanabox-gns/nanabox-guest-supervisor
    /opt/nanabox-gns/nanabox-guest-supervisor --status >/dev/null
    /opt/nanabox-gns/nanabox-guest-supervisor --stop
fi
if command -v systemctl >/dev/null && [ -d /run/systemd/system ]; then
    for legacy in nanabox-guest-tool.service nanabox-gns.service nanabox-guest-files.service nanabox-plan9.service; do
        if systemctl is-active --quiet "$legacy"; then echo 'Stop and remove the previous separate service layout before installing the portable bundle.' >&2; exit 1; fi
    done
fi
previous=manual
if [ -f /etc/nanabox-guest/backend ]; then previous=$(cat /etc/nanabox-guest/backend); fi
case "$previous" in systemd|openrc|sysv|manual) ;; *) echo 'Unrecognized previous startup registration.' >&2; exit 1 ;; esac
case "$previous" in systemd) [ -f "$unit" ] || { echo 'The previous systemd registration is missing; repair its ownership before changing backends.' >&2; exit 1; } ;;
    openrc|sysv) [ -f "$init" ] || { echo 'The previous init registration is missing; repair its ownership before changing backends.' >&2; exit 1; } ;; esac
if [ "$previous" != "$backend" ]; then
    case "$previous" in
        systemd) systemctl disable nanabox-guest-bundle.service ;;
        openrc) rc-update del nanabox-guest default ;;
        sysv) if command -v update-rc.d >/dev/null; then update-rc.d -f nanabox-guest remove; else chkconfig --del nanabox-guest; fi ;;
    esac
fi
metadata_file() {
    target=$1; content=$2
    temporary=$(mktemp /etc/nanabox-guest/.metadata.XXXXXXXX)
    printf '%s\n' "$content" > "$temporary"; chmod 0600 "$temporary"; mv -f "$temporary" "$target"
}
metadata_file "$owner" 'NanaBox.GuestServices.v1'
package_hash=$(sha256sum "$package/package.json" | awk '{print $1}')
metadata_file /etc/nanabox-guest/install-state.json "{\"Version\":1,\"Phase\":\"Installing\",\"PackageHash\":\"$package_hash\"}"
stage_file() {
    source=$1; target=$2; mode=$3
    if [ -e "$target" ] || [ -L "$target" ]; then regular "$target"; [ -f "$owner" ] || { echo 'Refusing an unowned existing component.' >&2; exit 1; }; fi
    temporary=$(mktemp "$(dirname -- "$target")/.nanabox-stage.XXXXXXXX")
    cp "$source" "$temporary"; chmod "$mode" "$temporary"; mv -f "$temporary" "$target"
}
for binary in nanabox-guest-tool nanabox-guest-supervisor nanabox-guest-files nanabox-plan9; do stage_file "$package/bin/$binary" "/opt/nanabox-gns/$binary" 0755; done
stage_file "$package/nanabox-guest-service.sh" /opt/nanabox-gns/nanabox-guest-service 0755
stage_file "$package/UninstallLinuxGuestPackage.sh" /opt/nanabox-gns/uninstall-guest-package 0755
stage_file "$package/GuestGpuEnvironmentCompatibility.sh" /opt/nanabox-gns/gpu-environment-compatibility.sh 0644
regular /opt/nanabox-gns/gpu-environment-compatibility.sh
. /opt/nanabox-gns/gpu-environment-compatibility.sh
if [ "$plan9" = true ] || [ "$Gpumanagement" = true ]; then
    nanabox_gpu_compat_enable
else
    nanabox_gpu_compat_disable
fi
temporary=$(mktemp /etc/nanabox-guest/.services.XXXXXXXX)
printf '{"Version":1,"Core":{"Enabled":true,"FileExchange":%s,"AllowClockSet":%s,"CheckpointQuiesce":%s,"AllowShutdown":%s,"AllowGpuManagement":%s},"Network":{"Enabled":%s},"Filesystem":{"Enabled":%s,"AllowWrite":%s},"Plan9":{"Enabled":%s}}\n' "$exchange" "$clock" "$checkpoint" "$shutdown" "$Gpumanagement" "$network" "$files" "$write" "$plan9" > "$temporary"
chmod 0600 "$temporary"; mv -f "$temporary" /etc/nanabox-guest/services.json
metadata_file /etc/nanabox-guest/backend "$backend"
if [ "$backend" = systemd ]; then
    protected /etc/systemd/system
    temporary=$(mktemp /etc/systemd/system/.nanabox-bundle.XXXXXXXX)
    cat > "$temporary" <<'UNIT'
# Managed by NanaBox Guest Services v1
[Unit]
Description=NanaBox portable guest services
After=local-fs.target
[Service]
Type=simple
ExecStart=/opt/nanabox-gns/nanabox-guest-supervisor --serve
ExecStop=/opt/nanabox-gns/nanabox-guest-supervisor --stop
Restart=on-failure
RestartSec=5
User=root
KillMode=process
SendSIGKILL=no
TimeoutStopSec=75
NoNewPrivileges=true
[Install]
WantedBy=multi-user.target
UNIT
    chmod 0644 "$temporary"; mv -f "$temporary" "$unit"
    systemctl daemon-reload; systemctl enable nanabox-guest-bundle.service
elif [ "$backend" = sysv ] || [ "$backend" = openrc ]; then
    protected /etc/init.d
    temporary=$(mktemp /etc/init.d/.nanabox-guest.XXXXXXXX)
    if [ "$backend" = openrc ]; then
        cat > "$temporary" <<'OPENRC'
#!/sbin/openrc-run
# Managed by NanaBox Guest Services v1
description="NanaBox portable guest services"
depend() { need localmount; after bootmisc; }
start() { /opt/nanabox-gns/nanabox-guest-service start; }
stop() { /opt/nanabox-gns/nanabox-guest-service stop; }
status() { /opt/nanabox-gns/nanabox-guest-service status; }
OPENRC
    else
        cat > "$temporary" <<'SYSV'
#!/bin/sh
# Managed by NanaBox Guest Services v1
### BEGIN INIT INFO
# Provides: nanabox-guest
# Required-Start: $local_fs
# Required-Stop: $local_fs
# Default-Start: 2 3 4 5
# Default-Stop: 0 1 6
# Short-Description: NanaBox portable guest services
### END INIT INFO
exec /opt/nanabox-gns/nanabox-guest-service "$@"
SYSV
    fi
    chmod 0755 "$temporary"; mv -f "$temporary" "$init"
    if [ "$backend" = openrc ]; then rc-update add nanabox-guest default
    elif command -v update-rc.d >/dev/null; then update-rc.d nanabox-guest defaults
    else chkconfig --add nanabox-guest; chkconfig nanabox-guest on
    fi
fi
/opt/nanabox-gns/nanabox-guest-supervisor --sync-install
metadata_file /etc/nanabox-guest/install-state.json "{\"Version\":1,\"Phase\":\"Installed\",\"PackageHash\":\"$package_hash\"}"
/opt/nanabox-gns/nanabox-guest-supervisor --sync-install
if [ "$start" = 1 ]; then
    if [ "$backend" = systemd ]; then systemctl start nanabox-guest-bundle.service
    else /opt/nanabox-gns/nanabox-guest-service start
    fi
fi
printf 'Guest package installed; service backend: %s.\n' "$backend"
if [ "$backend" = manual ]; then echo 'Automatic startup was not registered; use the native service-control entry with the guest platform startup manager.'; fi
echo 'Process startup is not a host connection or filesystem mount readiness claim.'
