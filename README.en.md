# SD-EQ

[日本語](README.md) | [English](README.en.md)

SD-EQ is a parametric and dynamic equalizer that runs as a REAPER JSFX and as a VST3. Bands are added as needed. The initial band count is 6, with up to 20 bands in JSFX and up to 24 bands in VST3.

- **Format**: JSFX, VST3
- **Supported OS**: Windows (VST3 build and distributed binary), any environment where REAPER runs (JSFX)
- **Framework**: JUCE 8 (VST3), C++20
- **Version**: 1.3.0
- **License**: Source code under the MIT License. The VST3 binary built with JUCE 8 is subject to the AGPLv3 terms (see "License").

## Features

- **Band count**: Initial 6 bands. JSFX supports up to 20 bands, VST3 supports up to 24 bands. The JSFX limit comes from REAPER's 256-slider limit: 20 bands x 12 sliders + 1 band-count slider + 5 globals + 2 UI sliders = 248 sliders. VST3 exposes 475 parameters (24 bands x 13 + 24 bands x 6 + 6 globals + 1 band count + 12 feature globals).
- **8 filter types**: `BELL`, `LSHF` (Low Shelf), `HSHF` (High Shelf), `HPF` (High Pass), `LPF` (Low Pass), `NTCH` (Notch), `BPF` (Band Pass), `APF` (All Pass).
- **Slope selection**: HPF and LPF slopes are `6 / 12 / 24 / 48 dB/oct` in JSFX and `6 / 12 / 18 / 24 / 36 / 48 dB/oct` in VST3.
- **Slope cascade and Butterworth option**: By default, the 24 dB, 36 dB, and 48 dB slopes repeat same-Q stages (2 stages for 24 dB, 3 stages for 36 dB, 4 stages for 48 dB). With Q at 0.7071, attenuation at the cutoff frequency is -6 dB at 24 dB, -9 dB at 36 dB, and -12 dB at 48 dB (24 dB equals LR4, 48 dB equals two LR4 stages in series). In VST3, enabling `bw_slope` switches to a Butterworth alignment (-3 dB).
- **TPT SVF DSP with decramping**: Uses Zavalishin's trapezoidal State Variable Filter topology. Q is decramped near Nyquist with `sin(ω0)/ω0`. Parameter smoothing is about 5 ms. Latency is 0 samples in the JSFX version and a fixed 32 samples in the VST3 version (compensation for the Character 2x oversampling, in all modes). By default, decramping applies to Bell, Shelf, Notch, Band Pass, and All Pass, and not to HPF and LPF. In VST3, enabling `decramp_hplp` applies decramping to HPF and LPF as well.
- **Output safety clamp**: When the EQ is enabled, the output is clamped to ±4.0 (about +12 dBFS).
- **Per-band dynamic EQ**: Threshold, Range, Attack, Release, internal / external sidechain (channels 3/4), and sidechain pre-filters (in VST3: `Full`, `Sub <120Hz`, `Low <250Hz`, `Mid 250Hz-4k`, `High >4kHz`, `De-Ess >6kHz`).
- **Stereo / M-S processing**: Each band routes to `Stereo`, `Mid`, `Side`, `Left`, or `Right`.
- **Real-time analyzer and metering**: Pre/post FFT spectrum with cut/boost delta fills, `FRZ` (Freeze), tilt selection (`+4.5 dB`, `+3.0 dB`, `0 dB`), envelope scope, and `L/R` / `dM/dS` meters. The VST3 FFT analyzer defaults to 4096 points (`fft_size`: `2048 / 4096 / 8192`; `spec_mode`: `Mid / Side / L / R`); JSFX uses 2048 points.
- **Display range** (VST3): Switch the graph display range between `±18 dB`, `±12 dB`, and `±30 dB` (the `±18` button in the header). Display only; the audio path and the band gain range (±18 dB) are unaffected.
- **Piano roll display** (VST3): Show a piano keyboard along the bottom of the graph (the `KEYS` button in the header). The keys follow the 20 Hz to 20 kHz log frequency axis and label the C notes.
- **Spectrum Grab** (VST3): `Alt` + double-click on empty graph area snaps the frequency to the strongest pre-EQ spectrum peak within +/-1 octave of the cursor and enables a Bell band at 0 dB gain. With a silent spectrum, the cursor frequency is used.
- **Global controls**: Output Gain, Gain Scale, Auto Gain, Bypass, Character Mode (`CLN` / `SBT` / `WRM` in VST3), A/B Compare (VST3), and 13 factory presets.
- **Auto Gain**: Evaluates 24 logarithmically spaced points from 80 Hz to 10 kHz. HP/LP bands are excluded from the evaluation. Compensation is limited to ±12 dB. By default only static gain is evaluated; enabling `auto_gain_dyn` in VST3 includes live dynamic EQ gain reduction.
- **UI**: Uses the Audiowide and Share Tech Mono fonts. Colors use a fixed Light / Orange palette. There is no theme switch.

