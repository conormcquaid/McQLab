#pragma once

/* USB HID trigger input (desktop replacement for engine/gpio.c).
 * Reads button/switch presses from any /dev/input/event* device the kernel
 * exposes as a generic HID input (keyboard, joystick, gamepad, or a custom
 * boot-protocol-style button box) via libevdev, and fires the matching
 * Bag(s) whose trigger_type == TRIGGER_HID and hid_code == the key code. */

int  hid_monitor_start(void);
void hid_monitor_stop(void);

/* Arms "learn" mode: the next HID keydown from any device is captured and
 * reported back via a CMD_HID_LEARNED push onto g_engine.notify_ring,
 * instead of being matched against existing bags. Used by the "Learn"
 * button in the trigger editor so users don't have to hand-type keycodes. */
void hid_start_learn(const char *bag_id);
