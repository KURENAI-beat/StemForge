#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <pluginterfaces/base/funknown.h>
#include <juce_audio_processors_headless/format_types/pslextensions/ipslcontextinfo.h>

// Studio One's per-instance context, obtained from the component handler.
// Querying active-window titles or guessing from recently opened songs is unnecessary.
class SongContext final : public juce::VST3ClientExtensions {
public:
    struct Folders {juce::String documentID,name;juce::File document,audio;bool available=false;};
    ~SongContext() override {setIComponentHandler(nullptr);}
    void setIComponentHandler(Steinberg::FUnknown* handler) override {
        const juce::ScopedLock lock(mutex);
        if(provider){provider->release();provider=nullptr;}
        if(handler)handler->queryInterface(Presonus::IContextInfoProvider_iid,reinterpret_cast<void**>(&provider));
    }
    Folders folders() const {
        const juce::ScopedLock lock(mutex);Folders result;if(!provider)return result;
        const auto read=[this](const char* key){
            Steinberg::Vst::TChar buffer[4096]{};
            if(provider->getContextInfoString(buffer,4096,key)!=Steinberg::kResultOk)return juce::String();
            buffer[4095]=0;
            return juce::String(juce::CharPointer_UTF16(reinterpret_cast<const juce::CharPointer_UTF16::CharType*>(buffer)));
        };
        result.documentID=read(Presonus::ContextInfo::kDocumentID);result.name=read(Presonus::ContextInfo::kDocumentName);
        const auto document=read(Presonus::ContextInfo::kDocumentFolder),audio=read(Presonus::ContextInfo::kAudioFolder);
        const auto path=[](const juce::String& value){if(value.startsWithIgnoreCase("file:"))return juce::URL(value).getLocalFile();return juce::File::isAbsolutePath(value)?juce::File(value):juce::File();};
        result.document=path(document);result.audio=path(audio);
        if(result.audio==juce::File() && result.document!=juce::File() && audio.isNotEmpty())result.audio=result.document.getChildFile(audio);
        if(result.audio==juce::File() && result.document!=juce::File())result.audio=result.document.getChildFile("Media");
        result.available=result.document.isDirectory() && result.audio!=juce::File() && (result.audio.isAChildOf(result.document)||result.audio==result.document);
        return result;
    }
private:
    mutable juce::CriticalSection mutex;
    Presonus::IContextInfoProvider* provider=nullptr;
};
