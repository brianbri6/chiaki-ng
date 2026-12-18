# Experimental MSI Claw RGB mirror (Windows)

This branch mirrors the Remote Play DualSense light-bar RGB event to both
joystick rings (four LEDs each) and the ABXY cluster on a compatible MSI Claw.
The existing SDL controller light-bar handling remains unchanged.

## Opt in for hardware testing

Close Chiaki first. From PowerShell in the directory containing the newly built
executable:

```powershell
$env:CHIAKI_MSI_CLAW_RGB = "1"
.\chiaki.exe
```

Launch a PS5 stream and use a game that changes its DualSense light-bar color.
Check the session log for "MSI Claw RGB". The first LED event starts the worker.
No external DualSense controller is required. If MSI Center M overrides the
lighting, select a static effect in that application before streaming; the
mirror stops rather than overwriting an unexpected profile change.

The experimental feature is disabled unless the environment variable equals 1.
To disable, close Chiaki and run `Remove-Item Env:CHIAKI_MSI_CLAW_RGB`.

## Implementation and limitations

- The Windows command collection is filtered by VID 0x0DB0, PID 0x1901,
  usage page 0xFFA0, usage 1. Only known newer firmware layout families are
  accepted (USB device release 1.66+, 2.17+, or 3.x).
- Reads and validates the 32-byte RAM lighting slice beginning at 0x024A.
  The read acknowledgement must match the requested page, offset and size.
  The original slice is saved; only the active animation index, frame count and
  first RGB frame are changed, preserving the slot's speed and brightness.
- Writes use opcode 0x21 only, never the persistent flash/ROM command 0x22.
  Each changed color is confirmed by a readback. Updates are coalesced and
  capped at ten per second, off the stream/UI thread.
- Before writing or restoring, verify the profile hasn't changed externally.
  The original RAM lighting is restored on orderly session destruction when
  the device still responds and the last written slice is unchanged.
- This is a hardware-test branch, not verified on a Claw 7 AI+ A2VM yet.
  The Windows protocol was documented on a different Intel Claw model.
  An unsupported firmware, different PID or incompatible RAM response
  is a no-write/no-op case. The old 0x01FA layout is intentionally unsupported.
  If the MCU needs a persistent commit for visible changes, this code will
  not perform that commit. MSI Center M may compete for the shared channel.

## References

- Windows RAM protocol and RGB profile layout:
  https://github.com/Stev3FrencH/ClawConfigurator/blob/main/docs/hardware-notes.md
- Firmware-dependent lighting offsets:
  https://kernel.googlesource.com/pub/scm/linux/kernel/git/torvalds/linux/+/refs/heads/master/drivers/hid/hid-msi.c
- SDL HIDAPI: https://wiki.libsdl.org/SDL2/SDL_hid_enumerate
