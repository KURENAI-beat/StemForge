# StemForge

Studio One / GarageBand / Logic Pro / その他 macOS (Apple Silicon) 向け DAW で使える AI ステム分離プラグイン（**VST3 / AU / Standalone**）です。
DAW 上で音源をドロップ・試聴し、必要なパート（ボーカル・ドラム・ベース・ギター・ピアノ・その他・伴奏）を選んで高精度に分離できます。

## 特徴
- **VST 内で完結するセットアップ＆モデル管理**: 初回起動時に画面の「セットアップ」ボタンから Python 3.10 環境・AI ライブラリを自動構築でき、「モデル管理」画面から各モデルのダウンロード／進捗確認／削除が行えます。
- **高精度 AI モデル対応（Apple Silicon MPS アクセラレーション）**:
  - `BS-RoFormer SW`（6ステム分離・標準）
  - `BS-RoFormer ViperX 1297`（ボーカル／伴奏 2ステム高音質）
  - `BS-RoFormer Resurrection` + `BS-RoFormer 1053` + `SW`（3段階分離）
  - `Demucs v4 Fine-tuned`（4ステム分離）
- **プラグイン内自動アップデート**: GitHub Releases に新バージョンが出るとプラグイン画面に「更新あり」が表示され、ワンクリックで VST3 / AU / エンジンを最新版へ更新できます（ダウンロード済みの AI モデルや仮想環境は保持されます）。
- **Studio One 連携**: ソングの音声フォルダ（`Media/StemForge`）へ自動保存し、分離結果をそのまま DAW トラックへドラッグ＆ドロップ可能。

---

## インストール方法（ビルド済み版・おすすめ）

1. [Releases](https://github.com/KURENAI-beat/StemForge/releases) から最新の `StemForge-v1.1.2-macOS-arm64.zip` をダウンロードして展開します。
2. お使いの DAW に合わせてプラグインをコピーします：
   - **Studio One / Ableton Live / Cubase / Reaper 等（VST3）**:
     `StemForge.vst3` → `~/Library/Audio/Plug-Ins/VST3/`
   - **GarageBand / Logic Pro（AU）**:
     `StemForge.component` → `~/Library/Audio/Plug-Ins/Components/`
   - **DAW なしで使う場合（Standalone）**:
     `StemForge.app` をそのまま起動（分離した WAV を GarageBand 等へドラッグ＆ドロップ可能）
   （※初回起動時に macOS の警告が出る場合は、システム設定 → プライバシーとセキュリティから許可してください）
3. 音声デコード用に `ffmpeg` が未導入の場合はインストールします：
   ```bash
   brew install ffmpeg
   ```
4. DAW（Studio One など）で **StemForge** を開き、右上の **「セットアップ」** → **「エンジンをセットアップ」** をクリックします（初回のみ数分かかります）。
5. 完了後、同じ画面の **「AI分離モデル」** から使いたいモデル（まずは標準の `BS-RoFormer SW` がおすすめ）をダウンロードすれば準備完了です！

> エンジンとモデルファイルは `~/Library/Application Support/StemForge/engine/` に保存されます（環境変数 `STEMFORGE_HOME` で変更可能）。

---

## ソースからのビルド方法（開発者向け）

必要環境：macOS 14+ (Apple Silicon), Xcode Command Line Tools, CMake 3.22+, JUCE 8.0.12

```bash
git clone https://github.com/KURENAI-beat/StemForge.git
git clone --depth 1 --branch 8.0.12 https://github.com/juce-framework/JUCE.git JUCE

cmake -S StemForge/source -B build -DJUCE_PATH="$(pwd)/JUCE" -DCMAKE_BUILD_TYPE=Release
cmake --build build --target StemForge_VST3 StemForge_AU StemForge_Standalone -j 6
codesign --force --deep --sign - build/StemForge_artefacts/Release/VST3/StemForge.vst3
codesign --force --deep --sign - build/StemForge_artefacts/Release/AU/StemForge.component
cp -R build/StemForge_artefacts/Release/VST3/StemForge.vst3 ~/Library/Audio/Plug-Ins/VST3/
cp -R build/StemForge_artefacts/Release/AU/StemForge.component ~/Library/Audio/Plug-Ins/Components/
```

## リポジトリ構成
```text
StemForge/
├── source/                 # VST3 / Standalone (JUCE C++17)
│   ├── CMakeLists.txt
│   ├── Plugin.cpp          # メインUI・波形・ドラッグ出力
│   ├── Processor.h         # オーディオ試聴・状態保存
│   ├── EnginePaths.h       # 共通データパス解決・バンドル展開
│   ├── ModelManagerOverlay.h # 初回セットアップ＆モデル管理UI
│   ├── HostContext.h       # Studio One ソングフォルダ取得
│   ├── OutputFiles.h       # 分離済みWAV検証・ステージング
│   └── Check.cpp           # 回帰テスト
└── engine/                 # Python分離エンジン（VST3バンドル内に自動同梱）
    ├── worker.py           # 分離ワーカー
    ├── downloads.py        # レジューム対応ダウンローダー
    ├── models_cli.py       # モデル管理CLI
    ├── setup.sh            # 初回自動セットアップスクリプト
    └── requirements.txt
```
