# Laptops and touch

**Keys.** Volume, mute, microphone mute, brightness and the player keys work out of the box. They run `tools/wayhorn-volumectl` and
`tools/wayhorn-brightness` (PipeWire, PulseAudio or ALSA; brightnessctl, light, or logind over D-Bus) and `playerctl`. Held down, volume
and brightness repeat. To change what a key does, put lines in `~/.config/wayhorn/keys`:

    volume_up=wpctl set-volume @DEFAULT_AUDIO_SINK@ 2%+
    brightness_down=brightnessctl set 10%-
    (also volume_down, mute, mic_mute, brightness_up, play, next, previous, stop)

**Touchpad** (`~/.config/wayhorn/input`, every line optional, defaults shown):

    tap=1  tap_drag=1  drag_lock=1  natural_scroll=0  dwt=1  scroll=two_finger  accel=0.0  accel_profile=adaptive  left_handed=0
    three_finger_drag=1  gestures=1  touch=1  touchpad_accel=(as accel)

Tap to click (two fingers right click), two-finger scrolling, palm rejection while typing. **Three fingers move the window** under
the pointer, wherever on it, without a click; a screen edge snaps it, as with the mouse. Four-finger swipes: left/right change workspace, up
opens Flip 3D, down shows the desktop (`gestures=0` hands them to the programs). Three fingers do that too where there is no window, or
everywhere with `three_finger_drag=0`. `drag_lock` lets a tap-and-drag go on when the finger leaves the touchpad for a moment. All of it is
also in Control Panel > Wayhorn Settings. Pinch and hold go to the programs.

**Touchscreen:** it is a pointer. A tap clicks, a finger held half a second right-clicks, dragging drags, two fingers scroll.
Programs that understand touch natively do not get touch events yet.

**Brightness without root:** `tools/wayhorn-brightness` asks logind (systemd or elogind) to set the backlight. Without either, install
brightnessctl and join the `video` group.
