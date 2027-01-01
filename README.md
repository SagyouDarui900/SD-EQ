# SD-EQ

[日本語](README.md) | [English](README.en.md)

SD-EQ は、REAPER 用 JSFX と VST3 の両方で動作するパラメトリック・ダイナミックイコライザーです。バンドは必要に応じて追加します。初期バンド数は 6、JSFX は最大 20 バンド、VST3 は最大 24 バンドです。

- **フォーマット**: JSFX、VST3
- **対応 OS**: Windows（VST3 のビルドと配布バイナリ）、REAPER が動作する環境（JSFX）
- **フレームワーク**: JUCE 8（VST3）、C++20
- **バージョン**: 1.3.0
- **ライセンス**: MIT License（本体ソースコード）。JUCE 8 でビルドした VST3 バイナリには AGPLv3 の条件が適用されます（「ライセンス」を参照）。

## 主な機能

- **バンド数の変更**: 初期 6 バンド。JSFX は最大 20 バンド、VST3 は最大 24 バンドです。JSFX の上限は、REAPER の 256 スライダー制限によります。20 バンド × 12 スライダー + バンド数スライダー 1 個 + グローバル 5 個 + UI 2 個（表示レンジ、ピアノロール）= 248 スライダーです。VST3 は 475 パラメータです（24 バンド × 13 + 24 バンド × 6 + グローバル 6 個 + バンド数 1 個 + 機能グローバル 12 個）。
- **8 種類のフィルタタイプ**: `BELL`、`LSHF`（ローシェルフ）、`HSHF`（ハイシェルフ）、`HPF`（ハイパス）、`LPF`（ローパス）、`NTCH`（ノッチ）、`BPF`（バンドパス）、`APF`（オールパス）。
- **スロープの選択**: HPF と LPF のスロープは、JSFX が `6 / 12 / 24 / 48 dB/oct`、VST3 が `6 / 12 / 18 / 24 / 36 / 48 dB/oct` です。
- **スロープのカスケードとバターワース選択**: 既定では 24 dB、36 dB、48 dB のスロープは同じ Q の段を繰り返します（24 dB は 2 段、36 dB は 3 段、48 dB は 4 段）。Q が 0.7071 のとき、カットオフ周波数での減衰は 24 dB で −6 dB、36 dB で −9 dB、48 dB で −12 dB です（24 dB は LR4 相当、48 dB は 8 次相当）。VST3 では `bw_slope` をオンにすると Butterworth 特性（−3 dB）へ切り替えられます。
- **TPT SVF DSP とデクランピング**: Zavalishin の台形型ステート・バリアブル・フィルタ（SVF）を使います。ナイキスト周波数付近では `sin(ω0)/ω0` による Q のデクランピングを行います。パラメータの平滑化は約 5 ms です。レイテンシは JSFX 版が 0 サンプル、VST3 版が固定 32 サンプルです（Character の 2x オーバーサンプリング補償のため、全モード共通）。既定ではデクランピングは Bell、Shelf、Notch、Band Pass、All Pass に適用し、HPF と LPF には適用しません。VST3 では `decramp_hplp` をオンにすると HPF と LPF にもデクランピングを適用できます。
- **出力の安全クランプ**: EQ が有効な場合、出力は ±4.0（約 +12 dBFS）にクランプします。
- **バンドごとのダイナミック EQ**: しきい値、レンジ、アタック、リリース、内部サイドチェイン / 外部サイドチェイン（チャンネル 3/4）、サイドチェイン・プリフィルタ（VST3 では `Full`、`Sub <120Hz`、`Low <250Hz`、`Mid 250Hz-4k`、`High >4kHz`、`De-Ess >6kHz`）を設定できます。
- **ステレオ / M-S 処理**: バンドごとに `Stereo`、`Mid`、`Side`、`Left`、`Right` のルーティングを選べます。
- **リアルタイムアナライザとメーター**: プリ / ポスト FFT スペクトラム（カット / ブーストの差分表示）、`FRZ`（フリーズ）、チルト選択（`+4.5 dB`、`+3.0 dB`、`0 dB`）、エンベロープスコープ、`L/R` / `dM/dS` メーターを備えます。FFT アナライザは VST3 が既定 `4096` 点（`fft_size` で `2048 / 4096 / 8192` 切替可、表示対象は `spec_mode` で `Mid / Side / L / R` 切替可）、JSFX は `2048` 点です。
- **表示レンジ切替**: グラフの表示レンジを `±18 dB`、`±12 dB`、`±30 dB` で切り替えます（VST3 はヘッダーの `±18` ボタン、JSFX はヘッダーの `±18` ピルまたはスライダー 247）。表示だけの変更で、音声処理とバンドのゲイン範囲（±18 dB）には影響しません。
- **ピアノロール表示**: グラフ下部にピアノ鍵盤を表示します（VST3 はヘッダーの `KEYS` ボタン、JSFX はヘッダーの `KEYS` ピルまたはスライダー 248）。鍵盤は 20 Hz から 20 kHz の対数周波数軸に沿い、C の音名を表示します。
- **Spectrum Grab**: グラフの空き部分を `Alt` + ダブルクリックすると、カーソル付近 ±1 オクターブで最も強いプリ EQ スペクトラムのピークに周波数を合わせ、ゲイン 0 dB の Bell バンドを有効化します。スペクトラムが無音の場合はカーソルの周波数を使います。
- **グローバル制御**: Output Gain、Gain Scale、Auto Gain、Bypass、Character Mode（VST3 では `CLN` / `SBT` / `WRM`）、A/B 比較（VST3）、13 個のファクトリープリセット。
- **Auto Gain**: 80 Hz から 10 kHz までの対数間隔 24 点で評価します。HP/LP バンドは評価から除外します。補償は ±12 dB に制限します。既定では静的なゲインだけを評価し、VST3 の `auto_gain_dyn` をオンにするとダイナミック EQ のライブ GR も補償に含めます。
- **UI**: Audiowide と Share Tech Mono のフォントを使います。配色は Light / Orange 固定パレットです。テーマ切替はありません。

