# OpenXR integration (src/openxr)

Owner: openxr-integration-dev. Design, IDs and rules are in the [V-model plan](../../docs/SimRacingXR%20V-model%20development%20plan.md). GameProfiles and GameQuirks (UT-17) come later; today the static library `srxr_openxr` holds LayerRegistration.

## LayerRegistration: development registration of the API layer

Plan build step 3, IF-10. The layer is an implicit OpenXR API layer: the loader finds it through a DWORD value under `HKEY_CURRENT_USER\Software\Khronos\OpenXR\1\ApiLayers\Implicit`, named by the absolute path of the layer manifest, with data 0 (enabled). HKCU needs no admin rights.

- `readLayerManifest` / `parseLayerManifest` read `SimRacingXR_Layer.json`, which the src/varjo build generates beside `SimRacingXR_Layer.dll`. It is the single source of the layer name and its enable and disable variables; this code never repeats them. The reader checks the whole file as JSON and refuses a manifest without `file_format_version`, `name`, `library_path`, `api_version`, `implementation_version` or `disable_environment` (the loader ignores an implicit layer without any of them).
- `queryRegistration` tells `NotRegistered`, `RegisteredHere`, `RegisteredDisabled`, `RegisteredElsewhere` (another copy of `SimRacingXR_Layer.json` is registered) or `QueryFailed`.
- `registerLayer` refuses an invalid manifest, a `library_path` that finds no DLL, and a manifest without `enable_environment` (unless asked), then registers this manifest and removes every other copy, so only one SimRacingXR layer is registered. `unregisterLayer` removes it again.
- `RegistryStore` is the registry behind an interface, so unit tests use a fake; `WindowsRegistryStore` (Windows only) is the real one.

**The enable variable stays per process.** The development manifest has `enable_environment`, so a registered layer loads only in a process whose own environment sets that variable: the launcher sets it for the bench or game it starts, and nothing else. Never set it user-wide or machine-wide: the layer would load into every OpenXR app.

`installer/dev/` has the same registration as PowerShell scripts, for use without the launcher.

## Build

Standalone (Windows, or any C++17 compiler for the portable parts):

```
cmake -S src/openxr -B build/openxr
cmake --build build/openxr --config Release
```

Or `add_subdirectory(src/openxr)` and link `srxr_openxr`. On Windows it links `advapi32`.
