# gta6-oppressor-mk2

MIT, Copyright (c) 2026 kotelkonrad ([LICENSE](LICENSE)).

SixM's hoverbike (docs/developers/HOVERBIKE.md) takes tuning values and handling rules from its flight and rocket logic:
`shared/hoverbike.hpp` and `shared/hover_rocket.hpp`. The code is SixM's own. The look (`adapters/larp/hover_fx.hpp`,
`hover_skin_host.inl`, `sixm-compile prop --chart`) takes over the names of the game's own effects it uses, the idea of a
prop on a faded-out bike and of sharing the donor prop's colour chart. Nothing else is used: no model, texture,
sound or name, and none of its asset extraction tools.
