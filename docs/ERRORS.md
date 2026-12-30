# SixM error codes

Every SixM error shows a code such as `SIXM-NET-1003`. Find it below for the likely cause and what to do.
This page is generated from `tools/diagnostics/errors.json`; edit the registry, not this page.

## SIXM-AUTH-1001: Sign-in required

**Component:** Launcher sign-in · **Severity:** error

**Common causes**

- You are not signed in to the launcher.
- The launcher closed during Join.

**What to do**

1. Sign in to the launcher, then press Join again.

You usually do not need to contact support for this one.

## SIXM-AUTH-1004: Too many sign-in attempts

**Component:** Account · **Severity:** warning

**Common causes**

- Several sign-ins or joins were attempted in a short time.

**What to do**

1. Wait a minute, then press Join once.

You usually do not need to contact support for this one.

## SIXM-AUTH-1005: Your sign-in did not reach the game

**Component:** Launcher sign-in · **Severity:** error

**Common causes**

- SixM 0.2.42.5 and earlier passed your sign-in to the game client in a form it refused when Windows' "Beta: Use Unicode UTF-8 for worldwide language support" option is turned on.

**What to do**

1. Update SixM to the latest version, then press Join again. Your game stays open.

**Contact support** if these steps do not fix it. Include the error code and a support bundle from the launcher's Diagnostics page.

## SIXM-AUTH-1006: The server could not check your account

**Component:** Server admission · **Severity:** error

**Common causes**

- The server could not reach the account service to confirm your sign-in: outgoing HTTPS, DNS or IPv6 on the server's machine.
- SixM servers 0.2.42 and earlier then refused every SixM login; 0.2.43 admits them on the verified sign-in pass unless the owner chose to refuse.

**What to do**

1. Your account is fine. Tell the server's owner: sixm doctor (or doctor.ps1) on the server shows the failing account check, and its log shows login_refused with the reason.
2. Owners: allow outgoing HTTPS (TCP 443) to the account service and update the server to 0.2.43 or newer.

You usually do not need to contact support for this one.

## SIXM-AUTH-1007: Sign-in refused as expired

**Component:** Server admission · **Severity:** error

**Common causes**

- The clock on this PC or on the server is wrong by more than a few minutes, so your sign-in pass looked expired or not yet valid.

**What to do**

1. Turn on automatic time in Windows settings, then join again.
2. If it happens on one server only, tell its owner to turn on time sync (sudo timedatectl set-ntp true).

You usually do not need to contact support for this one.

## SIXM-AUTH-1002: The server refused your sign-in

**Component:** Server admission · **Severity:** error

**Common causes**

- Your session expired.
- The server does not accept SixM accounts from this launcher.
- Your account is banned on this server.

**What to do**

1. Sign out and sign in again, then rejoin.
2. If it keeps happening on one server only, contact that server's owner.

**Contact support** if these steps do not fix it. Include the error code and a support bundle from the launcher's Diagnostics page.

## SIXM-AUTH-1003: Account admission timed out

**Component:** Server admission · **Severity:** error

**Common causes**

- The account service or the server did not answer in time.
- Your connection dropped while joining.

**What to do**

1. Check your internet connection and press Join again.

**Contact support** if these steps do not fix it. Include the error code and a support bundle from the launcher's Diagnostics page.

## SIXM-NET-1004: The server is restarting

**Component:** Connection · **Severity:** warning

**Common causes**

- The server's owner restarted it, usually for an update.

**What to do**

1. Wait a minute, then press Join.

You usually do not need to contact support for this one.

## SIXM-NET-1001: Connection to the server was lost

**Component:** Connection · **Severity:** error

**Common causes**

- Your internet connection dropped.
- The server restarted or went offline.

**What to do**

1. The game stays open. Press Join to reconnect.
2. Check the server is online in the server list.

You usually do not need to contact support for this one.

## SIXM-NET-1002: The server ended the session

**Component:** Connection · **Severity:** error

**Common causes**

- You were kicked or banned.
- The server is shutting down or full.

**What to do**

1. Read the reason shown with this error.
2. Try again later or choose another server.

You usually do not need to contact support for this one.

