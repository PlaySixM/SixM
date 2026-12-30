# Whiplash host observation

The two local Windows Rust workspaces own their D3D12 presentation paths. A source-built host can offer a built-in observer there without changing title files, discovering memory addresses or loading plug-ins. This would be a SixM-maintained host change. No such interface was verified in the installed binaries.

`render_feed.rs` is a dependency-free Windows module for that observer. Keep one Feed per host session. At the selected post-Present site call `feed.record(status.0)` with the final HRESULT. Read `feed.latest()` from the host's diagnostics thread. The sequence counts samples recorded by this feed. A busy reader can cause a sample to be dropped. Elapsed time is relative to feed creation. The OS thread ID identifies the caller. No callbacks, frame pointers, device handles or locks cross into game code.

| Windows host | Source integration point | Scope |
|---|---|---|
| NVIDIA-best | whiplash-gpu/src/host.rs, presented(result), also called from dlssfg.rs | Can include frame generation. Correlate results with thread IDs. |
| AMD | whiplash-gpu/src/host.rs, after the optional tearing retry and before present_end | Observes this final presentation result. Secondary present paths need separate consideration if measuring total calls. |

Do not feed these records into the SDK as simulation frames. Rendering can continue through a world change, skip frames or produce additional frames. The Windows API describes presentation of an image. [DXGI Present](https://learn.microsoft.com/en-us/windows/win32/api/dxgi/nf-dxgi-idxgiswapchain-present)

## Actual compatibility evidence

The rage.tools builds page lists Xbox Series X|S package 1.0.2.1 as 930.048.020. This matches the local package label. The displayed build table supplies no digest tying its native catalogue to our executable. The PLAYER and ENTITY catalogues identify candidate operations. The reviewed documentation supplies no supported host callable entry point. Searches for the documented pose-operation names and SDK entry points in both hosts' Rust apps and crates returned no matches. This is a bounded source search. [Build table](https://rage.tools/#/builds) · [Native catalogue](https://rage.tools/#/gta6/natives) · Local executable baseline

Both hosts also contain controller-input code. Host input, focus, timing, render diagnostics and process start/stop can be exposed independently in a maintained host build. Focus and raw controller motion still require a mapping to SixM intent. The SDK already handles callback fencing and generation-scoped handles once a backend supplies real events. A render snapshot supplies neither a player identity nor the simulation thread or a world generation. The observed host APIs supply no verified source of player pose, coordinate conventions, world teardown or independently owned remote entities. No gameplay capability should be advertised on that evidence. SixM adapter guide

## Verification and first game-facing test

From SixM in a Windows x64 Rust environment:

~~~powershell
rustc --edition 2024 --test adapters/host-observation/render_feed.rs -o "$env:TEMP/sixm-render-feed-tests.exe"
& "$env:TEMP/sixm-render-feed-tests.exe"
~~~

The module compiled as a Rust library and both module tests passed on Windows x64. The tests exercised actual Win32 thread IDs on two threads, result and timestamp retention, session reset and contention. The installed Windows DXGI event manifest independently exposes Present start/stop and result. Neither host was rebuilt or run. This module is available for embedding and has no active connection to either installed runner.

The smallest game-facing dependency is a documented, permitted read of the local character on a known world and thread, with position, heading, units and validity. With an authorised test build or title-owned telemetry export providing that information, check one stationary sample, a measured move and turn, and invalidation on reload before extending the provider. This requires no VIctory dependency. The GPL declarations in the host workspaces do not establish permission to use the title build or distribute the assembled runtime.
