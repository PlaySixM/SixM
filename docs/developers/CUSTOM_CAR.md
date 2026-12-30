# Add a custom car to your server

**Developer preview** · Build a miniature showroom car in about 15 minutes. This example tests transferring
a mesh and texture. It does not add driving, working wheels or collision for a full-size vehicle. Keep it
on a private development server. In-game rendering and clean unloading are still under test.

## Build the example

Use Python 3.11 or newer and a trusted development build of sixm-server with `--make-sxm`. Run the following
from the SixM source root in PowerShell. Pick a new output folder on each run.

```powershell
$server = (Resolve-Path .\build-houses\Release\sixm-server.exe).Path
python tools/content/sixm-content.py server/examples/content-source/marina.showroom ./out/resources/marina.showroom --server $server
& $server --check-resources ./out/resources
```

On Linux pass the path to the corresponding native server using `--server`. The sample contains a small
original coupe and badge. The resource should contain two assets. Check `assets.json` for their sizes
and SHA-256 digests. SixM generates the authoritative transfer list when the server loads the resource.

## Try your own design

Create a folder with `resource.toml` and your source files. The builder reads the following recipe.

```toml
[resource]
id = "marina.showroom"

[stream.models]
coupe = "coupe.obj"

[stream.textures]
badge = "badge.png"
```

Use an ID you control. The example produces a prop named `marina_showroom_coupe` and a dictionary named
`marina_showroom_textures`. The badge is a separate texture. It is not automatically mapped onto the car.

* For OBJ, use metres, Z up and Y forward. Keep the origin at ground level. The miniature is 30 cm long.
* For glTF 2.0, apply transforms, export one static triangulated mesh and include a single local .bin or
  embedded buffer. Use float32 positions. Export FBX to OBJ in your modelling tool first.
* For textures use PNG up to 4096 pixels per side. DDS conversion requires Pillow on the developer machine.
* For optional audio add a `[stream.sounds]` section with `horn = "horn.opus"`. Use Ogg Opus.
* Keep the output below 128 MiB and 512 assets. A model inherits its donor's collision and materials.

## Test the download

1. Put the **built** `marina.showroom` folder in the test server's resources folder. It contains a fixed
   empty server script and a separate client stream. Keep your source folder outside the deployed resources.
2. Add the following settings to the test server's `gameplay.toml`. Edit the existing section if present.

   ```toml
   [stream]
   enabled = true
   max_mib = 512
   replace = false
   ```

3. Start the test server with the resource enabled. Check its log for the stream file count and digest.
4. Refresh the server in the development launcher. Verify the offered size and choose **Download and join**.
   Look for `stream_ready` in the client log and inspect `stream_build` for errors. These confirm transfer and
   compiler status only. A model still needs an in-game registration test.
5. Leave and restart the game before joining another server. Remove the resource from the test server to
   stop offering it. Never send donor or compiled game files to players.

## Lua support

See [server sounds](STREAM_CONTENT.md#sounds-in-lua) for the supported sound calls and access grant.
The vehicle API in [networked vehicles](../VEHICLES.md) applies to registered vehicle models.
Custom vehicle spawning and per-player model-loaded queries are unavailable in this preview.
Do not use a successful download as a signal to spawn a vehicle.
