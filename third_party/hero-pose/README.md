# Riptide and VI Emotes (pose engine of SixM Heroes)

Both MIT ([LICENSE](LICENSE)): Riptide (github.com/Dev-gu/Riptide, commit 024e7193, `src/flightpose.cpp`), which builds on Kerosene, and
VI Emotes (github.com/skicarver522/VI-Emotes), whose pose core Riptide carries.

What SixM took from reading their source, for `adapters/larp/hero_skeleton.hpp` and `hero_pose_game.hpp`:

- which two jobs of the game (motion and cloth) hold an animation frame, and where in the job;
- the layout of a frame's bone map and the stamp that ties it to a skeleton, and the layout of a skeleton's bind pose;
- the two flags and the speed field of the cloth solver;
- the approach: write a pose into the frame before cloth is worked out and again on the finished skeleton, remember a half-way
  frame by its numbers, keep the topmost bone's own turn, hold the arms' muscle bones near their place.

The code is SixM's own. The addresses, first bytes and field offsets were checked again in the game's code (docs/TECHNICAL_UNKNOWNS.md, U25).
No pose, clip or picture of theirs is used, and none of their binaries was run.
