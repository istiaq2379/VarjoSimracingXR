# srxr, the command-line launcher

Owner: frontend-dev. Milestone M2 ("Layer in iRacing"): iRacing starts with the layer loaded and the game looks unchanged. srxr is the iRacing launch script of M2 and the first version of the M8d command-line launcher. Plan IDs: SR-09 (load as an OpenXR API layer in iRacing), SR-12 **in part** (srxr enables the layer per process, for the game it starts; enabling per game by executable name comes with GameProfiles in M13, so SR-12 is not met by srxr), SR-14 (the game list is a JSON file with a schema, nothing tunable hard-coded), IF-10 (the layer's variables come from its manifest, per process only), IT-02 (layer registered, iRacing started, empty mask: the layer loads and the image is unchanged). Proposed unit test: UT-34 (SrxrCli).

srxr starts a game with the layer's enable variable set **in that game's environment only**, never user-wide or machine-wide, so the layer loads into that game and no other OpenXR app. It reads the variable names from the layer manifest, the same way SimRacingXR_Launcher does for the bench (`src/frontend/Launcher/README.md`).

## Usage

```
srxr list
srxr launch <game> [--no-layer] [--loader-debug <level>] [--exe <path>] [--manifest <path>]
                   [--config <path>] [--force] [--dry-run] [-- <game arguments>]
srxr help | --help | -h
srxr --version
```

| Option | What it does |
| --- | --- |
| `--no-layer` | The comparison run: the enable variable removed and the disable variable set to 1, for the game only. |
| `--loader-debug <level>` | Sets `XR_LOADER_DEBUG` for the game only. Levels: `error`, `warn`, `info`, `verbose`, `all` (any case). Without it, `XR_LOADER_DEBUG` stays as srxr's own environment has it. |
| `--exe <path>` | Starts this exe instead of the candidates in the game list. |
| `--manifest <path>` | The layer manifest to read the variables from. Default: `layer\SimRacingXR_Layer.json` beside `srxr.exe` (rig bundle layout). |
| `--config <path>` | The game list to use instead of the lookup below (also for `srxr list`). |
| `--force` | Starts even when a process that must not run is running, or the layer isn't registered here (not registered, registered disabled, or another copy registered); each is then a warning, not a refusal. The layer will probably not load. |
| `--dry-run` | Prints the plan (the same lines as a real start) and starts nothing. |
| `-- <args>` | Everything after `--` goes to the game's exe as given, after the arguments the game list names. |

Game ids are case-insensitive (`srxr launch iRacing` works); option names are not. Options take `--name value` or `--name=value`, before or after the game id.

| Exit code | When |
| --- | --- |
| 0 | Started (srxr does not wait for the game), listed, printed help or the version, or a dry run with nothing refused |
| 1 | Refused (see below), the game list is missing or broken, or CreateProcess failed |
| 2 | Bad arguments (an unknown command or option, a missing value, an option twice, a stray argument) or an unknown game id; the message names it |

### What srxr refuses, and what it only warns about

Refused (nothing starts, exit 1):

- No exe found: neither `--exe` nor any of the game's `exeCandidates`.
- A process from the game's `mustNotBeRunning` list is running. A process srxr didn't start doesn't get the variable, and starting the iRacing UI a second time would most likely hand over to the one already running. Close iRacing fully first, including its tray icon. `--force` turns this into a warning.
- With the layer: the manifest is missing or invalid, or its `library_path` finds no DLL.
- With the layer: the loader wouldn't load this layer, because in the HKCU implicit layers key it is not registered, registered disabled (not DWORD 0), or another copy of `SimRacingXR_Layer.json` is registered instead of this one. `--force` turns each of these into a warning.

Warned about (the game still starts):

- With the layer: the registration can't be read, or other copies are registered beside this one.
- The manifest has no `enable_environment` (if registered, the layer loads into every OpenXR app).
- The enable or disable variable is set user-wide or machine-wide.
- The process list can't be read.
- Without the layer: the manifest can't be read, so the disable variable isn't set.

### What it prints and logs

```
# srxr-launch.log 2026-12-19T23:00:00Z (srxr 0.1.0)
# game iRacing (iracing), OpenXR in iRacingSim64DX11.exe
# exe C:\Program Files (x86)\iRacing\ui\iRacingUI.exe
# workdir C:\Program Files (x86)\iRacing\ui
# manifest C:\SimRacingXR\layer\SimRacingXR_Layer.json
# layer on (XR_APILAYER_...; enable <enable variable>; disable <disable variable>)
# environment <enable variable>=1, <disable variable> not set, XR_LOADER_DEBUG=info
# XR_LOADER_DEBUG info
# games C:\SimRacingXR\config\launcher.json
# log C:\Users\<you>\AppData\Local\SimRacingXR\logs\srxr-launch.log
# exe candidate 1: found C:\Program Files (x86)\iRacing\ui\iRacingUI.exe
WARNING: ...
REFUSED: ...
started iRacingUI.exe, process id 1234, with layer; srxr does not wait for it.
```

The `# environment` line shows only the layer's enable and disable variables and `XR_LOADER_DEBUG`, each as `NAME=value` or `NAME not set` (as they end up in the game's environment), never the rest of the environment. After a start (or a failed start) the same lines go to `%LOCALAPPDATA%\SimRacingXR\logs\srxr-launch.log`, replaced at each start; a dry run writes no log.

