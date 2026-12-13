osrsnx @VERSION@
================

Runs the Old School RuneScape Android app on a Nintendo Switch 2 running
kaiHEN homebrew. osrsnx does not include the game: it loads the app from
your own Android install.

This is an unofficial project, not made by or affiliated with Jagex or
Nintendo. Old School RuneScape is a trademark of Jagex Ltd.


What you need
-------------
- A Switch 2 that runs homebrew through kaiHEN (hbmenu).
- The Old School RuneScape app installed on an Android phone or tablet.
- A Windows PC on the same network as the Switch 2, for signing in.


1. Get your APKs
----------------
The app is two files on your Android device. With USB debugging on and
Android platform-tools (adb) installed on the PC:

    adb shell pm path com.jagex.oldscape.android

That prints two paths ending in base.apk and split_config.arm64_v8a.apk.
Copy each one, for example:

    adb pull /data/app/.../base.apk
    adb pull /data/app/.../split_config.arm64_v8a.apk

(use the full paths it printed).


2. Copy to the SD card
----------------------
Copy everything in the sd folder to the root of the SD card, then put your
two APKs next to PUT-YOUR-APKS-HERE.txt:

    sdmc:/switch/osrsnx.nro
    sdmc:/switch/osrsnx/base.apk
    sdmc:/switch/osrsnx/split_config.arm64_v8a.apk


3. Start it
-----------
Start osrsnx in title mode: hold R while opening any game, then pick osrsnx
in hbmenu. (Opened from the album, homebrew gets too little memory for the game.)

The first start downloads the game cache, which takes a few minutes.
Touch the screen to play. Press + to quit.


4. Sign in
----------
New to Old School RuneScape? Create your Jagex account on jagex.com first,
then sign in here: making the account through the sign-in page can take
longer than the console waits.

The Switch 2 can't show Jagex's sign-in page, so a PC does it:

1. In the game, tap the Jagex sign-in button. The console now waits
   10 minutes for the sign-in.
2. On the PC, open pc\osrsnx-signin.exe. The console appears in its list
   (or type the console's IP address).
3. Press Sign in. Jagex's page opens in your browser. Sign in, and when the
   browser asks to open osrsnx Sign-in, allow it.
4. The window says "Signed in" and the game continues.

The console stays signed in on later starts. Your sign-in is saved in
sdmc:/switch/osrsnx/data/jagex_oauth.txt: keep it private, and never share it
or the data folder. Signing out in the game clears it.

osrsnx-signin.exe needs no install and no admin rights. It only registers
itself to receive the sign-in from the browser while its window is open.


Keyboard
--------
Tap a text field and the console's keyboard opens with the field's text. OK
enters it and presses Enter (sends a chat message, confirms an amount); B or
Cancel leaves the field as it was.


Account safety
--------------
osrsnx does not change gameplay or automate anything: it runs the official
Android app as a phone would. But it is not approved by Jagex, and the game
reports the device as a Nintendo Switch 2. Use it at your own risk, and
consider trying it on an account you can afford to lose first.


Problems
--------
Everything osrsnx does is logged to sdmc:/switch/osrsnx/log.txt. Include it
with any report (it never contains your password or tokens).

- "does not support the current ABI" or "Unknown author" in hbmenu: the
  .nro copy is incomplete. Copy it again.
- The console doesn't appear in osrsnx Sign-in: tap the sign-in button in
  the game first, check both are on the same network, or type the console's
  IP address (log.txt shows it on the "waiting for osrsnx Sign-in" line).


Files
-----
sd\switch\osrsnx.nro     the app, for the SD card
pc\osrsnx-signin.exe     the sign-in helper for Windows (.NET Framework 4,
                         built into Windows 10 and 11)
SHA256SUMS.txt           checksums of both
