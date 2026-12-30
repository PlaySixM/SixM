# Running SixM on a Linux server

The SixM dedicated server, the server directory and the command-line client run on **Ubuntu 24.04 x64**. Windows players connect to a Linux server exactly as to a Windows one: the protocol, the gameplay commands and the CEF pages' calls are the same.

**What you need.**
- Any x64 VPS with Ubuntu 24.04. The smallest plan is enough to start: about 1 vCPU and 1 GB RAM. The server runs its game loop on one thread; measured on Ubuntu 24.04, the gameplay server uses about 15 MB of memory idle and with four players.
- SSH access with a sudo user.

## 1. Build the package

Build on any Ubuntu 24.04 machine. WSL2 works; the VPS itself works too.

```bash
sudo apt install build-essential cmake ninja-build git curl zip unzip tar pkg-config libssl-dev
bash <sixm-repo>/deploy/linux/build-ubuntu.sh <msix-repo> <sixm-repo> ~/sixm-linux
```

- `MSIX_REF` and `SIXM_REF` choose other commits than the checked-out ones. Linux uses the native TCP/TLS transport; the MSix transport is Windows only.
- From WSL, a folder on the Windows disk is `/mnt/c/...`. Both must be git checkouts: the script builds commits, not loose files.

**What the script does.**
- **Sources:** builds the checked-out commits (`MSIX_REF` / `SIXM_REF` choose others), never the working tree.
- **Dependencies:** pins vcpkg to MSix's baseline. Lua 5.4.8, toml++ 3.5.1 and SQLite 3.54.1 are built into the MSix libraries.
- **Tests:** runs the Linux tests.
- **Output:** writes two files:
  - `~/sixm-linux/sixm-linux-x64-<commit>.tar.gz` (about 3 MB);
  - `~/sixm-linux/sixm-linux-x64-<commit>.tar.gz.sha256`.
- **Reproducible:** the same commits give the same checksum.
- **Inside the archive:** `BUILDINFO` records the commits and toolchain, and `SHA256SUMS` checksums every file.

The first run takes a few minutes, mostly building the MSix libraries and their vcpkg packages.

To run the package, a machine needs only `libc6`, `libstdc++6`, `libgcc-s1` and `libssl3t64`, all part of every Ubuntu 24.04 install.

## 2. Install on the VPS

On the PC you built on (PowerShell for WSL), copy the package. Replace `<commit>` with the name the build printed, and `<user>@<vps-ip>` with your VPS login:

```powershell
scp \\wsl.localhost\Ubuntu-24.04\root\sixm-linux\sixm-linux-x64-<commit>.tar.gz <user>@<vps-ip>:
scp \\wsl.localhost\Ubuntu-24.04\root\sixm-linux\sixm-linux-x64-<commit>.tar.gz.sha256 <user>@<vps-ip>:
```

On the VPS:

```bash
sha256sum -c sixm-linux-x64-<commit>.tar.gz.sha256
tar xzf sixm-linux-x64-<commit>.tar.gz
cd sixm-linux-x64-<commit>
sha256sum -c SHA256SUMS --quiet
sudo ./install.sh                    # add --with-directory to run the server directory too
systemctl status sixm-server --no-pager
journalctl -u sixm-server -n 20 --no-pager
```

**Check the server** from the VPS itself:

```bash
/opt/sixm/client/sixm-client --port 30120 --query 1
```

It answers with name, players, capacity, `"gameplay":true` and protocol 1.2.

**What `install.sh` sets up.**

| Path | Contents |
|---|---|
| `/opt/sixm` | Programs and their libraries |
| `/var/lib/sixm/data` | Configuration, Lua resources, the SQLite database `state/gameplay.db`, logs |
| `/etc/sixm` | Directory tokens, with `--with-directory` |

- A `sixm` system user runs the services. The services are hardened: read-only system, and the server can write only `/var/lib/sixm`.
- Running `install.sh` again from a newer package updates the programs and keeps the data.

**Operate it.**
```bash
journalctl -u sixm-server -f          # JSON event log
sudo systemctl restart sixm-server    # SIGTERM: sessions saved, directory entry removed, then start
sudo systemctl stop sixm-server
```

**Back up** `/var/lib/sixm/data/state/` while the server is stopped.

## 3. Private testing (synthetic logins)

The installed service listens on **127.0.0.1:30120**: nobody outside can join. That is deliberate.

The sample data uses **synthetic logins** (`synthetic:<name>`): anyone can type any name and play as that player. Synthetic logins are for private testing only:
- the server **refuses to start on a public address with synthetic logins** unless it is given `--allow-remote-synthetic 1`;
- a synthetic server is never listed publicly in the directory.

A production login is not available yet.

**For a private playtest, open the port only to the testers' addresses:**

```bash
sudo ufw allow OpenSSH
sudo ufw default deny incoming
sudo ufw allow from <tester-ip> to any port 30120 proto tcp   # one line per tester
sudo ufw enable
sudo systemctl edit sixm-server
```

