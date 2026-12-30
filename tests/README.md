# Tests

They start their own servers and made-up players on your PC. None needs the game.

```bash
ctest --test-dir build --output-on-failure            # everything
ctest --test-dir build -N                             # only list the names
ctest --test-dir build -R arcade --output-on-failure  # those with "arcade" in the name
```

| File | Kind |
| --- | --- |
| `*.cpp` | A rule or a message on its own. Fast. Put a test of new logic here |
| `*.py`, `*.ps1` | Real server and client programs that talk to each other |
| `*.cjs` | The HTML pages (Node.js). Some measure the page in Microsoft Edge and skip where there is none |

The tests of a Lua resource are in its own `test.lua`: `sixm-server --test-resource <folder>`.

**Disabled** means that a test needs something this repository does not have, such as the game lists. [`needs.txt`](needs.txt) says which test needs what.
If a test fails only while your PC is busy, run it again alone: some measure time.
