# SD-EQ

Dynamic-Band Zero-Latency Parametric & Dynamic Equalizer for **REAPER (JSFX)** and **VST3 (JUCE 8 / C++20)**. Bands are added as needed, ReaEQ-style: **up to 20 bands in JSFX, up to 24 bands in VST3**, starting from **6 bands**. (JSFX is capped at 20 bands by REAPER's 256-slider limit: 20 bands × 12 sliders + 1 band-count slider + 5 globals = 246. VST3 has 319 parameters (24 bands × 13 + 6 globals + 1 band count). The difference of 73 is 24 per-band sidechain pre-filters (sc_flt), 48 parameters for the 4 extra bands (4 × 12), and 1 Character Mode.)

## Features

- **Dynamic Band Count**: Up to 20 bands (JSFX) / 24 bands (VST3), starting from 6 bands. Frequency (`20 Hz` – Nyquist-safe clamped), Gain (`±24 dB`), Q (`0.15` – `12.0`), Bypass/Enable, and Band Solo.
- **8 Filter Types**: `BELL`, `LSHF` (Low Shelf), `HSHF` (High Shelf), `HPF` (High Pass), `LPF` (Low Pass), `NTCH` (Notch), `BPF` (Band Pass), `APF` (All Pass).
- **Selectable Slopes**: `6 / 12 / 24 / 48 dB/oct` (JSFX) and `6 / 12 / 18 / 24 / 36 / 48 dB/oct` (VST3) for HPF and LPF.
- **Slope Cascade (by design)**: The 24 dB and 48 dB slopes repeat same-Q stages (2 stages for 24 dB, 4 stages for 48 dB). Attenuation at the cutoff frequency is −6 dB at 24 dB and −12 dB at 48 dB, unlike a Butterworth alignment (−3 dB).
- **TPT SVF DSP with Decramping**: Zavalishin trapezoidal State Variable Filter topology with `sin(ω0)/ω0` Q decramping near Nyquist, ~5 ms parameter smoothing, and **zero latency**. Decramping applies to Bell, Shelf, Notch, Band Pass, and All Pass. It does not apply to HPF and LPF by design: applying it would lower their Q too much at high frequencies, so their effective Q rises at high frequencies.
- **Output Safety Clamp**: When the EQ is enabled, the output is safety-clamped to ±4.0 (about +12 dBFS).
- **Per-Band Dynamic EQ**: Threshold, Range, Attack, Release, Internal / External Sidechain (`ch 3/4`), and Sidechain Pre-Filters (`Full`, `Sub <120Hz`, `Low <250Hz`, `Mid 250Hz-4k`, `High >4kHz`, `De-Ess >6kHz` in VST3).
- **Stereo / M-S Processing**: Independent `Stereo`, `Mid`, `Side`, `Left`, and `Right` routing per band.
- **Real-Time Analyzer & Metering**: Pre/Post FFT spectrum with Cut/Boost delta fills, `FRZ` (Freeze), selectable Tilt (`+4.5 dB`, `+3.0 dB`, `0 dB`), Envelope Scope, and `L/R` / `dM/dS` meters.
- **Global Controls**: Output Gain, Gain Scale, Auto Gain, Bypass, Character Mode (`CLN` / `SBT` / `WRM` in VST3), A/B Compare (VST3), and 13 Factory Presets.
- **Auto Gain**: Evaluates 24 logarithmically spaced points from 80 Hz to 10 kHz; HP/LP bands are excluded from the evaluation; compensation is limited to ±12 dB. Only static gain is evaluated — gain changes from Dynamic EQ are not included in Auto Gain.

## Repository Structure

```text
SD-EQ/
├── JSFX/
│   ├── SD-EQ.jsfx          # REAPER JSFX plugin
│   └── SD-EQ.jsfx.rpl      # REAPER preset library (13 factory presets)
├── VST3-Source/
│   ├── CMakeLists.txt      # CMake configuration (VST3 target)
│   ├── Source/             # C++20 DSP & JUCE UI source files
│   └── Resources/Fonts/    # Bundled SIL OFL 1.1 fonts (Audiowide, Share Tech Mono)
├── LICENSE                 # MIT License
├── LICENSE-GPLv3.txt       # GNU General Public License v3 (VST3 binary distribution)
└── README.md
```

## Installation & Usage

### 1. REAPER JSFX

1. Copy `JSFX/SD-EQ.jsfx` into your REAPER `Effects` folder (e.g. `%APPDATA%\REAPER\Effects\SD-Series\SD-EQ.jsfx` on Windows).
2. *(Optional)* To import the factory presets, open `SD-EQ` in REAPER, click the `+` button next to the preset dropdown, select **Import preset library (.rpl)...**, and load `JSFX/SD-EQ.jsfx.rpl`.
3. **External Sidechain**: Route another track's send to channels `3/4` on the track running `SD-EQ`.
4. **Quick Controls**:
   - **Double-click** an empty area on the graph to activate the next inactive band as a `BELL` filter. If no inactive band exists, a new band is added instead (up to 20 bands).
   - Click the **`+`** / **`−`** buttons after the band buttons to add a band or remove the selected band.
   - **Right-click** any graph node, `B1–B20` button, or `MODE` button to quickly switch Stereo/M-S mode, Filter Type, or Slope.
   - **Mouse wheel** on a graph node adjusts `Q`.

### 2. VST3 Build (Windows / Visual Studio 2022)

See [`VST3-Source/README.md`](VST3-Source/README.md) for full build instructions.

```powershell
cd VST3-Source
git clone --depth 1 https://github.com/juce-framework/JUCE.git JUCE
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release -- /nr:false /m:1
```

When `COPY_PLUGIN_AFTER_BUILD` is enabled (default), the built `SD-EQ.vst3` is automatically copied to `C:\Program Files\Common Files\VST3\`.

## License

- **Code**: [MIT License](LICENSE)
- **VST3 Binary**: The VST3 binary built with JUCE 8 is distributed under the terms of the **GNU General Public License v3** (see [LICENSE-GPLv3.txt](LICENSE-GPLv3.txt)). The source code is publicly available at https://github.com/SagyouDarui900/SD-EQ.
- **Bundled Fonts**: `Audiowide` and `Share Tech Mono` are licensed under the **SIL Open Font License 1.1** (see `VST3-Source/Resources/Fonts/`).
- **JUCE 8** (required separately to build VST3): Subject to JUCE's licensing terms.
