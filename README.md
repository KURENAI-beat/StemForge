# StemForge

**macOS (Apple Silicon)** および **Windows 10/11 (x64)** 対応の DAW 向け AI ステム分離プラグイン（**VST3 / AU / Standalone**）です。
Studio One・GarageBand・Logic Pro・Ableton Live・Cubase・Reaper・FL Studio 等で音源をドロップ・試聴し、必要なパート（ボーカル・ドラム・ベース・ギター・ピアノ・その他・伴奏）を選んで高精度に分離できます。

## 特徴
- **プラグイン内で完結する初回セットアップ ＆ モデル管理**:
  - 初回起動時に「エンジンをセットアップ」を押すだけで、Python 3.10 仮想環境と AI 分離ライブラリを自動構築（進捗バー表示付き）。
  - Windows 版では **NVIDIA GPU（CUDA）の自動検出・高速化** と **`ffmpeg.exe` の自動取得** にも対応（Python や ffmpeg の事前インストール不要）。
  - 「モデル管理」画面から各 AI モデルのダウンロード（進捗バー付き）・削除が可能。
- **プラグイン内自動アップデート**:
  - GitHub Releases に新バージョンが公開されると画面右上に **`更新あり ●`** が表示され、ワンクリックで最新版へ更新できます（ダウンロード済みの AI モデルや仮想環境はそのまま保持）。
- **高精度 AI モデル対応（macOS MPS / Windows CUDA & CPU）**:
  - `BS-RoFormer SW`（6ステム分離・標準）
  - `BS-RoFormer ViperX 1297`（ボーカル／伴奏 2ステム高音質）
  - `BS-RoFormer Resurrection` + `BS-RoFormer 1053` + `SW`（3段階分離）
  - `Demucs v4 Fine-tuned`（4ステム分離）
- **Studio One 自動連携**: Studio One 上ではソングの音声フォルダ（`Media/StemForge`）へ自動保存。その他の DAW では共通フォルダへ自動保存され、そのまま DAW トラックへドラッグ＆ドロップ可能。

---

## インストール方法（ビルド済み版・おすすめ）

### Windows 10 / 11 (64-bit)
1. [Releases](https://github.com/KURENAI-beat/StemForge/releases) から最新の **`StemForge-v1.2.0-Windows-x64.zip`** をダウンロードして展開します。
2. お使いの環境に合わせて配置します：
   - **VST3 対応 DAW（Studio One / Cubase / Ableton Live / FL Studio / Reaper 等）**:
     `StemForge.vst3` フォルダごと以下のいずれかへコピーします：
     - `C:\Program Files\Common Files\VST3\`（標準）
     - または `%LOCALAPPDATA%\Programs\Common\VST3\`（管理者権限不要）
   - **DAW なしで使う場合（Standalone）**:
     `Standalone` フォルダ内の `StemForge.exe` を起動します（隣の `engine` フォルダと一緒に置いてください）。
3. DAW（または `StemForge.exe`）を開き、初回画面の **「エンジンをセットアップ」** をクリックします（Python・AIライブラリ・`ffmpeg` がすべて自動構築されます）。
4. 完了後、**「AI分離モデル」** から使いたいモデル（まずは一番上の `BS-RoFormer SW`）をダウンロードして利用開始！

> Windows のデータ保存先：`%APPDATA%\StemForge\engine\`（環境変数 `STEMFORGE_HOME` で変更可能）

---

### macOS 14+ (Apple Silicon)
1. [Releases](https://github.com/KURENAI-beat/StemForge/releases) から最新の **`StemForge-v1.2.0-macOS-arm64.zip`** をダウンロードして展開します。
2. お使いの DAW に合わせてプラグインをコピーします：
   - **Studio One / Ableton Live / Cubase / Reaper 等（VST3）**:
     `StemForge.vst3` → `~/Library/Audio/Plug-Ins/VST3/`
   - **GarageBand / Logic Pro（AU）**:
     `StemForge.component` → `~/Library/Audio/Plug-Ins/Components/`
   - **DAW なしで使う場合（Standalone）**:
     `StemForge.app` をそのまま起動
   （※初回起動時に macOS の警告が出る場合は、システム設定 → プライバシーとセキュリティから許可してください）
3. 音声デコード用に `ffmpeg` が未導入の場合は `brew install ffmpeg` を実行します。
4. DAW で **StemForge** を開き、初回画面の **「エンジンをセットアップ」** → 完了後にモデルをダウンロードして利用開始！

> macOS のデータ保存先：`~/Library/Application Support/StemForge/engine/`（環境変数 `STEMFORGE_HOME` で変更可能）

---

## ソースからのビルド方法（開発者向け）

### Windows (PowerShell / Visual Studio 2022 + CMake)
```powershell
git clone https://github.com/KURENAI-beat/StemForge.git
git clone --depth 1 --branch 8.0.12 https://github.com/juce-framework/JUCE.git JUCE

cmake -S StemForge/source -B build -A x64 -DJUCE_PATH="$PWD/JUCE"
cmake --build build --config Release --target StemForge_VST3 StemForge_Standalone --parallel 4
```

### macOS (Apple Silicon / Xcode Command Line Tools + CMake)
```bash
git clone https://github.com/KURENAI-beat/StemForge.git
git clone --depth 1 --branch 8.0.12 https://github.com/juce-framework/JUCE.git JUCE

cmake -S StemForge/source -B build -DJUCE_PATH="$(pwd)/JUCE" -DCMAKE_BUILD_TYPE=Release
cmake --build build --target StemForge_VST3 StemForge_AU StemForge_Standalone -j 6
codesign --force --deep --sign - build/StemForge_artefacts/Release/VST3/StemForge.vst3
codesign --force --deep --sign - build/StemForge_artefacts/Release/AU/StemForge.component
```
