# Building SixM

You do not need the game to build or run a server. Put the source trees side by side:

```
work/
  sixm/       this repository
  msix/       the MSix libraries
```

## Linux server, Ubuntu 24.04

```bash
sudo apt install build-essential cmake ninja-build git curl zip unzip tar pkg-config libssl-dev
JOBS=4 bash sixm/deploy/linux/build-ubuntu.sh "$PWD/msix" "$PWD/sixm" "$HOME/sixm-build"
```

The script fetches vcpkg at a fixed version, builds the libraries and the server, runs the tests and writes
`sixm-linux-x64-<commit>.tar.gz` with its checksum. It builds the last commit of both folders, not unsaved changes, so both must be
git checkouts. [docs/LINUX.md](docs/LINUX.md) says how to install the result as a service.

## Docker

`docker build -f sixm/deploy/docker/Dockerfile.source -t my-server .` in the folder that holds `sixm` and `msix` builds the same server into an
image. The first lines of that file say how to run it.

## Windows server and client, Visual Studio 2022

You need the C++ workload, Git, and CMake 3.25 or newer. Python 3 and Node.js are used by some tests only. In the "x64 Native Tools" prompt,
in the folder that holds `sixm` and `msix`:

```bat
git clone https://github.com/microsoft/vcpkg
git -C vcpkg checkout 085a2c3559229d0f0828d8eabc5d8acecefef2ba
vcpkg\bootstrap-vcpkg.bat -disableMetrics
vcpkg\vcpkg install openssl:x64-windows-static-md --classic

cmake -S msix -B msix\build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=%CD%\vcpkg\scripts\buildsystems\vcpkg.cmake ^
  -DVCPKG_TARGET_TRIPLET=x64-windows-msix -DVCPKG_HOST_TRIPLET=x64-windows-msix -DVCPKG_OVERLAY_TRIPLETS=%CD%\msix\cmake\triplets ^
  -DVCPKG_MANIFEST_NO_DEFAULT_FEATURES=ON -DMSIX_BUILD_TRANSPORT=OFF -DMSIX_BUILD_TESTS=OFF
cmake --build msix\build
for %c in (scripting server gameplay) do cmake --install msix\build --component %c --prefix sdk

cmake -S sixm -B sixm\build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSIXM_WITH_GAMEPLAY=ON ^
  -DCMAKE_PREFIX_PATH=%CD%\sdk -DOPENSSL_ROOT_DIR=%CD%\vcpkg\installed\x64-windows-static-md
cmake --build sixm\build
ctest --test-dir sixm\build --output-on-failure
```

Tests that need the game lists or a file of our own servers say "Disabled" (`tests/needs.txt`).

## Run a server on your own PC

```bash
./sixm-server --bind 127.0.0.1 --port 30120 --data <data folder>
```

The data folder is `server/data` (the build puts a copy beside the server). It uses development sign-in: anybody can claim any name,
so the server refuses to use it on an open address. Look at it with `sixm-client --port 30120 --query 1`.
For players on the internet, set `authentication = "sixm"` and the `issuer`, the address of an account service, in `gameplay.toml`.

## Your services: `service.json`

Every address, name and folder that belongs to one distribution is in [`service.json`](service.json). Empty means off. Change it,
or keep your own file elsewhere and configure with `-DSIXM_SERVICE_FILE=<file>`. Never fill in the addresses of the official SixM.

| Field | What it is |
| --- | --- |
| `product` | The name of your build, as players see it |
| `folder` | Its folder below `%LOCALAPPDATA%`. Not the official one: two builds must not share files |
| `accounts` | `https://` address of your account service, for servers that register themselves in your list |
| `website` | `https://` address of your website: server registration and help pages |
| `discord_app` | The number of your own Discord application, for "Playing ..." |
| `phone_market` | Leave it empty: the page it opens is not in this repository |

The launcher has a `service.json` of its own. `product`, `folder`, `accounts` and `website` must be the same in both.

## The part that runs in the game

`-DSIXM_LARP_EXTENSION=ON -DSIXM_RUNTIME_ROOT=<msix folder>` builds `sixm-larp.dll`, which connects the client to the game.
The complete module and the F8 menu also need:

- `SIXM_VICEHOOK_SDK` and `SIXM_VICEHOOK_IMPORT_LIB`: a [ViceHook](third_party/vicehook/README.md) with our changes:

  ```bat
  powershell -NoProfile -File tools\vicehook\Prepare-ViceHook.ps1 -Destination ..\ViceHook-SixM
  cmake -S ..\ViceHook-SixM -B ..\ViceHook-SixM\build -G "Visual Studio 17 2022" -A x64 -DMSIX_C006_INCLUDE_DIR=<msix folder>/src/runtime/include
  cmake --build ..\ViceHook-SixM\build --config Release
  ```

  The SDK is that folder, the import library `build\Release\ViceHook.lib`.
- `SIXM_MENU_SOURCE`: the menu's sources. `tools/menu/Prepare-KeroseneFork.ps1 -Destination <new folder>` makes them from public Kerosene and
  our patch.

`tools/content-compiler` (Rust) prepares models and sounds for a server's own content. It uses [OpenRAGE](https://github.com/ragetools/openrage) at a
fixed commit: `cargo build --release` in that folder.