## SIXM-NET-1003: Unable to connect to the selected server

**Component:** Connection · **Severity:** error

**Common causes**

- The server is offline or unreachable.
- A firewall blocks the server's port.
- The server's security identity changed.

**What to do**

1. Check your internet connection and whether the server is online.
2. If the problem persists, provide this error code to SixM support.

**Contact support** if these steps do not fix it. Include the error code and a support bundle from the launcher's Diagnostics page.

## SIXM-INSTALL-1001: SixM files are damaged or incomplete

**Component:** Installation · **Severity:** error

**Common causes**

- A file was changed, removed or blocked by antivirus software.
- The download was incomplete.

**What to do**

1. Extract the SixM package again into a new folder.
2. Allow SixM in your antivirus software.

**Contact support** if these steps do not fix it. Include the error code and a support bundle from the launcher's Diagnostics page.

## SIXM-INSTALL-1002: Unexpected files in the game setup

**Component:** Installation · **Severity:** error

**Common causes**

- Another mod or tool placed files in SixM's game setup.
- A different SixM version prepared this setup.

**What to do**

1. Choose Prepare for multiplayer again in the launcher's Game installation page.
2. Remove other mods from SixM's game setup.

**Contact support** if these steps do not fix it. Include the error code and a support bundle from the launcher's Diagnostics page.

## SIXM-INSTALL-1003: The game setup points to another game installation

**Component:** Installation · **Severity:** error

**Common causes**

- The game folder was moved or replaced.

**What to do**

1. Select the game folder again in Game installation and prepare it.

You usually do not need to contact support for this one.

## SIXM-UPDATE-1003: Update required

**Component:** Connection · **Severity:** error

**Common causes**

- This server needs a newer SixM than the one on this PC.

**What to do**

1. Choose Restart to update in the launcher (or close SixM and open it again): it installs the update.

You usually do not need to contact support for this one.

## SIXM-UPDATE-1002: Online content was removed or rolled back

**Component:** Content · **Severity:** warning

**Common causes**

- Online content was removed or rolled back from the launcher.
- The previous release kept for rollback is missing or damaged.

**What to do**

1. Open the installation and select Prepare, or Repair Online content when it is already prepared.

You usually do not need to contact support for this one.

## SIXM-UPDATE-1001: Online content could not be prepared

**Component:** Online content · **Severity:** error

**Common causes**

- The download of SixM's Online content was interrupted.
- A content file was damaged.

**What to do**

1. Press Join again: SixM repairs its content automatically.
2. Check your internet connection.

**Contact support** if these steps do not fix it. Include the error code and a support bundle from the launcher's Diagnostics page.

## SIXM-GAME-1001: Unsupported game or host build

**Component:** Game · **Severity:** error

**Common causes**

- Your game or compatibility host is a version SixM does not support yet.

**What to do**

1. Use the supported game build and Larp 1.3.0 listed in the launcher.
2. Update SixM when a newer release supports your build.

You usually do not need to contact support for this one.

## SIXM-GAME-1002: The game did not start

**Component:** Game · **Severity:** error

**Common causes**

- The compatibility host failed to start the game.
- The game files are damaged.

**What to do**

1. Close any open game window and try again.
2. Use Generate support bundle in Diagnostics and send it to support.

**Contact support** if these steps do not fix it. Include the error code and a support bundle from the launcher's Diagnostics page.

## SIXM-GAME-1003: A game is already open

**Component:** Game · **Severity:** warning

**Common causes**

- A game window from an earlier session is still open.

**What to do**

1. Close the open game, or press Join to go online with the game SixM started.

You usually do not need to contact support for this one.

## SIXM-GAME-1004: The game closed during the session

**Component:** Game · **Severity:** error

**Common causes**

- The game or compatibility host stopped.
- The game crashed.

**What to do**

1. Start the game again from the launcher.
2. If it repeats, generate a support bundle.

**Contact support** if these steps do not fix it. Include the error code and a support bundle from the launcher's Diagnostics page.

## SIXM-SPAWN-1003: This character cannot join online yet

**Component:** Character · **Severity:** warning

**Common causes**

- Your save loads a character other players cannot see yet, for example a prologue character.

