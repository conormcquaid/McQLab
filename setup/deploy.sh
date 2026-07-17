#!/bin/bash
# Deploy McQLab: rsync sources to Pi, build natively, install.
# Usage:  ./setup/deploy.sh [user@host]
#         ./setup/deploy.sh pi@10.0.0.37   (Pi 3B — default)
#         ./setup/deploy.sh pi@192.168.7.2  (Pi Zero W over USB)
#         ./setup/deploy.sh pi@192.168.4.1  (any Pi over WiFi AP)
set -euo pipefail

PI=${1:-pi@10.0.0.37}
SRC="$(cd "$(dirname "$0")/.." && pwd)"

SSH_OPTS="-o StrictHostKeyChecking=no -o ConnectTimeout=10"
export SSH_AUTH_SOCK=""
export SSHPASS=raspberry

pi_ssh()   { sshpass -e ssh   $SSH_OPTS "${PI}" "$@"; }
pi_rsync() { sshpass -e rsync -e "ssh $SSH_OPTS" "$@"; }

echo "[deploy] Target: ${PI}"

# ---- push sources ----
echo "[deploy] Syncing sources..."
pi_rsync -az --delete \
    --exclude='build*/' \
    --exclude='libgpiod-*/' \
    --exclude='.git/' \
    "${SRC}/" "${PI}:/home/pi/McQLab/"

# ---- build on Pi ----
echo "[deploy] Building on Pi..."
pi_ssh 'set -e
    cd /home/pi/McQLab
    mkdir -p build && cd build
    cmake .. -DCMAKE_BUILD_TYPE=Release > /dev/null
    cmake --build . -j$(nproc)
    echo "Build OK: $(file mcqlab | grep -oE '"'"'ARM[^,]*'"'"')"
'

# ---- install ----
# pi has no passwordless sudo beyond the one apply-ap.sh rule (see
# setup_ap.sh), and this ssh call never gets a pty, so plain `sudo cp` would
# just hang/fail waiting for a password no one can type. Cache a ticket with
# -v up front instead, piping the same password already used for the ssh
# connection itself.
echo "[deploy] Installing..."
pi_ssh "echo '${SSHPASS}' | sudo -S -v
    sudo systemctl stop mcqlab 2>/dev/null || true
    sudo cp /home/pi/McQLab/build/mcqlab /opt/mcqlab/bin/mcqlab
    sudo cp /home/pi/McQLab/build/splash /opt/mcqlab/bin/splash
    sudo cp /home/pi/McQLab/splash/Untitled.bmp /opt/mcqlab/bin/Untitled.bmp
    sudo mkdir -p /opt/mcqlab/web/assets
    sudo cp -r /home/pi/McQLab/web/* /opt/mcqlab/web/
    sudo systemctl restart mcqlab
    sleep 3
    systemctl is-active mcqlab && echo 'mcqlab running' || {
        echo 'mcqlab failed — last 20 lines:'
        journalctl -u mcqlab -n 20 --no-pager
    }"

echo "[deploy] Done."
