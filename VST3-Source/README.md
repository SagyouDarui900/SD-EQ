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