## 用語説明

- **パラメトリック EQ**: 周波数、ゲイン、Q を指定して帯域を調整するイコライザーです。
- **ダイナミック EQ**: 入力信号のレベルに応じてゲインが変わるイコライザーです。しきい値を超えた信号に対してだけゲインを変えます。
- **SVF**: ステート・バリアブル・フィルタ。ローパス、ハイパス、バンドパス、ノッチの出力を 1 つの構造から得るフィルタです。
- **TPT**: トポロジー保存変換（Topology-Preserving Transform）。アナログ回路の構造を保ったままデジタルフィルタへ変換する設計方法です。
- **デクランピング**: ナイキスト周波数付近で Q が上がりすぎないよう、Q を補正する処理です。
- **サイドチェイン**: 処理のトリガーにする、処理対象とは別の信号です。外部サイドチェインではチャンネル 3/4 に送られた信号を使います。
- **M-S**: Mid（左右の和）と Side（左右の差）に分けて処理する方式です。
- **Auto Gain**: EQ による音量変化を補償するため、出力ゲインを自動で調整する機能です。
- **A/B 比較**: 2 つの設定スロット A と B を切り替えて比較する機能です。切り替えはホストへのオートメーション通知を行いません。非アクティブ側のスロットとアクティブなスロットはプロジェクト保存時に一緒に保存され、再読込で復元されます（保存形式バージョン 2。バージョン 1 の保存データは非アクティブ側が空の状態で読み込まれます）。2 つのスロットの内容の差分件数は常時表示されず、`A` / `B` ボタンのツールチップと右クリックメニューで確認できます。現在アクティブなスロットは `A` / `B` ボタンの文字でのみ分かります。
- **チルト**: スペクトラム表示の傾きを補正する設定です。周波数が上がるにつれて表示を下げる量を決めます。
- **フリーズ（FRZ）**: スペクトラム表示の更新を止めて、現在の表示を保持する機能です。

## 操作方法

### JSFX のインストール

