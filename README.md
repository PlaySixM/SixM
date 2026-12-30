# SixM

A multiplayer framework: a dedicated game server, a client, and the part that runs in the game. Server owners write their own
game modes in Lua.

SixM is a community project. It is not made, approved or supported by Rockstar Games or Take-Two Interactive.
This repository contains no game files and no lists copied out of the game. We do not provide the game.

## Where do I start?

| I want to | Go to |
| --- | --- |
| **Play** | Nothing here to build. Get the launcher from <https://sixm.win/download> |
| **Start a server from this code** | [Quick start](#quick-start), then [Host your server](docs/developers/HOST_YOUR_SERVER.md) |
| **Write a game mode or script** | [Your first resource](docs/developers/FIRST_RESOURCE.md), about ten minutes. Then copy from the [examples](server/examples/README.md) |
| **Look up a Lua function** | [Lua API reference](docs/developers/API_REFERENCE.md) |
| **Come from FiveM** | [What is the same and what differs](docs/developers/README.md#what-sixm-gives-a-resource) |
| **Understand or change the code** | [How SixM works](docs/HOW_IT_WORKS.md): the parts, and which file to open for what |
| **Build everything** | [BUILDING](BUILDING.md) |
| **Fix something and send it in** | [CONTRIBUTING](CONTRIBUTING.md) |
| **Find any other guide** | [All guides](docs/README.md) |
| **Look up an error such as `SIXM-NET-1003`** | [Error codes](docs/ERRORS.md) |

## Quick start

A test server needs no game and no account. You need this repository and [**MSix**](https://github.com/PlaySixM/msix), the libraries under it, side by side in one folder:

```bash
git clone https://github.com/PlaySixM/msix.git msix
git clone https://github.com/PlaySixM/SixM.git sixm
```

**With Docker, on Linux.** In the folder that holds both:

```bash
docker build -f sixm/deploy/docker/Dockerfile.source -t my-server .
docker run --rm --network host my-server
```

The first command compiles everything and runs the tests, so it takes a while. Add `--build-arg SKIP_TESTS=1` to leave the tests out.
The server then answers on `127.0.0.1:30120`, for this PC only. The first lines of [the Dockerfile](deploy/docker/Dockerfile.source) say how to
open it to players.

**Without Docker, or on Windows:** [BUILDING](BUILDING.md) has the commands to copy.

**Make your first script.** With Docker, in a volume called `my-data` that keeps your files:

```bash
docker run --rm -v my-data:/data --entrypoint /opt/server/server/sixm-server my-server --new-resource acme.taxi --dir /data/resources --ui
docker run --rm -v my-data:/data --entrypoint /opt/server/server/sixm-server my-server --test-resource /data/resources/acme.taxi
```

With a server you built yourself, in its data folder:

```bash
sixm-server --new-resource acme.taxi --dir resources --ui
sixm-server --test-resource resources/acme.taxi
```

[Your first resource](docs/developers/FIRST_RESOURCE.md) goes on from there.

## What is here

| Folder | What it is |
| --- | --- |
| [`server/`](server) | The server. [`server/examples/`](server/examples/README.md) holds the Lua game modes, `server/modes/` what each mode starts |
| `shared/`, `protocol/`, `networking/` | What server and client share: rules, messages, connections |
| `client/` | The client program that connects a game to a server |
| `adapters/` | The part that runs in the game, and the in-game menu's own pages |
| `directory/` | A server list you can run yourself |
| `sdk/` | The types of the page API |
| [`docs/`](docs/README.md) | The guides |
| [`tests/`](tests/README.md) | The tests, and how to run one |
| [`tools/`](tools/README.md) | Small programs that make or check things |
| `deploy/` | Build and install scripts for Ubuntu, and the Dockerfile |

Two more repositories belong to it: [**MSix**](https://github.com/PlaySixM/msix) (transport, Lua, gameplay library), which the server needs, and the
[**launcher**](https://github.com/PlaySixM/launcher-source).
Third-party parts are listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

The server, the server list and the command-line client build and run without the game, on Windows and Ubuntu 24.04. The game lists
(people, clothes, vehicles, props) are empty in this repository: [tools/gamedata](tools/gamedata/README.md) says what that means
and how to fill them from your own copy of the game.

## Official SixM and your own copy

The code is open. The official services are not part of it.

| Official, run by the SixM project | Yours to run |
| --- | --- |
| Accounts and sign-in | Your own account service, or development sign-in on your own PC |
| The server list on [sixm.win](https://sixm.win) | Your own list (`sixm-directory`), or joining by address |
| Updates, signed with our key | Your own downloads, signed with your own key |
| The servers called SixM Online and SixM Mod Menu | Any number of your own servers |
| The name and the logo | Your own name and logo |

What you build yourself is a **community build**. All service addresses are empty, so it signs nobody in with us, asks us for no
server list and takes no updates from us. Fill in your own in [`service.json`](service.json); [BUILDING](BUILDING.md) explains each field.
If you share a build, give it your own name and logo.

Get official SixM only from <https://sixm.win>.

## Help

- Something does not build or work: open an issue and say what you ran, what you expected and what you got.
- A security problem: do not open an issue, see [SECURITY](SECURITY.md).

## Licence

Copyright (c) 2026 the SixM contributors. The code is under the [Mozilla Public License 2.0](LICENSE): use it, change it, share it, and keep
changes to these files open. Everything in `server/examples` and `sdk` is under the [MIT licence](server/examples/LICENSE), so you can do what you like with it. Parts from others keep their own licence.

The licences do not cover the name and logo: [TRADEMARK](TRADEMARK.md).
