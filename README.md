# osrsnx

Old School RuneScape's Android engine, running natively on a Switch 2 with kaiHEN.

osrsnx loads the engine library (`liblibs.hal.system.osclient.so`) straight
out of the official APK, maps it with kaiHEN's RO service, and supplies
everything it expects from Android:

- **bionic** (the Android C library): every one of the engine's 501 imports is
  bound, either to the same newlib / zlib / OunceVK function or to a shim
  where Android and Horizon differ (struct layouts, errno numbers, socket
  constants, pthread object sizes, pipes, `/proc`).
- **the NDK libraries**: `liblog`, `ALooper`, `AConfiguration`,
  `ANativeWindow`, EGL on the console's window, OpenSL ES on `audout`.
- **Java**: a JNI environment whose classes (`MainActivity`,
  `ApplicationContext`, `JagexMobileSDKWrapper`, ...) are C functions that
  mirror the app's own Java code.

## Using it

Download the zip from the [Releases](../../releases) page; its README.txt
covers everything: copying your own APKs off your Android device, the SD
card layout, starting in title mode, and signing in with osrsnx Sign-in on a
Windows PC.

osrsnx contains nothing from Jagex. It runs the app from **your own**
Android install (`base.apk` and `split_config.arm64_v8a.apk`) and talks to
Jagex's servers only through the unmodified game engine and Jagex's own
sign-in flow.

### Account safety

osrsnx is unofficial and not approved by Jagex. It does not change gameplay
or automate anything: the official engine runs as it does on a phone, and
touch and the keyboard reach it as they would on Android. Still, it is a
compatibility layer Jagex has not sanctioned, and the engine reports the
device as a Nintendo Switch 2. **Use it at your own risk**; consider trying
it on an account you can afford to lose first.

### Keyboard

Tapping a text field opens the console's keyboard with the field's text.
OK enters it and presses Enter (sends a chat message, confirms an amount);
B or Cancel leaves the field unchanged.

## Building

Needs devkitPro with the ounce-devkit toolchain for Switch 2 (libounce,
libkaihen and OunceVK's EGL) installed into `$DEVKITPRO`, plus zlib:

```sh
sudo dkp-pacman -S switch-zlib
make
```

The result is `osrsnx.nro`. A full release (a clean build, osrsnx Sign-in
and the zip) is one command in WSL, from the repository:

```sh
bash release.sh
```

It builds `signin/osrsnx-signin.exe` with the .NET Framework C# compiler that
ships with Windows, and writes `release/osrsnx-<version>.zip`. On Windows
alone, `signin\build.bat` builds the sign-in app.

### Running from the PC

In hbmenu press Y (NetLoader), then in WSL:

```sh
bash deploy.sh <console IP>
```

It builds, checks and sends the NRO, and the console runs it. The run then
streams back to the PC until it ends (a listener on Windows, so allow
PowerShell through the firewall the first time):

- `console.log`: every log line, live
- `console-samples.log`: with the `debug` argument, every running thread's
  PC, LR and call chain every 2 ms
- `console-flight.txt`: the latest flight recorder snapshot (`debug`)

Arguments after the IP go to osrsnx: `debug` (tracing), `mesa=threaded`,
`glcompile=parallel`, `crashtest`.

`nro_check.py` checks an NRO (and, with two paths, a copy of it, e.g. on the
SD card) the way hbloader reads it.

## Log

Everything goes to `sdmc:/switch/osrsnx/log.txt`: the loader, every JNI
class and method the engine uses (with the ones that have no
implementation yet), the engine's own Android log, EGL/GL details, and a
symbolized report of any crash. Press + to quit.

If the engine hangs, `watch:` lines name every thread that has waited more
than 3 seconds (in which pthread call, poll, read or sleep, and from which
engine address), and once the UI thread has been stuck for 6 seconds they
list every thread's state. + still quits while the engine holds the UI
thread.

On a retail console the kernel does not give a homebrew process its CPU
exceptions: a crash closes the software at once ("There was a problem, and
the software needed to close") and nothing can be logged. For that, with
the `debug` argument, osrsnx records every call the engine makes into it
(libc, pthreads, GL, NDK) per thread, and rewrites
`sdmc:/switch/osrsnx/flight.txt` forty times a second with each thread's last
32 calls, the engine address of each, and any wait in progress. After a
crash, that file shows where every thread was to within 100 ms.

## Data

The engine's files are in `sdmc:/switch/osrsnx/data/` (`files/` is the
app's private directory; the game cache it downloads lives there).
`files/shared_prefs.txt` holds its saved settings.

## Layout

| Path | What |
|---|---|
| `source/`, `include/` | osrsnx: the loader, bionic, NDK and JNI layers, sign-in, input |
| `signin/` | osrsnx Sign-in, the Windows sign-in app (C#, one file) |
| `host/` | a Linux build that runs the real engine under qemu-aarch64 with stub GL, for debugging (see `host/README-host.md`) |
| `release-files/` | the README and notes that go into the release zip |
| `release.sh`, `deploy.sh`, `netlog_receiver.ps1`, `nro_check.py` | release, deploy and log tools |

## Credits

- Built on libounce (a libnx fork for Switch 2), kaiHEN and OunceVK, with
  Mesa (zink) on NVK. zlib.
- Old School RuneScape is a trademark of Jagex Ltd. This project is not
  made by, affiliated with or endorsed by Jagex or Nintendo.

## License

MIT, see [LICENSE](LICENSE). The libraries linked into the NRO keep their
own licenses.