The last command opens an editor. Enter these lines; the empty `ExecStart=` clears the packaged one:

```ini
[Service]
ExecStart=
ExecStart=/opt/sixm/server/sixm-server --bind 0.0.0.0 --allow-remote-synthetic 1 --port 30120 --data /var/lib/sixm/data --diagnostics-ms 60000
```

Then restart, and check that the warning is logged:

```bash
sudo systemctl restart sixm-server
journalctl -u sixm-server -n 5 --no-pager | grep -E 'warning|listen'
```

Testers check the server and join from Windows:

```powershell
sixm-client.exe --host <vps-ip> --port 30120 --query 1
sixm-client.exe --host <vps-ip> --port 30120 --login synthetic:<name> --interactive 1
```

The launcher can also add the server by address.

**To end the playtest:**

```bash
sudo systemctl revert sixm-server && sudo systemctl restart sixm-server
sudo ufw delete allow from <tester-ip> to any port 30120 proto tcp
```

## 3b. SixM accounts and TLS (A011)

With SixM accounts, players sign in with their permanent SixM player ID; anyone may then be let in through the firewall. This needs the account service running at an HTTPS address you control (the UI library's `accounts`).

**What changes for players.** Once the game is ready, the Freeroam Alpha launcher requests a five-minute join token for the selected server and delivers it to the native client through the controller's redirected input. The client sends the token only inside TLS, after checking this server's key against the pin it trusts.

**What to set in `/var/lib/sixm/data/gameplay.toml`:**

```toml
[gameplay]
server_id = "<unique, for example eu-dev-01>"   # join tokens name it; never the sample "sixm-dev"
authentication = "sixm"                           # "sixm+synthetic" keeps development logins too (then TLS is optional)

[auth]
issuer = "https://auth.example.org"              # exactly as your account service issues it
```

**TLS** needs no setup:
- On first start the server creates a self-signed key in `/var/lib/sixm/data/state/tls/` and keeps it.
- Its pin (`sha256/...`) appears in `journalctl -u sixm-server` as `{"event":"tls",...}` and in status queries.
- With `authentication = "sixm"`, TLS is **required**: plain connections may still ask for status, but cannot join.
- Back up `state/tls/` with the database. A new key means a new pin, and every player's launcher then warns that the server changed.
- To use a certificate from a CA instead, pass `--tls-cert <pem> --tls-key <pem>` in the service's `ExecStart`.

**Check it** from the VPS. The status query shows `"auth":"sixm"`, `"tls":"required"`, the `server_id` and the `issuer`:

```bash
journalctl -u sixm-server -n 20 --no-pager | grep -E '"auth_ready"|"tls"'
/opt/sixm/client/sixm-client --port 30120 --query 1 --tls 1
```

**`auth_ready`** must show `"keys":1` or more. If it shows an error, the server cannot reach `{issuer}/api/auth/jwks`. It retries every 10 minutes and on the first unknown key.

**Keep the server clock correct:** Ubuntu's `systemd-timesyncd` is on by default. Tokens expire 5 minutes after they're issued, with 60 seconds of tolerance.

## 4. Configure

Edit `/var/lib/sixm/data/` and run `sudo systemctl restart sixm-server`.

| File | Settings |
|---|---|
| `server.toml` | Server name, `max_players`, admins, logs |
| `gameplay.toml` | Economy (starting cash), character limits, rate limits, listing (region, mode, tags), directory registration |
| `resources/` | Lua resources |

## 5. The server directory (optional)

`sudo ./install.sh --with-directory` runs `sixm-directory` on 127.0.0.1:30200. It creates two tokens:

| Token | Purpose |
|---|---|
| `/etc/sixm/registration.token` | Servers register with it |
| `/etc/sixm/dev.token` | Shows private entries |

**To register this server,** set in `gameplay.toml`:

```toml
[directory]
url = "http://127.0.0.1:30200"
token_file = "/etc/sixm/registration.token"
host = "<public IP or name players connect to>"
```

**To publish the directory,** put a TLS proxy in front of it, for example Caddy with `reverse_proxy 127.0.0.1:30200` for your domain. The directory itself speaks plain HTTP and should never be exposed directly. Servers with synthetic logins always register as private.

## Building by hand

The steps the script runs, without the packaging:

```bash
cmake -S msix -B msix-build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE=$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake \
  -DVCPKG_TARGET_TRIPLET=x64-linux -DVCPKG_MANIFEST_NO_DEFAULT_FEATURES=ON
cmake --build msix-build
for c in scripting server gameplay; do cmake --install msix-build --component $c --prefix msix-sdk; done
cmake -S sixm -B sixm-build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSIXM_WITH_GAMEPLAY=ON -DCMAKE_PREFIX_PATH=$PWD/msix-sdk
cmake --build sixm-build && (cd sixm-build && ctest)
sixm-build/sixm-server --port 30120 --data sixm-build/data
```

MSix also has a `linux-x64` CMake preset (`cmake --preset linux-x64`).
