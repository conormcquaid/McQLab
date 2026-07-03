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
COUNTRY=IE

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
country=${COUNTRY}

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
