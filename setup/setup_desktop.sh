#!/bin/bash
# McQLab desktop install — builds and installs mcqlab as a standalone Linux
# app: no WiFi AP, no GPIO, no boot splash (see setup_ap.sh for the Pi
# appliance install, which remains unaffected by this script).
#
# Run with sudo from a normal user's checkout:
#   sudo ./setup/setup_desktop.sh
set -euo pipefail

if [ -z "${SUDO_USER:-}" ]; then
    echo "Run this with sudo, e.g.: sudo ./setup/setup_desktop.sh" >&2
    exit 1
fi

# ──────────────── configuration ────────────────
TARGET_USER="${SUDO_USER}"
TARGET_HOME=$(getent passwd "${TARGET_USER}" | cut -d: -f6)
REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MC_BIN="/opt/mcqlab/bin/mcqlab"
MC_WEB="/opt/mcqlab/web"
MC_HOME="${TARGET_HOME}/.local/share/mcqlab"
MC_PROJECTS="${MC_HOME}/projects"
MC_AUDIO="${MC_HOME}/audio"
# ───────────────────────────────────────────────

# ---- packages ----
echo "[setup] Installing build + runtime packages..."
apt-get update -qq
apt-get install -y \
    cmake gcc pkg-config \
    libgpiod-dev libevdev-dev libasound2-dev \
    pulseaudio

# ---- build ----
echo "[setup] Building mcqlab..."
cmake -S "${REPO_DIR}" -B "${REPO_DIR}/build"
cmake --build "${REPO_DIR}/build" -j"$(nproc)"

# ---- install ----
echo "[setup] Installing to /opt/mcqlab..."
mkdir -p /opt/mcqlab/bin
cp "${REPO_DIR}/build/mcqlab" "${MC_BIN}"
rm -rf "${MC_WEB}"
cp -r "${REPO_DIR}/web" "${MC_WEB}"

# ---- project/audio directories (owned by the invoking user, not root) ----
echo "[setup] Creating ${TARGET_USER}'s project/audio directories..."
mkdir -p "${MC_PROJECTS}" "${MC_AUDIO}"
chown -R "${TARGET_USER}:${TARGET_USER}" "${MC_HOME}"

# ---- USB HID device access ----
# /dev/input/event* nodes are group-readable by 'input' on stock distros;
# engine/hid.c needs this to read the button/switch box.
echo "[setup] Adding ${TARGET_USER} to the 'input' group..."
usermod -aG input "${TARGET_USER}"

# ---- real-time audio scheduling ----
# audio.c self-elevates its callback thread to SCHED_FIFO on first run; that
# requires rtprio granted via limits.d (Raspberry Pi OS's default 'pi' user
# already gets this via the distro's own audio-group config — desktop
# distros generally don't grant it out of the box).
echo "[setup] Granting real-time audio priority to the 'audio' group..."
usermod -aG audio "${TARGET_USER}"
cat > /etc/security/limits.d/95-mcqlab-audio.conf <<EOF
@audio   -  rtprio     95
@audio   -  memlock    unlimited
EOF

# ---- application launcher ----
echo "[setup] Installing application launcher..."
cat > /usr/share/applications/mcqlab.desktop <<EOF
[Desktop Entry]
Type=Application
Name=McQLab
Comment=Show cue controller — audio, OSC, Pixelblaze
Exec=${MC_BIN} --kiosk --projects ${MC_PROJECTS} --audio ${MC_AUDIO}
Icon=multimedia-volume-control
Terminal=false
Categories=AudioVideo;Audio;
EOF

echo ""
echo "════════════════════════════════════════════"
echo " Setup complete."
echo "   Launch McQLab from your application menu, or run:"
echo "     ${MC_BIN} --kiosk"
echo ""
echo "   NOTE: log out and back in — the new 'input'/'audio'"
echo "   group membership only takes effect on next login."
echo "════════════════════════════════════════════"
