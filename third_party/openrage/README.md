# OpenRAGE in SixM: sixm-compile

`sixm-compile` (`tools/content-compiler`, server-sent game content, `docs/developers/STREAM_CONTENT.md`) is built on
OpenRAGE's `or-io` crate for GTA VI's formats.

## Dependency record

| | |
|---|---|
| Upstream | https://github.com/ragetools/openrage |
| Version | commit `5f5c0d5dd4e38c6938434a289377b9694ededafc` (8 December 2026): check out that commit and give its folder to CMake as `SIXM_OPENRAGE_ROOT` |
| Licence | MIT, "OpenRage contributors", [LICENSE](LICENSE) (upstream's file, unchanged) |
| Used | `or-io` with features `gta5 gta6 authoring crypto meta`: RPF9 archives read with the keys of the player's own executable, GTA VI texture tiling and texture dictionary layout, BC1/BC3 encoding (`texpresso`), the drawable, dictionary and map readers sixm-compile reads its output back with. Built offline with OpenRAGE's own `Cargo.lock`. |
| Not used | BC7 encoding (`bc7-encode`: `intel_tex_2` ships prebuilt kernels), OpenRAGE's tools and app, `or-media` (its only LGPL/AGPL parts). |
| Crates | 83 crates, all MIT, Apache-2.0, BSD, Zlib or Unicode licences; `tools/content-compiler/make-notices.py` writes their notices (the package ships them as `notices/sixm-compile-licences.txt`) and refuses any GPL, LGPL or AGPL crate. |
