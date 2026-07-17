#!/bin/bash
# McQLab system setup — WiFi AP, USB gadget dev access, PulseAudio, mcqlab service.
# Run as root on a fresh Raspberry Pi OS Lite (bookworm).
# After this script: copy the binary, run setup_bt.sh, then reboot.
set -euo pipefail

# ──────────────── configuration ────────────────
SSID="McQLab"
PASSPHRASE="mcqlab123"        # change before deployment
COUNTRY="IE"                  # WiFi regulatory domain
AP_IP="192.168.4.1"
AP_IFACE="wlan0"
DEV_IP="192.168.7.2"          # USB gadget ethernet (developer SSH)
MC_USER="pi"
MC_HOME="/home/${MC_USER}"
MC_BIN="/opt/mcqlab/bin/mcqlab"
MC_WEB="/opt/mcqlab/web"
MC_PROJECTS="${MC_HOME}/projects"
MC_AUDIO="${MC_HOME}/audio"
# ───────────────────────────────────────────────

# ---- packages ----
echo "[setup] Installing packages..."
apt-get update -qq
apt-get install -y \
    hostapd dnsmasq wpasupplicant iw \
    cmake gcc libgpiod-dev \
    libcap2-bin \
    bluez pulseaudio pulseaudio-module-bluetooth \
    avahi-daemon

# ---- USB gadget ethernet (persistent developer SSH access) ----
echo "[setup] Configuring USB gadget ethernet (${DEV_IP})..."
BOOT_CFG=/boot/firmware/config.txt
[ -f "$BOOT_CFG" ] || BOOT_CFG=/boot/config.txt
# Remove any existing dwc2 line then add peripheral mode
sed -i '/dtoverlay=dwc2/d' "$BOOT_CFG"
echo "dtoverlay=dwc2,dr_mode=peripheral" >> "$BOOT_CFG"
# Load kernel modules, pin host MAC so laptop interface name is stable across reboots
echo "dwc2"    > /etc/modules-load.d/dwc2.conf
echo "g_ether" > /etc/modules-load.d/g_ether.conf
CMDLINE=/boot/firmware/cmdline.txt
[ -f "$CMDLINE" ] || CMDLINE=/boot/cmdline.txt
DEV_ADDR="82:f4:2a:83:69:fa"
sed -i "s/g_ether\b/g_ether g_ether.dev_addr=${DEV_ADDR} g_ether.host_addr=02:00:00:00:07:01/" "$CMDLINE"
# Static IP on usb0 via systemd-networkd (already active on bookworm)
systemctl enable systemd-networkd
cat > /etc/systemd/network/usb0.network <<EOF
[Match]
Name=usb0

[Network]
Address=${DEV_IP}/24
EOF

# ---- give mcqlab exclusive ownership of the onboard LCD (/dev/fb1) ----
# The board has no HDMI framebuffer (headless), only the small SPI LCD as
# fb1, and fbcon=map:1 in cmdline.txt renders the text console onto it. Left
# alone, kernel boot messages and the tty1 login prompt draw straight over
# whatever mcqlab/splash puts on screen. Stop both so fb1 is exclusively
# under application control: mcqlab execs splash once at startup (see
# engine/main.c run_splash()) and nothing else may write to it afterward.
echo "[setup] Reserving the onboard LCD for mcqlab (disabling console on tty1)..."
sed -i 's/console=tty1 //' "$CMDLINE"
systemctl disable getty@tty1.service 2>/dev/null || true
systemctl mask getty@tty1.service

# ---- prevent NetworkManager stealing wlan0 / uap0 ----
echo "[setup] Locking wlan0 and uap0 out of NetworkManager..."
mkdir -p /etc/NetworkManager/conf.d
cat > /etc/NetworkManager/conf.d/99-unmanaged-wlan0.conf <<EOF
[keyfile]
unmanaged-devices=interface-name:${AP_IFACE};interface-name:uap0
EOF

# ---- hostapd ----
echo "[setup] Writing hostapd config (SSID=${SSID})..."
cat > /etc/hostapd/hostapd.conf <<EOF
ctrl_interface=/var/run/hostapd
interface=${AP_IFACE}
driver=nl80211
ssid=${SSID}
hw_mode=g
channel=6
country_code=${COUNTRY}
ieee80211d=1
wpa=2
wpa_passphrase=${PASSPHRASE}
wpa_key_mgmt=WPA-PSK
rsn_pairwise=CCMP
EOF
# hostapd is started manually by apply-ap.sh, never via systemd (see below) —
# no DAEMON_CONF wiring needed.

# ---- dnsmasq ----
echo "[setup] Writing dnsmasq AP config..."
# Drop-in so the global dnsmasq.conf is untouched
cat > /etc/dnsmasq.d/mcqlab-ap.conf <<EOF
interface=${AP_IFACE}
bind-interfaces
dhcp-range=192.168.4.100,192.168.4.200,255.255.255.0,24h
dhcp-option=3,${AP_IP}
dhcp-option=6,${AP_IP}
address=/#/${AP_IP}
EOF

