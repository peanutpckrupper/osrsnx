# osrsnx Sign-in

Signs osrsnx on the Switch 2 in to a Jagex account, using this PC's browser. The console can't show Jagex's sign-in page, so the page opens here and the result goes back to the console.

## Build

Double-click `signin\build.bat`. It uses the C# compiler that comes with Windows (.NET Framework 4.x), so you don't need Visual Studio or an SDK. The result is `signin\osrsnx-signin.exe`, a single file that you can copy anywhere. (`release.sh` builds it too.)

## Use

1. Start osrsnx on the console and tap the Jagex sign-in button.
2. Open `osrsnx-signin.exe`. Within a few seconds the console shows up in the list. If it doesn't, type the console's IP address.
3. Press **Sign in**. Jagex's page opens in your default browser.
4. Sign in. When the browser asks whether to open osrsnx Sign-in, allow it.
5. The window shows "Signed in" and the game carries on. Later starts of osrsnx stay signed in.

## How it works

- **Finding the console:** this program sends a UDP broadcast to port 28774. A console that is waiting for a sign-in answers it.
- **Getting the sign-in page:** this program asks the console for the page over TCP port 28773. The console creates the PKCE secret and state and keeps them to itself.
- **Catching the redirect:** while the window is open, the `com.jagex.mobilesdk.android.osrs:` link type points to this exe. It is registered under `HKCU\Software\Classes` only, so no admin rights are needed, and the registration is removed when the window closes. The browser's redirect starts a second copy of the exe, which hands the address to the window through a named pipe.
- **Finishing the sign-in:** the window sends the redirect to the console. The console checks the state and exchanges the code for tokens itself, so the tokens never touch this PC.
- **Firewall:** both connections go out from the PC, so Windows Firewall doesn't prompt.
