# SixM extension for Larp v1.3.0

The opt-in Windows x64 target builds sixm-larp.dll and adds two offline checks to sixm-client. The release DLL and client build together. The only external build input is the existing MSix runtime SDK headers.

## Try it

From the SixM root in an x64 Visual Studio CMake shell, with a checkout of MSix beside it:

~~~powershell
cmake -S . -B build-larp -A x64 -DSIXM_LARP_EXTENSION=ON "-DSIXM_RUNTIME_ROOT=$((Resolve-Path ../MSix).Path)"
cmake --build build-larp --config Release --target sixm-client
ctest --test-dir build-larp -C Release -R '^larp-extension$' --output-on-failure
$dll = Resolve-Path ./build-larp/Release/sixm-larp.dll
$pin = (Get-FileHash $dll -Algorithm SHA256).Hash
./build-larp/Release/sixm-client.exe --larp-check $pin
~~~

Use the digest of the locally built artifact. For a distributed build the expected digest must come from a separately trusted release record. The client restricts loading to its own directory.

## What crosses the boundary

- **At DLL load** the extension publishes a PID-scoped Windows event. Detach clears the event and closes its handle. There are no worker threads, waits, game calls or SDK initialisation in DllMain. From a separate process in the same Windows session, run `sixm-client --larp-status <decimal-host-PID>`. Exit 0 means present, 2 absent and 1 an error. This is local diagnostic presence. It carries no game data or server authority and is not proof of process identity.
- **At explicit SDK open** the provider kit creates the provider on the caller's thread. In the offline check, sixm-client opens its own pinned copy through the consumer SDK, starts it, queries its capabilities, stops it, closes it and verifies DLL unload. The client's SDK calls cannot initialise a separate host process. Larp's documented loader supplies no post-load SDK callback.
- **At test time** Windows PowerShell loads our DLL with LoadLibraryW. The existing client probes that PowerShell PID across process boundaries before load, after load and after FreeLibrary. The test repeats the cycle and rejects an incorrect SHA-256 in the SDK check. This exercises real Windows loading and unloading without a synthetic application. Larp's production loader retains modules and reaches its mod load path in execute mode. The test does not establish an in-Larp run or an explicit Larp unload callback. [Tagged loader](https://github.com/larpcity/larp/blob/v1.3.0/apps/larp/src/mods.rs) · [Host entry point](https://github.com/larpcity/larp/blob/v1.3.0/apps/larp/src/main.rs)

## Gameplay dependency

The provider advertises no local observation, input intent or remote entity capability. It reports world zero. The reviewed Larp contract specifies startup DLL loading. It supplies no callable local-character pose getter, coordinate conventions, safe gameplay thread or world-ready/lost notifications. A permitted title-facing pose producer for the matched build is required before registering an observation backend. Producing a real sample and invalidating it on reload are the next gameplay acceptance checks. [Larp extension documentation](https://github.com/larpcity/larp/blob/v1.3.0/docs/controls-and-input.md) · SixM consumer mapping

## Larp v1.3.0 process validation, 9 December 2026

The upstream Windows x64 NVIDIA release ran in a separate directory with isolated data, cache and per-user mod lookup. The release ZIP and the Release DLL from ae452f5 matched the previously recorded SHA-256 values. The only user mod present was sixm-larp.dll. The guest input was the existing CMake compiler ABI binary from the SixM build. A local pipe delivered those bytes after the client checked the running host PID, making the short startup interval observable. No Scarlett files were used.

| Run | Host result | SixM result |
|---|---|---|
| Mods enabled | Larp logged that it loaded sixm-larp from its mods folder. | A separate sixm-client returned present for the running PID. On host exit a separately held event handle changed from signalled to reset, confirming the DLL detach handler ran. A fresh client query returned absent. |
| Mods disabled | Larp did not report loading the extension. | The client returned absent both during startup and after exit. |

Both final runs exited under their own control with status 1. Larp reported missing debug CRT imports for the desktop input and then rejected its unknown build because it lacked the title-specific streamed-buffer function table. Extension cleanup on this startup error is verified. Successful title startup, gameplay, world reload and normal in-game quit are untested. The observed attach path published presence only. It did not open the MSix provider, deliver a gameplay callback or supply a player pose.

## Playable session and local observation decision

The project owner selected Larp v1.3.0 as the primary Windows development host based on their gameplay experience. In the 9 December session the user moved and looked around for one to two minutes. The host logged the accepted DLL loading, and the independent client observed its presence. The log ended with the window-close, suspend and title-ending sequence. The monitor observed absence after exit, but its held event did not reset and it did not obtain an exit code. Clean detach during this gameplay session is unresolved.

The session contained no labelled local-character position/heading sample. The tagged mod-loader implementation calls LoadLibraryW and reports the result. Its documented ViceHook handling delegates plug-in loading to a separate component. The tested mods directory contained only sixm-larp.dll. [Tagged mod loader](https://github.com/larpcity/larp/blob/v1.3.0/apps/larp/src/mods.rs) · [Documented extension behaviour](https://github.com/larpcity/larp/blob/v1.3.0/docs/controls-and-input.md)

ViceHook documents its own script interface and identifies its tested environment as offline story mode on VIctory-NVIDIA, build 1794606036. It declares MIT for its code and CC BY 4.0 for its native database and header. No Larp gameplay compatibility test or title-owner permission for SixM was established from those materials. The upstream README says native faults can return zeros. A zero-valued tuple alone cannot distinguish a valid observation from failure. [Upstream documentation at the reviewed revision](https://github.com/0x000NULL/vicehook/blob/10d4c35f53aa0e273ed12e2139699e6cd7b00ed9/README.md)

First pose acceptance requires a permitted producer with a success/availability signal and a safe sampling point. Use the existing SDK observation backend to publish a timestamped canonical pose for the current world. In one offline session, verify stationary position, translation during movement, and heading change when turning the character independently of the camera. Invalidate observations across a world transition. Keep msix.local.observe unavailable until those checks pass. No new binary was deployed for this decision.
