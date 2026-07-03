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
# Tell the init script where the config is
sed -i 's|#DAEMON_CONF=.*|DAEMON_CONF="/etc/hostapd/hostapd.conf"|' \
    /etc/default/hostapd 2>/dev/null || true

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
ExecStartPre=/bin/bash -c \\
  'XDG_RUNTIME_DIR=/run/user/1000 /usr/bin/pulseaudio --start 2>/dev/null; \\
   for i in \$(seq 60); do [ -S /run/user/1000/pulse/native ] && break; sleep 0.5; done'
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
echo "[setup] Installing apply-ap.sh..."
cat > /opt/mcqlab/apply-ap.sh <<'APEOF'
#!/bin/bash
# McQLab WiFi mode switcher.
# AP-only:  hostapd on wlan0, static IP 192.168.4.1
# AP+STA:   hostapd on uap0 (virtual), wpa_supplicant on wlan0 for venue WiFi
# Called at boot via mcqlab-wifi.service, and at runtime after settings save.
set -euo pipefail

SETTINGS=/home/pi/projects/settings.json
HOSTAPD_CONF=/etc/hostapd/hostapd.conf
DNSMASQ_CONF=/etc/dnsmasq.d/mcqlab-ap.conf
AP_IP=192.168.4.1

log() { echo "[apply-ap] $*" | tee -a /var/log/mcqlab-wifi.log; }

read_setting() {
    python3 -c "import json; d=json.load(open('${SETTINGS}')); print(d.get('$1',''))" 2>/dev/null || true
}

freq_to_channel() {
    local freq=$1
    if   [ "$freq" -ge 2412 ] && [ "$freq" -le 2484 ]; then echo $(( (freq - 2407) / 5 ))
    elif [ "$freq" -ge 5180 ] && [ "$freq" -le 5825 ]; then echo $(( (freq - 5000) / 5 ))
    else echo 6
    fi
}

if [ -f "$SETTINGS" ]; then
    CLIENT_SSID=$(read_setting client_ssid)
    CLIENT_PASS=$(read_setting client_passphrase)
else
    CLIENT_SSID=""
    CLIENT_PASS=""
fi

if [ -z "$CLIENT_SSID" ]; then
    # ── AP-only mode ──────────────────────────────────────────────────────────
    log "Mode: AP-only (wlan0)"

    systemctl stop wpa_supplicant@wlan0 2>/dev/null || true

    if ip link show uap0 &>/dev/null; then
        ip link set uap0 down 2>/dev/null || true
        iw dev uap0 del 2>/dev/null || true
    fi

    rm -f /etc/systemd/network/wlan0.network
    networkctl reload 2>/dev/null || true

    sed -i 's/^interface=.*/interface=wlan0/' "$HOSTAPD_CONF"
    sed -i 's/^interface=.*/interface=wlan0/' "$DNSMASQ_CONF"

    ip link set wlan0 up
    ip addr replace ${AP_IP}/24 dev wlan0

    systemctl restart hostapd
    systemctl restart dnsmasq
    log "AP-only ready at ${AP_IP}"

else
    # ── AP+STA mode ───────────────────────────────────────────────────────────
    log "Mode: AP+STA (AP on uap0, client on wlan0 → \"$CLIENT_SSID\")"

    # Stop hostapd while reconfiguring wlan0
    systemctl stop hostapd 2>/dev/null || true

    # Create virtual AP interface on top of wlan0
    if ! ip link show uap0 &>/dev/null; then
        iw dev wlan0 interface add uap0 type __ap
    fi

    # Write wpa_supplicant client config
    cat > /etc/wpa_supplicant/wpa_supplicant-wlan0.conf <<EOF
ctrl_interface=DIR=/var/run/wpa_supplicant GROUP=netdev
update_config=1
country=MCQLAB_COUNTRY

network={
    ssid="${CLIENT_SSID}"
    psk="${CLIENT_PASS}"
    key_mgmt=WPA-PSK
    scan_ssid=1
}
EOF
    chmod 600 /etc/wpa_supplicant/wpa_supplicant-wlan0.conf

    # Let systemd-networkd issue DHCP on wlan0 once associated
    cat > /etc/systemd/network/wlan0.network <<EOF
[Match]
Name=wlan0

[Network]
DHCP=ipv4
EOF
    networkctl reload 2>/dev/null || true

    # Start wpa_supplicant client on wlan0
    systemctl restart wpa_supplicant@wlan0

    # Wait up to 30s for association; read the negotiated channel
    CHANNEL=6
    log "Waiting for client association (max 30s)..."
    for i in $(seq 30); do
        sleep 1
        FREQ=$(wpa_cli -i wlan0 status 2>/dev/null | grep '^freq=' | cut -d= -f2 || true)
        if [ -n "${FREQ:-}" ] && [ "${FREQ}" -gt 0 ] 2>/dev/null; then
            CHANNEL=$(freq_to_channel "$FREQ")
            log "Associated on ${FREQ} MHz → channel ${CHANNEL}"
            break
        fi
        if [ "$i" -eq 30 ]; then
            log "Association timed out; defaulting to channel ${CHANNEL}"
        fi
    done

    # Point hostapd at uap0, set channel to match client
    sed -i 's/^interface=.*/interface=uap0/' "$HOSTAPD_CONF"
    sed -i "s/^channel=.*/channel=${CHANNEL}/" "$HOSTAPD_CONF"

    # Point dnsmasq at uap0
    sed -i 's/^interface=.*/interface=uap0/' "$DNSMASQ_CONF"

    # Bring up uap0 with the AP static IP before hostapd starts
    ip link set uap0 up
    ip addr replace ${AP_IP}/24 dev uap0

    systemctl start hostapd
    systemctl restart dnsmasq
    log "AP+STA ready: AP on uap0 ch${CHANNEL} at ${AP_IP}, client on wlan0"
fi
APEOF

# Substitute the WiFi regulatory country code
sed -i "s/MCQLAB_COUNTRY/${COUNTRY}/" /opt/mcqlab/apply-ap.sh
chmod 755 /opt/mcqlab/apply-ap.sh

# Allow pi user to run apply-ap.sh as root without a password
echo "pi ALL=(ALL) NOPASSWD: /opt/mcqlab/apply-ap.sh" \
    > /etc/sudoers.d/mcqlab-apply-ap
chmod 440 /etc/sudoers.d/mcqlab-apply-ap

# ---- enable services ----
echo "[setup] Enabling services..."
systemctl unmask hostapd 2>/dev/null || true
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