## Glossary

- **Parametric EQ**: An equalizer that adjusts a band by frequency, gain, and Q.
- **Dynamic EQ**: An equalizer whose gain changes with the level of the input signal. It changes gain only for signals above a threshold.
- **SVF**: State Variable Filter. A filter structure that produces low-pass, high-pass, band-pass, and notch outputs from one structure.
- **TPT**: Topology-Preserving Transform. A design method that converts an analog circuit to a digital filter while keeping the circuit structure.
- **Decramping**: A correction that keeps Q from rising too much near the Nyquist frequency.
- **Sidechain**: A signal, separate from the signal being processed, that triggers the processing. An external sidechain uses the signal sent to channels 3/4.
- **M-S**: Mid/Side processing. The signal is split into Mid (sum of left and right) and Side (difference of left and right) and processed separately.
- **Auto Gain**: A function that adjusts output gain automatically to compensate for volume changes caused by the EQ.
- **A/B compare**: A function that switches between two setting slots, A and B, to compare them. Switching does not send automation notifications to the host. The inactive slot and the active slot are saved together with the project and restored on reload (state format version 2; version 1 states load with an empty inactive slot).
- **Tilt**: A setting that corrects the slope of the spectrum display. It sets how much the display is lowered as frequency rises.
- **Freeze (FRZ)**: A function that stops spectrum display updates and keeps the current display.

## Usage

### JSFX installation

1. Copy `JSFX/SD-EQ.jsfx` into your REAPER `Effects` folder (for example `%APPDATA%\REAPER\Effects\SD-Series\SD-EQ.jsfx` on Windows).
2. To use the factory presets, open `SD-EQ` in REAPER, click the `+` button next to the preset dropdown, select **Import preset library (.rpl)...**, and load `JSFX/SD-EQ.jsfx.rpl`.
3. To use an external sidechain, route another track's send to channels `3/4` on the track running `SD-EQ`.

### VST3 installation

Installer (recommended):

