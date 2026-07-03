#!/bin/bash
# McQLab Bluetooth speaker setup.
# Run as the pi user (not root). Speaker must be in pairing mode.
set -euo pipefail

echo "[setup_bt] Starting bluetoothctl — pair your speaker now."
echo ""
echo "  Commands:"
echo "    scan on                          wait for your device MAC"
echo "    pair   XX:XX:XX:XX:XX:XX"
echo "    trust  XX:XX:XX:XX:XX:XX         auto-reconnect on boot"
echo "    connect XX:XX:XX:XX:XX:XX"
echo "    quit"
echo ""
bluetoothctl

# ---- find the device we just paired ----
BT_MAC=$(bluetoothctl devices Trusted 2>/dev/null | awk 'NR==1{print $2}')
if [ -z "$BT_MAC" ]; then
    echo "[setup_bt] No trusted device found. Run bluetoothctl manually and trust the speaker."
    exit 1
fi
echo "[setup_bt] Found trusted device: ${BT_MAC}"

# ---- wait for A2DP sink to appear ----
PA_SINK="bluez_sink.${BT_MAC//:/_}.a2dp_sink"
echo "[setup_bt] Waiting for PulseAudio sink ${PA_SINK}..."
for i in $(seq 20); do
    if pactl list sinks short 2>/dev/null | grep -q "$PA_SINK"; then
        echo "[setup_bt] Sink is ready."
        break
    fi
    sleep 1
done

# ---- set as default sink ----
if pactl list sinks short 2>/dev/null | grep -q "$PA_SINK"; then
    pactl set-default-sink "$PA_SINK"
    echo "[setup_bt] Set ${PA_SINK} as default PulseAudio sink."
    # Persist across reboots via PulseAudio default.pa
    DEFPA="$HOME/.config/pulse/default.pa"
    mkdir -p "$(dirname "$DEFPA")"
    # Write a minimal default.pa that includes system defaults then overrides sink
    if ! grep -q "set-default-sink" "$DEFPA" 2>/dev/null; then
        cat > "$DEFPA" <<EOF
.include /etc/pulse/default.pa
set-default-sink ${PA_SINK}
EOF
        echo "[setup_bt] Persisted default sink in ${DEFPA}."
    fi
else
    echo "[setup_bt] Sink not found — connect the speaker and run:"
    echo "  pactl set-default-sink ${PA_SINK}"
fi

echo ""
echo "[setup_bt] Done. Verify audio with:"
echo "  paplay /usr/share/sounds/alsa/Front_Left.wav"
echo ""
echo "  If the speaker disconnects after inactivity, check:"
echo "  bluetoothctl > info ${BT_MAC}  (should show Trusted: yes)"