# ---- WiFi mode service (replaces mcqlab-ap-ip; manages AP and optional STA) ----
echo "[setup] Writing mcqlab-wifi.service..."
cat > /etc/systemd/system/mcqlab-wifi.service <<EOF
[Unit]
Description=McQLab WiFi mode (AP-only or AP+STA)
After=basic.target
Before=mcqlab.service

[Service]
Type=oneshot
ExecStart=/opt/mcqlab/apply-ap.sh
RemainAfterExit=yes
TimeoutStartSec=90

[Install]
WantedBy=multi-user.target
EOF

# ---- PulseAudio tuning ----
echo "[setup] Tuning PulseAudio for BT A2DP..."
# Append only if not already configured
PA_CONF=/etc/pulse/daemon.conf
for setting in \
    "default-sample-rate = 44100" \
    "default-sample-format = s16le" \
    "default-fragment-size-msec = 50" \
    "resample-method = trivial"
do
    key="${setting% =*}"
    # Remove existing (possibly commented) line, then append correct value
    sed -i "/^[;#]*\s*${key}/d" "$PA_CONF"
    echo "${setting}" >> "$PA_CONF"
done
# Enable linger so pi user's PulseAudio starts at boot
loginctl enable-linger "${MC_USER}"

# ---- mDNS ----
echo "[setup] Configuring mDNS (mcqlab.local)..."
hostnamectl set-hostname mcqlab
systemctl enable avahi-daemon

# ---- directory layout ----
echo "[setup] Creating mcqlab directories..."
mkdir -p /opt/mcqlab/{bin,web}
chown -R "${MC_USER}:${MC_USER}" /opt/mcqlab
mkdir -p "${MC_PROJECTS}" "${MC_AUDIO}"
chown "${MC_USER}:${MC_USER}" "${MC_PROJECTS}" "${MC_AUDIO}"

# ---- mcqlab systemd service ----
echo "[setup] Writing mcqlab.service..."
cat > /etc/systemd/system/mcqlab.service <<EOF
[Unit]
Description=McQLab Show Cue Controller
After=mcqlab-wifi.service sound.target bluetooth.target
Wants=sound.target

[Service]
Type=simple
User=${MC_USER}
Group=${MC_USER}
Environment=XDG_RUNTIME_DIR=/run/user/1000
Environment=PULSE_SERVER=unix:/run/user/1000/pulse/native
ExecStartPre=/bin/bash -c 'XDG_RUNTIME_DIR=/run/user/1000 /usr/bin/pulseaudio --start 2>/dev/null; true'
ExecStart=${MC_BIN} \\
  --projects ${MC_PROJECTS} \\
  --audio    ${MC_AUDIO} \\
  --web      ${MC_WEB} \\
  --bind     0.0.0.0:80
Restart=on-failure
RestartSec=5

[Install]
WantedBy=multi-user.target
EOF

# ---- apply-ap.sh: AP-only or AP+STA mode switcher ----
# The canonical copy lives in setup/apply-ap.sh alongside this script — install
# it verbatim rather than duplicating its logic in a heredoc here, so the two
# copies can't drift out of sync.
echo "[setup] Installing apply-ap.sh..."
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cp "${SCRIPT_DIR}/apply-ap.sh" /opt/mcqlab/apply-ap.sh
sed -i "s/^COUNTRY=.*/COUNTRY=${COUNTRY}/" /opt/mcqlab/apply-ap.sh
chmod 755 /opt/mcqlab/apply-ap.sh

# Allow pi user to run apply-ap.sh as root without a password
echo "pi ALL=(ALL) NOPASSWD: /opt/mcqlab/apply-ap.sh" \
    > /etc/sudoers.d/mcqlab-apply-ap
chmod 440 /etc/sudoers.d/mcqlab-apply-ap

# ---- enable services ----
echo "[setup] Enabling services..."
# hostapd is started manually by apply-ap.sh (raw `hostapd -B`), never via
# systemd — systemd's hostapd.service targets the same PID file and config,
# and if left enabled it races the manually-started process at boot (its
# Restart=on-failure respawns it right after apply-ap.sh kills it to take
# over the interface), which is what causes the AP to intermittently fail
# to come up. Mask it so it can never start.
systemctl disable hostapd 2>/dev/null || true
systemctl mask hostapd 2>/dev/null || true
systemctl enable dnsmasq mcqlab-wifi.service mcqlab.service
systemctl daemon-reload

echo ""
echo "════════════════════════════════════════════"
echo " Setup complete. Remaining steps:"
echo "   1. Run: ./deploy.sh  (build + install binary)"
echo "   2. Run: ./setup_bt.sh  (pair Bluetooth speaker)"
echo "   3. Run: reboot"
echo ""
echo "   WiFi AP:  ${SSID}  /  ${PASSPHRASE}"
echo "   App URL:  http://${AP_IP}"
echo "   Dev SSH:  ssh ${MC_USER}@${DEV_IP}  (USB cable)"
echo "════════════════════════════════════════════"
