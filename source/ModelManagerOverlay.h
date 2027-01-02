#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "EnginePaths.h"

class ModelManagerOverlay final : public juce::Component, private juce::Timer {
public:
    struct ModelSpec {
        juce::String id;
        juce::String name;
        juce::String desc;
        int sizeHintMb = 0;
        bool recommended = false;
    };

    std::function<void()> onClose;
    std::function<void()> onStateChanged;

    ModelManagerOverlay() {
        setOpaque(true);
        specs = {
            {"BS-Roformer-SW.ckpt", juce::String::fromUTF8("BS-RoFormer SW（6ステム・標準）"),
             juce::String::fromUTF8("ボーカル・ドラム・ベース・ギター・ピアノ・その他を高精度分離"), 699, true},
            {"model_bs_roformer_ep_317_sdr_12.9755.ckpt", juce::String::fromUTF8("BS-RoFormer ViperX 1297（2ステム）"),
             juce::String::fromUTF8("ボーカルと伴奏のみを高音質に分離"), 639, false},
            {"bs_roformer_vocals_resurrection_unwa.ckpt", juce::String::fromUTF8("BS-RoFormer Resurrection（3段階・1/3）"),
             juce::String::fromUTF8("3段階分離モードのボーカル除去モデル"), 639, false},
            {"model_bs_roformer_ep_937_sdr_10.5309.ckpt", juce::String::fromUTF8("BS-RoFormer 1053（3段階・2/3）"),
             juce::String::fromUTF8("3段階分離モードのメロディ／リズム分離モデル"), 639, false},
            {"htdemucs_ft.yaml", juce::String::fromUTF8("Demucs v4 Fine-tuned（4ステム）"),
             juce::String::fromUTF8("ボーカル・ドラム・ベース・その他の定番4ステム分離"), 320, false}
        };

        closeBtn.setButtonText(juce::String::fromUTF8("閉じる"));
        closeBtn.onClick = [this] { if (onClose) onClose(); };
        addAndMakeVisible(closeBtn);

        updateBtn.setButtonText(juce::String::fromUTF8("更新を確認"));
        updateBtn.onClick = [this] {
            if (updateAvailable && !updateRunning) startUpdateApply();
            else if (!updateRunning) startUpdateCheck();
        };
        addAndMakeVisible(updateBtn);

        setupBtn.setComponentID("primary");
        setupBtn.setButtonText(juce::String::fromUTF8("エンジンをセットアップ"));
        setupBtn.onClick = [this] { startEngineSetup(); };
        addAndMakeVisible(setupBtn);

        openDirBtn.setButtonText(juce::String::fromUTF8("フォルダを開く"));
        openDirBtn.onClick = [] { StemForgePaths::engineDir().startAsProcess(); };
        addAndMakeVisible(openDirBtn);

        openLogBtn.setButtonText(juce::String::fromUTF8("ログを開く"));
        openLogBtn.onClick = [] {
            const auto log = StemForgePaths::engineDir().getChildFile("setup.log");
            if (log.existsAsFile()) log.startAsProcess();
        };
        addAndMakeVisible(openLogBtn);

        for (int i = 0; i < (int)specs.size(); ++i) {
            auto* b = actionButtons.add(new juce::TextButton());
            addAndMakeVisible(b);
            b->onClick = [this, i] { handleModelAction(i); };
        }

        refreshState();
        startTimer(60);
    }

    ~ModelManagerOverlay() override { stopTimer(); }

