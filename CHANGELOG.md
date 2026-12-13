# Changelog

## 0.4.1

- Keyboard (source/textinput.c). The engine asks for it through the app's
  com.jagex.android.AndroidKeyboard (show, hide, isVisible, setCurrentText),
  which on Android drives a hidden EditText whose changes reach the engine
  as key presses through its exported natives on com.jagex.android.ru (bu:
  a typed character, hx/wv: key down/up, ax: the whole text). Here show()
  opens the console's software keyboard with the field's text: OK reports
  the edit the same way (Backspaces for removed characters, then the typed
  ones) and presses Done (Enter), Cancel is Back. Number fields (amounts,
  PIN, authenticator, date of birth) get the number pad, password fields
  hide the text. The keyboard opens for a request that follows a touch, so
  a field that keeps asking cannot reopen it in a loop.
- Release packaging: release.sh, an hbmenu icon, the author is literahcola.

## 0.4.0

- Signing in goes through osrsnx Sign-in, a Windows app (signin/). Tap the
  Jagex sign-in button in the game, open osrsnx-signin.exe on a PC on the
  same network and press Sign in: Jagex's page opens in the PC's browser and
  the result goes back to the console. The console keeps the PKCE secret and
  exchanges the code itself, and waits 10 minutes for the sign-in.
- Ports: UDP 28774 (the app finds the console) and TCP 28773 (the sign-in).
- Removed: the console browser attempt (the "feature not available" popup),
  the Chromium NX hooks, data/jagex_config.txt, and netlog_receiver.ps1's
  AUTH-URL sign-in.
- A redirect from an older sign-in page is refused and the console keeps
  waiting, so pressing Sign in again just works.

## 0.3.7

- Saved sign-in: the Jagex tokens are kept in
  sdmc:/switch/osrsnx/data/jagex_oauth.txt (as the Android SDK keeps them in
  its preferences). With them the engine skips the browser and calls
  requestGameToken: the access token is refreshed at
  https://auth.jagex.com//shield/oauth/token when within a minute of expiry
  (Basic client auth, as the SDK), then the game token comes from
  /public/v1/games/YCfdbvr2pM1zUYMxJRexZY/play. Signing out revokes the
  refresh token (/shield/oauth/revoke) and clears the file. The file holds
  account credentials: keep the SD card's copy private.
- Console browser: the page applet gets its own whitelist (the host
  application has none, which is why it said "not available"); the News
  applet is tried next; the PC remains the last resort.
- fps: the window's frame rate and slowest frame are logged every 10 s.

## 0.3.6

- Google Play Billing answers for the SDK's pre-connect check: the engine
  calls checkForPendingTransactions and waits for getPendingTransactionCheckState
  to leave NOT_STARTED; with no Play store there are no pending purchases, so
  it reports NONE_FOUND (2). applyPendingTransactions reports APPLY_SUCCESS,
  the purchase history fetch succeeds empty, as for an account without
  purchases. Analytics, attribution, notification and CMP set-up are no-ops.
- The console's web browser applet refuses to run in this process ("not
  available"), so sign-in uses the PC's browser (deploy.sh runs).

## 0.3.5

- Jagex account sign-in (source/jagex_auth.c, source/https.c), as the
  Android SDK's AppAuth flow: OpenID discovery on https://account.jagex.com/,
  PKCE (S256), state, nonce, prompt=login; the code is exchanged over HTTPS
  (Horizon's ssl service, certificate and host name checked) and the ID token
  goes to the engine as setSSOTokenState(token, 1499) then (token, -3).
- The page opens in the console's web browser applet, whose CallbackUrl
  catches the redirect. If that applet cannot open or closes without it, and
  the run came from deploy.sh, the PC's browser opens the page instead:
  netlog_receiver.ps1 registers com.jagex.mobilesdk.android.osrs: for this
  Windows user, and osrs_redirect.ps1 sends the redirect to the console
  (port 28773). Windows asks once whether to open it with PowerShell.

## 0.3.4

- Touch screen (source/input.c): Horizon's touches become Android MotionEvents
  through GameActivity's onTouchEventNative (DOWN / POINTER_DOWN / MOVE /
  POINTER_UP / UP, pointer ids kept), read back through a MotionEvent object.
  Touch space 1280x720 is scaled to the window; a reading beyond it switches
  to 1920x1080. The first 16 events are logged.

## 0.3.3

- Page cache for files (source/bionic_file.c): 64 KiB pages, 10 MiB per file,
  dirty pages written sorted and merged (up to 1 MiB per write) on fsync, last
  close, exit, eviction, at 96 dirty pages, and every 2 s; one SetSize for all
  growth. The engine writes its game cache in 520-byte sectors plus 6-byte
  index entries, each a Horizon IPC before (and a SetSize when appending): in
  a test of that pattern, 80,000 writes now reach the card as 39 writes and
  11 SetSizes.
- The flight recorder's trampolines and the 2 ms sampler are off unless the
  NetLoader command line has `debug`; they took a large share of the render
  thread and streamed ~180 MB of samples per few minutes.

## 0.3.2

- Files: every open of a path shares one Horizon handle, with its own offset
  and access mode (source/bionic_file.c). Horizon refuses a second open of a
  file that is open for writing (newlib: EIO); the engine opens its game cache
  (main_file_cache.dat2) for writing and again for reading, got EIO and ended
  with an uncaught exception. Streams (fopen/fdopen) use the same descriptors.
- abort() ends the process at once instead of going through exit(), whose
  handlers deadlocked and left the last frame on screen.
- files/Old School Runescape is created at start, where the engine saves its
  preferences.
- Mesa options from 0.3.1 (mesa=serial|threaded, glcompile=serial|parallel)
  are unchanged; serial is still the default.

## 0.3.0

- eglTerminate keeps the EGL display (and OunceVK's zink screen, Vulkan device
  and GPU platform) alive. The engine probes EGL on its UI thread, terminates,
  and initializes again on its render thread; without this the game ran on a
  second GPU stack built right after the first was torn down.
- svcBreak and diagAbortWithResult are wrapped. Both end the process without a
  CPU exception, so nothing else can report them. libounce's mutexLock calls
  svcBreak when svcArbitrateLock refuses a lock word; the report names the
  lock, its owner handle and thread, and every thread's state.
- host/: a Linux build of osrsnx that runs the real engine under qemu-aarch64
  with stub GL (see host/README-host.md).
