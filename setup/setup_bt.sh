#!/bin/bash
# Pair and connect a Bluetooth audio speaker.
# Run as root. The speaker must already be in pairing mode.
set -e

echo "[setup_bt] Installing packages..."
apt-get install -y bluez bluez-tools pulseaudio pulseaudio-module-bluetooth

echo "[setup_bt] Starting bluetooth and pulseaudio..."
systemctl enable bluetooth
systemctl start bluetooth
pulseaudio --start 2>/dev/null || true

echo ""
echo "[setup_bt] Starting interactive pairing..."
echo "  Put your speaker in pairing mode, then type:"
echo "    scan on          (wait for your device to appear)"
echo "    pair XX:XX:XX:XX:XX:XX"
echo "    trust XX:XX:XX:XX:XX:XX"
echo "    connect XX:XX:XX:XX:XX:XX"
echo "    quit"
echo ""
bluetoothctl

# After pairing, configure PulseAudio to route audio to the BT device
BT_MAC=$(bluetoothctl devices | grep -m1 "Device" | awk '{print $2}')
if [ -n "$BT_MAC" ]; then
    PA_SINK="bluez_sink.${BT_MAC//:/_}.a2dp_sink"
    echo "[setup_bt] Setting default PulseAudio sink to $PA_SINK"
    pactl set-default-sink "$PA_SINK" 2>/dev/null || \
        echo "[setup_bt] Warning: could not set default sink yet (connect speaker first)"

    # Persist default sink
    mkdir -p /etc/pulse
    echo "set-default-sink $PA_SINK" >> /etc/pulse/default.pa
fi

echo "[setup_bt] Done. If audio does not play, verify with: pactl list sinks short"
