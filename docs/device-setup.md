# Connecting a device to CCB

[Docs index](index.md)

*ccb-device*

`ccb install`, `ccb run`, and `ccb logcat` talk to a device through `adb`.
CCB never exposes adb to the public internet — adb has no authentication:
anyone who can reach an adb port can run commands on the device. Never
forward an adb port through ngrok, a Cloudflare tunnel, or any other
public tunnel, and never run `adb tcpip` on a public network.

## Wireless debugging over Tailscale

*ccb-device-wireless*

The phone and this VM are on the same private Tailscale tailnet. Only
tailnet devices can reach each other, so adb traffic stays inside the
private mesh.

On the phone (one-time setup):

1. Enable Developer options (Settings → About phone → tap Build number 7
   times, if not already enabled).
2. Open Developer options → **Wireless debugging** → turn it on.
3. Tap **Pair device with pairing code**. The phone shows an IP address, a
   pairing port, and a 6-digit code. Note the IP: it is the phone's tailnet
   address (tailnet name `pixel-7-pro-1.tail428c53.ts.net`).
4. On this VM, pair once (the pairing port is only for pairing):
   `adb pair <phone-tailnet-ip>:<pairing-port>`, enter the code.
5. Then connect (the phone also shows a separate connect port under
   Wireless debugging): `adb connect <phone-tailnet-ip>:<connect-port>`.
6. Verify: `adb devices` shows the phone as `device`.

After that, `ccb install`, `ccb run`, and `ccb logcat` work unchanged. The
pairing survives reconnects; if the phone reboots or the tailnet address
changes, repeat steps 3–5.

## Multiple devices attached

*ccb-device-multiple*

When more than one device is attached, `ccb install`, `ccb run`, and
`ccb logcat` print a numbered menu and let you pick:

```
Multiple devices connected:
  1) adb-28021FDH300395-DstkFo._adb-tls-connect._tcp (Pixel_7_Pro)
  2) 100.115.6.50:35773 (Pixel_7_Pro)
Select a device [1-2]:
```

The choice is passed as `-s <serial>` to every adb call in that
command. With a single device there is no menu. In a script or pipe
(stdin is not a TTY) the commands never prompt: they fail with
`CCB-E5001` and tell you to set `ANDROID_SERIAL`.

## Default device

*ccb-device-default*

The default device is stored per machine, never in `ccb.toml`:

- `ccb device list` shows attached devices and marks the default.
- `ccb device set <serial>` stores the default.
- `ccb device clear` removes it.

Device commands try the default first: when it is attached they use
it silently, even when other devices are paired. When it is not
attached they print `default device not available` and, when another
device is attached, offer it instead and ask whether it becomes the
new default. Saying no remembers that device for 30 minutes only;
after that the original default is tried again. The default lives in
`~/.config/ccb/default-device` (`$XDG_CONFIG_HOME/ccb` when set) and
the temporary choice in `~/.local/state/ccb/temp-device`
(`$XDG_STATE_HOME/ccb` when set). An explicit choice
(`ANDROID_SERIAL`, `[sdk] adb`) always wins over the default.

## No device attached

*ccb-device-no-device*

| Command | Behavior |
| ------- | -------- |
| `ccb install`, `ccb run` | Fail with `CCB-E5001` and a concrete next step; never report success without a device. |
| `ccb logcat` | Checks `adb devices` first and fails fast with `CCB-E5001` instead of blocking on adb's "- waiting for device -". |
| `ccb install --dry-run`, `ccb run --dry-run` | Print the exact adb commands that would run, without touching a device. |

## Different signing key

If `adb install` reports `INSTALL_FAILED_UPDATE_INCOMPATIBLE`, the
device already has the package signed with a different key. This can
happen after replacing the debug keystore.

CCB reports `CCB-E5001` and uses the package named by Android to suggest an uninstall command for the selected device.
If Android's error omits the package name, CCB asks you to verify it first.
Uninstalling deletes the old app and its data.
After uninstalling, retry `ccb install` or `ccb run`.

## Notes

*ccb-device-notes*

- The phone's Termux sshd (over the same tailnet) is a separate channel
  for shell access; it is not adb and does not make `ccb install` work.
- `ccb install` installs the debug APK from
  `build/outputs/debug/app.apk` (or `--variant release` for release).
  `ccb run` always builds first, then installs, then launches the
  MAIN/LAUNCHER activity from the manifest.
