# SixM body shape (Body Fat, Muscle, body types, body parts and face shape): credits

SixM's Body Fat, Muscle, body types and body parts (`adapters/larp/body_shape.hpp`, `adapters/larp/body_host.inl`) write
the game's own body controls through its internal parameter store on game build 1.0.2.1. Its face shape
(`adapters/larp/face_shape.hpp`, 0.2.40) moves the head's bones after the game posed them, through a hook on the game's
pose routine.

- **KLVS and Z-ROX** found the body-control store chain, the setter and its use, and the bone look-up and posing the
  face shape relies on. Their notice asks every work built on
  that method to credit "KLVS and Z-ROX". SixM does so here, in the game module's log line and in the F8 menu's About.
- **Modmee** (Modmee Character Editor, https://github.com/Modmee/modmee-character-editor) uses that method for its body
  sliders; the fat and muscle input pairs follow its approach.
- **holdmysocks** (SixNG, https://github.com/holdmysocks/SixNG) named the game's body controls.
- **Kerosene** (ACDevkit and contributors, MIT, `third_party/kerosene/LICENSE`): SixM's code was written from Kerosene's
  Body Shape (`src/bodyshape.cpp`), its own rewrite of the method: the body sliders, and the face shape's controls,
  ranges and pose hook (made to shape many skeletons at once in SixM).

No code from Modmee, SixNG, Z-ROX or vi-body (all GPL-3.0) is in SixM. The addresses, offsets and control ids are facts
about the game build; SixM checks them against the running game before any call and switches the feature off when
they don't match.
