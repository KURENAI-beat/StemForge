#pragma once
#include <juce_core/juce_core.h>

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOGDI
  #define NOGDI
 #endif
 #include <windows.h>
#else
 #include <sys/stat.h>
 #include <signal.h>
 #include <cerrno>
#endif

namespace StemForgePaths {

inline bool isPidAlive(int pid) {
    if (pid <= 0) return false;
#if JUCE_WINDOWS
    HANDLE h = ::OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
    if (h == nullptr) return false;
    const DWORD waitRes = ::WaitForSingleObject(h, 0);
    ::CloseHandle(h);
    return waitRes == WAIT_TIMEOUT;
#else
    return ::kill(pid, 0) == 0 || errno == EPERM;
#endif
}

inline juce::File appDataRoot() {
    const auto env = juce::SystemStats::getEnvironmentVariable("STEMFORGE_HOME", {});
    if (env.isNotEmpty())
        return juce::File(env);
#if JUCE_WINDOWS
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("StemForge");
#else
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("Application Support")
        .getChildFile("StemForge");
#endif
}

inline juce::File engineDir() {
    return appDataRoot().getChildFile("engine");
}

inline juce::File modelsDir() {
    return engineDir().getChildFile("models");
}

inline juce::File pythonExe() {
#if JUCE_WINDOWS
    return engineDir().getChildFile(".venv/Scripts/python.exe");
#else
    return engineDir().getChildFile(".venv/bin/python");
#endif
}

inline juce::File workerScript() {
    return engineDir().getChildFile("worker.py");
}

inline juce::File modelsCliScript() {
    return engineDir().getChildFile("models_cli.py");
}

inline juce::File setupScript() {
#if JUCE_WINDOWS
    return engineDir().getChildFile("setup.ps1");
#else
    return engineDir().getChildFile("setup.sh");
#endif
}

inline juce::StringArray setupCommand() {
#if JUCE_WINDOWS
    return juce::StringArray{
        "powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass",
        "-WindowStyle", "Hidden", "-File", setupScript().getFullPathName(),
        "-EngineDir", engineDir().getFullPathName()
    };
#else
    return juce::StringArray{
        "/bin/bash", setupScript().getFullPathName(), engineDir().getFullPathName()
    };
#endif
}

inline juce::File updaterScript() {
    return engineDir().getChildFile("updater.py");
}

inline juce::String updaterPythonPath() {
    if (pythonExe().existsAsFile())
        return pythonExe().getFullPathName();
#if !JUCE_WINDOWS
    if (juce::File("/usr/bin/python3").existsAsFile())
        return "/usr/bin/python3";
#endif
    return {};
}

inline bool isEngineReady() {
    return pythonExe().existsAsFile() && workerScript().existsAsFile();
}

inline juce::String currentVst3BundlePath() {
    auto cur = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
    for (int i = 0; i < 5 && cur != juce::File(); ++i) {
        if (cur.isDirectory() && cur.getFileName().equalsIgnoreCase("StemForge.vst3"))
            return cur.getFullPathName();
        cur = cur.getParentDirectory();
    }
    return {};
}

inline juce::File bundledEngineDir() {
    const auto exe = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
    // VST3 (macOS & Windows) and macOS AU/App: Contents/<arch>/StemForge -> Contents/Resources/engine
    const auto contents = exe.getParentDirectory().getParentDirectory();
    const auto res = contents.getChildFile("Resources").getChildFile("engine");
    if (res.isDirectory())
        return res;
    // Windows Standalone: StemForge.exe alongside engine/
    const auto sibling = exe.getSiblingFile("engine");
    if (sibling.isDirectory())
        return sibling;
    return {};
}

inline void syncBundledEngine() {
    const auto dst = engineDir();
    dst.createDirectory();
    modelsDir().createDirectory();

    const auto src = bundledEngineDir();
    if (!src.isDirectory())
        return;

    const juce::StringArray files{
        "worker.py", "downloads.py", "models_cli.py",
        "setup.sh", "setup.ps1", "updater.py", "requirements.txt"
    };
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
#if !JUCE_WINDOWS
        if (name.endsWith(".sh") || name.endsWith(".py")) {
            ::chmod(d.getFullPathName().toRawUTF8(), 0755);
        }
#endif
    }
}

} // namespace StemForgePaths
