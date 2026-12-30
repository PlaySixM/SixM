#!/usr/bin/env bash
# Installs an unpacked sixm-linux-x64.tar.gz on Ubuntu 24.04 as systemd services. Run as root
# from the unpacked "sixm" folder:  sudo ./install.sh [--with-directory]
#   /opt/sixm              programs and libraries (read-only)
#   /var/lib/sixm/data     server configuration, Lua resources, SQLite database, logs
#   /etc/sixm              directory tokens (only with --with-directory)
# Re-running it updates the programs; existing data and tokens are kept.
set -euo pipefail
[ "$(id -u)" = 0 ] || { echo "run as root (sudo)"; exit 1; }
here=$(cd "$(dirname "$0")" && pwd)
with_directory=0
[ "${1:-}" = --with-directory ] && with_directory=1

id sixm > /dev/null 2>&1 || useradd --system --home-dir /var/lib/sixm --shell /usr/sbin/nologin sixm
# An update replaces running programs, which Linux refuses ("Text file busy"): stop the services
# first (SIGTERM: sessions are saved, the directory entry is removed) and start them again below.
was_running=()
for s in sixm-server sixm-directory; do
    systemctl is-active --quiet $s && was_running+=($s)
done
if [ ${#was_running[@]} -gt 0 ]; then
    echo "stopping ${was_running[*]} for the update"
    systemctl stop "${was_running[@]}"
fi
mkdir -p /opt/sixm
cp -r "$here/server" "$here/client" /opt/sixm/
[ -d "$here/directory" ] && cp -r "$here/directory" /opt/sixm/
chown -R root:root /opt/sixm
chmod -R go-w /opt/sixm

install -d -o sixm -g sixm -m 750 /var/lib/sixm
if [ ! -d /var/lib/sixm/data ]; then
    cp -r /opt/sixm/server/data /var/lib/sixm/data
    chown -R sixm:sixm /var/lib/sixm/data
    echo "created /var/lib/sixm/data from the sample configuration"
fi

install -m 644 "$here/sixm-server.service" /etc/systemd/system/sixm-server.service
if [ $with_directory = 1 ]; then
    install -d -o root -g sixm -m 750 /etc/sixm
    for t in registration dev; do
        if [ ! -f /etc/sixm/$t.token ]; then
            head -c 32 /dev/urandom | od -An -tx1 | tr -d ' \n' > /etc/sixm/$t.token
            chown root:sixm /etc/sixm/$t.token
            chmod 640 /etc/sixm/$t.token
        fi
    done
    install -m 644 "$here/sixm-directory.service" /etc/systemd/system/sixm-directory.service
fi
systemctl daemon-reload
# The directory first, so the server can register with it at start-up.
[ $with_directory = 1 ] && systemctl enable --now sixm-directory
for s in "${was_running[@]}"; do systemctl start $s; done
systemctl enable --now sixm-server
systemctl --no-pager --lines=5 status sixm-server || true
echo "installed. Logs: journalctl -u sixm-server -f"