    void refreshState() {
        engineReady = StemForgePaths::isEngineReady();

        // Poll setup_status.json
        const auto setupFile = StemForgePaths::engineDir().getChildFile("setup_status.json");
        setupRunning = false;
        setupPercent = 0;
        if (setupFile.existsAsFile()) {
            const auto st = juce::JSON::parse(setupFile);
            if (st.isObject()) {
                const auto state = st["state"].toString();
                const int pid = int(st["pid"]);
                setupMessage = st["message"].toString();
                setupPercent = juce::jlimit(0, 100, int(st["percent"]));
                if (state == "running") {
                    if (StemForgePaths::isPidAlive(pid) || setupProc.isRunning()) {
                        setupRunning = true;
                    } else {
                        setupMessage = juce::String::fromUTF8("セットアップが中断されました。もう一度お試しください。");
                    }
                }
            }
        }
        if (setupMessage.isEmpty()) {
#if JUCE_WINDOWS
            const auto readyMsg = juce::String::fromUTF8("Python分離エンジン（NVIDIA CUDA / CPU対応）は準備完了です。");
#else
            const auto readyMsg = juce::String::fromUTF8("Python分離エンジン（Apple Silicon MPS対応）は準備完了です。");
#endif
            setupMessage = engineReady
                ? readyMsg
                : juce::String::fromUTF8("初回のみPython環境とAIライブラリの自動セットアップが必要です（数分かかります）。");
        }

        // Poll model_task.json
        const auto taskFile = StemForgePaths::engineDir().getChildFile("model_task.json");
        activeModelId.clear();
        activeModelPercent = 0;
        if (taskFile.existsAsFile()) {
            const auto st = juce::JSON::parse(taskFile);
            if (st.isObject()) {
                const auto state = st["state"].toString();
                const int pid = int(st["pid"]);
                modelTaskMessage = st["message"].toString();
                if (state == "running") {
                    if (StemForgePaths::isPidAlive(pid) || modelProc.isRunning()) {
                        activeModelId = st["model"].toString();
                        activeModelPercent = juce::jlimit(0, 100, int(st["percent"]));
                    } else {
                        modelTaskMessage = juce::String::fromUTF8("ダウンロードが中断されました。もう一度押すと続きから再開します。");
                    }
                }
            }
        }

        setupBtn.setButtonText(setupRunning
            ? juce::String::fromUTF8("セットアップ中 ") + juce::String(setupPercent) + "%"
            : engineReady ? juce::String::fromUTF8("再セットアップ") : juce::String::fromUTF8("エンジンをセットアップ"));
        setupBtn.setComponentID(engineReady ? "" : "primary");
        setupBtn.setEnabled(!setupRunning && activeModelId.isEmpty());
        closeBtn.setVisible(engineReady);
        closeBtn.setEnabled(engineReady && !setupRunning);
        openLogBtn.setVisible(StemForgePaths::engineDir().getChildFile("setup.log").existsAsFile());

        // Poll update_status.json
        const auto updFile = StemForgePaths::engineDir().getChildFile("update_status.json");
        updateRunning = false;
        updateAvailable = false;
        updateUpdated = false;
        updatePercent = 0;
        if (updFile.existsAsFile()) {
            const auto st = juce::JSON::parse(updFile);
            if (st.isObject()) {
                const auto state = st["state"].toString();
                const int pid = int(st["pid"]);
                latestVersion = st["latest"].toString();
                updateMessage = st["message"].toString();
                updatePercent = juce::jlimit(0, 100, int(st["percent"]));
                if (state == "checking" || state == "updating") {
                    if (StemForgePaths::isPidAlive(pid) || updateProc.isRunning()) {
                        updateRunning = true;
                    }
                } else if (state == "updated") {
                    updateUpdated = true;
                } else if (state == "idle") {
                    updateAvailable = bool(st["update_available"]);
                }
            }
        }
        if (updateRunning) {
            updateBtn.setButtonText(updatePercent > 0 ? juce::String::fromUTF8("更新中 ") + juce::String(updatePercent) + "%" : juce::String::fromUTF8("確認中…"));
            updateBtn.setComponentID("");
            updateBtn.setEnabled(false);
        } else if (updateUpdated) {
            updateBtn.setButtonText(juce::String::fromUTF8("DAW再起動で反映"));
            updateBtn.setComponentID("");
            updateBtn.setEnabled(false);
        } else if (updateAvailable && latestVersion.isNotEmpty()) {
            updateBtn.setButtonText("v" + latestVersion + juce::String::fromUTF8(" に更新"));
            updateBtn.setComponentID("primary");
            updateBtn.setEnabled(!setupRunning && activeModelId.isEmpty());
        } else {
            updateBtn.setButtonText(juce::String::fromUTF8("更新を確認"));
            updateBtn.setComponentID("");
            updateBtn.setEnabled(!setupRunning && activeModelId.isEmpty());
        }

        for (int i = 0; i < (int)specs.size(); ++i) {
            auto* b = actionButtons[i];
            const auto& s = specs[(size_t)i];
            const bool installed = isModelInstalled(s.id);
            const bool downloading = (activeModelId == s.id);
            if (downloading) {
                b->setButtonText(juce::String(activeModelPercent) + "%");
                b->setComponentID("");
                b->setEnabled(false);
            } else if (installed) {
                b->setButtonText(juce::String::fromUTF8("削除"));
                b->setComponentID("");
                b->setEnabled(!setupRunning && activeModelId.isEmpty());
            } else {
                b->setButtonText(juce::String::fromUTF8("ダウンロード"));
                b->setComponentID(s.recommended && engineReady ? "primary" : "");
                b->setEnabled(engineReady && !setupRunning && activeModelId.isEmpty());
            }
        }

        if (onStateChanged) onStateChanged();
        repaint();
    }