**What to do**

1. Load a free-roam save where you play as Lucia or Jason, then press Join. Your game stays open.

You usually do not need to contact support for this one.

## SIXM-SPAWN-1001: Your character could not be placed

**Component:** Spawning · **Severity:** error

**Common causes**

- The world was paused or still loading while joining.
- The spawn point could not be reached.

**What to do**

1. Close the pause menu while joining.
2. Press Join again; your game stays open.

You usually do not need to contact support for this one.

## SIXM-SPAWN-1002: Timed out waiting for your character

**Component:** Spawning · **Severity:** error

**Common causes**

- The game had not finished loading.
- Your character could not be controlled yet (cutscene, menu).

**What to do**

1. Wait until you can walk around, then press Join.

**Contact support** if these steps do not fix it. Include the error code and a support bundle from the launcher's Diagnostics page.

## SIXM-MOD-1001: A required mod opt-in is missing

**Component:** Mods · **Severity:** error

**Common causes**

- The server requires an approved mod that is not enabled.

**What to do**

1. Enable the server's approved mods in the launcher, then rejoin.

You usually do not need to contact support for this one.

## SIXM-SRV-1001: Server data directory is not configured

**Component:** Dedicated server · **Severity:** fatal

**Common causes**

- The server was started without a writable data directory.

**What to do**

1. Start the server with --data pointing at a private folder it can write.

You usually do not need to contact support for this one.

## SIXM-SRV-1002: Server authentication is misconfigured

**Component:** Dedicated server · **Severity:** fatal

**Common causes**

- gameplay.toml does not set the authentication the server's role needs.

**What to do**

1. Set the authentication mode in gameplay.toml as described in the server guide.

You usually do not need to contact support for this one.

## SIXM-UI-1003: A page could not open in the game

**Component:** In-game pages · **Severity:** warning

**Common causes**

- Windows does not let the page's separate, locked-down process read its files.
- The process that draws pages did not start, or its picture did not arrive.
- Security software stopped it or removed one of its files.

**What to do**

1. Update SixM if the launcher offers it.
2. Leave the server, join again and open the page once more.
3. The game itself goes on; only this page is missing.

**Contact support** if these steps do not fix it. Include the error code and a support bundle from the launcher's Diagnostics page.

## SIXM-UI-1002: Native Online menu does not match this game version

**Component:** Native menu · **Severity:** warning

**Common causes**

- The game was updated, or its files differ from the version SixM supports.
- A SixM content file was damaged while downloading.

**What to do**

1. Verify the game files in your game library, then select Repair Online content.
2. You can still join from the launcher; the pause menu shows Store until this is fixed.

**Contact support** if these steps do not fix it. Include the error code and a support bundle from the launcher's Diagnostics page.

## SIXM-UI-1001: Native Online menu unavailable

**Component:** Native Online menu · **Severity:** warning

**Common causes**

- Your game files differ from the supported build.
- Other game mods are active.

**What to do**

1. Remove other game mods from the game's mods folder.
2. Verify your game files, then start again.

You usually do not need to contact support for this one.

## SIXM-SEC-1001: Launcher identity check failed

**Component:** Security · **Severity:** error

**Common causes**

- Another program is controlling SixM's game setup.
- Two launchers are running.

**What to do**

1. Close other launchers and SixM tools, then try again.

**Contact support** if these steps do not fix it. Include the error code and a support bundle from the launcher's Diagnostics page.

## SIXM-DEV-1001: Developer diagnostics are not set up

**Component:** Developer tools · **Severity:** error

**Common causes**

- A developer or qualification option was used without its required profile, identity or server pin.

**What to do**

1. Players: start the game from the launcher Join button instead.
2. Developers: see docs/ERRORS.md and the diagnostics guide for the required options.

You usually do not need to contact support for this one.

## SIXM-GEN-1000: Unexpected error

**Component:** SixM · **Severity:** error

**Common causes**

- An error SixM does not recognise yet.

**What to do**

1. Copy the error details and generate a support bundle from Diagnostics.
2. Send both to SixM support.

**Contact support** if these steps do not fix it. Include the error code and a support bundle from the launcher's Diagnostics page.
