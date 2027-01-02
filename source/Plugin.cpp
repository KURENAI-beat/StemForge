#include "Processor.h"
#include "OutputFiles.h"
#include "EnginePaths.h"
#include "ModelManagerOverlay.h"
using namespace juce;
static String ja(const char* s){return String::fromUTF8(s);}
static const Colour ink(0xff101018),panel(0xff191822),muted(0xff9994a8),pink(0xffd783e9),cyan(0xff45c9ee);
static String clockText(double seconds){const auto n=jmax(0,int(seconds));return String(n/60).paddedLeft('0',2)+":"+String(n%60).paddedLeft('0',2);}
static String stemName(const String& key){
    const StringArray keys{"Vocals","Drums","Bass","Guitar","Piano","Other","Instrumental"};
    const StringArray names{ja("ボーカル"),ja("ドラム"),ja("ベース"),ja("ギター"),ja("ピアノ"),ja("その他"),ja("伴奏")};
    const auto i=keys.indexOf(key);return i>=0?names[i]:key.startsWith("Mix_")?ja("楽器ミックス"):key;
}
class StudioLook final:public LookAndFeel_V4 {
public:
    StudioLook(){
#if JUCE_WINDOWS
        setDefaultSansSerifTypefaceName("Yu Gothic UI");
#endif
        setColour(PopupMenu::backgroundColourId,panel);setColour(PopupMenu::textColourId,Colours::white);setColour(PopupMenu::highlightedBackgroundColourId,Colour(0xff46304f));setColour(TooltipWindow::backgroundColourId,panel);setColour(TooltipWindow::textColourId,Colours::white);
    }
    void drawButtonBackground(Graphics& g,Button& b,const Colour&,bool over,bool down) override {
        auto area=b.getLocalBounds().toFloat().reduced(1);const bool primary=b.getComponentID()=="primary";
        if(primary){ColourGradient gradient(Colour(0xffe9ae85),area.getX(),0,cyan,area.getRight(),area.getBottom(),false);gradient.addColour(0.48,pink);g.setGradientFill(gradient);}
        else g.setColour(b.getToggleState()?Colour(0xff453050):over?Colour(0xff2c2937):panel);
        if(!b.isEnabled())g.setOpacity(0.4f);g.fillRoundedRectangle(area,primary?12.0f:10.0f);
        if(!primary){g.setColour(b.getToggleState()?pink:Colour(0xff36313f));g.drawRoundedRectangle(area,10,1);}
        if(down){g.setColour(Colours::black.withAlpha(0.15f));g.fillRoundedRectangle(area,10);}
    }
    void drawButtonText(Graphics& g,TextButton& b,bool,bool) override {
        g.setColour((b.getComponentID()=="primary"?Colour(0xff201126):b.getToggleState()?Colours::white:Colour(0xffc9c4d4)).withMultipliedAlpha(b.isEnabled()?1.0f:0.4f));
        g.setFont(FontOptions(14.0f,Font::bold));g.drawText(b.getButtonText(),b.getLocalBounds().reduced(7,0),Justification::centred);
    }
};
class WaveView final:public Component,private ChangeListener {
    ForgeProcessor& p;AudioFormatManager formats;AudioThumbnailCache cache{8};AudioThumbnail thumbnail{512,formats,cache};
public:
    explicit WaveView(ForgeProcessor& processor):p(processor){formats.registerBasicFormats();thumbnail.addChangeListener(this);setName(ja("波形。クリックして再生位置を変更"));}
    ~WaveView() override {thumbnail.removeChangeListener(this);}
    void setFile(const File& file){thumbnail.setSource(new FileInputSource(file));repaint();}
    void paint(Graphics& g) override {
        const auto area=getLocalBounds().toFloat().reduced(0,5);
        if(thumbnail.getTotalLength()<=0){g.setColour(muted);g.setFont(FontOptions(13));g.drawText(ja("波形を読み込んでいます…"),getLocalBounds(),Justification::centred);return;}
        g.setColour(Colour(0xff302738));g.drawHorizontalLine(getHeight()/2,0,float(getWidth()));
        ColourGradient gradient(pink,0,0,cyan,float(getWidth()),0,false);g.setGradientFill(gradient);
        thumbnail.drawChannels(g,area.toNearestInt(),0,thumbnail.getTotalLength(),0.85f);
        const float x=float(jlimit(0.0,1.0,p.previewPosition()/jmax(0.001,p.previewDuration())))*float(getWidth());
        g.setColour(Colours::white.withAlpha(0.9f));g.drawVerticalLine(roundToInt(x),area.getY(),area.getBottom());g.fillEllipse(x-3,area.getY()-3,6,6);
    }
    void mouseDown(const MouseEvent& e) override {if(p.hasPreview())p.seekPreview(double(jlimit(0,getWidth(),e.x))/jmax(1,getWidth())*p.previewDuration());repaint();}
    void mouseDrag(const MouseEvent& e) override {mouseDown(e);}
private:
    void changeListenerCallback(ChangeBroadcaster*) override {repaint();}
};
class ExportButton final:public TextButton {
public:
    std::function<StringArray()> files;std::function<void()> failed;
    ExportButton():TextButton(ja("DAWへドラッグ ↗")){}
    void mouseDown(const MouseEvent& e) override{attempted=false;TextButton::mouseDown(e);}
    void mouseDrag(const MouseEvent& e) override {
        TextButton::mouseDrag(e);if(attempted || !isEnabled() || e.getDistanceFromDragStart()<6)return;attempted=true;
        const auto paths=files?files():StringArray();if(paths.isEmpty() || !DragAndDropContainer::performExternalDragDropOfFiles(paths,false,this))if(failed)failed();
    }
private:bool attempted=false;
};
class ForgeEditor final:public AudioProcessorEditor,private Timer,public FileDragAndDropTarget,public DragAndDropContainer,private ListBoxModel {
    ForgeProcessor& p;StudioLook look;TooltipWindow tooltips{this,550};WaveView wave;
    TextButton choose{ja("ファイルを選ぶ")},separate{ja("分離する")},play{ja("再生")},original{ja("原音")},modelsBtn{ja("モデル管理")},more{ja("•••")};Label destination;
    ExportButton dragAll;OwnedArray<TextButton> instruments;StringArray keys{"Vocals","Drums","Bass","Guitar","Piano","Other","Instrumental"};
    ListBox results{ja("分離した音源"),this};StringArray exportFiles;
    ModelManagerOverlay modelOverlay;
    std::unique_ptr<FileChooser> chooser;
    File root{StemForgePaths::appDataRoot()};String sourceTitle,statusMessage,previewTitle,observedMessage,observedState,observedJob;StringArray terminalLines;
    bool loaded=false,busy=false,copying=false,dragHover=false,updatingRows=false,showingModels=false;int64 lastPoll=0;
public:
    explicit ForgeEditor(ForgeProcessor& proc):AudioProcessorEditor(proc),p(proc),wave(proc){
        setLookAndFeel(&look);setOpaque(true);
        StemForgePaths::syncBundledEngine();
        for(auto* c:std::initializer_list<Component*>{&choose,&separate,&play,&original,&modelsBtn,&more,&destination,&wave,&results,&dragAll})addAndMakeVisible(c);
        addChildComponent(modelOverlay);
        modelOverlay.onClose=[this]{closeModelManager();};
        modelOverlay.onStateChanged=[this]{updateModelButton();};
        modelsBtn.onClick=[this]{openModelManager();};
        for(const auto& key:keys){auto* b=instruments.add(new TextButton(stemName(key)));addAndMakeVisible(b);b->setClickingTogglesState(true);b->setToggleState(p.selectedStems.contains(key),dontSendNotification);b->onClick=[this]{p.selectedStems.clear();for(int i=0;i<instruments.size();++i)if(instruments[i]->getToggleState())p.selectedStems.add(keys[i]);updateControls();};}
        instruments[5]->setTooltip(ja("ほかの分類に入らない音。鍵盤・ブラスだけを独立して取り出す機能ではありません。"));
        choose.onClick=[this]{chooseAudio();};separate.onClick=[this]{if(busy)cancelJob();else launch();};
        play.onClick=[this]{p.togglePreview();updateControls();};play.setTooltip(ja("このトラックの出力から試聴します。DAWの再生を止めてお使いください。"));
        original.onClick=[this]{preview(File(p.input),ja("原音"));};more.onClick=[this]{showMenu();};
        results.setMultipleSelectionEnabled(true);results.setRowHeight(38);results.setColour(ListBox::backgroundColourId,Colours::transparentBlack);results.setColour(ListBox::outlineColourId,Colours::transparentBlack);
        dragAll.files=[this]{return portableFiles()?exportFiles:StringArray();};dragAll.failed=[this]{addEvent(ja("ドラッグできませんでした。保存先とWAVを確認してください。"));};
        dragAll.setTooltip(ja("押したままStudio Oneへドラッグ。複数のWAVをまとめて取り込めます。"));
        destination.setColour(Label::textColourId,muted);destination.setFont(FontOptions(12));refreshDestination();
        if(File(p.input).existsAsFile()){loaded=p.loadPreview(File(p.input));if(loaded){wave.setFile(File(p.input));previewTitle=ja("原音");sourceTitle=File(p.input).getFileName();}}
        setSize(loaded?880:760,loaded?740:430);statusMessage=ja("取り出す音を選んで、分離を始めましょう。");
        if(loaded)addEvent(ja("音源を読み込みました。波形をクリックすると再生位置を変更できます。"));
        updateControls();
        modelOverlay.startUpdateCheck();
        if(!StemForgePaths::isEngineReady())openModelManager();
        startTimer(50);pollJob();
    }
    ~ForgeEditor() override {stopTimer();p.stopPreview();setLookAndFeel(nullptr);results.setModel(nullptr);}
    void paint(Graphics& g) override {
        g.fillAll(ink);auto outer=getLocalBounds().toFloat().reduced(2);
        ColourGradient edge(Colour(0xffd9a586),0,0,cyan,float(getWidth()),float(getHeight()),false);edge.addColour(0.5,pink);
        for(int i=5;i>=1;--i){g.setGradientFill(edge);g.setOpacity(0.025f*float(6-i));g.drawRoundedRectangle(outer.reduced(float(i)),15,float(i+1));}
        g.setOpacity(1);g.setGradientFill(edge);g.drawRoundedRectangle(outer,15,1.2f);
        g.setColour(Colour(0xffe8deef));g.setFont(FontOptions(17,Font::bold));g.drawText("STEMFORGE",32,21,200,28,Justification::centredLeft);
        g.setColour(muted);g.setFont(FontOptions(11));g.drawText("MAKE ROOM FOR EVERY SOUND",32,48,300,17,Justification::centredLeft);
        if(!loaded){
            auto drop=juce::Rectangle<float>(52,88,float(getWidth()-104),246);g.setColour(dragHover?Colour(0xff292030):Colour(0xff15121d));g.fillRoundedRectangle(drop,18);
            Path path,dashed;path.addRoundedRectangle(drop,18);const float lengths[]{7,7};PathStrokeType(1).createDashedStroke(dashed,path,lengths,2);g.setColour(dragHover?cyan:Colour(0xff8b8295));g.fillPath(dashed);
            g.setColour(muted);g.setFont(FontOptions(14));g.drawText(ja("または、ここに音源をドラッグ＆ドロップ"),72,244,getWidth()-144,26,Justification::centred);
            g.setFont(FontOptions(11));g.drawText(ja("WAV · MP3 · FLAC · AIFF · M4A"),72,280,getWidth()-144,20,Justification::centred);
            g.setColour(muted);g.setFont(FontOptions(12));g.drawText(statusMessage,32,354,getWidth()-64,38,Justification::centred);return;
        }
        g.setColour(Colours::white);g.setFont(FontOptions(19,Font::bold));g.drawText(sourceTitle,32,81,810,28,Justification::centredLeft);
        g.setColour(panel);g.fillRoundedRectangle(32,122,816,145,14);
        g.setColour(muted);g.setFont(FontOptions(13));g.drawText(previewTitle,144,133,495,25,Justification::centredLeft);
        g.setColour(Colour(0xffc4bbd0));g.setFont(FontOptions(12));g.drawText(clockText(p.previewPosition())+" / "+clockText(p.previewDuration()),656,133,167,25,Justification::centredRight);
        g.setColour(Colours::white);g.setFont(FontOptions(16,Font::bold));g.drawText(ja("取り出す音を選択"),32,282,400,25,Justification::centredLeft);
        g.setColour(muted);g.setFont(FontOptions(11));g.drawText(ja("複数選択できます"),620,282,228,25,Justification::centredRight);
        g.setFont(FontOptions(11));g.drawText(ja("AIが曲全体を解析し、選んだパートだけをWAVに保存します。"),32,354,816,22,Justification::centredLeft);
        g.setColour(Colour(0xff0b0b10));g.fillRoundedRectangle(32,440,816,91,12);
        g.setColour(busy||copying?cyan:pink);g.fillEllipse(46,453,6,6);g.setFont(FontOptions(Font::getDefaultMonospacedFontName(),11,Font::plain));
        const int first=jmax(0,terminalLines.size()-3);for(int i=first;i<terminalLines.size();++i){g.setColour(i==terminalLines.size()-1?Colour(0xffd0c6dd):muted);g.drawText(terminalLines[i],62,449+(i-first)*23,768,22,Justification::centredLeft);}
        if(busy||copying){const float x=float(std::fmod(Time::getMillisecondCounterHiRes()/12.0,760.0));g.setColour(pink.withAlpha(0.7f));g.fillRoundedRectangle(48+x,527,28,2,1);}
        g.setColour(Colours::white);g.setFont(FontOptions(16,Font::bold));g.drawText(ja("分離した音源"),32,545,360,27,Justification::centredLeft);
        g.setColour(muted);g.setFont(FontOptions(11));g.drawText(ja("クリックで試聴を切替 · 行をドラッグしてDAWへ"),32,571,610,20,Justification::centredLeft);
        g.setColour(panel);g.fillRoundedRectangle(32,600,816,83,12);
        if(exportFiles.isEmpty()){g.setColour(muted);g.setFont(FontOptions(13));g.drawText(ja("分離が終わると、選んだ音がここに並びます。"),46,615,788,46,Justification::centred);}
        g.setColour(muted);g.setFont(FontOptions(10));g.drawText(ja("Studio One内ではソングの音声フォルダへ自動保存。移行時はMediaも一緒にコピーしてください。"),32,710,816,17,Justification::centredLeft);
    }
    void resized() override {
        more.setBounds(getWidth()-76,24,44,30);
        modelsBtn.setBounds(getWidth()-194,24,110,30);
        modelOverlay.setBounds(getLocalBounds());
        if(!loaded){choose.setBounds(getWidth()/2-130,170,260,56);return;}
        choose.setBounds(getWidth()-337,24,135,30);wave.setBounds(49,175,782,74);play.setBounds(48,133,84,28);original.setBounds(549,133,82,27);
        for(int i=0;i<instruments.size();++i)instruments[i]->setBounds(32+i*118,315,108,34);
        separate.setBounds(590,387,258,40);destination.setBounds(32,387,540,40);
        dragAll.setBounds(646,548,202,33);results.setBounds(44,604,792,75);
    }
    void updateControls(){
        for(auto* c:std::initializer_list<Component*>{&separate,&play,&original,&destination,&wave,&results,&dragAll})c->setVisible(loaded);
        for(auto* b:instruments){b->setVisible(loaded);b->setEnabled(!busy&&!copying);}
        choose.setButtonText(loaded?ja("音源を変更"):ja("ファイルを選ぶ"));choose.setComponentID(loaded?"":"primary");choose.setEnabled(!busy&&!copying);
        separate.setComponentID("primary");separate.setButtonText(busy?ja("中止する"):ja("選んだ音を分離"));separate.setEnabled(!copying&&(busy||!p.selectedStems.isEmpty()));
        play.setButtonText(p.previewPlaying()?ja("一時停止"):ja("再生"));play.setEnabled(p.hasPreview());original.setEnabled(File(p.input).existsAsFile());original.setVisible(loaded&&previewTitle!=ja("原音"));
        destination.setText(p.projectFolder.isNotEmpty()?ja("自動保存：")+File(p.projectFolder).getFileName()+" / "+File(p.output).getParentDirectory().getFileName():ja("保存先：StemForge/results（共通フォルダ）"),dontSendNotification);
        destination.setTooltip(p.output);
        dragAll.setEnabled(portableFiles());updateModelButton();resized();repaint();
    }
    void updateModelButton(){
        const bool ready=StemForgePaths::isEngineReady();
        const bool hasUpd=modelOverlay.hasUpdateAvailable();
        modelsBtn.setButtonText(!ready?ja("セットアップ"):hasUpd?ja("更新あり ●"):ja("モデル管理"));
        modelsBtn.setComponentID((!ready||hasUpd)?"primary":"");
        modelsBtn.setEnabled(!busy&&!copying);
    }
    void openModelManager(){
        showingModels=true;modelOverlay.refreshState();modelOverlay.setVisible(true);modelOverlay.toFront(true);
        if(!loaded)setSize(760,605);
        resized();
    }
    void closeModelManager(){
        showingModels=false;modelOverlay.setVisible(false);
        if(!loaded)setSize(760,430);
        updateControls();
    }
    void addEvent(const String& message){if(message.isEmpty())return;statusMessage=message;terminalLines.add("["+Time::getCurrentTime().formatted("%H:%M:%S")+"]  > "+message);while(terminalLines.size()>40)terminalLines.remove(0);repaint();}
    bool portableFiles()const{if(p.output.isEmpty()||exportFiles.isEmpty()||copying)return false;for(const auto& f:exportFiles)if(!File(f).isAChildOf(File(p.output))||!File(f).existsAsFile())return false;return true;}
    bool preview(const File& file,const String& title){
        if(!p.loadPreview(file)){addEvent(ja("この音源は試聴できません。WAVやMP3を選び直してください。"));return false;}
        wave.setFile(file);previewTitle=title;updateControls();return true;
    }
    void selectAudio(const File& file){
        if(!preview(file,ja("原音")))return;p.input=file.getFullPathName();p.job.clear();observedJob.clear();observedState.clear();observedMessage.clear();exportFiles.clear();results.updateContent();sourceTitle=file.getFileName();loaded=true;terminalLines.clear();
        setSize(880,740);addEvent(ja("音源を読み込みました。再生ボタンで試聴できます。"));addEvent(ja("取り出したい楽器を選んでください。"));updateControls();
    }
    void chooseAudio(){chooser=std::make_unique<FileChooser>(ja("分離する音源を選択"),File(p.input),"*.wav;*.flac;*.aiff;*.aif;*.mp3;*.m4a");chooser->launchAsync(FileBrowserComponent::openMode|FileBrowserComponent::canSelectFiles,[safe=Component::SafePointer<ForgeEditor>(this)](const FileChooser& c){if(safe&&c.getResult().existsAsFile())safe->selectAudio(c.getResult());});}
    bool isInterestedInFileDrag(const StringArray& files) override{return !showingModels&&!busy&&!copying&&files.size()==1&&File(files[0]).hasFileExtension("wav;flac;aiff;aif;mp3;m4a;ogg");}
    void fileDragEnter(const StringArray&,int,int) override {dragHover=true;repaint();}
    void fileDragExit(const StringArray&) override {dragHover=false;repaint();}
    void filesDropped(const StringArray& paths,int,int) override {dragHover=false;if(isInterestedInFileDrag(paths))selectAudio(File(paths[0]));}
    bool refreshDestination(){
        const auto previous=p.output;
        if(p.wrapperType!=AudioProcessor::wrapperType_Standalone){
            const auto folders=p.songContext.folders();
            if(folders.available){
                p.projectFolder=folders.document.getFullPathName();
                p.output=folders.audio.getChildFile("StemForge").getFullPathName();
                if(p.job.isNotEmpty()&&!File(p.job).getParentDirectory().isDirectory()){
                    const auto relocated=File(p.output).getChildFile(File(p.job).getParentDirectory().getFileName()).getChildFile("job.json");
                    if(!completedStemPaths(relocated).isEmpty())p.job=relocated.getFullPathName();
                }
                if(previous!=p.output&&loaded&&!exportFiles.isEmpty()&&!busy&&!copying)stageResults();
                return true;
            }
        }
        p.projectFolder.clear();
        p.output=root.getChildFile("results").getFullPathName();
        File(p.output).createDirectory();
        return true;
    }
    void stageResults(){
        if(exportFiles.isEmpty()||p.output.isEmpty()||portableFiles())return;
        copying=true;updateControls();addEvent(ja("既存の分離音源をソング内へコピーしています…"));
        const auto job=File(p.job),media=File(p.output);Component::SafePointer<ForgeEditor> safe(this);
        Thread::launch([safe,job,media]{File staged;const auto result=stageCompletedJob(job,media,staged);MessageManager::callAsync([safe,result,staged]{if(!safe)return;safe->copying=false;if(result.wasOk()){safe->p.job=staged.getFullPathName();safe->observedJob.clear();safe->addEvent(ja("ソング内へのコピーが完了しました。DAWへドラッグできます。"));safe->pollJob();}else safe->addEvent(ja("コピーできませんでした。保存先の空き容量とアクセス権を確認してください。"));safe->updateControls();});});
    }
    void launch(){
        if(busy||copying||p.selectedStems.isEmpty())return;if(!File(p.input).existsAsFile()){addEvent(ja("元の音源が見つかりません。ファイルを選び直してください。"));return;}
        if(!refreshDestination()){addEvent(ja("先にStudio Oneでソングを保存してください。音声フォルダへ自動保存します。"));return;}
        auto mode=p.mode;if(mode==0)mode=(p.selectedStems.contains("Drums")||p.selectedStems.contains("Bass")||p.selectedStems.contains("Guitar")||p.selectedStems.contains("Piano")||p.selectedStems.contains("Other"))?1:3;
        if(mode==3&&(p.selectedStems.contains("Drums")||p.selectedStems.contains("Bass")||p.selectedStems.contains("Guitar")||p.selectedStems.contains("Piano")||p.selectedStems.contains("Other")))mode=1;
        if(mode==4&&(p.selectedStems.contains("Guitar")||p.selectedStems.contains("Piano")))mode=1;
        const auto dir=File(p.output).getChildFile(File::createLegalFileName(File(p.input).getFileNameWithoutExtension())+"_"+Time::getCurrentTime().formatted("%Y%m%d_%H%M%S")+"_"+Uuid().toString().substring(0,6));
        if(dir.createDirectory().failed()){addEvent(ja("ソングの音声フォルダへ書き込めません。空き容量とアクセス権を確認してください。"));return;}
        auto* object=new DynamicObject();object->setProperty("input",p.input);object->setProperty("mode",mode);Array<var> stems;for(const auto& key:p.selectedStems)stems.add(key);object->setProperty("selected_stems",var(stems));
        const auto job=dir.getChildFile("job.json");if(!job.replaceWithText(JSON::toString(var(object)))){addEvent(ja("処理の設定を保存できませんでした。"));return;}
        p.stopPreview();p.job=job.getFullPathName();observedJob.clear();observedState.clear();observedMessage.clear();exportFiles.clear();results.updateContent();
        if(!StemForgePaths::isEngineReady()){addEvent(ja("初回セットアップが必要です。右上の「セットアップ」からエンジンを構築してください。"));openModelManager();return;}
        const auto python=StemForgePaths::pythonExe(),script=StemForgePaths::workerScript();
        if(!p.worker.start(StringArray{python.getFullPathName(),script.getFullPathName(),"--job",p.job},0)){addEvent(ja("分離エンジンを起動できませんでした。"));return;}
        busy=true;addEvent(ja("分離を開始します。選択した")+String(p.selectedStems.size())+ja("パートを書き出します。"));updateControls();
    }
    void cancelJob(){if(p.job.isNotEmpty())File(p.job).getSiblingFile("cancel").replaceWithText("cancel");addEvent(ja("中止しています…"));}
    String readableStatus(const var& st)const{
        const auto state=st["state"].toString(),message=st["message"].toString();
        if(state=="done")return ja("完了：")+String(st["outputs"].size())+ja("パートを保存しました。行を選ぶと試聴できます。");
        if(state=="cancelled")return ja("中止しました。もう一度分離を開始できます。");
        if(state=="error")return message.startsWith("Failed:")?ja("分離できませんでした。メニューから詳細ログを確認してください。"):message;
        if(message=="Starting engine")return ja("AIエンジンを起動しています…");
        if(message.startsWith("Loading"))return ja("AIモデルを読み込んでいます…");if(message.startsWith("Separating"))return ja("AIでパートを分離しています…");
        if(message.startsWith("Waiting"))return ja("ほかの処理が終わるまで待機しています…");if(message.startsWith("Writing")||message.startsWith("Aligning"))return ja("WAVを書き出しています…");return message;
    }
    void pollJob(){
        if(!loaded||p.job.isEmpty())return;
        const auto st=JSON::parse(File(p.job).getSiblingFile("status.json"));
        if(st.isObject()){
            busy=st["state"].toString()=="running";const int pid=int(st["pid"]);
            if(busy&&pid>0&&!StemForgePaths::isPidAlive(pid)){busy=false;addEvent(ja("処理が停止しました。もう一度分離を開始してください。"));}
            const auto message=readableStatus(st),state=st["state"].toString();
            if(message!=observedMessage||p.job!=observedJob||state!=observedState){observedMessage=message;observedState=state;observedJob=p.job;addEvent(message);}
        }else if(busy&&!p.worker.isRunning()){busy=false;addEvent(ja("処理を開始できませんでした。詳細ログを確認してください。"));}
        const auto files=completedStemPaths(File(p.job));
        if(files!=exportFiles){updatingRows=true;exportFiles=files;results.deselectAllRows();results.updateContent();updatingRows=false;if(!exportFiles.isEmpty())results.selectRow(0);repaint();}
        updateControls();
    }
    void timerCallback() override {
        if(p.previewPlaying())wave.repaint();const auto text=p.previewPlaying()?ja("一時停止"):ja("再生");if(play.getButtonText()!=text)play.setButtonText(text);
        if(loaded&&p.previewPlaying())repaint(640,130,190,34);
        const auto now=Time::currentTimeMillis();if(now-lastPoll>=500){lastPoll=now;if(!busy&&!copying)refreshDestination();pollJob();if(!showingModels)modelOverlay.refreshState();if(busy||copying)repaint(32,440,816,91);localizeStandalone();}
    }
    void localizeStandalone(){if(p.wrapperType!=AudioProcessor::wrapperType_Standalone)return;std::function<void(Component&)> visit=[&](Component& c){if(auto* b=dynamic_cast<Button*>(&c)){if(b->getButtonText()=="Options")b->setButtonText(ja("設定"));if(b->getButtonText()=="Settings...")b->setButtonText(ja("音声設定"));}if(auto* label=dynamic_cast<Label*>(&c))if(label->getText()=="Audio input is muted to avoid feedback loop")label->setText(ja("音声入力をミュートしています。ファイルの試聴・分離は利用できます。"),dontSendNotification);for(auto* child:c.getChildren())visit(*child);};visit(*getTopLevelComponent());}
    void showMenu(){
#if JUCE_WINDOWS
        const auto openFolderLabel=ja("保存先をエクスプローラーで開く");
#else
        const auto openFolderLabel=ja("保存先をFinderで開く");
#endif
        PopupMenu menu;menu.addItem(1,ja("過去の分離結果を開く…"),!busy&&!copying);menu.addItem(2,openFolderLabel,File(p.output).isDirectory());
        menu.addItem(3,ja("詳細ログを開く"),p.job.isNotEmpty()&&File(p.job).getSiblingFile("engine.log").existsAsFile());
        menu.addItem(4,ja("エンジン ＆ モデル管理…"),!busy&&!copying);
        PopupMenu quality;quality.addItem(10,ja("自動（選んだ楽器に合わせる）"),true,p.mode==0);quality.addItem(11,ja("6ステム・RoFormer"),true,p.mode==1);quality.addItem(12,ja("3段階・RoFormer"),true,p.mode==2);quality.addItem(14,ja("4ステム・Demucs"),true,p.mode==4);menu.addSubMenu(ja("分離方式"),quality,!busy);
        menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&more),[safe=Component::SafePointer<ForgeEditor>(this)](int id){if(!safe)return;if(id==1)safe->openHistory();if(id==2)File(safe->p.output).startAsProcess();if(id==3)File(safe->p.job).getSiblingFile("engine.log").startAsProcess();if(id==4)safe->openModelManager();if(id>=10){safe->p.mode=id-10;safe->addEvent(ja("分離方式を変更しました。"));}});
    }
    void openHistory(){
        chooser=std::make_unique<FileChooser>(ja("完成した分離結果フォルダを選択"),p.output.isEmpty()?root.getChildFile("results"):File(p.output));
        chooser->launchAsync(FileBrowserComponent::openMode|FileBrowserComponent::canSelectDirectories,[safe=Component::SafePointer<ForgeEditor>(this)](const FileChooser& c){
            if(!safe||!c.getResult().isDirectory())return;const auto job=c.getResult().getChildFile("job.json");const auto files=completedStemPaths(job);
            if(files.isEmpty()){safe->addEvent(ja("完成したWAVがありません。分離結果のフォルダを選んでください。"));return;}
            safe->p.job=job.getFullPathName();const auto source=JSON::parse(c.getResult().getChildFile("manifest.json"))["source"].toString();safe->p.input=source;safe->sourceTitle=File(source).getFileName();safe->loaded=true;safe->setSize(880,740);safe->observedJob.clear();safe->refreshDestination();safe->pollJob();safe->stageResults();
        });
    }
    int getNumRows() override{return exportFiles.size();}
    String getNameForRow(int row) override{return isPositiveAndBelow(row,exportFiles.size())?stemName(File(exportFiles[row]).getFileNameWithoutExtension()):String();}
    String getTooltipForRow(int row) override{return isPositiveAndBelow(row,exportFiles.size())?ja("クリックで波形を表示・再生ボタンで試聴。DAWへドラッグできます。"):String();}
    void paintListBoxItem(int row,Graphics& g,int width,int height,bool selected) override {
        if(!isPositiveAndBelow(row,exportFiles.size()))return;
        if(selected){g.setColour(Colour(0xff35263e));g.fillRoundedRectangle(juce::Rectangle<float>(0,2,float(width),float(height-4)),8);}
        g.setColour(selected?pink:Colour(0xffdbd3e6));g.setFont(FontOptions(14,Font::bold));g.drawText(stemName(File(exportFiles[row]).getFileNameWithoutExtension()),12,0,300,height,Justification::centredLeft);
        g.setColour(muted);g.setFont(FontOptions(11));g.drawText(File(exportFiles[row]).getFileName(),320,0,width-360,height,Justification::centredLeft);g.drawText(ja("⠿"),width-28,0,20,height,Justification::centred);
    }
    void selectedRowsChanged(int row) override {if(!updatingRows&&isPositiveAndBelow(row,exportFiles.size()))preview(File(exportFiles[row]),stemName(File(exportFiles[row]).getFileNameWithoutExtension()));}
    var getDragSourceDescription(const SparseSet<int>& rows) override {
        if(!portableFiles()){addEvent(ja("先にStudio Oneでソングを保存してください。音声フォルダへ自動コピーします。"));return {};}
        Array<var> paths;for(int i=0;i<rows.size();++i)if(isPositiveAndBelow(rows[i],exportFiles.size()))paths.add(exportFiles[rows[i]]);return paths.isEmpty()?var():var(paths);
    }
    bool shouldDropFilesWhenDraggedExternally(const DragAndDropTarget::SourceDetails& details,StringArray& paths,bool& move) override {
        if(details.sourceComponent.get()!=&results||!portableFiles())return false;
        if(auto* files=details.description.getArray())for(const auto& f:*files)if(exportFiles.contains(f.toString())&&File(f.toString()).existsAsFile())paths.add(f.toString());move=false;return !paths.isEmpty();
    }
};
AudioProcessorEditor* ForgeProcessor::createEditor(){return new ForgeEditor(*this);}
AudioProcessor* JUCE_CALLTYPE createPluginFilter(){return new ForgeProcessor();}