    void paint(juce::Graphics& g) override {
        const juce::Colour ink(0xff101018), panel(0xff191822), muted(0xff9994a8), pink(0xffd783e9), cyan(0xff45c9ee);
        g.fillAll(ink.withAlpha(0.97f));

        auto outer = getLocalBounds().toFloat().reduced(2);
        juce::ColourGradient edge(juce::Colour(0xffd9a586), 0, 0, cyan, float(getWidth()), float(getHeight()), false);
        edge.addColour(0.5, pink);
        g.setGradientFill(edge);
        g.drawRoundedRectangle(outer, 15, 1.2f);

        g.setColour(juce::Colours::white);
        g.setFont(juce::FontOptions(18.0f, juce::Font::bold));
        g.drawText(engineReady ? juce::String::fromUTF8("エンジン ＆ AIモデル管理")
                               : juce::String::fromUTF8("StemForge 初回セットアップ"),
                   28, 20, 420, 28, juce::Justification::centredLeft);

        g.setColour(muted);
        g.setFont(juce::FontOptions(11.5f));
        const juce::String verLine = "v" + juce::String(STEMFORGE_VERSION)
            + (updateMessage.isNotEmpty() ? "  ·  " + updateMessage : "  ·  " + StemForgePaths::engineDir().getFullPathName());
        g.setColour(updateAvailable || updateUpdated ? cyan : muted);
        g.drawText(verLine, 28, 48, getWidth() - 260, 18, juce::Justification::centredLeft);

        if (updateRunning) {
            auto ubar = juce::Rectangle<float>(28, 68, float(getWidth() - 56), 4);
            g.setColour(juce::Colour(0xff2c2738));
            g.fillRoundedRectangle(ubar, 2);
            juce::ColourGradient upg(pink, ubar.getX(), 0, cyan, ubar.getRight(), 0, false);
            g.setGradientFill(upg);
            const float fillW = juce::jmax(24.0f, ubar.getWidth() * (float(updatePercent) / 100.0f));
            g.fillRoundedRectangle(ubar.withWidth(fillW), 2);
        }

        // Engine card
        const auto card = juce::Rectangle<float>(28, 76, float(getWidth() - 56), 96);
        g.setColour(panel);
        g.fillRoundedRectangle(card, 12);
        g.setColour(engineReady ? cyan.withAlpha(0.45f) : pink.withAlpha(0.75f));
        g.drawRoundedRectangle(card, 12, 1.0f);

        g.setColour(engineReady ? cyan : pink);
        g.setFont(juce::FontOptions(14.0f, juce::Font::bold));
        g.drawText(setupRunning ? juce::String::fromUTF8("● 分離エンジン：セットアップ中（") + juce::String(setupPercent) + "%）"
                                : engineReady ? juce::String::fromUTF8("● 分離エンジン：準備完了")
                                              : juce::String::fromUTF8("● 分離エンジン：未セットアップ"),
                   44, 86, 380, 22, juce::Justification::centredLeft);

        g.setColour(juce::Colour(0xffcfc8db));
        g.setFont(juce::FontOptions(12.0f));
        g.drawText(setupMessage, 44, 111, getWidth() - 270, 22, juce::Justification::centredLeft);

        if (setupRunning) {
            auto bar = juce::Rectangle<float>(44, 142, float(getWidth() - 320), 12);
            g.setColour(juce::Colour(0xff2a2536));
            g.fillRoundedRectangle(bar, 6);
            juce::ColourGradient pg(pink, bar.getX(), 0, cyan, bar.getRight(), 0, false);
            g.setGradientFill(pg);
            const float fillW = juce::jmax(16.0f, bar.getWidth() * (float(setupPercent) / 100.0f));
            g.fillRoundedRectangle(bar.withWidth(fillW), 6);

            // Animated shimmer highlight along the filled bar
            const float phase = float(std::fmod(juce::Time::getMillisecondCounterHiRes() / 900.0, 1.0));
            const float shimmerX = bar.getX() + (fillW - 24.0f) * phase;
            if (fillW > 28.0f) {
                g.setColour(juce::Colours::white.withAlpha(0.35f));
                g.fillRoundedRectangle(shimmerX, bar.getY() + 2.0f, 24.0f, bar.getHeight() - 4.0f, 4.0f);
            }

            g.setColour(cyan);
            g.setFont(juce::FontOptions(12.5f, juce::Font::bold));
            g.drawText(juce::String(setupPercent) + "%", int(bar.getRight()) + 10, 138, 46, 20, juce::Justification::centredLeft);
        }

        // Models section header
        g.setColour(juce::Colours::white);
        g.setFont(juce::FontOptions(15.0f, juce::Font::bold));
        g.drawText(juce::String::fromUTF8("AI分離モデル"), 28, 184, 240, 24, juce::Justification::centredLeft);

        if (modelTaskMessage.isNotEmpty()) {
            g.setColour(activeModelId.isNotEmpty() ? cyan : muted);
            g.setFont(juce::FontOptions(11.5f));
            g.drawText(modelTaskMessage, 180, 186, getWidth() - 210, 22, juce::Justification::centredRight);
        }

        // Model rows
        const int rowTop = 216;
        const int rowH = 66;
        const int gap = 8;
        for (int i = 0; i < (int)specs.size(); ++i) {
            const auto& s = specs[(size_t)i];
            const auto r = juce::Rectangle<float>(28, float(rowTop + i * (rowH + gap)), float(getWidth() - 56), float(rowH));
            g.setColour(panel);
            g.fillRoundedRectangle(r, 10);

            const bool installed = isModelInstalled(s.id);
            const bool downloading = (activeModelId == s.id);
            g.setColour(installed ? cyan.withAlpha(0.35f) : juce::Colour(0xff2e293a));
            g.drawRoundedRectangle(r, 10, 1.0f);

            g.setColour(juce::Colours::white);
            g.setFont(juce::FontOptions(13.5f, juce::Font::bold));
            g.drawText(s.name, int(r.getX()) + 16, int(r.getY()) + 10, int(r.getWidth()) - 180, 20, juce::Justification::centredLeft);

            g.setColour(muted);
            g.setFont(juce::FontOptions(11.5f));
            g.drawText(s.desc, int(r.getX()) + 16, int(r.getY()) + 32, int(r.getWidth()) - 280, 18, juce::Justification::centredLeft);

            // Status pill text
            juce::String badge;
            juce::Colour badgeCol = muted;
            if (downloading) {
                badge = juce::String::fromUTF8("ダウンロード中 ") + juce::String(activeModelPercent) + "%";
                badgeCol = cyan;
            } else if (installed) {
                const double mb = double(StemForgePaths::modelsDir().getChildFile(s.id).getSize()) / 1e6;
                badge = juce::String::fromUTF8("✓ 取得済み (") + juce::String(mb, 1) + " MB)";
                badgeCol = cyan;
            } else {
                badge = juce::String::fromUTF8("未取得 (約") + juce::String(s.sizeHintMb) + " MB)";
            }
            g.setColour(badgeCol);
            g.setFont(juce::FontOptions(11.5f, juce::Font::bold));
            g.drawText(badge, int(r.getRight()) - 285, int(r.getY()) + 12, 145, 20, juce::Justification::centredRight);

            if (downloading) {
                auto bar = juce::Rectangle<float>(r.getX() + 16, r.getBottom() - 10, r.getWidth() - 160, 4);
                g.setColour(juce::Colour(0xff2c2738));
                g.fillRoundedRectangle(bar, 2);
                juce::ColourGradient pg(pink, bar.getX(), 0, cyan, bar.getRight(), 0, false);
                g.setGradientFill(pg);
                g.fillRoundedRectangle(bar.withWidth(bar.getWidth() * (float(activeModelPercent) / 100.0f)), 2);
            }
        }
    }

