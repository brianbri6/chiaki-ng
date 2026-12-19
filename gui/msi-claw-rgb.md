# Experimental MSI Claw RGB mirror (Windows)

This branch mirrors the Remote Play DualSense light-bar RGB event to both
joystick rings (four LEDs each) and the ABXY cluster on a compatible MSI Claw.
The existing SDL controller light-bar handling remains unchanged.

## Opt in for hardware testing

In Windows, open Settings > Controllers and check **MSI Claw RGB — Sync
with DualSense light bar (experimental)**. This setting is off by default
and saved per profile. Changes apply to the next streaming session.

Launch a PS5 stream and use a game that changes its DualSense light-bar color.
Check the session log for "MSI Claw RGB". The first LED event starts the worker.
No external DualSense controller is required. If MSI Center M overrides the
lighting, select a static effect in that application before streaming; the
mirror stops rather than overwriting an unexpected profile change.

To disable, clear the checkbox before starting the next stream.

## Settings (Settings > Controllers, Windows only)

- **MSI Claw Stick LEDs**: sync both stick rings with the DualSense light bar.
- **Stick LED Brightness**: 0-100% for the mirrored stick colour.
- **MSI Claw Button LEDs (ABXY)**: *Same as stick LEDs*, or *Custom colour*.
  A custom colour ignores the PS5 light bar and is shown from the start of the
  stream, even if stick sync is off.
- **Button Colour / Button LED Brightness**: preset or picked colour, 0-100%.

Settings apply to the next stream. The original lighting is restored when the
stream ends or chiaki-ng is closed (not if the process is killed or crashes).

## LED layout

Nine zones, in firmware order: 0-3 left stick ring, 4-7 right stick ring,
8 ABXY cluster. The DualSense light bar is a single colour, so both rings show
the same colour. The firmware has one brightness value for all zones; separate
stick and button brightness is done by scaling each zone's RGB with the
hardware brightness set to 100%.

## Implementation and limitations

- The Windows config interface is found by VID 0x0DB0 and controller mode:
  XInput PID 0x1901 (usage 0xFFA0/0x0001) or DirectInput PID 0x1902
  (usage 0xFFF0/0x0040). Every MSI HID interface found is listed in the log.
- The lighting offset follows the Linux hid-msi firmware thresholds: 0x024A for
  release 1.66+, 2.17+ or 3.x and later, otherwise 0x01FA.
- Reads and validates the 32-byte RAM lighting slice at that offset.
  The read acknowledgement must match the requested page, offset and size.
  The original slice is saved; only the active animation index, frame count and
  first RGB frame are changed, preserving the slot's speed and brightness
  (a brightness of 0 is raised to 100, otherwise nothing would show).
- Writes use opcode 0x21 only, never the persistent flash/ROM command 0x22.
  Each changed color is confirmed by a readback. Updates are coalesced and
  capped at ten per second, off the stream/UI thread.
- Before writing or restoring, verify the profile hasn't changed externally.
  The original RAM lighting is restored on orderly session destruction when
  the device still responds and the last written slice is unchanged.
- This is a hardware-test branch, not verified on a Claw 7 AI+ A2VM yet.
  The Windows protocol was documented on a different Intel Claw model.
  An unsupported firmware, different PID or incompatible RAM response
  is a no-write/no-op case.
  If the MCU needs a persistent commit for visible changes, this code will
  not perform that commit. MSI Center M may compete for the shared channel.

## References

- Windows RAM protocol and RGB profile layout:
  https://github.com/Stev3FrencH/ClawConfigurator/blob/main/docs/hardware-notes.md
- Firmware-dependent lighting offsets:
  https://kernel.googlesource.com/pub/scm/linux/kernel/git/torvalds/linux/+/refs/heads/master/drivers/hid/hid-msi.c
- SDL HIDAPI: https://wiki.libsdl.org/SDL2/SDL_hid_enumerate
