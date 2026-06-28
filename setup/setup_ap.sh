#!/bin/bash
# Configure Raspberry Pi as a WiFi access point.
# Run as root. Tested on Raspberry Pi OS Lite (bookworm).
set -e

SSID="McQLab"
PASSPHRASE="mcqlab123"          # change this
IFACE="wlan0"
AP_IP="192.168.4.1"
DHCP_RANGE="192.168.4.10,192.168.4.50,24h"
WEB_PORT=80

echo "[setup_ap] Installing packages..."
apt-get install -y hostapd dnsmasq iptables

echo "[setup_ap] Configuring static IP on $IFACE..."
cat > /etc/dhcpcd.conf.mcqlab <<EOF
interface $IFACE
    static ip_address=$AP_IP/24
    nohook wpa_supplicant
EOF
# Append if not already present
if ! grep -q "interface $IFACE" /etc/dhcpcd.conf; then
    cat /etc/dhcpcd.conf.mcqlab >> /etc/dhcpcd.conf
fi

echo "[setup_ap] Writing hostapd config..."
cat > /etc/hostapd/hostapd.conf <<EOF
interface=$IFACE
driver=nl80211
ssid=$SSID
hw_mode=g
channel=6
wmm_enabled=0
macaddr_acl=0
auth_algs=1
ignore_broadcast_ssid=0
wpa=2
wpa_passphrase=$PASSPHRASE
wpa_key_mgmt=WPA-PSK
wpa_pairwise=TKIP
rsn_pairwise=CCMP
EOF

sed -i 's|#DAEMON_CONF=.*|DAEMON_CONF="/etc/hostapd/hostapd.conf"|' /etc/default/hostapd

echo "[setup_ap] Writing dnsmasq config..."
mv /etc/dnsmasq.conf /etc/dnsmasq.conf.orig 2>/dev/null || true
cat > /etc/dnsmasq.conf <<EOF
interface=$IFACE
dhcp-range=$DHCP_RANGE
domain=local
address=/#/$AP_IP
EOF

echo "[setup_ap] Enabling services..."
systemctl unmask hostapd
systemctl enable hostapd dnsmasq

echo "[setup_ap] Writing mcqlab systemd service..."
cat > /etc/systemd/system/mcqlab.service <<EOF
[Unit]
Description=McQLab Show Cue Controller
After=network.target sound.target bluetooth.target

[Service]
Type=simple
ExecStart=/opt/mcqlab/bin/mcqlab \
  --projects /sdcard/projects \
  --audio    /sdcard/audio \
  --web      /opt/mcqlab/web \
  --bind     http://0.0.0.0:$WEB_PORT
Restart=on-failure
User=root

[Install]
WantedBy=multi-user.target
EOF

systemctl daemon-reload
systemctl enable mcqlab

echo "[setup_ap] Done. Reboot to activate AP."
echo "  SSID:       $SSID"
echo "  Passphrase: $PASSPHRASE"
echo "  Web UI:     http://$AP_IP"