    void resized() override {
        closeBtn.setBounds(getWidth() - 104, 20, 76, 30);
        updateBtn.setBounds(getWidth() - (closeBtn.isVisible() ? 242 : 160), 20, 130, 30);
        setupBtn.setBounds(getWidth() - 216, 90, 174, 34);
        openDirBtn.setBounds(getWidth() - 216, 130, 84, 26);
        openLogBtn.setBounds(getWidth() - 126, 130, 84, 26);

        const int rowTop = 216;
        const int rowH = 66;
        const int gap = 8;
        for (int i = 0; i < actionButtons.size(); ++i) {
            actionButtons[i]->setBounds(getWidth() - 156, rowTop + i * (rowH + gap) + 16, 114, 34);
        }
    }

    void startUpdateCheck() {
        if (updateRunning) return;
        StemForgePaths::syncBundledEngine();
        const auto py = StemForgePaths::updaterPythonPath();
        const auto script = StemForgePaths::updaterScript();
        if (py.isEmpty() || !script.existsAsFile()) return;
        updateProc.start(juce::StringArray{py, script.getFullPathName(), "check", "--current", STEMFORGE_VERSION}, 0);
        updateRunning = true;
        updateMessage = juce::String::fromUTF8("最新バージョンを確認しています…");
        repaint();
    }

