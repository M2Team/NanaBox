#!/bin/sh
set -eu
if [ "$(id -u)" -ne 0 ]; then echo 'Run as root.' >&2; exit 1; fi
if [ -e /etc/nanabox-guest/owner ] || [ -L /etc/nanabox-guest/owner ]; then
    portable_script=/opt/nanabox-gns/uninstall-guest-package
    for portable_file in /etc/nanabox-guest/owner "$portable_script"; do
        [ -f "$portable_file" ] && [ ! -L "$portable_file" ] && [ "$(stat -c %h "$portable_file")" = 1 ] || { echo 'The portable guest installation is incomplete; repair it before uninstalling.' >&2; exit 1; }
        portable_path=$portable_file
        while :; do
            [ ! -L "$portable_path" ] && [ "$(stat -c %u "$portable_path")" = 0 ] || { echo 'The portable uninstall path is not root-owned and unlinked.' >&2; exit 1; }
            portable_mode=$(stat -c %a "$portable_path")
            [ $((0$portable_mode & 0022)) -eq 0 ] || { echo 'The portable uninstall path allows untrusted modification.' >&2; exit 1; }
            [ "$portable_path" != / ] || break
            portable_path=$(dirname -- "$portable_path")
        done
    done
    [ "$(cat /etc/nanabox-guest/owner)" = NanaBox.GuestServices.v1 ] || { echo 'Unknown guest services owner marker.' >&2; exit 1; }
    exec /bin/sh "$portable_script" "$@"
fi
filesystem_unit=/etc/systemd/system/nanabox-guest-files.service
if systemctl cat nanabox-guest-files.service >/dev/null 2>&1; then
    for filesystem_directory in / /etc /etc/systemd /etc/systemd/system /opt /opt/nanabox-gns; do
        if [ -L "$filesystem_directory" ] || [ ! -d "$filesystem_directory" ] ||
            [ "$(stat -c %u -- "$filesystem_directory")" != 0 ]; then
            echo 'Unsafe guest filesystem installation directory.' >&2; exit 1
        fi
        filesystem_mode=$(stat -c %a -- "$filesystem_directory")
        [ $((0$filesystem_mode & 0022)) -eq 0 ] || {
            echo 'The guest filesystem installation directory permits untrusted writes.' >&2; exit 1;
        }
    done
    if [ -L "$filesystem_unit" ] || [ ! -f "$filesystem_unit" ] ||
        ! grep -Fxq '# Managed by NanaBox Guest Filesystem' "$filesystem_unit"; then
        echo 'Refusing to remove an unrecognized guest filesystem service.' >&2; exit 1
    fi
    fragment=$(systemctl show --property=FragmentPath --value nanabox-guest-files.service)
    [ "$fragment" = "$filesystem_unit" ] || { echo 'Foreign guest filesystem service unit.' >&2; exit 1; }
    systemctl disable --now nanabox-guest-files.service
    rm -f -- "$filesystem_unit" /opt/nanabox-gns/nanabox-guest-files
fi
if systemctl cat nanabox-gns.service >/dev/null 2>&1; then
    systemctl disable --now nanabox-gns.service
fi
if systemctl cat nanabox-guest-tool.service >/dev/null 2>&1; then
    systemctl disable --now nanabox-guest-tool.service
fi
rm -f /etc/systemd/system/nanabox-guest-tool.service /etc/systemd/system/nanabox-guest-tool.service.d/50-options.conf /opt/nanabox-gns/nanabox-guest-tool
rmdir /etc/systemd/system/nanabox-guest-tool.service.d 2>/dev/null || true
if systemctl cat nanabox-plan9.service >/dev/null 2>&1; then
    systemctl disable --now nanabox-plan9.service
fi
if [ -x /opt/nanabox-gns/nanabox-plan9 ]; then
    /opt/nanabox-gns/nanabox-plan9 cleanup
elif [ -f /opt/nanabox-gns/plan9.py ]; then
    python3 -I /opt/nanabox-gns/plan9.py cleanup
fi
case "$(readlink /usr/local/bin/nanabox-plan9 || true)" in
    /opt/nanabox-gns/plan9.py|/opt/nanabox-gns/nanabox-plan9) rm -f /usr/local/bin/nanabox-plan9 ;;
esac
rm -f /etc/systemd/system/nanabox-plan9.service /opt/nanabox-gns/plan9.py /opt/nanabox-gns/nanabox-plan9
rm -f /etc/systemd/system/nanabox-gns.service /etc/systemd/system/nanabox-gns.service.d/50-options.conf
if [ "$(readlink /usr/local/bin/nanabox-bind || true)" = /opt/nanabox-gns/nanabox-bind ]; then rm -f /usr/local/bin/nanabox-bind; fi
rm -f /opt/nanabox-gns/gns.py /opt/nanabox-gns/libnanabox-bind.so /opt/nanabox-gns/nanabox-bind
rmdir /opt/nanabox-gns /etc/systemd/system/nanabox-gns.service.d 2>/dev/null || true
systemctl daemon-reload
resolver_file=/etc/systemd/resolved.conf.d/90-nanabox-dns-tunnel.conf
if [ ! -L "$resolver_file" ] && [ -f "$resolver_file" ] && grep -Fxq '# Managed by NanaBox DNS Tunnel' "$resolver_file"; then
    rm -f "$resolver_file"
    if systemctl is-active --quiet systemd-resolved.service; then systemctl restart systemd-resolved.service; fi
fi
echo 'Guest service removed. Exchanged files remain in /var/lib/nanabox-gns/exchange.'
