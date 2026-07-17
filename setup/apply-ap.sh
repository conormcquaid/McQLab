#!/bin/bash
# McQLab WiFi mode switcher.
# AP-only:  hostapd on wlan0, static IP 192.168.4.1
# AP+STA:   hostapd on uap0 (virtual), wpa_supplicant on wlan0 for venue WiFi
#
# The AP is always brought up and verified FIRST, before the venue WiFi client
# link is touched. The Pi's onboard BCM43430 radio is single-channel and can
# fail the AP netlink call (nl80211 error -52) if wlan0 is mid-scan/associating
# while hostapd starts, so STA setup must never precede or race AP setup, and
# a failed/absent venue network must never leave the AP down.
#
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

# systemd's own hostapd.service targets the same PID file/config and must
# never be allowed to start — see setup_ap.sh, which masks it at provision
# time. Defensively stop it here too in case it was ever unmasked.
hostapd_teardown() {
    systemctl stop hostapd 2>/dev/null || true
    killall hostapd 2>/dev/null || true
}

# Verify hostapd actually brought the BSS up — not just that the process
# exists. The onboard radio can accept the process while still failing the
# AP netlink call, so process-alive alone is not sufficient.
hostapd_verify() {
    local tries=6
    while [ "$tries" -gt 0 ]; do
        if [ -f /run/hostapd.pid ] && kill -0 "$(cat /run/hostapd.pid)" 2>/dev/null \
           && hostapd_cli -p /var/run/hostapd status 2>/dev/null | grep -q '^state=ENABLED'; then
            return 0
        fi
        sleep 0.5
        tries=$((tries - 1))
    done
    return 1
}

# Bring hostapd up on $1 (wlan0 or uap0), retrying a few times. The onboard
# radio occasionally rejects the first AP-start attempt and needs the
# interface torn down and recreated before a retry succeeds.
hostapd_start() {
    local iface=$1
    local attempt
    for attempt in 1 2 3; do
        hostapd_teardown
        rfkill unblock wifi 2>/dev/null || true

        if [ "$iface" = "uap0" ]; then
            ip link set uap0 down 2>/dev/null || true
            iw dev uap0 del 2>/dev/null || true
            iw dev wlan0 interface add uap0 type __ap
        fi
        ip link set "$iface" up
        ip addr replace ${AP_IP}/24 dev "$iface"

        hostapd -B -P /run/hostapd.pid "$HOSTAPD_CONF"

        if hostapd_verify; then
            log "hostapd up on $iface (attempt $attempt)"
            return 0
        fi
        log "hostapd failed to come up on $iface (attempt $attempt)"
    done
    log "WARNING: hostapd did not come up on $iface after 3 attempts"
    return 1
}

# Enable hostapd's control socket so hostapd_verify can query real BSS state.
if ! grep -q '^ctrl_interface=' "$HOSTAPD_CONF" 2>/dev/null; then
    sed -i '1i ctrl_interface=/var/run/hostapd' "$HOSTAPD_CONF"
fi

if [ -f "$SETTINGS" ]; then
    CLIENT_SSID=$(read_setting client_ssid)
    CLIENT_PASS=$(read_setting client_passphrase)
else
    CLIENT_SSID=""
    CLIENT_PASS=""
fi

# Unblock WiFi radio (soft-block is set at boot on Pi 3B until explicitly cleared)
rfkill unblock wifi 2>/dev/null || true

# NetworkManager owns the WiFi radio's global soft-rfkill switch independent
# of wlan0/uap0 being marked unmanaged (that flag only stops it configuring
# IPs/connections on them). If its persisted WirelessEnabled preference is
# ever false, it reapplies a soft block a few seconds into boot — after the
# AP has already started — silently killing both wlan0 and uap0 together.
# Force it on and repersist every run so this can't regress unnoticed.
nmcli radio wifi on 2>/dev/null || true

# Always stop any existing station link before touching the AP: a wlan0 that
# is mid-scan/mid-association is what causes the AP netlink call to fail.
systemctl stop wpa_supplicant@wlan0 2>/dev/null || true

if [ -z "$CLIENT_SSID" ]; then
    # ── AP-only mode ──────────────────────────────────────────────────────────
    log "Mode: AP-only (wlan0)"

    if ip link show uap0 &>/dev/null; then
        ip link set uap0 down 2>/dev/null || true
        iw dev uap0 del 2>/dev/null || true
    fi

    rm -f /etc/systemd/network/wlan0.network
    networkctl reload 2>/dev/null || true

    sed -i 's/^interface=.*/interface=wlan0/' "$HOSTAPD_CONF"
    sed -i 's/^interface=.*/interface=wlan0/' "$DNSMASQ_CONF"

    if hostapd_start wlan0; then
        systemctl restart dnsmasq
        log "AP-only ready at ${AP_IP}"
    else
        log "AP-only FAILED — no network available"
    fi

else
    # ── AP+STA mode ───────────────────────────────────────────────────────────
    log "Mode: AP+STA (AP on uap0, client on wlan0 → \"$CLIENT_SSID\")"

    # 1. Bring the AP up on uap0 and verify it — independent of whether the
    #    venue WiFi even exists here. This must succeed (or at least be tried
    #    to exhaustion) before wlan0 is touched.
    sed -i 's/^interface=.*/interface=uap0/' "$HOSTAPD_CONF"
    sed -i 's/^channel=.*/channel=6/' "$HOSTAPD_CONF"
    sed -i 's/^interface=.*/interface=uap0/' "$DNSMASQ_CONF"

    if hostapd_start uap0; then
        systemctl restart dnsmasq
        log "AP up on uap0 at ${AP_IP}"
    else
        log "AP+STA: AP FAILED to come up on uap0 — venue WiFi will still be attempted"
    fi

    # 2. Only now attempt the venue WiFi client. This is best-effort and
    #    association happens in the background; it must never block or take
    #    down the AP that's already serving.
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

    cat > /etc/systemd/network/wlan0.network <<EOF
[Match]
Name=wlan0

[Network]
DHCP=ipv4
EOF
    networkctl reload 2>/dev/null || true

    systemctl restart wpa_supplicant@wlan0
    log "AP+STA: client association for \"$CLIENT_SSID\" running in background on wlan0"
fi
