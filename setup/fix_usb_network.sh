#!/bin/bash
# Fix USB gadget ethernet so it survives reboots without manual intervention.
#
# Run from the laptop while USB cable is connected and Pi is reachable at 192.168.7.2.
# Requires sudo on the laptop.
set -euo pipefail

# Cache sudo credentials upfront so later calls don't need a TTY
sudo -v

PI=${1:-pi@192.168.7.2}
FIXED_HOST_MAC="02:00:00:00:07:01"       # laptop-side USB interface MAC (pinned)
PI_MAC="82:f4:2a:83:69:fa"               # Pi usb0 MAC (networkd persistent, derived from machine-id)
PI_IP="192.168.7.2"
LAPTOP_IP="192.168.7.1"

echo "[1/4] Pinning g_ether host_addr on Pi..."
# -t: allocate PTY so sudo on the Pi doesn't complain about requiretty
# SSH_AUTH_SOCK=: bypass agent (it refuses signing outside interactive sessions)
SSH_AUTH_SOCK= ssh -t "$PI" \
    "sudo sed -i 's/g_ether\b/g_ether g_ether.host_addr=${FIXED_HOST_MAC}/' /boot/firmware/cmdline.txt && cat /boot/firmware/cmdline.txt"

echo "[2/4] Removing old mcqlab-dev NM connection (if any)..."
nmcli connection delete mcqlab-dev 2>/dev/null && echo "      deleted" || echo "      (none found)"

echo "[3/4] Creating NM connection for MAC ${FIXED_HOST_MAC}..."
nmcli connection add \
    type ethernet \
    con-name "mcqlab-dev" \
    ethernet.mac-address "${FIXED_HOST_MAC}" \
    ipv4.method manual \
    ipv4.addresses "${LAPTOP_IP}/24" \
    ipv6.method disabled

echo "[4/4] Installing NM dispatcher script for permanent Pi ARP entry..."
# Match on IP address (not interface name) — interface may be usb0 or enxXXX
cat > /tmp/99-mcqlab-arp <<EOF
#!/bin/bash
# Add permanent ARP entry for McQLab Pi whenever the dev interface comes up.
[ "\$2" = "up" ] || exit 0
ip addr show "\$1" 2>/dev/null | grep -q '${LAPTOP_IP}' || exit 0
ip neigh replace ${PI_IP} lladdr ${PI_MAC} dev "\$1" nud permanent
EOF
sudo mv /tmp/99-mcqlab-arp /etc/NetworkManager/dispatcher.d/99-mcqlab-arp
sudo chmod +x /etc/NetworkManager/dispatcher.d/99-mcqlab-arp

echo ""
echo "Done. Reboot the Pi to apply the cmdline.txt change:"
echo "  ssh ${PI} 'sudo reboot'"
echo ""
echo "After reboot the laptop interface will be stable (MAC ${FIXED_HOST_MAC})"
echo "and the mcqlab-dev NM connection will activate it automatically."