    void startUpdateApply() {
        if (updateRunning) return;
        StemForgePaths::syncBundledEngine();
        const auto py = StemForgePaths::updaterPythonPath();
        const auto script = StemForgePaths::updaterScript();
        if (py.isEmpty() || !script.existsAsFile()) return;
        juce::StringArray args{py, script.getFullPathName(), "apply", "--current", STEMFORGE_VERSION};
        const auto bundle = StemForgePaths::currentVst3BundlePath();
        if (bundle.isNotEmpty()) {
            args.add("--bundle");
            args.add(bundle);
        }
        updateProc.start(args, 0);
        updateRunning = true;
        updatePercent = 5;
        updateMessage = juce::String::fromUTF8("アップデートを開始しています…");
        repaint();
    }

    bool hasUpdateAvailable() const { return updateAvailable; }

private:
    bool isModelInstalled(const juce::String& id) const {
        return StemForgePaths::modelsDir().getChildFile(id).existsAsFile();
    }

    void startEngineSetup() {
        if (setupRunning) return;
        StemForgePaths::syncBundledEngine();
        const auto script = StemForgePaths::setupScript();
        if (!script.existsAsFile()) {
            setupMessage = script.getFileName() + juce::String::fromUTF8(" が見つかりません。");
            repaint();
            return;
        }
        setupProc.start(StemForgePaths::setupCommand(), 0);
        setupRunning = true;
        setupPercent = 5;
        setupMessage = juce::String::fromUTF8("セットアップを開始しています…");
        refreshState();
    }

    void handleModelAction(int index) {
        if (!juce::isPositiveAndBelow(index, (int)specs.size())) return;
        const auto& s = specs[(size_t)index];
        if (!engineReady) return;
        const auto py = StemForgePaths::pythonExe().getFullPathName();
        const auto cli = StemForgePaths::modelsCliScript().getFullPathName();
        if (isModelInstalled(s.id)) {
            juce::ChildProcess delProc;
            delProc.start(juce::StringArray{py, cli, "delete", s.id}, 0);
            delProc.waitForProcessToFinish(5000);
            modelTaskMessage = s.name + juce::String::fromUTF8(" を削除しました。");
            refreshState();
        } else {
            modelProc.start(juce::StringArray{py, cli, "download", s.id}, 0);
            activeModelId = s.id;
            activeModelPercent = 0;
            modelTaskMessage = s.id + juce::String::fromUTF8(" のダウンロードを開始しています…");
            refreshState();
        }
    }

    void timerCallback() override {
        if (!isVisible()) return;
        const auto now = juce::Time::getMillisecondCounterHiRes();
        if (now - lastPollMs >= 400.0) {
            lastPollMs = now;
            refreshState();
        } else if (setupRunning || updateRunning || activeModelId.isNotEmpty()) {
            repaint(28, 66, getWidth() - 56, 110);
        }
    }

    std::vector<ModelSpec> specs;
    juce::TextButton closeBtn, updateBtn, setupBtn, openDirBtn, openLogBtn;
    juce::OwnedArray<juce::TextButton> actionButtons;
    juce::ChildProcess setupProc, modelProc, updateProc;
    bool engineReady = false;
    bool setupRunning = false;
    int setupPercent = 0;
    juce::String setupMessage;
    juce::String activeModelId;
    int activeModelPercent = 0;
    juce::String modelTaskMessage;
    bool updateRunning = false;
    bool updateAvailable = false;
    bool updateUpdated = false;
    int updatePercent = 0;
    juce::String latestVersion;
    juce::String updateMessage;
    double lastPollMs = 0.0;
};
