#pragma once
#include <juce_core/juce_core.h>
#include <sys/stat.h>

namespace StemForgePaths {

inline juce::File appDataRoot() {
    const auto env = juce::SystemStats::getEnvironmentVariable("STEMFORGE_HOME", {});
    if (env.isNotEmpty())
        return juce::File(env);
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("Application Support")
        .getChildFile("StemForge");
}

inline juce::File engineDir() {
    return appDataRoot().getChildFile("engine");
}

inline juce::File modelsDir() {
    return engineDir().getChildFile("models");
}

inline juce::File pythonExe() {
    return engineDir().getChildFile(".venv/bin/python");
}

inline juce::File workerScript() {
    return engineDir().getChildFile("worker.py");
}

inline juce::File modelsCliScript() {
    return engineDir().getChildFile("models_cli.py");
}

inline juce::File setupScript() {
    return engineDir().getChildFile("setup.sh");
}

inline bool isEngineReady() {
    return pythonExe().existsAsFile() && workerScript().existsAsFile();
}

inline juce::File bundledEngineDir() {
    const auto exe = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
    // Bundle layout: StemForge.vst3/Contents/MacOS/StemForge -> Contents/Resources/engine
    const auto contents = exe.getParentDirectory().getParentDirectory();
    const auto res = contents.getChildFile("Resources").getChildFile("engine");
    if (res.isDirectory())
        return res;
    return {};
}

inline void syncBundledEngine() {
    const auto dst = engineDir();
    dst.createDirectory();
    modelsDir().createDirectory();

    const auto src = bundledEngineDir();
    if (!src.isDirectory())
        return;

    const juce::StringArray files{"worker.py", "downloads.py", "models_cli.py", "setup.sh", "requirements.txt"};
    for (const auto& name : files) {
        const auto s = src.getChildFile(name);
        if (!s.existsAsFile())
            continue;
        const auto d = dst.getChildFile(name);
        const auto srcText = s.loadFileAsString();
        if (!d.existsAsFile() || d.loadFileAsString() != srcText) {
            d.replaceWithText(srcText);
        }
        if (name.endsWith(".sh") || name.endsWith(".py")) {
            ::chmod(d.getFullPathName().toRawUTF8(), 0755);
        }
    }
}

} // namespace StemForgePaths
