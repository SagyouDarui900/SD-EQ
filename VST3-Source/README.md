# SD-EQ (VST3 source)

[日本語](../README.md) | [English](../README.en.md)

This folder holds the VST3 source of SD-EQ (JUCE 8, C++20). For features, parameters, presets, and usage, see the root README ([日本語](../README.md) / [English](../README.en.md)).

## Build (Windows)

Requirements: CMake 3.22 or later, Visual Studio 2022 (or Build Tools for Visual Studio 2022 with the C++ desktop development workload), Git (to fetch JUCE 8).

```powershell
# 1. Clone JUCE 8 into VST3-Source/JUCE
git clone --depth 1 https://github.com/juce-framework/JUCE.git JUCE

# 2. Configure with CMake
cmake -S . -B build -G "Visual Studio 17 2022" -A x64

# 3. Build Release VST3
cmake --build build --config Release -- /nr:false /m:1
```

After building, `SD-EQ.vst3` is created under `build/SD_EQ_artefacts/Release/VST3/` and copied to `C:\Program Files\Common Files\VST3\` when `COPY_PLUGIN_AFTER_BUILD` is enabled (the default).

`Audiowide-Regular.ttf` and `ShareTechMono-Regular.ttf` (SIL Open Font License 1.1) are bundled in `Resources/Fonts/`.

## Formats and distribution (status)

- **VST3 only.** The distributed binary is the Windows VST3 (installer and ZIP). CI builds the Linux VST3 (`build-linux` job) but does not package or distribute it: the Linux artefact is `build/SD_EQ_artefacts/Release/VST3/SD-EQ.vst3`. A Linux distribution would need a packaging step (ZIP of the `.vst3` bundle), an artifact upload in the `build-linux` job, and a Release attachment. The installer (Inno Setup) is Windows-only and is unaffected.
- **CLAP is not implemented.** JUCE 8 (pinned 8.0.9) has no native CLAP support, so `FORMATS CLAP` does not work. CLAP needs the third-party `clap-juce-extensions` (MIT, https://github.com/free-audio/clap-juce-extensions.git, with its `clap` and `clap-helpers` submodules) as a new external dependency, plus a `clap_juce_extensions_plugin(TARGET SD_EQ CLAP_ID "com.sd-audio.sd-eq" CLAP_FEATURES audio-effect equalizer stereo)` call after `juce_add_plugin` in `CMakeLists.txt`. That was verified in a scratch copy on Linux (JUCE 8.0.9): the `SD_EQ_CLAP` target builds a working `SD-EQ.clap` (5,359,240 bytes, `clap_entry` exported, ID `com.sd-audio.sd-eq`), with no new runtime dependencies beyond the system libraries the VST3 already uses, and the existing DSP tests still pass. It is not in this repository: it needs the submodule, the `CMakeLists.txt` change, a CI job (or an addition to `build-linux`) to build and validate the `.clap` (for example with `clap-validator`), and a packaging and distribution decision (Linux `~/.clap`, Windows `C:\Program Files\Common Files\CLAP`). The processor and editor code has no VST3-specific calls that block the CLAP build. The CLAP ID `com.sd-audio.sd-eq` used in the scratch verification is a proposal, not a decided identity.
