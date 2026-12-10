# SD-EQ (VST3)

Dynamic-Band Zero-Latency Parametric & Dynamic Equalizer built with **JUCE 8** and **C++20**. Bands are added as needed, ReaEQ-style: **up to 24 bands**, starting from **6 bands**. (The JSFX version is capped at 20 bands by REAPER's 256-slider limit.)

VST3 has 319 parameters, while the JSFX version has 246 sliders. The difference of 73 comes from the per-band sidechain pre-filter (sc_flt, 24), Character Mode (1), and the 4 extra bands (48).

## Prerequisites

- **CMake** 3.22 or later
- **Visual Studio 2022** (or Build Tools for Visual Studio 2022 with C++ desktop development workload) on Windows, or a C++20-compatible toolchain on macOS/Linux
- **Git** (to clone JUCE 8)

> **Note**: `Audiowide-Regular.ttf` and `ShareTechMono-Regular.ttf` (SIL Open Font License 1.1) are already bundled in `Resources/Fonts/`.

## Build Instructions (Windows)

```powershell
# 1. Clone JUCE 8 into VST3-Source/JUCE
git clone --depth 1 https://github.com/juce-framework/JUCE.git JUCE

# 2. Configure with CMake
cmake -S . -B build -G "Visual Studio 17 2022" -A x64

# 3. Build Release VST3
cmake --build build --config Release -- /nr:false /m:1
```

After building, `SD-EQ.vst3` is generated under `build/SD_EQ_artefacts/Release/VST3/` and automatically copied to `C:\Program Files\Common Files\VST3\` (if permissions allow).