## The game list: launcher.json

Looked for, in order, and the first that exists is used:

1. `%LOCALAPPDATA%\SimRacingXR\config\launcher.json`: the person's own copy (the plan's config folder, never the working directory).
2. `<srxr.exe folder>\config\launcher.json`: the default bundled with srxr, from `config/launcher.json` in the repository. The build copies it beside `srxr.exe`.

A file that exists but is broken is **refused with the field named**, e.g. `games[0].exeCandidates[1] (line 7 column 9): must be a string, not number`; srxr never skips it for the next file, so a mistake in your copy can't silently start the bundled default. To change a path, copy the bundled file to the config folder and edit it there.

The schema is `schemas/launcher.schema.json` (JSON Schema 2020-12); the bundled file's `"$schema"` points at `../schemas/launcher.schema.json`, which is right both in the repository and in the rig bundle and build folder (`schemas\` beside `config\`). srxr checks the same rules itself, by hand-written code in `parseGameList`. **These checks are interim**: ConfigLoader (M4) will check every config file against its schema, and srxr will use it then; until then a schema change needs the same change in `parseGameList`. The rules: no unknown fields, required fields present, types, the id pattern `^[a-z0-9][a-z0-9_-]*$`, unique ids (which JSON Schema can't express), and file names without folders. Comments (`//`, `/* */`) are accepted, as the plan's Configuration section allows; the bundled file has none, so any JSON Schema tool validates it.

| Field | Required | What |
| --- | --- | --- |
| `version` | yes | `1`. A newer version is refused ("from a newer srxr"); a future version 2 adds a migration on load. |
| `games[]` | yes | At least one game. |
| `.id` | yes | What follows `srxr launch`. |
| `.name` | yes | Shown in messages and the log. |
| `.exeCandidates[]` | yes | Full paths of the exe srxr starts, tried in order; the first that exists wins. `%NAME%` is replaced from srxr's environment (names case-insensitive, as Windows), e.g. `%ProgramFiles(x86)%`; a path with a variable that isn't set is skipped and shown as such. |
| `.arguments[]` | no | Always passed, before the arguments after `--`. |
| `.layerProcess` | no | The process that opens OpenXR, when srxr starts another one: an exe file name, not empty. Shown and logged only. |
| `.mustNotBeRunning[]` | no | Exe file names (no folder) that must not run when srxr starts the game. Compared case-insensitively. |
| `.note` | no | Shown by `srxr list`. |
| `recenter` | no | SimRacingXR_Launcher's recenter hotkey. srxr allows it and ignores it; the launcher checks it (see `src/frontend/Launcher/README.md`). |
| `maskHotkeys` | no | SimRacingXR_Launcher's hotkeys for the masks in games. srxr allows it and ignores it; the launcher checks it (same README). An srxr from before this setting refuses a `launcher.json` that has it. |

**This list is temporary.** games.json and GameProfiles (openxr-integration-dev, M13, UT-17) replace it: enabling per game by executable name (the rest of SR-12) is decided there, inside the layer. srxr will then read its exe paths from games.json or keep only the start-up part.

## iRacing: the assumptions (unverified until the rig test)

- The sim exe is `iRacingSim64DX11.exe`, and it is started by the iRacing UI, not directly. srxr therefore starts the UI, `%ProgramFiles(x86)%\iRacing\ui\iRacingUI.exe` (then `%ProgramFiles%\...`), with the enable variable in its environment, and **expects the sim to inherit it from the UI**. If iRacing starts the sim through another process (a broker, for example a service), the sim won't get the variable and the layer won't load; IT-02 step 4 shows which. The fallback is then exe-name gating through GameProfiles (IF-10, openxr-integration-dev): the layer decides by the sim's executable name, inside the game. **Never a user-wide or machine-wide variable**: that would load the layer into every OpenXR app.
- srxr refuses while `iRacingUI.exe` or `iRacingSim64DX11.exe` runs. If iRacing has other helper processes that keep the UI alive, add them to `mustNotBeRunning`.
- The install paths are the defaults; a different install folder needs `--exe` or a copy of launcher.json.
- iRacing must be set to use OpenXR as its VR mode, and Varjo Base must be the active OpenXR runtime. srxr doesn't check or change either.
- If the UI asks for administrator rights, CreateProcess fails with error 740 and srxr says to run it from an administrator terminal (an elevated start through the shell would drop the environment).

