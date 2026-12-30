# IMZ Map Editor in SixM: the furniture editor

SixM Online's furniture editor (`online.furniture`, the game's `furniture_host.inl`) reuses code and data from
[IMZ Map Editor](https://github.com/TheImZguy/IMZMapEditor), a ViceHook map editor for GTA VI build 1.0.2.1.

## Dependency record

| | |
|---|---|
| Upstream | https://github.com/TheImZguy/IMZMapEditor |
| Version | 1.0.2, commit `c1763fdc28c10a849a5be6f221fab56beb510f46` (11 December 2026) |
| Licence | MIT, Copyright (c) 2026 IMZ, [LICENSE](LICENSE) (upstream's file, unchanged). The package ships it as `notices/IMZ-Map-Editor-MIT.txt`. |
| Not taken | IMZ's own async create (`src/spawn.cpp`, itself adapted from Kerosene): SixM creates objects with ViceHook's `spawnObject`, its tested path. IMZ's menu (`src/ui.cpp`), keyboard and mouse hooks, XML maps, autoload, world-object take-over and hiding (`CREATE_MODEL_HIDE`). |

## What SixM took

Each adapted file says so in its header comment.

| SixM file | From IMZ | Changed for SixM |
|---|---|---|
| `adapters/larp/furniture_records.hpp` | `src/editor.cpp`: the fly camera's look and move step (`moveCam`), the per-item box test of the picking ray (`ray`), `standAt`, `planePoint`, `snapAngle`, `wrap180` | the ray goes through the page's cursor, not the screen centre; pieces turn about z only; the camera and pieces stay inside the home's zone; no input read here |
| `adapters/larp/furniture_host.inl` | `src/editor.cpp`: the script camera (`startCam`, `tryNextCam`, `applyCam`, `stopCam`: type `0x019286A9`, radians), the shape-test ray (`START_EXPENSIVE_SYNCHRONOUS_SHAPE_TEST_LOS_PROBE` + `GET_SHAPE_TEST_RESULT` `0xAEF704E212175383`), `modelBox` (`GET_MODEL_DIMENSIONS` with the 64-bit key), the preview (`startPreview`, `previewTick`) and the drag (`dragTick`) | the layout comes from the server; models are requested without waiting; `spawnObject` creates the objects |
| `tools/furniture/make_catalogue.py` and `server/examples/online.furniture/config.toml` `[[pieces]]` | `data/props.txt`: prop names and bounding boxes (built by IMZ's `tools/make_catalog.py` from the game files) | 70 curated pieces in 8 categories, 401 models as variants; each model's key and bottom height |

The undo stack is the server's (`online.furniture`), written for SixM; IMZ's `undo` was a reference only.

GPL mods studied for the property system (Open All Interiors and others) are a
reference only: none of their code is in SixM.
