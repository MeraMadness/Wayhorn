# Laptops and touch

**Keys.** Volume, mute, microphone mute, brightness and the player keys work out of the box. They run `tools/wayhorn-volumectl` and
`tools/wayhorn-brightness` (PipeWire, PulseAudio or ALSA; brightnessctl, light, or logind over D-Bus) and `playerctl`. Held down, volume
and brightness repeat. To change what a key does, put lines in `~/.config/wayhorn/keys`:

    volume_up=wpctl set-volume @DEFAULT_AUDIO_SINK@ 2%+
    brightness_down=brightnessctl set 10%-
    (also volume_down, mute, mic_mute, brightness_up, play, next, previous, stop)

**Touchpad** (`~/.config/wayhorn/input`, every line optional, defaults shown):

    tap=1  tap_drag=1  natural_scroll=0  dwt=1  scroll=two_finger  accel=0.0  accel_profile=adaptive  left_handed=0
    gestures=1  touch=1

Tap to click (two fingers right click), two-finger scrolling, palm rejection while typing. Three- or four-finger swipes: left/right
change workspace, up opens Flip 3D, down shows the desktop (`gestures=0` hands them to the programs). Pinch and hold go to the programs.

**Touchscreen:** it is a pointer. A tap clicks, a finger held half a second right-clicks, dragging drags, two fingers scroll.
Programs that understand touch natively do not get touch events yet.

**Brightness without root:** `tools/wayhorn-brightness` asks logind (systemd or elogind) to set the backlight. Without either, install
brightnessctl and join the `video` group.
