# Building SECTOR 3060 from source

This repository (and the `SECTOR3060-x.y.z-source.zip` attached to each
release) holds the complete source of SECTOR 3060: the VST3 instrument and
standalone app, under the GNU AGPLv3 (see `LICENSE`).

## Layout

| Path | What it is |
| --- | --- |
| `CMakeLists.txt` | Top-level build: adds JUCE and the plugin |
| `plugins/SECTOR3060/` | The plugin: `Source/`, `Tests/`, `Documentation/`, `Design/`, `Assets/` |
| `plugins/SECTOR3060/Source/S9/`, `Source/disk/` | The SECTOR-9 engine and disk readers, from [SECTOR-9](https://github.com/NutsoSix/sector9) commit 81f2776 |
| `_tools/NeuralAmpModelerCore/` | NAM core (commit 0b3d3c9, MIT) with Eigen (MPL2) and nlohmann/json (MIT); only the parts the build uses |
| `docs/` | The manuals and README images |

## What you need (Windows)

- Visual Studio 2022 or Build Tools 2022 (C++ desktop workload), CMake 3.22+
- **JUCE 9.0.1** in `_tools/JUCE`:
  `git clone --branch 9.0.1 --depth 1 https://github.com/juce-framework/JUCE _tools/JUCE`
- The Microsoft WebView2 SDK NuGet package (JUCE finds it in the NuGet cache):
  `nuget install Microsoft.Web.WebView2 -Version 1.0.3485.44 -OutputDirectory "$env:LOCALAPPDATA\PackageManagement\NuGet\Packages"`

## Build

```powershell
cmake -S . -B build -G "Visual Studio 17 2022"
cmake --build build --config Release --target SECTOR3060_VST3 -- /m
cmake --build build --config Release --target SECTOR3060_Standalone -- /m
```

Output: `build/plugins/SECTOR3060/SECTOR3060_artefacts/Release/VST3/SECTOR 3060.vst3`
and `.../Release/Standalone/SECTOR 3060.exe`. Copy the `.vst3` folder into
`C:\Program Files\Common Files\VST3`.

## UI

The WebView2 UI is `plugins/SECTOR3060/Source/ui` (theme.css, app.js, pop.css,
pop.js). `node plugins/SECTOR3060/Source/ui/build-index.js` inlines them, with
the frozen UI kit in `Design/apc-ui`, into `Source/ui/public/index.html` and
`pop.html`, which are compiled into the plugin. The built pages are committed,
so Node.js is only needed when you change the UI.

## Tests

```powershell
cmake --build build --config Release --target SECTOR3060Tests SECTOR3060SeqSmoke -- /m
```

- `SECTOR3060Tests.exe`: headless contract tests.
- `SECTOR3060SeqSmoke.exe`: the real processor with a fake DAW transport.
- Disk checks use SECTOR-9's synthetic fixtures. Make them from SECTOR-9 at
  commit 81f2776 (`python tools/make_fixtures.py <dir>`) and set
  `SECTOR9_FIXTURES` to that folder; without it they are skipped.
- Ableton checks use Live 12's Core Library if it is installed, and skip
  otherwise.
- `SECTOR3060NamSmoke.exe <model.nam>`: real NAM inference.

GitHub Actions runs the build and both test programs on every push
(`.github/workflows/ci.yml`).
