#!/bin/bash
# Deploy McQLab to a Pi over SSH.
# Usage:  ./setup/deploy.sh [user@host]
#         ./setup/deploy.sh pi@192.168.7.2   (USB cable)
#         ./setup/deploy.sh pi@192.168.4.1   (WiFi AP)
#
# Assumes:
#   - Passwordless sudo on the Pi (default on Pi OS)
#   - /opt/mcqlab owned by the pi user (done by setup_ap.sh)
#   - SSH key auth, or ssh-agent has the key loaded
set -euo pipefail

PI=${1:-pi@192.168.7.2}
SRC="$(cd "$(dirname "$0")/.." && pwd)"

echo "[deploy] Target: ${PI}"

# ---- sync source ----
echo "[deploy] Syncing source..."
rsync -az --delete \
    --exclude=build --exclude='.git' --exclude='setup' --exclude='/assets' \
    "${SRC}/" "${PI}:/home/pi/McQLab/"

# ---- build on Pi ----
echo "[deploy] Building (takes 2–15 min on Pi Zero W)..."
ssh "${PI}" 'set -e
    cd /home/pi/McQLab
    mkdir -p build && cd build
    cmake .. -DCMAKE_BUILD_TYPE=Release > /dev/null 2>&1
    make -j1 2>&1 | grep -E "^\[|error:|warning:" | tail -5
    echo "build ok"'

# ---- install binary + web files ----
echo "[deploy] Installing..."
ssh "${PI}" 'set -e
    sudo systemctl stop mcqlab
    cp /home/pi/McQLab/build/mcqlab /opt/mcqlab/bin/mcqlab
    sudo setcap cap_net_bind_service=+ep /opt/mcqlab/bin/mcqlab
    getcap /opt/mcqlab/bin/mcqlab | grep -q cap_net_bind_service || { echo "setcap failed!"; exit 1; }
    cp /home/pi/McQLab/web/index.html \
       /home/pi/McQLab/web/style.css \
       /home/pi/McQLab/web/app.js \
       /opt/mcqlab/web/
    mkdir -p /opt/mcqlab/web/assets
    cp /home/pi/McQLab/web/assets/* /opt/mcqlab/web/assets/
    sudo systemctl restart mcqlab
    sleep 2
    systemctl is-active mcqlab && echo "mcqlab running" || echo "mcqlab failed — check: journalctl -u mcqlab -n 30"'

echo "[deploy] Done."
