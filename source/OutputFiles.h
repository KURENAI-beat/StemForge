#pragma once
#include <juce_core/juce_core.h>
// Only completed jobs are exported. Retain the manifest's deterministic stem order.
inline juce::StringArray completedStemPaths(const juce::File& job) {
    juce::StringArray files;
    const auto directory=job.getParentDirectory();
    const auto status=juce::JSON::parse(directory.getChildFile("status.json"));
    if(status["state"].toString()!="done") return files;
    auto outputs=status["outputs"];
    if(!outputs.isArray()) outputs=juce::JSON::parse(directory.getChildFile("manifest.json"))["outputs"];
    if(auto* items=outputs.getArray()) for(const auto& item:*items) {
        const auto name=item["file"].toString();
        if(name.isEmpty() || juce::File::isAbsolutePath(name)) continue;
        const auto candidate=directory.getChildFile(name);
        if(candidate.getParentDirectory()==directory && candidate.hasFileExtension("wav") && candidate.existsAsFile())
            files.addIfNotAlreadyThere(candidate.getFullPathName());
    }
    return files;
}

// Copy completed results into a song's Media directory before exposing drag paths.
// A new destination directory is committed only after all copies succeed.
inline juce::Result stageCompletedJob(const juce::File& job,const juce::File& media,juce::File& stagedJob) {
    const auto source=job.getParentDirectory();
    const auto paths=completedStemPaths(job);
    if(paths.isEmpty())return juce::Result::fail("No completed audio files");
    if(source.isAChildOf(media)){stagedJob=job;return juce::Result::ok();}
    if(media.createDirectory().failed())return juce::Result::fail("Cannot create song media folder");
    const auto temporary=media.getChildFile(".import-"+juce::Uuid().toString());
    if(temporary.createDirectory().failed())return juce::Result::fail("Cannot create staging folder");
    for(const auto& path:paths) {
        const juce::File file(path);
        if(!file.copyFileTo(temporary.getChildFile(file.getFileName()))) {temporary.deleteRecursively();return juce::Result::fail("Audio copy failed");}
    }
    for(const auto* name:{"manifest.json","job.json","engine.log"}) {
        const auto file=source.getChildFile(name);
        if(file.existsAsFile() && !file.copyFileTo(temporary.getChildFile(name))) {temporary.deleteRecursively();return juce::Result::fail("Metadata copy failed");}
    }
    if(!source.getChildFile("status.json").copyFileTo(temporary.getChildFile("status.json"))) {temporary.deleteRecursively();return juce::Result::fail("Status copy failed");}
    const auto destination=media.getNonexistentChildFile(source.getFileName(),"",false);
    if(!temporary.moveFileTo(destination)) {temporary.deleteRecursively();return juce::Result::fail("Could not finish copying");}
    stagedJob=destination.getChildFile("job.json");
    return juce::Result::ok();
}