1. Download `SD-EQ-<version>-win64-setup.exe` from the Releases page and run it.
2. `SD-EQ.vst3` is placed in `C:\Program Files\Common Files\VST3\SD-Audio\`. If Windows SmartScreen shows a warning, select "More info" and then "Run anyway".
3. Restart the DAW and load `SD-EQ` from the plugin list. To uninstall, use "Apps" in the Windows Settings.

The installer automatically removes the legacy manual location `C:\Program Files\Common Files\VST3\SD-EQ.vst3` (the install location moves to the `SD-Audio` subfolder). To keep a manually placed older version, move it elsewhere before running the installer.

ZIP (manual placement):

1. Download `SD-EQ-Windows-x64.zip` from the Releases page.
2. Copy `SD-EQ.vst3` from the zip to `C:\Program Files\Common Files\VST3\` (or the `SD-Audio\` subfolder).
3. Restart the DAW and load `SD-EQ` from the plugin list.

### Screen operations

- Double-click an empty area on the graph to activate the next unused band as a `BELL` filter. If no unused band exists, a new band is added instead (up to the limit).
- Use the `+` / `-` buttons after the band buttons to add a band or remove the selected band.
- Right-click a graph node, a `B1–B24` (JSFX: `B1–B20`) button, or a `MODE` button to switch stereo / M-S mode, filter type, or slope.
- Turn the mouse wheel on a graph node to adjust `Q`.
- Drag a knob or use the mouse wheel on it to change its value. Double-click a knob to return it to its initial value. In the VST3 version, Alt+click or Shift+double-click opens direct numeric input (a trailing `k` multiplies the value by 1000). In the JSFX version, click the value label below a knob to type a number directly.
- The `A` / `B` button in the header switches between setting slots A and B. Switching does not send automation notifications to the host. Right-click the button to show a menu that copies the current slot's settings to the other slot.

## Parameters

In parameter IDs, `bN` is the band number (`1 〜 24` in VST3, `1 〜 20` in JSFX). `type`, `stereo`, and `slope` options are specified by number.

### Per-band parameters (same for each band)

| Parameter ID | Display name | Range / options | Default | Description |
| :--- | :--- | :--- | :--- | :--- |
| `bN_freq` | Band N Freq | `20 〜 20000 Hz` | Bands 1-12: 30, 60, 120, 250, 500, 1000, 2000, 3500, 5000, 8000, 12000, 16000 Hz. Bands 13-24: 1000 Hz | Band center frequency |
| `bN_gain` | Band N Gain | `±18.0 dB` | `0.0 dB` | Band gain |
| `bN_q` | Band N Q | `0.20 〜 12.0` | `0.71` | Band Q (the reciprocal of bandwidth) |
| `bN_type` | Band N Type | `0=BELL, 1=LSHF, 2=HSHF, 3=HPF, 4=LPF, 5=NTCH, 6=BPF, 7=APF` | Band 1: LSHF, band 12: HSHF, others: BELL | Filter type |
| `bN_stereo` | Band N Stereo | `0=Stereo, 1=Mid, 2=Side, 3=Left, 4=Right` | `Stereo` | Channels the band processes |
| `bN_active` | Band N Active | `On` / `Off` | Bands 1-6: on, bands 7-12: off, bands 13-24: on | Band enabled / disabled |
| `bN_slope` | Band N Slope | VST3: `0=6, 1=12, 2=24, 3=48, 4=18, 5=36 dB/oct`. JSFX: `0=6, 1=12, 2=24, 3=48 dB/oct` | `12 dB/oct` | HPF / LPF slope (all 6 options) and BPF slope (effective `12 / 24 / 48 dB/oct`). Not used for Bell, Shelf, Notch, or APF |
| `bN_dyn_rng` | Band N Dyn Range | `±18.0 dB` | `0.0 dB` | Maximum gain change of dynamic EQ |
| `bN_dyn_thr` | Band N Dyn Thresh | `-48.0 〜 0.0 dB` | `-18.0 dB` | Threshold at which dynamic EQ starts |
| `bN_dyn_atk` | Band N Dyn Attack | `1.0 〜 100.0 ms` | `10.0 ms` | Dynamic EQ attack time |
| `bN_dyn_rel` | Band N Dyn Release | `10.0 〜 1000.0 ms` | `80.0 ms` | Dynamic EQ release time |
| `bN_ext_sc` | Band N Ext SC | `Off` = internal, `On` = external (channels 3/4) | `Off` | Detection signal for dynamic EQ |
| `bN_sc_flt` | Band N SC Filter | `0=Full, 1=Sub <120Hz, 2=Low <250Hz, 3=Mid 250Hz-4k, 4=High >4kHz, 5=De-Ess >6kHz` | `Full` | Pre-filter for the sidechain detection signal (VST3 only) |
| `bN_dyn_knee` | Band N Dyn Knee | `0.0 to 12.0 dB` | `0.0 dB` | Soft-knee width for dynamic EQ (VST3 only) |
| `bN_dyn_ratio` | Band N Dyn Ratio | `1.0 to 20.0` | `1.0` | Dynamic EQ ratio (VST3 only) |
| `bN_dyn_rms` | Band N Dyn RMS Detect | `On` / `Off` | `Off` | Switches dynamic EQ detection to RMS (VST3 only) |
| `bN_dyn_cut` | Band N Dyn Cut Depth | `0.00 to 4.00` | `0.00` | Dynamic cutoff excursion depth for HPF / LPF (VST3 only) |
| `bN_sc_hp` | Band N SC HP Freq | `0 to 20000 Hz` | `0 Hz` | Per-band sidechain HPF frequency (0 disables, VST3 only) |
| `bN_sc_lp` | Band N SC LP Freq | `0 to 20000 Hz` | `0 Hz` | Per-band sidechain LPF frequency (0 disables, VST3 only) |

### Global parameters

| Parameter ID | Display name | Range / options | Default | Description |
| :--- | :--- | :--- | :--- | :--- |
| `out_gain` | Output Gain | `±24.0 dB` | `0.0 dB` | Output gain |
| `scale` | Gain Scale | `50 〜 200 %` | `100 %` | Multiplier applied to all band gains |
| `bypass` | Bypass | `On` / `Off` | `Off` | Bypass for the whole plugin |
| `band_solo` | Band Solo | `On` / `Off` | `Off` | Solo that plays only the selected band |
| `auto_gain` | Auto Gain | `On` / `Off` | `Off` | Automatic compensation for EQ volume changes |
| `char_mode` | Character Mode | `0=CLN, 1=SBT, 2=WRM` | `CLN` | Character mode for tone (VST3 only; when `SBT` / `WRM`, internal EQ processing continues while bypassed to keep filter history seamless) |
| `num_bands` | Number of Bands | `1 〜 24` (`1 〜 20` in JSFX) | `6` | Number of bands processed |
| `bw_slope` | Butterworth Slope | `On` / `Off` | `Off` | Enables Butterworth (-3 dB) HPF / LPF slopes (VST3 only) |
| `decramp_hplp` | HP/LP Decramp | `On` / `Off` | `Off` | Applies Q decramping to HPF / LPF (VST3 only) |
| `char_drive` | Character Drive | `0.00 to 2.00` | `1.00` | Drive amount for the Character stage (VST3 only) |
| `char_mix` | Character Mix | `0 to 100 %` | `100 %` | Wet mix of the Character stage (VST3 only) |
| `char_pos` | Character Position | `0=Post-EQ, 1=Pre-EQ` | `Post-EQ` | Insertion point of the Character stage (VST3 only) |
| `wet_dry` | Wet/Dry Mix | `0 to 100 %` | `100 %` | Overall EQ Wet / Dry mix (VST3 only) |
| `sc_listen` | SC Listen | `On` / `Off` | `Off` | Auditions the sidechain detection signal (VST3 only) |
| `sc_listen_band` | SC Listen Band | `0 to 23` (displayed `Band 1 to 24`) | `0` (`Band 1`) | Band monitored by `sc_listen` (VST3 only) |
| `delta_listen` | Delta Listen | `On` / `Off` | `Off` | Auditions the difference signal (`wet - dry`, VST3 only) |
| `auto_gain_dyn` | Auto Gain Dynamic GR | `On` / `Off` | `Off` | Includes live dynamic EQ GR in `auto_gain` (VST3 only) |
| `fft_size` | FFT Size | `0=2048, 1=4096, 2=8192` | `4096` | Spectrum analyzer FFT size (VST3 only) |
| `spec_mode` | Spectrum Mode | `0=Mid, 1=Side, 2=L, 3=R` | `Mid` | Spectrum analyzer channel mode (VST3 only) |

## Factory Presets

The 13 factory presets. In the JSFX version, import the preset library (`JSFX/SD-EQ.jsfx.rpl`); in the VST3 version, select them as built-in programs in the editor preset box.

| No. | Name |
| :--- | :--- |
| 01 | INIT (FLAT) |
| 02 | VOCAL CLEAN |
| 03 | VOCAL DE-ESS |
| 04 | KICK PUNCH |
| 05 | KICK TIGHT |
| 06 | SNARE CRACK |
| 07 | BASS SOLID |
| 08 | BASS DYN SUB |
| 09 | A.GUITAR AIR |
| 10 | E.GUITAR FIT |
| 11 | PIANO CLEAR |
| 12 | DRUM BUS GLUE |
| 13 | MASTER TIGHT |

## Installation and Build

### VST3 build (Windows / Visual Studio 2022)

Requirements:

- CMake 3.22 or later
- Visual Studio 2022 (with the C++ desktop development workload) or Build Tools for Visual Studio 2022
- Git (to fetch JUCE 8)

Steps:

```powershell
cd VST3-Source
git clone --depth 1 https://github.com/juce-framework/JUCE.git JUCE
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release -- /nr:false /m:1
```

When `COPY_PLUGIN_AFTER_BUILD` is enabled (the default), the built `SD-EQ.vst3` is copied to `C:\Program Files\Common Files\VST3\` automatically. Build artifacts are created under `build/SD_EQ_artefacts/Release/VST3/`.

### JSFX use

No build is needed. Copy `JSFX/SD-EQ.jsfx` to the REAPER `Effects` folder. See "JSFX installation" under Usage.

### Tests

There is a unit test for the DSP (`SVFEQEngine.h`). Configure CMake with `-DSD_EQ_BUILD_TESTS=ON` to build the `SD_EQ_DspTest` target and run it with `ctest`. It checks that coefficients return to the static gain when Dynamic EQ Dyn Range goes back to 0, the 6-48 dB/oct slope responses, and the magnitude values Auto Gain is computed from.

## Notes on Specifications

### JSFX and VST3 differences

| Item | JSFX | VST3 |
| :--- | :--- | :--- |
| Maximum bands | 20 | 24 |
| HPF / LPF slopes | 6 / 12 / 24 / 48 dB/oct | 6 / 12 / 18 / 24 / 36 / 48 dB/oct |
| Sidechain pre-filter | No | `Full`, `Sub <120Hz`, `Low <250Hz`, `Mid 250Hz-4k`, `High >4kHz`, `De-Ess >6kHz` |
| Character Mode | No | `CLN` / `SBT` / `WRM` |
| A/B compare | No | Yes |
| Latency | 0 samples | Fixed 32 samples |
| Factory presets | Import the `.rpl` library | Built-in programs (select in the editor preset box) |
| Parameter count | 246 sliders | 319 parameters |

### Directory Structure

```text
SD-EQ/
├── JSFX/
│   ├── SD-EQ.jsfx          # REAPER JSFX plugin
│   └── SD-EQ.jsfx.rpl      # REAPER preset library (13 factory presets)
├── VST3-Source/
│   ├── CMakeLists.txt      # CMake configuration (VST3 target)
│   ├── Source/             # C++20 DSP and JUCE UI source files
│   ├── Tests/              # DSP unit test (SD_EQ_DspTest)
│   ├── Resources/Fonts/    # Bundled fonts (SIL OFL 1.1: Audiowide, Share Tech Mono)
│   └── README.md           # Guide to the VST3 source
├── installer/
│   └── SD-EQ.iss           # Windows installer (Inno Setup 6)
├── .github/workflows/
│   └── build.yml           # Windows/Linux build, ASan/UBSan, pluginval, and Release workflow
├── LICENSE                 # MIT License
├── LICENSE-AGPLv3.txt       # Full text of the AGPLv3 terms that apply to the binary built with JUCE 8
├── README.md               # This file (Japanese)
└── README.en.md            # English README
```

## Notes

- This plugin was created with the support of generative AI. Support for environment-specific issues and feature requests may not be available. Pull requests for bug fixes are welcome.
- The author is not responsible for any damage or problems arising from the use of this software.
- Manufacturer code change: the VST3 manufacturer code changed from `SDsr` to `SgDr` (shared across the SD-Audio series). Existing projects that used the old version need the DAW to re-recognize the plugin. The moduleinfo Vendor `SD-Audio` is unchanged.
- 36 dB/oct change: the HPF/LPF 36 dB/oct slope changed from 2 SVF stages + 1 pole (5th order, asymptotic 30 dB/oct) to 3 SVF stages (true 6th order, 36 dB/oct). Attenuation at the cutoff frequency is -9.03 dB (with Q at 0.7071). Settings that used 36 dB/oct in the old version sound different away from the cutoff. The BPF 36 dB/oct stays 2 stages.

## License

- **Source code**: [MIT License](LICENSE) (Copyright (c) 2026 🈂️行).
- **VST3 binary**: The VST3 binary built with JUCE 8 is subject to the [GNU Affero General Public License v3.0](LICENSE-AGPLv3.txt). JUCE 8 is offered under AGPLv3 or a commercial license; this plugin is distributed under AGPLv3. See also the [JUCE licence terms](https://juce.com/juce-8-licence/). Source code is public at https://github.com/SagyouDarui900/SD-EQ.
- **Bundled fonts**: `Audiowide` and `Share Tech Mono` are distributed under the **SIL Open Font License 1.1** (see `Audiowide-OFL.txt` and `ShareTechMono-OFL.txt` in `VST3-Source/Resources/Fonts/`).
- Note that the licensing notes here are a wording cleanup, not legal advice. Consult a specialist when a licensing decision is needed.
