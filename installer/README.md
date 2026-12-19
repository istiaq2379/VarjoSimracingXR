# Installer (installer/)

Owner: openxr-integration-dev. Registers the SimRacingXR API layer and, later, installs and uninstalls it (SR-12, IF-10).

## dev/: development registration (plan build step 3)

PowerShell scripts, Windows PowerShell 5.1 or later, no admin rights. They are the fallback when the launcher isn't used, and do what `src/openxr/LayerRegistration` does. In the release bundle they sit in `scripts\`, beside `bench\` and `layer\`, and find both by default.

| Script | What it does |
| --- | --- |
| `Register-Layer.ps1` | Registers `layer\SimRacingXR_Layer.json` as an implicit layer for the current user (HKCU) and removes any other registered copy. `-Status` only shows the state, `-Unregister` removes it (`-All`: every copy). `-Manifest` points at another manifest, such as a build output |
| `Start-BenchWithLayer.ps1` | Starts `bench\SimRacingXR.exe` with the layer's enable variable set in the bench's environment only (`-NoLayer`: off), in `%LOCALAPPDATA%\SimRacingXR\bench`, and writes its console to `%LOCALAPPDATA%\SimRacingXR\logs\bench-console.log`. `-LoaderDebug info` makes the loader log the layers it loads. Other arguments go to the bench |
| `LayerRegistration.ps1` | Shared functions, dot-sourced by the two above |

The layer name and its enable and disable variables come from the manifest; the scripts never repeat them. The enable variable is set per process only: never user-wide, which would load the layer into every OpenXR app.

```
powershell -ExecutionPolicy Bypass -File scripts\Register-Layer.ps1
powershell -ExecutionPolicy Bypass -File scripts\Start-BenchWithLayer.ps1 -LoaderDebug info
powershell -ExecutionPolicy Bypass -File scripts\Start-BenchWithLayer.ps1 -NoLayer
powershell -ExecutionPolicy Bypass -File scripts\Register-Layer.ps1 -Unregister
```

From a source tree, pass the build outputs: `-Manifest build\varjo\Release\SimRacingXR_Layer.json` and `-Bench build\bench\Release\SimRacingXR.exe`.

Nothing here touches a game's files.
