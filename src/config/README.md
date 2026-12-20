# src/config: configuration (srxr_config)

Owner: frontend-dev. Milestone M4 ("Masks from a rig profile"): the masks come from rig.json instead of the hard-coded M3 test box. Plan IDs: SR-14 (nothing tunable in code; every setting in a JSON file with a schema), SR-01 (the masks), IF-06 (config to every subsystem), IF-08 (the front end writes JSON, the layer picks it up). Unit tests (written by unit-tester from this design): UT-01 (RigConfig), UT-02 and UT-18 (ConfigLoader), UT-03 (ConfigStore).

`srxr_config` is a static library in plain C++17: no OpenXR, Varjo, D3D or third-party code, no exceptions out of it, so the layer, srxr, the bench and the editor link the same code and CI tests it without a headset. It links `srxr_detection` (src/detection) for the MaskGeometry primitive types.

## Modules

| Module | Files | What it does |
| --- | --- | --- |
| JsonValue | `Json/JsonValue.{h,cpp}` | Reads JSON into a tree whose values remember line and column; allows a BOM and `//`, `/* */` comments; refuses duplicate names, trailing text, numbers out of double range, nesting over 64 and files over 1 MiB. `write()` turns a tree back into text with the fewest digits that read back as the same double. srxr reads launcher.json with it. |
| JsonSchema | `Json/JsonSchema.{h,cpp}` | Checks a document against a JSON Schema 2020-12 subset: `type` (with `integer`), `properties`, `required`, `additionalProperties`, `items`, `minItems`, `maxItems`, `minLength`, `maxLength`, `pattern`, `enum`, `const`, `minimum`, `maximum`, `exclusiveMinimum`, `exclusiveMaximum`, `allOf`, `if`/`then`/`else`, `$ref` to `#/$defs/<name>`, and the schemas `true`/`false`. `$schema`, `$id`, `$comment`, `title`, `description`, `default` and `examples` are ignored. Any other keyword refuses the schema when it is loaded, so a typo can't switch a check off. Errors name the field as a JSON pointer with line and column: `/rigs/0/masks/1/size_m/2 (line 14 column 9): must be > 0`. |
| ConfigStore | `ConfigStore/ConfigStore.{h,cpp}` | The config folder: `%LOCALAPPDATA%\SimRacingXR\config`, absolute, never the working directory. No fallback: without LOCALAPPDATA (or with a relative one) it fails with an error that says so. The environment is injectable for tests. |
| ConfigLoader | `ConfigLoader/ConfigLoader.{h,cpp}` | Loads a registered file from the config folder, parses it, checks it against its schema and an extra check, and takes it or refuses it with the file and field named, keeping the last good config. A missing file means the built-in default. Returns log lines; file reading is injectable for tests. |
| EmbeddedConfig | `EmbeddedConfig/EmbeddedConfig.h`, `EmbeddedConfigData.cpp.in` | Copies of `schemas/rig.schema.json` and `config/rig.json` built into the library (see below). |
| RigConfig | `RigConfig/RigConfig.{h,cpp}` | rig.json as structs: `rigFromJson`, `rigToJson` (saved and loaded without loss), `checkRigDocument` (what the schema can't say), `loadRigConfig`, and `activeMasks`, the masks to draw. |

### ConfigLoader in short

| What happened | Result | In use afterwards |
| --- | --- | --- |
| File read and passes its checks | accepted, source `File` | the file |
| File missing | not accepted, source `BuiltInDefault` | the built-in default (a fresh install, or the person deleted their copy) |
| Not JSON, breaks the schema, fails the extra check, or can't be read | refused, error names the file and field, source `LastGood` or `BuiltInDefault` | the last good copy of this file, else the built-in default |

The error reads, for example, `rig.json: /rigs/0/masks/0/size_m/2 (line 21 column 33): must be > 0`, and the log line `config: refused C:\Users\...\rig.json: ...; keeping the last good rig.json`.

### Schemas built into the library

The schemas in `schemas/` are the single source of truth. At configure time `src/config/CMakeLists.txt` reads `schemas/rig.schema.json` and `config/rig.json` with `file(READ ... HEX)` and writes them as byte arrays into `<build>/generated/EmbeddedConfigData.cpp` (from `EmbeddedConfig/EmbeddedConfigData.cpp.in`); the configure step re-runs when either file changes. Byte arrays rather than string literals, because MSVC caps a string literal at 16 KiB. So the layer inside the game never looks for a schema on disk, and it has the default rig.json when the person has none. `embeddedSchema("rig.json")` and `embeddedDefault("rig.json")` return the texts.

## rig.json

Where it lives: `%LOCALAPPDATA%\SimRacingXR\config\rig.json`. The default is `config/rig.json` in the repository (and `config\rig.json` in the rig bundle and beside `srxr.exe`); copy it there and edit it. The layer reads it when the game starts (when the game creates its OpenXR instance) and again whenever it changes while the game runs (a watcher checks it every `live_reload_ms`; see src/varjo/README.md). A file that breaks its schema is refused, the layer log names the field, and the layer keeps the masks it had (at game start: the built-in default). SimRacingXR_Launcher's **Masks (rig.json)** panel edits it (src/frontend/Launcher/README.md): it writes the whole file with `rigToJson` after the same checks the layer runs (`ConfigLoader::check`), clamped to the schema's limits, so it never writes a file the layer refuses.

Keys are snake_case with the unit in the name (`_m` metres, `_deg` degrees), the style of the M3 `test-mask.cfg` keys (`box_size_m`) that people already edit on the rig: the unit is in front of whoever edits the file in Notepad, without the schema open. launcher.json keeps its camelCase keys; it is temporary (games.json replaces it in M13), and new config files follow rig.json. The format version is `version`, as in launcher.json, so every file names it the same way.

Positions are in rig space, metres, OpenXR axes: +X right, +Y up, -Z forward. Until Anchoring arrives, rig space is the game's reference space, as for the M3 test box (iRacing: LOCAL, origin at the head at the last recentre). Wheel and button box masks are in rig space too, until RigKinematics moves them with the wheel.

### Top level

| Field | Type, unit | Default (config/rig.json) | Meaning |
| --- | --- | --- | --- |
| `$schema` | string | `../schemas/rig.schema.json` | For editors; ignored. |
| `version` | integer, 1 | 1 | File format version. 1 is the only format so far; any other value is refused. |
| `active_rig` | id | `rig_a` | The rig in use; must be one of `rigs[].id`. |
| `rigs` | array, 1 to 16 | one rig | The rigs. Ids unique. |

An id is lower-case letters, digits, `_` and `-`, starting with a letter or digit, up to 64 characters.

### A rig

| Field | Type, unit | Default | Meaning |
| --- | --- | --- | --- |
| `id` | id | `rig_a` | Unique among the rigs. |
| `name` | string, optional | `Rig A` | Shown to the person; the id when missing. |
| `active_wheel` | id or null | `wheel_1` | The wheel fitted now; its enabled masks are drawn. Must be one of `wheels[].id`. |
| `active_button_box` | id or null | `box_1` | The button box fitted now; its enabled masks are drawn. Must be one of `button_boxes[].id`. |
| `edges.soft_m` | metres, 0 to 0.5 | 0 | Soft edge: the mask fades out over this distance from its edge outwards. 0 is a hard edge, as the M3 test box; soft edges are opt-in (the launcher's Masks panel). |
| `edges.steps` | integer, 1 to 8 | 4 | Rings in the soft edge ramp; unused while the soft edge is 0. |
| `real_world` | 0 to 1 | 1.0 | How much of the real world shows inside a mask: 1 only the real world, 0.5 half game half real world, 0 only the game. |
| `masks` | array of masks, up to 64 | `test_box` | Masks fixed to the rig. Ids unique in the list. |
| `wheels` | array, optional, up to 32 | `wheel_1` | `{ id, name?, masks }` per wheel. Ids unique. |
| `button_boxes` | array, optional, up to 32 | `box_1` | `{ id, name?, masks }` per button box. Ids unique. |

### A mask

| Field | Type, unit | Meaning |
| --- | --- | --- |
| `id` | id | Unique among the masks of its rig, wheel or button box. |
| `name` | string, optional | Shown to the person. |
| `enabled` | boolean | The on/off switch: false keeps the mask in the file without drawing it. |
| `shape` | `box`, `cylinder`, `torus` | The primitive. |
| `position_m` | [x, y, z] metres, each -10 to 10 | Centre in rig space. |
| `rotation_deg` | [yaw, pitch, roll] degrees, each -360 to 360 | Yaw about +Y, pitch about +X, roll about +Z, applied yaw * pitch * roll (as the M3 test box). |
| `size_m` | box only: [w, h, d] metres, each > 0 and up to 5 | Full width (local X), height (local Y), depth (local Z). |
| `radius_m`, `length_m` | cylinder only: metres, > 0 and up to 5 | Radius; full length along local +Y. |
| `segments` | cylinder only: integer 3 to 256 | Facets around the axis. |
| `major_radius_m`, `minor_radius_m` | torus only: metres, > 0 and up to 5 | Axis to the middle of the tube (a rim: to the middle of the grip); tube radius (half the grip's thickness). `minor_radius_m + margin_m` must be below `major_radius_m`, and so must `minor_radius_m + margin_m +` the mask's soft edge when that is above 0 (the layer's outermost soft ring). The torus axis is local +Y. |
| `major_segments`, `minor_segments` | torus only: integer 3 to 256 | Facets around the axis and around the tube. |
| `margin_m` | metres, 0 to 0.5 | Grows the mask on every side by inflating its sizes (MaskGeometry's rule): box full sizes + 2 * margin, cylinder radius and half length + margin, torus tube radius + margin. |
| `soft_m` | metres, optional | This mask's soft edge instead of the rig's `edges.soft_m`. |
| `real_world` | 0 to 1, optional | This mask's real-world share instead of the rig's. |

Sizes of another shape are refused (a box with `radius_m` is an error), so a mask never carries values that do nothing. Per rig, the enabled masks of the rig, its active wheel and its active button box must fit the layer's mesh cap, `kMaxMaskMeshVertices` (65536, the value of `kMaxMaskVertices` in src/varjo/FrameHook/LayerMasks.h): each mask is one shell plus `edges.steps` soft rings when its soft edge is above 0, a shell being 8 vertices for a box, 2 x `segments` + 2 for a cylinder, `major_segments` x `minor_segments` for a torus. `checkRigDocument` refuses a file beyond it, naming the mask where the count passes the cap, so the layer never has to draw a file in part; `maskMeshVertices(rig)` gives the count. The facets of a cylinder or torus lie inside the true circle by `radius * (1 - cos(180° / segments))`; more segments or some margin cover that.

The default file reproduces the M3 hole exactly: the M3 test box as the enabled rig mask `test_box` (centre 0, -0.35, -0.5 m; size 0.6 x 0.35 x 0.4 m; no rotation, no margin) with a hard edge (`edges.soft_m` 0, so one shell and no rings) and `real_world` 1; a disabled torus `rim` on `wheel_1` and a disabled box `buttons` on `box_1` with its own `real_world` 0.5, so it shows every switch. It has no comments, so any JSON Schema tool validates it; comments are allowed in a person's copy, but **they are lost when the launcher's Masks panel writes the file** (the JSON writer writes none; the panel warns when the file has some).

## For the layer (IF-06)

Once, when the game starts, never per frame:

```cpp
#include "RigConfig.h"
#include "ConfigStore.h"

const srxr::config::ConfigFolder folder = srxr::config::resolveConfigFolderFromSystem();
// folder.ok false: log folder.error; the loader below then finds no file and uses the built-in default.
srxr::config::ConfigLoader loader(folder.path);
const srxr::config::RigLoad rig = srxr::config::loadRigConfig(loader);   // log rig.load.logLines
if (rig.ok) {
    const srxr::config::ActiveMasks masks = srxr::config::activeMasks(rig.config);  // log masks.problems
    for (const srxr::config::ActiveMask& m : masks.masks) {
        // m.shape picks m.box, m.cylinder (m.segments) or m.torus (m.majorSegments, m.minorSegments):
        // rig-space MaskGeometry primitives, already inflated by margin_m, ready for
        // detection::appendBox / appendCylinder / appendTorus. m.softM, m.edgeSteps and
        // m.realWorld say how to blend it. describe(m) is a log line.
    }
}
```

`activeMasks` returns the enabled masks of the active rig, then of its active wheel, then of its active button box, each with its effective `soft_m` (its own, else the rig's) and `real_world` (likewise) and the rig's `edges.steps`.

## Build

Part of every project that needs it: `src/frontend` adds `src/config` when the target doesn't exist yet (so the launcher CI job builds it), and a parent project adds `src/detection` itself (src/frontend and src/varjo before `src/config`, tests/unit after it); `src/config` adds it only when built on its own. Under a parent, a deferred check at the end of the parent's configure fails with a clear message when nobody added it: CMake doesn't allow `add_subdirectory` in deferred calls, which is what broke the launcher's standalone configure on CI run 50609929901. On its own: `cmake -S src/config -B build/config`.
