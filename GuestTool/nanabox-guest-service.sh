#!/bin/sh
# Managed by NanaBox Guest Services v1
set -eu
PATH=/usr/sbin:/usr/bin:/sbin:/bin
export PATH
case "${1-}" in
    start) exec /opt/nanabox-gns/nanabox-guest-supervisor --start ;;
    stop) exec /opt/nanabox-gns/nanabox-guest-supervisor --stop ;;
    status) exec /opt/nanabox-gns/nanabox-guest-supervisor --status ;;
    diagnose) exec /opt/nanabox-gns/nanabox-guest-supervisor --diagnose-platform ;;
    restart)
        /opt/nanabox-gns/nanabox-guest-supervisor --stop
        exec /opt/nanabox-gns/nanabox-guest-supervisor --start ;;
    *) echo 'Use start, stop, restart, status or diagnose.' >&2; exit 2 ;;
esac
