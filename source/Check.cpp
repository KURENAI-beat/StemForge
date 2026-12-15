#include <juce_audio_utils/juce_audio_utils.h>
#include <iostream>
#include "OutputFiles.h"
#include "Processor.h"
class MockSongHost final:public Presonus::IContextInfoProvider {
public:
    juce::String folder,audio="Media";Steinberg::uint32 references=1;
    Steinberg::tresult PLUGIN_API queryInterface(const Steinberg::TUID iid,void** object) override {
        *object=nullptr;if(std::memcmp(iid,Presonus::IContextInfoProvider_iid,16)!=0)return Steinberg::kNoInterface;
        *object=static_cast<Presonus::IContextInfoProvider*>(this);addRef();return Steinberg::kResultOk;
    }
    Steinberg::uint32 PLUGIN_API addRef() override{return ++references;}
    Steinberg::uint32 PLUGIN_API release() override{return --references;}
    Steinberg::tresult PLUGIN_API getContextInfoValue(Steinberg::int32&,Steinberg::FIDString) override{return Steinberg::kResultFalse;}
    Steinberg::tresult PLUGIN_API getContextInfoString(Steinberg::Vst::TChar* buffer,Steinberg::int32 size,Steinberg::FIDString id) override {
        const juce::String key(id);juce::String value;
        if(key=="documentFolder")value=folder;else if(key=="audioFolder")value=audio;
        else if(key=="documentID")value="own-song";else if(key=="activeDocumentID")value="another-song";
        else if(key=="documentName")value=juce::String::fromUTF8("検証ソング");else return Steinberg::kResultFalse;
        value.copyToUTF16(reinterpret_cast<juce::CharPointer_UTF16::CharType*>(buffer),size_t(size)*2);return Steinberg::kResultOk;
    }
};
int main(int argc,char** argv){
    juce::ScopedJuceInitialiser_GUI gui;
    if(argc!=2)return 2;
    const auto temp=juce::File::getCurrentWorkingDirectory().getChildFile("work/export-check-"+juce::Uuid().toString());
    temp.createDirectory();
    temp.getChildFile("Vocals.wav").replaceWithText("fixture");
    const auto job=temp.getChildFile("job.json");
    const auto status=temp.getChildFile("status.json");
    status.replaceWithText(R"({"state":"running","outputs":[{"file":"Vocals.wav"}]})");
    if(!completedStemPaths(job).isEmpty())return 8;
    status.replaceWithText(R"({"state":"done","outputs":[{"file":"Vocals.wav"},{"file":"Vocals.wav"},{"file":"missing.wav"},{"file":"../escape.wav"},{"file":"/tmp/escape.wav"}]})");
    const auto files=completedStemPaths(job);
    if(files.size()!=1 || files[0]!=temp.getChildFile("Vocals.wav").getFullPathName())return 9;
    juce::File staged;
    const auto media=temp.getChildFile("Song/Media/StemForge");
    if(stageCompletedJob(job,media,staged).failed() || !files[0].isNotEmpty() || !juce::File(files[0]).existsAsFile())return 10;
    if(completedStemPaths(staged).size()!=1 || !completedStemPaths(staged)[0].startsWith(media.getFullPathName()))return 11;
    // Use a real WAV to verify audio samples produced by in-plugin preview.
    const auto tone=temp.getChildFile("Tone.wav");
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(tone.createOutputStream().release(),48000,2,16,{},0));
    juce::AudioBuffer<float> toneAudio(2,48000);
    for(int c=0;c<2;++c)for(int n=0;n<48000;++n)toneAudio.setSample(c,n,0.2f*std::sin(float(n)*0.057595865f));
    if(!writer || !writer->writeFromAudioSampleBuffer(toneAudio,0,48000))return 12;writer.reset();
    {
        ForgeProcessor preview;preview.prepareToPlay(48000,512);
        if(!preview.loadPreview(tone) || std::abs(preview.previewDuration()-1.0)>0.001)return 13;
        preview.togglePreview();juce::AudioBuffer<float> rendered(2,512);juce::MidiBuffer empty;
        float peak=0;for(int i=0;i<10;++i){rendered.clear();preview.processBlock(rendered,empty);peak=juce::jmax(peak,rendered.getMagnitude(0,512));}
        if(peak<0.01f)return 14;
        preview.stopPreview();preview.seekPreview(0.5);
        if(std::abs(preview.previewPosition()-0.5)>0.01)return 15;
        preview.projectFolder=temp.getFullPathName();preview.selectedStems={"Guitar","Piano"};juce::MemoryBlock saved;preview.getStateInformation(saved);
        ForgeProcessor restored;restored.setStateInformation(saved.getData(),int(saved.getSize()));
        if(restored.projectFolder!=preview.projectFolder || restored.selectedStems!=preview.selectedStems)return 16;
        preview.releaseResources();
    }
    {
        MockSongHost host;host.folder=temp.getFullPathName();SongContext context;context.setIComponentHandler(&host);
        auto folders=context.folders();
        if(!folders.available || folders.documentID!="own-song" || folders.audio!=temp.getChildFile("Media"))return 17;
        if(folders.name!=juce::String::fromUTF8("検証ソング"))return 18;
        host.folder.clear();if(context.folders().available)return 19;
        context.setIComponentHandler(nullptr);if(host.references!=1 || context.folders().available)return 20;
        juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Standalone);
        ForgeProcessor standalone;juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Undefined);
        if(standalone.getTotalNumInputChannels()!=0 || standalone.getTotalNumOutputChannels()!=2)return 21;
    }
    temp.deleteRecursively();
    juce::VST3PluginFormat format;
    juce::OwnedArray<juce::PluginDescription> types;
    format.findAllTypesForFile(types,argv[1]);
    if(types.size()!=1){std::cerr<<"Scan failed\n";return 3;}
    juce::String error;
    auto plugin=format.createInstanceFromDescription(*types[0],48000,512,error);
    if(!plugin){std::cerr<<error<<"\n";return 4;}
    plugin->prepareToPlay(48000,512);
    juce::AudioBuffer<float> audio(2,512);juce::MidiBuffer midi;
    for(int ch=0;ch<2;++ch)for(int n=0;n<512;++n)audio.setSample(ch,n,float(n-256)/512.0f);
    juce::AudioBuffer<float> original;original.makeCopyOf(audio);
    plugin->processBlock(audio,midi);
    for(int ch=0;ch<2;++ch)for(int n=0;n<512;++n)if(audio.getSample(ch,n)!=original.getSample(ch,n))return 5;
    juce::MemoryBlock state;plugin->getStateInformation(state);if(state.getSize()==0)return 6;
    plugin->setStateInformation(state.getData(),int(state.getSize()));
    auto editor=std::unique_ptr<juce::AudioProcessorEditor>(plugin->createEditorIfNeeded());
    if(!editor || editor->getWidth()<100)return 7;
    editor=nullptr;plugin->releaseResources();
    std::cout<<"PASS: VST3 scan, instantiate, stereo 48kHz passthrough, state round-trip, editor construction; safe WAV export, song Media copy, preview sample rendering, seek, instrument persistence and per-instance Studio One folder lookup\n";
    return 0;
}
