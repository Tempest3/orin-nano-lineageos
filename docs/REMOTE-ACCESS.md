# Remote access (VNC): first connection and securing it

The headless build ("Headless Phone Control") runs a VNC server, orinvnc, from the first boot. You can set the
device up from another phone, tablet or computer on your home network without a monitor or adb. A monitor and
a USB keyboard and mouse work too: if a monitor is connected at boot, the device shows its screen there.

Screenshots for each step will be added once the build has been tested on hardware.

## Default login

| | |
|---|---|
| Address | the device's IP address on your network, port 5900 |
| Username | `tempest3` |
| Password | `Orin-Lineage-VNC` |

The address can be found in several places:
- in your router's list of devices,
- on the network-discovery list of viewers that support it (the device announces itself as "Orin Nano" while
  LAN access is on),
- on the device itself, under Settings > Remote access, if a monitor is connected.

Until you change the password, the device stays in **limited mode** (below), and a notification asks you to
change the password.

## Recommended viewers

| Platform | Viewer | Login method |
|---|---|---|
| Android | AVNC (F-Droid or Play Store) | VeNCrypt |
| Windows, Linux | TigerVNC | VeNCrypt or RSA-AES |
| macOS | OpenScreens | VeNCrypt |
| iOS / iPadOS | RealVNC Viewer, Screens | RSA-AES |
| iOS / iPadOS | bVNC Pro, Mocha VNC | VeNCrypt |

Both login methods encrypt the whole session and send the username and password only inside the encryption.

**Check the identity the first time you connect.** On the first connection, the viewer shows the device's
certificate fingerprint (VeNCrypt) or key signature (RSA-AES) and asks whether to trust it.
- If a monitor is connected, compare it with Settings > Remote access on the device.
- If the viewer shows a warning on a later connection, something has changed: do not log in.

## Step by step

1. **Connect.** Connect a viewer over your home network with the default login, or use a monitor and keyboard.
2. **Set up the device.** Finish the setup wizard.
3. **Change the password.** Open Settings > Remote access > Username and password and choose your own.
   - The password must be 8 to 255 characters and cannot be the default one.
   - Your viewer is disconnected; log in again with the new password.
4. **Set up Tailscale.** Install Tailscale from the Play Store and sign in.
   - Add your viewer device to the same Tailscale network.
   - Reconnect the viewer to the device's Tailscale address (100.x.y.z, also shown under Remote access).
5. **Turn off LAN access** in Remote access. From now on the device accepts only Tailscale and local
   connections. Viewers on your home network are disconnected.
6. **Optional: turn on full device control,** and only after that set a screen lock (PIN, pattern or password).

The device enforces this order. It allows full device control only after the password has been changed and while
LAN access is off. Turning LAN access back on switches full device control off again.

## Limited mode and full device control

| | Limited mode (default) | Full device control |
|---|---|---|
| See and use the screen while unlocked | yes | yes |
| Lock screen with a PIN, pattern or password | visible, but input is ignored | visible and usable |
| Windows that block screenshots (banking apps, password fields) | black | visible |
| Allowed while LAN access is on | yes | no |

In limited mode you cannot unlock a device that has a screen lock from a distance. You can set no screen lock
(fine for a device that stays at home), or use full device control over Tailscale.

## Compatibility mode for basic viewers

Some older viewers know only the classic VNC password. Compatibility mode (Remote access) lets them in, with
two limits:
- only the first 8 characters of your password count,
- the connection is not encrypted.

Turn it on only for viewers that need it, and only use it over Tailscale.

## Locked out?

- **Too many wrong passwords:** after 3 wrong passwords, the address that sent them must wait. The wait starts
  at 30 seconds and doubles with each further failure, up to an hour.
- **Many failed logins from different addresses:** after many failures from any addresses, network logins stop
  for 5 minutes.
- **Forgotten password:** connect a monitor, keyboard and mouse, and change it under Settings > Remote access.
