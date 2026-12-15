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

inline juce::File updaterScript() {
    return engineDir().getChildFile("updater.py");
}

inline juce::String systemPythonPath() {
    if (juce::File("/usr/bin/python3").existsAsFile()) return "/usr/bin/python3";
    if (pythonExe().existsAsFile()) return pythonExe().getFullPathName();
    return "python3";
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

    const juce::StringArray files{"worker.py", "downloads.py", "models_cli.py", "setup.sh", "updater.py", "requirements.txt"};
    for (const auto& name : files) {
        const auto s = src.getChildFile(name);
        if (!s.existsAsFile())
            continue;
        const auto d = dst.getChildFile(name);
        juce::MemoryBlock srcData, dstData;
        s.loadFileAsData(srcData);
        const bool same = d.existsAsFile() && d.loadFileAsData(dstData) && (srcData == dstData);
        if (!same) {
            s.copyFileTo(d);
        }
        if (name.endsWith(".sh") || name.endsWith(".py")) {
            ::chmod(d.getFullPathName().toRawUTF8(), 0755);
        }
    }
}

} // namespace StemForgePaths
