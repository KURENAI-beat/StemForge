#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include "HostContext.h"
class ForgeProcessor final : public juce::AudioProcessor {
public:
    ForgeProcessor(): AudioProcessor(BusesProperties().withInput("Input",juce::AudioChannelSet::stereo(),true).withOutput("Output",juce::AudioChannelSet::stereo(),true)) {
        if(wrapperType==wrapperType_Standalone){auto layout=getBusesLayout();layout.inputBuses.getReference(0)=juce::AudioChannelSet::disabled();setBusesLayout(layout);}
        previewFormats.registerBasicFormats();previewThread.startThread();
    }
    ~ForgeProcessor() override {clearPreview();previewThread.stopThread(2000);}
    const juce::String getName() const override {return "StemForge";}
    void prepareToPlay(double rate,int block) override {
        previewBuffer.setSize(2,juce::jmax(2048,block));transport.prepareToPlay(block,rate);
    }
    void releaseResources() override {transport.releaseResources();}
    bool isBusesLayoutSupported(const BusesLayout& l) const override {
        if(wrapperType==wrapperType_Standalone && l.getMainInputChannelSet().isDisabled())return l.getMainOutputChannelSet()==juce::AudioChannelSet::stereo();
        return (l.getMainOutputChannelSet()==juce::AudioChannelSet::stereo() || l.getMainOutputChannelSet()==juce::AudioChannelSet::mono()) && l.getMainInputChannelSet()==l.getMainOutputChannelSet();
    }
    void processBlock(juce::AudioBuffer<float>& buffer,juce::MidiBuffer& midi) override {
        juce::ScopedNoDenormals noDenormals;midi.clear();
        if(!previewReady.load() || previewBuffer.getNumSamples()==0)return;
        for(int start=0;start<buffer.getNumSamples();) {
            const auto count=juce::jmin(previewBuffer.getNumSamples(),buffer.getNumSamples()-start);
            previewBuffer.clear();transport.getNextAudioBlock({&previewBuffer,0,count});
            for(int channel=0;channel<buffer.getNumChannels();++channel)
                buffer.addFrom(channel,start,previewBuffer,juce::jmin(channel,1),0,count,0.7f);
            start+=count;
        }
    }
    bool loadPreview(const juce::File& file) {
        if(previewFile==file && previewReady.load())return true;
        auto reader=std::unique_ptr<juce::AudioFormatReader>(previewFormats.createReaderFor(file));
        if(!reader || reader->sampleRate<=0 || reader->lengthInSamples<=0)return false;
        clearPreview();
        const auto rate=reader->sampleRate;
        previewSource=std::make_unique<juce::AudioFormatReaderSource>(reader.release(),true);
        transport.setSource(previewSource.get(),32768,&previewThread,rate,2);
        previewFile=file;previewReady.store(true);return true;
    }
    void clearPreview() {previewReady.store(false);transport.stop();transport.setSource(nullptr);previewSource.reset();previewFile=juce::File();}
    void togglePreview() {if(!previewReady.load())return;if(transport.isPlaying())transport.stop();else {if(transport.getCurrentPosition()>=transport.getLengthInSeconds()-0.02)transport.setPosition(0);transport.start();}}
    void stopPreview(){transport.stop();}
    bool previewPlaying() const {return transport.isPlaying();}
    bool hasPreview() const {return previewReady.load();}
    double previewPosition() const {return transport.getCurrentPosition();}
    double previewDuration() const {return transport.getLengthInSeconds();}
    void seekPreview(double seconds){transport.setPosition(juce::jlimit(0.0,transport.getLengthInSeconds(),seconds));}
    bool acceptsMidi() const override {return false;}
    bool producesMidi() const override {return false;}
    double getTailLengthSeconds() const override {return 0;}
    int getNumPrograms() override {return 1;}
    int getCurrentProgram() override {return 0;}
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override {return {};}
    void changeProgramName(int,const juce::String&) override {}
    bool hasEditor() const override {return true;}
    juce::AudioProcessorEditor* createEditor() override;
    juce::String input,output,job,projectFolder;
    juce::StringArray selectedStems{"Vocals"};
    int mode=0;
    juce::ChildProcess worker;
    SongContext songContext;
    juce::VST3ClientExtensions* getVST3ClientExtensions() override {return &songContext;}
    void getStateInformation(juce::MemoryBlock& b) override {
        juce::XmlElement x("StemForge");x.setAttribute("uiVersion",3);x.setAttribute("projectFolder",projectFolder);x.setAttribute("input",input);x.setAttribute("output",output);x.setAttribute("job",job);x.setAttribute("mode",mode);x.setAttribute("selected",selectedStems.joinIntoString(","));copyXmlToBinary(x,b);
    }
    void setStateInformation(const void* d,int size) override {
        if(auto x=getXmlFromBinary(d,size);x && x->hasTagName("StemForge")) {
            projectFolder=x->getStringAttribute("projectFolder");output=x->getStringAttribute("output");job=x->getStringAttribute("job");
            if(x->getIntAttribute("uiVersion",0)>=3) {
                input=x->getStringAttribute("input");mode=juce::jlimit(0,4,x->getIntAttribute("mode",0));
                selectedStems=juce::StringArray::fromTokens(x->getStringAttribute("selected","Vocals"),",","");
            }else {input.clear();mode=0;selectedStems={"Vocals"};}
        }
    }
private:
    juce::AudioFormatManager previewFormats;
    juce::TimeSliceThread previewThread{"StemForge Preview"};
    std::unique_ptr<juce::AudioFormatReaderSource> previewSource;
    juce::AudioTransportSource transport;
    juce::AudioBuffer<float> previewBuffer;
    juce::File previewFile;
    std::atomic<bool> previewReady{false};
};