## IT-02 on the rig

With the rig bundle unpacked (layer registered with SimRacingXR_Launcher or `scripts\Register-Layer.ps1`, Varjo Base running, iRacing closed):

1. `srxr list`: the iRacing exe shows as found. If not, use `--exe` or edit a copy of launcher.json.
2. `srxr launch iracing --dry-run`: no `REFUSED:` lines; read the warnings.
3. `srxr launch iracing --loader-debug info`, join a test session (empty mask: M2 draws nothing) and drive a lap.
4. While the sim runs, open Sysinternals Process Explorer and select `iRacingSim64DX11.exe`. On its Image tab, the parent must be the `iRacingUI.exe` whose process id srxr printed ("started iRacingUI.exe, process id N"). On its Environment tab, the manifest's enable variable must be listed with value `1`. If the parent is another process (a broker) or the variable is missing, the inheritance assumption is wrong: record it in IT-02 and see the fallback under "iRacing: the assumptions" above.
5. Check the layer's log, `%LOCALAPPDATA%\SimRacingXR\logs\SimRacingXR_Layer.log`: a new session whose application is iRacing (the sim), with timing summary lines while driving. That is the proof the layer loaded. The loader's own debug output goes to the sim's stderr, which a windowed game doesn't show; it may be visible with Sysinternals DebugView (unverified), so treat it as optional.
6. Look at the game: it must look exactly as without the layer (no black frame, no tint, same frame rate).
7. Quit iRacing fully, then `srxr launch iracing --no-layer` and compare: the image is the same, and the layer log gets no new session.
8. Write the run log with `srxr_runlog --console %LOCALAPPDATA%\SimRacingXR\logs\srxr-launch.log --target iracing --commit <sha> --branch <branch> --out tests\results\runs\<branch with / as ->.log` (see `src/diagnostics/README.md`), so the srxr header lines sit in the run log's console section.

## Code

| File | What | Platform |
| --- | --- | --- |
| `SrxrCli.{h,cpp}` | Arguments, the game list checks, environment variables in paths, the launch plan, the printed text, and `runCli`, the whole program behind the `CliPlatform` interface | Portable C++17, unit-testable (`srxr_cli_logic`) |
| `JsonValue.{h,cpp}` | A small JSON reader that keeps line and column for each value (comments allowed, duplicate names refused); meant to move to ConfigLoader in src/config | Portable C++17 (`srxr_cli_logic`) |
| `CliWin.{h,cpp}` | `WindowsCliPlatform`: environment, process list (Toolhelp32), registration query (HKCU), CreateProcessW with a Unicode environment block, console output. A start fails, naming the variable, when srxr's environment has an entry that isn't valid UTF-16 (or the plan one that isn't valid UTF-8), rather than passing on a cut or changed environment | Windows |
| `main.cpp` | `wmain`: UTF-16 arguments to UTF-8, then `runCli` | Windows |

srxr reuses `srxr_launcher_logic` (`buildChildEnvironment`, `quoteCommandLineArgument`, `LayerVariables`, `LayerMode`), the launcher's `WinUtil.cpp`, and `srxr_openxr` (`parseLayerManifest`, `layerLibraryFile`, `queryRegistration`).

For M8d, new launch options (`--rig A`, `--wheel 1`, `--mask footwell=off`) go into the option table in `SrxrCli.cpp` and new fields of `LaunchRequest`; the help text is built from that table.

## Build

Windows, x64 MSVC, CMake 3.20 or later, from src/frontend as for the launcher:

```
cmake -S src/frontend -B build/frontend -A x64 -DSRXR_BUILD_COMMIT=<short sha> -DSRXR_BUILD_BRANCH=<branch>
cmake --build build/frontend --config Release --target srxr
```

The exe is `build/frontend/Release/srxr.exe`, with `config\launcher.json` and `schemas\launcher.schema.json` copied beside it. It uses the static C++ runtime like the launcher. On other platforms (or with `SRXR_FRONTEND_BUILD_APP=OFF`) only `srxr_cli_logic` is built. In the rig bundle, `srxr.exe` goes beside `SimRacingXR_Launcher.exe`, with `config\launcher.json` and `schemas\launcher.schema.json` beside it.