1. `JSFX/SD-EQ.jsfx` を REAPER の `Effects` フォルダへコピーします（Windows では `%APPDATA%\REAPER\Effects\SD-Series\SD-EQ.jsfx` など）。
2. ファクトリープリセットを使う場合は、REAPER で `SD-EQ` を開き、プリセットドロップダウン横の `+` ボタンをクリックして **Import preset library (.rpl)...** を選び、`JSFX/SD-EQ.jsfx.rpl` を読み込みます。
3. 外部サイドチェインを使う場合は、別トラックのセンドを、`SD-EQ` が動作するトラックのチャンネル `3/4` へ送ります。

### VST3 のインストール

インストーラー版（推奨）:

1. Releases ページから `SD-EQ-<バージョン>-win64-setup.exe` をダウンロードして実行します。
2. `SD-EQ.vst3` は `C:\Program Files\Common Files\VST3\SD-Audio\` へ配置されます。Windows SmartScreen の警告が表示された場合は、「詳細情報」を選んでから「実行」を選びます。
3. DAW を再起動し、プラグイン一覧から `SD-EQ` を読み込みます。アンインストールは Windows の「設定」の「アプリ」から行います。

インストーラーは、旧来の手動配置先 `C:\Program Files\Common Files\VST3\SD-EQ.vst3` を自動で削除します（配置先は `SD-Audio` サブフォルダへ移行します）。手動配置した旧バージョンを残す場合は、インストーラーを実行する前に別の場所へ移動してください。

ZIP 版（手動配置）:

1. Releases ページから `SD-EQ-Windows-x64.zip` をダウンロードします。
2. zip 内の `SD-EQ.vst3` を `C:\Program Files\Common Files\VST3\`（または `SD-Audio\` サブフォルダ）へコピーします。
3. DAW を再起動し、プラグイン一覧から `SD-EQ` を読み込みます。

### 画面操作

- グラフの空き領域をダブルクリックすると、次に使われていないバンドが `BELL` として有効になります。使われていないバンドがない場合は、新しいバンドを追加します（上限まで）。グラフの空き領域を `Alt` + ダブルクリックすると Spectrum Grab になります（カーソル付近の最も強いプリ EQ スペクトラムのピークに周波数を合わせ、ゲイン 0 dB の Bell バンドを有効化します）。
- ヘッダーの `±18` ピル／ボタンでグラフの表示レンジを `±18` → `±12` → `±30 dB` の順に切り替え、`KEYS` ピル／ボタンでグラフ下部のピアノロール表示を切り替えます（JSFX ではスライダー 247・248 でも切り替えられます）。
- バンドボタンの後にある `+` / `−` ボタンで、バンドの追加と選択中バンドの削除を行います。
- グラフのノード、`B1–B24`（JSFX は `B1–B20`）ボタン、`MODE` ボタンを右クリックすると、ステレオ / M-S モード、フィルタタイプ、スロープを切り替えます。
- グラフのノード上でマウスホイールを回すと、`Q` を調整します。
- ノブのドラッグとホイールで値を変更します。ノブをダブルクリックすると初期値に戻ります。VST3 版では Alt + クリック、または Shift + ダブルクリックで数値を直接入力します（末尾に `k` を付けると 1000 倍として扱います）。JSFX 版ではノブの下の数値ラベルをクリックすると数値を直接入力できます。
- ヘッダーの `A` / `B` ボタンで、設定スロット A と B を切り替えます（VST3 のみ）。切り替えはホストへのオートメーション通知を行いません。ボタンを右クリックすると、現在のスロットの設定をもう一方のスロットへコピーするメニューを表示します。2 つのスロットの内容の差分件数は常時表示されず、ボタンのツールチップと右クリックメニューで確認できます。現在アクティブなスロットはボタンの文字（`A` / `B`）でのみ分かります。

## パラメータ一覧

パラメータ ID の `bN` はバンド番号（VST3 は 1〜24、JSFX は 1〜20）です。`type`、`stereo`、`slope` の選択肢は番号で指定します。

### パラメータの整理（DAW のオートメーション一覧）

VST3 は 475 パラメータを DAW へ公開します。内訳は、バンドパラメータ 13 個 × 24 バンド = 312 個、ダイナミック EQ・SC 関連のバンドパラメータ 6 個 × 24 バンド = 144 個、グローバルパラメータ 6 個、バンド数（`num_bands`）1 個、機能グローバルパラメータ 12 個（`bw_slope`、`decramp_hplp`、`char_drive`、`char_mix`、`char_pos`、`wet_dry`、`sc_listen`、`sc_listen_band`、`delta_listen`、`auto_gain_dyn`、`fft_size`、`spec_mode`）です。パラメータ ID はバンド番号ごとの接頭辞で整理されています。バンド N のパラメータ ID はすべて `bN_` で始まります（`b1_freq`、`b1_gain`、`b1_q`、`b1_type`、`b1_stereo`、`b1_active`、`b1_slope`、`b1_dyn_rng`、`b1_dyn_thr`、`b1_dyn_atk`、`b1_dyn_rel`、`b1_ext_sc`、`b1_sc_flt`、`b1_dyn_knee`、`b1_dyn_ratio`、`b1_dyn_rms`、`b1_dyn_cut`、`b1_sc_hp`、`b1_sc_lp`）。グローバルパラメータは `out_gain`、`scale`、`bypass`、`band_solo`、`auto_gain`、`char_mode` です。なお、JUCE のパラメータグループ（`AudioProcessorParameterGroup`）による正式なグループ化は使っていません。整理は ID の接頭辞によるものです。

初期バンド数が 6 でも、24 バンド分すべてが常時公開されます。`num_bands` より後ろの未使用バンドのパラメータも DAW のオートメーション一覧に表示されますが、音には影響しません。セッション互換性を保つため、未使用バンドのパラメータを非表示にする仕組みはありません。DAW のオートメーション一覧が長い場合は、パラメータ名の `bN_` の部分（バンド番号）で絞り込むと目的のバンドを探しやすくなります。音に影響するのはバンド 1 から `num_bands` までのパラメータだけです。

JSFX は 248 スライダーを公開します。内訳は、バンドパラメータ 12 個 × 20 バンド = 240 個、グローバル 5 個、バンド数 1 個、UI 2 個（表示レンジ、ピアノロール）です。JSFX のバンドパラメータは VST3 の `bN_sc_flt`（サイドチェイン・プリフィルタ）を除く 12 個です。

### バンドパラメータ（各バンド共通）

| パラメータ ID | 表示名 | 範囲 / 選択肢 | 初期値 | 説明 |
| :--- | :--- | :--- | :--- | :--- |
| `bN_freq` | Band N Freq | `20 〜 20000 Hz` | バンド 1〜12: 30、60、120、250、500、1000、2000、3500、5000、8000、12000、16000 Hz。バンド 13〜24: 1000 Hz | バンドの中心周波数 |
| `bN_gain` | Band N Gain | `±18.0 dB` | `0.0 dB` | バンドのゲイン |
| `bN_q` | Band N Q | `0.20 〜 12.0` | `0.71` | バンドの Q（帯域幅の逆数に相当する値） |
| `bN_type` | Band N Type | `0=BELL、1=LSHF、2=HSHF、3=HPF、4=LPF、5=NTCH、6=BPF、7=APF` | バンド 1: LSHF、バンド 12: HSHF、それ以外: BELL | フィルタタイプ |
| `bN_stereo` | Band N Stereo | `0=Stereo、1=Mid、2=Side、3=Left、4=Right` | `Stereo` | バンドの処理対象チャンネル |
| `bN_active` | Band N Active | `オン` / `オフ` | バンド 1〜6: オン、バンド 7〜12: オフ、バンド 13〜24: オン | バンドの有効 / 無効 |
| `bN_slope` | Band N Slope | VST3: `0=6、1=12、2=24、3=48、4=18、5=36 dB/oct`。JSFX: `0=6、1=12、2=24、3=48 dB/oct` | `12 dB/oct` | HPF / LPF のスロープ（全 6 種）、および BPF のスロープ（実効 `12 / 24 / 48 dB/oct`）。BELL、Shelf、Notch、APF では使いません |
| `bN_dyn_rng` | Band N Dyn Range | `±18.0 dB` | `0.0 dB` | ダイナミック EQ のゲイン変化量の上限 |
| `bN_dyn_thr` | Band N Dyn Thresh | `-48.0 〜 0.0 dB` | `-18.0 dB` | ダイナミック EQ が動作するしきい値 |
| `bN_dyn_atk` | Band N Dyn Attack | `1.0 〜 100.0 ms` | `10.0 ms` | ダイナミック EQ のアタック時間 |
| `bN_dyn_rel` | Band N Dyn Release | `10.0 〜 1000.0 ms` | `80.0 ms` | ダイナミック EQ のリリース時間 |
| `bN_ext_sc` | Band N Ext SC | `オフ` = 内部、`オン` = 外部（チャンネル 3/4） | `オフ` | ダイナミック EQ の検出信号の選択 |
| `bN_sc_flt` | Band N SC Filter | `0=Full、1=Sub <120Hz、2=Low <250Hz、3=Mid 250Hz-4k、4=High >4kHz、5=De-Ess >6kHz` | `Full` | サイドチェイン検出信号のプリフィルタ（VST3 のみ） |
| `bN_dyn_knee` | Band N Dyn Knee | `0.0 〜 12.0 dB` | `0.0 dB` | ダイナミック EQ のソフトニー幅（VST3 のみ） |
| `bN_dyn_ratio` | Band N Dyn Ratio | `1.0 〜 20.0` | `1.0` | ダイナミック EQ のレシオ（VST3 のみ） |
| `bN_dyn_rms` | Band N Dyn RMS Detect | `オン` / `オフ` | `オフ` | RMS 検出への切替（VST3 のみ） |
| `bN_dyn_cut` | Band N Dyn Cut Depth | `0.00 〜 4.00` | `0.00` | HPF / LPF の動的カットオフ移動量（VST3 のみ） |
| `bN_sc_hp` | Band N SC HP Freq | `0 〜 20000 Hz` | `0 Hz` | サイドチェイン用個別 HPF 周波数（0 で無効、VST3 のみ） |
| `bN_sc_lp` | Band N SC LP Freq | `0 〜 20000 Hz` | `0 Hz` | サイドチェイン用個別 LPF 周波数（0 で無効、VST3 のみ） |

### グローバルパラメータ

| パラメータ ID | 表示名 | 範囲 / 選択肢 | 初期値 | 説明 |
| :--- | :--- | :--- | :--- | :--- |
| `out_gain` | Output Gain | `±24.0 dB` | `0.0 dB` | 出力ゲイン |
| `scale` | Gain Scale | `50 〜 200 %` | `100 %` | 全バンドのゲインにかける倍率 |
| `bypass` | Bypass | `オン` / `オフ` | `オフ` | プラグイン全体のバイパス |
| `band_solo` | Band Solo | `オン` / `オフ` | `オフ` | 選択中バンドだけを聴くソロ |
| `auto_gain` | Auto Gain | `オン` / `オフ` | `オフ` | EQ による音量変化の自動補償 |
| `char_mode` | Character Mode | `0=CLN、1=SBT、2=WRM` | `CLN` | 音色のキャラクターモード（VST3 のみ。`SBT` / `WRM` のときはバイパス中も履歴維持のため内部処理・CPU 消費を継続します） |
| `num_bands` | Number of Bands | `1 〜 24`（JSFX は `1 〜 20`） | `6` | 処理するバンド数 |
| `bw_slope` | Butterworth Slope | `オン` / `オフ` | `オフ` | HPF / LPF の Butterworth スロープ（−3 dB）切替（VST3 のみ） |
| `decramp_hplp` | HP/LP Decramp | `オン` / `オフ` | `オフ` | HPF / LPF への Q デクランピング適用（VST3 のみ） |
| `char_drive` | Character Drive | `0.00 〜 2.00` | `1.00` | Character 飽和段のドライブ量（VST3 のみ） |
| `char_mix` | Character Mix | `0 〜 100 %` | `100 %` | Character 飽和段のウェット混合率（VST3 のみ） |
| `char_pos` | Character Position | `0=Post-EQ、1=Pre-EQ` | `Post-EQ` | Character 段の挿入位置（VST3 のみ） |
| `wet_dry` | Wet/Dry Mix | `0 〜 100 %` | `100 %` | EQ 全体の Wet / Dry 混合率（VST3 のみ） |
| `sc_listen` | SC Listen | `オン` / `オフ` | `オフ` | サイドチェイン検出信号の試聴（VST3 のみ） |
| `sc_listen_band` | SC Listen Band | `0 〜 23`（表示 `Band 1 〜 24`） | `0`（`Band 1`） | `sc_listen` で試聴する対象バンド（VST3 のみ） |
| `delta_listen` | Delta Listen | `オン` / `オフ` | `オフ` | 差分信号（`wet - dry`）の試聴（VST3 のみ） |
| `auto_gain_dyn` | Auto Gain Dynamic GR | `オン` / `オフ` | `オフ` | `auto_gain` にダイナミック EQ のライブ GR を含める（VST3 のみ） |
| `fft_size` | FFT Size | `0=2048、1=4096、2=8192` | `4096` | スペクトラムアナライザの FFT 点数（VST3 のみ） |
| `spec_mode` | Spectrum Mode | `0=Mid、1=Side、2=L、3=R` | `Mid` | スペクトラムアナライザの表示チャンネル（VST3 のみ） |

## プリセット一覧

13 個のファクトリープリセットです。JSFX 版ではプリセットライブラリ（`JSFX/SD-EQ.jsfx.rpl`）を読み込み、VST3 版では内蔵プログラムとしてエディタのプリセット欄で選択します。ファクトリープリセットはバンド 1〜12 のパラメータだけを定義し、グローバルパラメータ（旧来のものと機能グローバルの 12 個のどちらも）は変更しません。

| 番号 | 名前 |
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

## インストールとビルド

### VST3 のビルド（Windows / Visual Studio 2022）

必要環境:

- CMake 3.22 以降
- Visual Studio 2022（C++ デスクトップ開発ワークロードを含むもの）または Build Tools for Visual Studio 2022
- Git（JUCE 8 の取得に使います）

手順:

```powershell
cd VST3-Source
git clone --depth 1 https://github.com/juce-framework/JUCE.git JUCE
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release -- /nr:false /m:1
```

`COPY_PLUGIN_AFTER_BUILD` が有効な場合（既定で有効）、ビルドした `SD-EQ.vst3` は `C:\Program Files\Common Files\VST3\` へ自動でコピーします。ビルド成果物は `build/SD_EQ_artefacts/Release/VST3/` に作ります。

### JSFX の利用

ビルドは不要です。`JSFX/SD-EQ.jsfx` を REAPER の `Effects` フォルダへコピーするだけで使えます。手順は「操作方法」の「JSFX のインストール」を参照してください。

### テスト

DSP（`SVFEQEngine.h`）の単体テストがあります。CMake の設定時に `-DSD_EQ_BUILD_TESTS=ON` を付けると `SD_EQ_DspTest` ターゲットを作り、`ctest` で実行できます。Dynamic EQ の Dyn Range を 0 に戻した際の係数の復帰、6〜48 dB/oct スロープの周波数特性、Auto Gain の算出に使う評価値を確認します。

## 仕様上の補足

### JSFX 版と VST3 版の違い

| 項目 | JSFX 版 | VST3 版 |
| :--- | :--- | :--- |
| 最大バンド数 | 20 | 24 |
| HPF / LPF のスロープ | 6 / 12 / 24 / 48 dB/oct | 6 / 12 / 18 / 24 / 36 / 48 dB/oct |
| サイドチェイン・プリフィルタ | なし | `Full`、`Sub <120Hz`、`Low <250Hz`、`Mid 250Hz-4k`、`High >4kHz`、`De-Ess >6kHz` |
| Character Mode | なし | `CLN` / `SBT` / `WRM` |
| A/B 比較 | なし | あり |
| 表示レンジ切替 | あり（`±12` / `±18` / `±30 dB`、ヘッダーの `±18` ピルまたはスライダー 247） | あり（`±12` / `±18` / `±30 dB`、ヘッダーの `±18` ボタン） |
| ピアノロール表示 | あり（ヘッダーの `KEYS` ピルまたはスライダー 248） | あり（ヘッダーの `KEYS` ボタン） |
| Spectrum Grab | あり（グラフの空き領域を `Alt` + ダブルクリック） | あり（グラフの空き領域を `Alt` + ダブルクリック） |
| レイテンシ | 0 サンプル | 固定 32 サンプル |
| ファクトリープリセット | `.rpl` ライブラリを読み込む | 内蔵プログラム（エディタのプリセット欄で選択） |
| パラメータ数 | 248 スライダー | 475 パラメータ |

### ディレクトリ構成

```text
SD-EQ/
├── JSFX/
│   ├── SD-EQ.jsfx          # REAPER JSFX プラグイン
│   └── SD-EQ.jsfx.rpl      # REAPER プリセットライブラリ（13 個のファクトリープリセット）
├── VST3-Source/
│   ├── CMakeLists.txt      # CMake 設定（VST3 ターゲット）
│   ├── Source/             # C++20 DSP と JUCE UI のソースファイル
│   ├── Tests/              # DSP 単体テスト（SD_EQ_DspTest）
│   ├── Resources/Fonts/    # 添付フォント（SIL OFL 1.1: Audiowide、Share Tech Mono）
│   └── README.md           # VST3 ソースの案内
├── installer/
│   └── SD-EQ.iss           # Windows インストーラー（Inno Setup 6）
├── .github/workflows/
│   └── build.yml           # Windows / Linux ビルド、ASan・UBSan、pluginval、Release 作成のワークフロー
├── LICENSE                 # MIT License
├── LICENSE-AGPLv3.txt      # JUCE 8 でビルドしたバイナリに適用される AGPLv3 の全文
├── README.md               # このファイル（日本語）
└── README.en.md            # 英語版 README
```

## 注意事項

- 本プラグインは生成 AI のサポートを受けて作成されました。個別の環境依存の不具合や機能追加要望には対応できない場合があります。不具合修正等のプルリクエストは受け付けています。
- 本ソフトウェアの使用によって生じた損害や障害について、作成者は責任を負いません。
- メーカーコードの変更: VST3 のメーカーコードを `SDsr` から `SgDr` へ変更しました（SD-Audio シリーズ共通）。旧版を使っていた既存のプロジェクトでは、DAW がプラグインを再認識する必要があります。moduleinfo の Vendor `SD-Audio` は変わりません。
- 36 dB/oct の変更: HPF と LPF の 36 dB/oct を 2 段 SVF + 1 ポール（5 次、漸近 30 dB/oct）から 3 段 SVF（真の 6 次、36 dB/oct）へ変更しました。カットオフ周波数での減衰は −9.03 dB です（Q が 0.7071 のとき）。旧版で 36 dB/oct を使っていた設定は、カットオフから離れた帯域の音が変わります。BPF の 36 dB/oct は 2 段のままです。

## ライセンス

- **本体ソースコード**: [MIT License](LICENSE)（Copyright (c) 2026 🈂️行）です。
- **VST3 バイナリ**: JUCE 8 でビルドした VST3 バイナリには、[GNU Affero General Public License v3.0](LICENSE-AGPLv3.txt) の条件が適用されます。JUCE 8 は AGPLv3 / 商用ライセンスの二択で、本プラグインは AGPLv3 のまま配布します。JUCE のライセンス条項は [JUCE ライセンス条項](https://juce.com/juce-8-licence/) も参照してください。ソースコードは https://github.com/SagyouDarui900/SD-EQ で公開しています。
- **添付フォント**: `Audiowide` と `Share Tech Mono` は、**SIL Open Font License 1.1** の条件で配布します（`VST3-Source/Resources/Fonts/` 内の `Audiowide-OFL.txt`、`ShareTechMono-OFL.txt` を参照）。
- なお、ここでのライセンス表記は文言の整理であり、法的助言ではありません。ライセンスの判断が必要な場合は専門家に確認してください。
