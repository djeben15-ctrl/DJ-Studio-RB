#pragma once
#include "SmartMixCore.h"
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <memory>
#include <cstring>
#include <atomic>

class SmartMixPanel final : public juce::Component, private juce::ListBoxModel
{
    using Hit = rbsmart::Hit;
    using Audio = juce::AudioBuffer<float>;
    struct Deck
    {
        juce::File file;
        std::shared_ptr<Audio> audio;
        double rate=0, bpm=0;
        juce::String artist, title, year, key, keyOrigin;
        int serial=0;
        bool pending=false, analysed=false;
    };
    static constexpr int limitBytes=8*1024*1024;
    static constexpr const char* catalogUrl=
        "https://raw.githubusercontent.com/rfordatascience/tidytuesday/main/data/2025/2025-08-26/billboard.csv";
public:
    std::function<void()> onClose;
    std::function<void(int,const juce::File&)> onLoad;
    std::function<void(int)> onCount;
    SmartMixPanel()
    {
        addAndMakeVisible(heading); heading.setText("RB SMART MIX",juce::dontSendNotification);
        heading.setFont(juce::Font(24.0f,juce::Font::bold));
        for(auto* b : {&enable,&online,&harmonic,&releaseOnly}) { addAndMakeVisible(b); b->setClickingTogglesState(true); }
        enable.setButtonText("SMART MIX ACTIVO"); enable.setToggleState(true,juce::dontSendNotification);
        online.setButtonText("INTERNET"); online.setToggleState(false,juce::dontSendNotification);
        harmonic.setButtonText("KEY COMPATIBLE"); harmonic.setToggleState(false,juce::dontSendNotification);
        releaseOnly.setButtonText("SOLO AÑO ESTRENO"); releaseOnly.setToggleState(false,juce::dontSendNotification);
        for(auto* b : {&import,&refresh,&close,&apply,&loadA,&loadB}) addAndMakeVisible(b);
        import.setButtonText("IMPORTAR CSV"); refresh.setButtonText("ACTUALIZAR HITS");
        close.setButtonText("VOLVER"); apply.setButtonText("BUSCAR");
        loadA.setButtonText("CARGAR A"); loadB.setButtonText("CARGAR B");
        addAndMakeVisible(deckChoice); deckChoice.addItem("DECK A",1); deckChoice.addItem("DECK B",2);
        deckChoice.setSelectedId(1,juce::dontSendNotification);
        for(auto* e:{&year,&tonic}) addAndMakeVisible(e);
        year.setTextToShowWhenEmpty("Año",juce::Colours::grey);
        year.setInputRestrictions(4,"0123456789");
        tonic.setTextToShowWhenEmpty("Key (8A / Am)",juce::Colours::grey);
        tonic.setInputRestrictions(20);
        addAndMakeVisible(reference); addAndMakeVisible(status);
        reference.setColour(juce::Label::textColourId,juce::Colour(96,210,220));
        status.setColour(juce::Label::textColourId,juce::Colour(185,195,208));
        list.setModel(this); list.setRowHeight(47);
        list.setColour(juce::ListBox::backgroundColourId,juce::Colour(18,24,33));
        addAndMakeVisible(list);
        enable.onClick=[this]{
            if(enable.getToggleState()) { startAnalysis(selected); if(online.getToggleState()&&onlineHits.empty()) download(); }
            else { ++downloadGeneration; netToken->store(downloadGeneration); busy=false; online.setToggleState(false,juce::dontSendNotification); }
            syncButtons(); showReference();
        };
        online.onClick=[this]{
            if(online.getToggleState() && enable.getToggleState()) download();
            else { ++downloadGeneration; netToken->store(downloadGeneration); busy=false; status.setText("Sin internet: se conserva el catalogo local.",juce::dontSendNotification); }
            syncButtons();
        };
        refresh.onClick=[this]{ download(); };
        import.onClick=[this]{ chooseCatalog(); };
        close.onClick=[this]{ if(onClose) onClose(); };
        deckChoice.onChange=[this]{ selected=deckChoice.getSelectedId()==2?1:0; startAnalysis(selected); showReference(); };
        harmonic.onClick=[this]{ search(); }; releaseOnly.onClick=[this]{ search(); };
        apply.onClick=[this]{ search(); };
        year.onReturnKey=[this]{ search(); }; tonic.onReturnKey=[this]{ search(); };
        loadA.onClick=[this]{ loadSelected(0); }; loadB.onClick=[this]{ loadSelected(1); };
        localHits=readCache("local.csv"); onlineHits=readCache("chart-cache.csv");
        syncButtons(); showReference();
    }
    ~SmartMixPanel() override
    {
        netToken->store(-1);
        list.setModel(nullptr);
        analysisPool.removeAllJobs(true,3000);
        networkPool.removeAllJobs(true,12000);
    }
    void trackLoaded(int deck,const juce::File& file,std::shared_ptr<Audio> audio,
                     double rate,double bpm,const juce::StringPairArray& metadata)
    {
        auto& d=decks[deck]; ++d.serial; d.file=file; d.audio=std::move(audio); d.rate=rate; d.bpm=bpm;
        d.artist=metadata.getValue("artist",{}); d.title=metadata.getValue("title",{});
        d.year=metadata.getValue("date",metadata.getValue("year",{})).substring(0,4);
        d.key=metadata.getValue("initialkey",metadata.getValue("key",{}));
        d.keyOrigin=d.key.isNotEmpty()?"etiqueta":"";
        d.pending=false; d.analysed=false;
        selected=deck; deckChoice.setSelectedId(deck+1,juce::dontSendNotification);
        startAnalysis(deck); showReference();
    }
    void setLibrary(const juce::Array<juce::File>& files)
    {
        libraryFiles=files; search();
    }
    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(13,18,25));
    }
    void resized() override
    {
        auto a=getLocalBounds().reduced(22);
        auto titleRow=a.removeFromTop(42);
        close.setBounds(titleRow.removeFromRight(115)); heading.setBounds(titleRow);
        a.removeFromTop(8); auto toggles=a.removeFromTop(32);
        enable.setBounds(toggles.removeFromLeft(185)); online.setBounds(toggles.removeFromLeft(118));
        harmonic.setBounds(toggles.removeFromLeft(160));
        releaseOnly.setBounds(toggles.removeFromLeft(166));
        refresh.setBounds(toggles.removeFromRight(165)); import.setBounds(toggles.removeFromRight(145));
        a.removeFromTop(10); auto filters=a.removeFromTop(34);
        deckChoice.setBounds(filters.removeFromLeft(112)); filters.removeFromLeft(8);
        year.setBounds(filters.removeFromLeft(88)); filters.removeFromLeft(8);
        tonic.setBounds(filters.removeFromLeft(126)); filters.removeFromLeft(8);
        apply.setBounds(filters.removeFromLeft(100));
        a.removeFromTop(6); reference.setBounds(a.removeFromTop(46));
        a.removeFromTop(6);
        auto bottom=a.removeFromBottom(39);
        loadB.setBounds(bottom.removeFromRight(130)); bottom.removeFromRight(8);
        loadA.setBounds(bottom.removeFromRight(130)); status.setBounds(bottom);
        a.removeFromBottom(8); list.setBounds(a);
    }
private:
    juce::Label heading, reference, status;
    juce::ToggleButton enable,online,harmonic,releaseOnly;
    juce::TextButton import,refresh,close,apply,loadA,loadB;
    juce::ComboBox deckChoice;
    juce::TextEditor year,tonic;
    juce::ListBox list;
    juce::ThreadPool analysisPool{1},networkPool{1};
    std::unique_ptr<juce::FileChooser> chooser;
    std::vector<Hit> localHits,onlineHits,results;
    juce::Array<juce::File> libraryFiles;
    std::array<Deck,2> decks;
    int selected=0, downloadGeneration=0;
    bool busy=false;
    std::shared_ptr<std::atomic<int>> netToken=std::make_shared<std::atomic<int>>(0);
    static juce::File cache(const juce::String& name)
    {
        auto dir=juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("DJStudioRB").getChildFile("SmartMix");
        dir.createDirectory(); return dir.getChildFile(name);
    }
    static std::vector<Hit> readCache(const juce::String& name)
    {
        auto file=cache(name);
        if(!file.existsAsFile() || file.getSize()>limitBytes) return {};
        return rbsmart::parseCatalog(file.loadFileAsString().toStdString());
    }
    static juce::String js(const std::string& s) { return juce::String::fromUTF8(s.c_str()); }
    static unsigned int syncSize(const unsigned char* p)
    {
        return (p[0]&127u)<<21 | (p[1]&127u)<<14 | (p[2]&127u)<<7 | (p[3]&127u);
    }
    // Read common ID3v2.3/2.4 fields, even when the MP3 reader omits tags.
    static void readID3(Deck& d)
    {
        juce::FileInputStream in(d.file);
        unsigned char header[10]{};
        if(!in.openedOk() || in.read(header,10)!=10 || std::memcmp(header,"ID3",3)!=0
           || (header[3]!=3 && header[3]!=4) || (header[5]&0xc0)!=0) return;
        auto n=syncSize(header+6);
        if(n<10 || n>1024*1024) return;
        juce::MemoryBlock bytes(n);
        if(in.read(bytes.getData(),static_cast<int>(n))!=static_cast<int>(n)) return;
        auto p=static_cast<const unsigned char*>(bytes.getData());
        for(unsigned int i=0;i+10<=n;)
        {
            auto frame=p+i;
            if(frame[0]==0) break;
            auto len=header[3]==4?syncSize(frame+4):
                (static_cast<unsigned>(frame[4])<<24)|(static_cast<unsigned>(frame[5])<<16)|
                (static_cast<unsigned>(frame[6])<<8)|frame[7];
            i+=10;
            if(len>n-i) break;
            if(len>1 && frame[0]=='T' && frame[9]==0)
            {
                auto data=p+i; juce::String value;
                if(data[0]==3) value=juce::String::fromUTF8(reinterpret_cast<const char*>(data+1),static_cast<int>(len-1));
                else if(data[0]==0)
                {
                    for(unsigned int j=1;j<len&&data[j]!=0;++j) value+=juce::String::charToString(data[j]);
                }
                else if(data[0]==1 || data[0]==2)
                {
                    bool little=len>=3&&data[1]==0xff&&data[2]==0xfe;
                    unsigned int j=(len>=3&&((data[1]==0xff&&data[2]==0xfe)||(data[1]==0xfe&&data[2]==0xff)))?3:1;
                    for(;j+1<len;j+=2)
                    {
                        unsigned int ch=little?(data[j]|(data[j+1]<<8)):((data[j]<<8)|data[j+1]);
                        if(ch==0) break;
                        if(ch<0xd800||ch>0xdfff) value+=juce::String::charToString(ch);
                    }
                }
                if(std::memcmp(frame,"TPE1",4)==0) d.artist=value;
                if(std::memcmp(frame,"TIT2",4)==0) d.title=value;
                if(std::memcmp(frame,"TYER",4)==0||std::memcmp(frame,"TDRC",4)==0) d.year=value.substring(0,4);
                if(std::memcmp(frame,"TKEY",4)==0 && value.isNotEmpty()) { d.key=value; d.keyOrigin="etiqueta"; }
            }
            i+=len;
        }
    }
    // Sample dispersed windows only; never decode or process on the audio callback.
    static juce::String estimateKey(const Deck& d)
    {
        constexpr int order=13, n=1<<order;
        if(!d.audio || d.rate<8000 || d.audio->getNumSamples()<n) return {};
        juce::dsp::FFT fft(order);
        std::vector<float> buf(2*n),window(n);
        for(int i=0;i<n;++i) window[i]=0.5f-0.5f*std::cos(juce::MathConstants<float>::twoPi*i/(n-1));
        std::array<double,12> chroma{};
        auto length=d.audio->getNumSamples();
        for(int part=0;part<40;++part)
        {
            int pos=static_cast<int>((length-n)*(0.12+0.76*part/39.0));
            std::fill(buf.begin(),buf.end(),0.0f);
            for(int i=0;i<n;++i)
            {
                float x=d.audio->getSample(0,pos+i);
                if(d.audio->getNumChannels()>1) x=0.5f*(x+d.audio->getSample(1,pos+i));
                buf[static_cast<size_t>(i)]=x*window[static_cast<size_t>(i)];
            }
            fft.performFrequencyOnlyForwardTransform(buf.data(),true);
            int first=juce::jmax(2,static_cast<int>(90*n/d.rate));
            int last=juce::jmin(n/2-2,static_cast<int>(3000*n/d.rate));
            std::array<double,12> frame{};
            for(int i=first;i<=last;++i)
            {
                float v=buf[i]; if(v<buf[i-1] || v<buf[i+1] || v<1.0e-5f) continue;
                double denom=buf[i-1]-2.0*v+buf[i+1];
                double offset=std::abs(denom)>1.0e-12?0.5*(buf[i-1]-buf[i+1])/denom:0;
                double midi=69+12*std::log2((i+juce::jlimit(-0.5,0.5,offset))*d.rate/n/440.0);
                auto note=static_cast<int>(std::round(midi));
                if(std::abs(midi-note)<0.42) frame[static_cast<size_t>((note%12+12)%12)]+=std::sqrt(v);
            }
            double total=0; for(double v:frame) total+=v;
            if(total>0) for(int k=0;k<12;++k) chroma[k]+=frame[k]/total;
        }
        static const double major[]={6.35,2.23,3.48,2.33,4.38,4.09,2.52,5.19,2.39,3.66,2.29,2.88};
        static const double minor[]={6.33,2.68,3.52,5.38,2.60,3.53,2.54,4.75,3.98,2.69,3.34,3.17};
        double avg=0; for(double v:chroma) avg+=v/12;
        double best=-2, second=-2; int root=-1; bool isMinor=false;
        for(int mode=0;mode<2;++mode) for(int k=0;k<12;++k)
        {
            const auto* p=mode?minor:major;
            double mean=0; for(int j=0;j<12;++j) mean+=p[j]/12;
            double num=0,a=0,b=0;
            for(int j=0;j<12;++j)
            {
                double x=chroma[(j+k)%12]-avg,y=p[j]-mean;
                num+=x*y;a+=x*x;b+=y*y;
            }
            if(a*b<=1.0e-12) continue;
            double score=num/std::sqrt(a*b);
            if(score>best) { second=best;best=score;root=k;isMinor=mode!=0; }
            else if(score>second) second=score;
        }
        return best>=0.5&&best-second>=0.035?js(rbsmart::camelot(root,isMinor)):juce::String{};
    }
    void startAnalysis(int deck)
    {
        auto& d=decks[deck];
        if(!enable.getToggleState() || !d.file.existsAsFile() || d.pending || d.analysed) return;
        d.pending=true;
        juce::Component::SafePointer<SmartMixPanel> safe(this);
        auto copy=d;
        analysisPool.addJob(std::function<void()>([safe,copy,deck]() mutable {
            readID3(copy);
            auto k=rbsmart::key(copy.key.toStdString());
            if(k.empty()) { copy.key=estimateKey(copy); copy.keyOrigin=copy.key.isEmpty()?"":"estimada"; }
            else copy.key=js(k);
            copy.pending=false; copy.analysed=true;
            juce::MessageManager::callAsync([safe,copy,deck]{
                if(auto* self=safe.getComponent())
                    if(self->decks[deck].serial==copy.serial)
                    {
                        self->decks[deck]=copy;
                        if(self->selected==deck) self->showReference();
                    }
            });
        }));
    }
    void syncButtons()
    {
        online.setEnabled(enable.getToggleState());
        refresh.setEnabled(enable.getToggleState()&&online.getToggleState()&&!busy);
    }
    void download()
    {
        if(!enable.getToggleState()||!online.getToggleState()||busy) return;
        busy=true; auto generation=++downloadGeneration; netToken->store(generation); syncButtons();
        status.setText("Descargando catalogo #1 Billboard 1958-2025...",juce::dontSendNotification);
        juce::Component::SafePointer<SmartMixPanel> safe(this);
        networkPool.addJob(std::function<void()>([safe,generation,token=netToken]{
            if(token->load()!=generation) return;
            int code=0;
            auto options=juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
                .withConnectionTimeoutMs(8000).withNumRedirectsToFollow(0).withStatusCode(&code);
            auto stream=juce::URL(catalogUrl).createInputStream(options);
            std::vector<Hit> hits;
            if(stream && code==200)
            {
                juce::MemoryBlock buf;
                stream->readIntoMemoryBlock(buf,limitBytes+1);
                if(buf.getSize()>0&&buf.getSize()<=limitBytes)
                    hits=rbsmart::parseCatalog(std::string(static_cast<const char*>(buf.getData()),buf.getSize()),true);
            }
            juce::MessageManager::callAsync([safe,generation,hits=std::move(hits)]() mutable {
                if(auto* self=safe.getComponent())
                {
                    if(generation!=self->downloadGeneration) return;
                    self->busy=false; self->syncButtons();
                    if(hits.empty()) { self->status.setText("No se pudo actualizar. Se conserva el cache local.",juce::dontSendNotification); return; }
                    bool saved=cache("chart-cache.csv").replaceWithText(js(rbsmart::serialize(hits)));
                    self->onlineHits=std::move(hits); self->showReference();
                    if(!saved) self->status.setText("Catalogo disponible; no se pudo guardar para Offline.",juce::dontSendNotification);
                }
            });
        }));
    }
    void chooseCatalog()
    {
        chooser=std::make_unique<juce::FileChooser>("Selecciona catalogo de exitos CSV",juce::File{},"*.csv");
        juce::Component::SafePointer<SmartMixPanel> safe(this);
        chooser->launchAsync(juce::FileBrowserComponent::openMode|juce::FileBrowserComponent::canSelectFiles,
            [safe](const juce::FileChooser& fc){
                auto file=fc.getResult();
                if(auto* self=safe.getComponent())
                {
                    if(!file.existsAsFile()) return;
                    if(file.getSize()>limitBytes) { self->status.setText("CSV mayor de 8 MB.",juce::dontSendNotification); return; }
                    auto hits=rbsmart::parseCatalog(file.loadFileAsString().toStdString());
                    if(hits.empty()) { self->status.setText("CSV invalido: artist,title,year,key,bpm,rank,genre,path.",juce::dontSendNotification); return; }
                    // Local file paths are intentionally opt-in, and relative paths refer to the CSV folder.
                    for(auto& h:hits) if(!h.path.empty()&&!juce::File::isAbsolutePath(js(h.path)))
                        h.path=file.getSiblingFile(js(h.path)).getFullPathName().toStdString();
                    bool saved=cache("local.csv").replaceWithText(js(rbsmart::serialize(hits)));
                    self->localHits=std::move(hits); self->showReference();
                    if(!saved) self->status.setText("Importado, pero no se pudo guardar el catalogo.",juce::dontSendNotification);
                }
            });
    }
    const Hit* identify(const Deck& d) const
    {
        if(!d.file.existsAsFile()) return nullptr;
        auto equal=[&](const Hit& h){
            if(!h.path.empty()&&js(h.path)==d.file.getFullPathName()) return true;
            if(d.artist.isNotEmpty()&&d.title.isNotEmpty())
                return rbsmart::normal(h.artist)==rbsmart::normal(d.artist.toStdString()) &&
                       rbsmart::normal(h.title)==rbsmart::normal(d.title.toStdString());
            return rbsmart::matchesFile(h,d.file.getFileNameWithoutExtension().toStdString());
        };
        for(auto* entries:{&localHits,&onlineHits}) for(const auto& h:*entries) if(equal(h)) return &h;
        return nullptr;
    }
    void showReference()
    {
        auto& d=decks[selected];
        auto y=d.year, k=d.key;
        juce::String yearSource=y.isNotEmpty()?"año de etiqueta":"año desconocido";
        auto keySource=d.keyOrigin;
        if(auto* h=identify(d))
        {
            if(y.getIntValue()<1900) { y=juce::String(h->year); yearSource=h->yearKind=="chart"?"año del #1 (no estreno)":"año de catalogo"; }
            if(rbsmart::key(k.toStdString()).empty()&&!h->key.empty()) { k=js(h->key); keySource="catalogo"; }
        }
        year.setText(y,false); tonic.setText(js(rbsmart::key(k.toStdString())),false);
        juce::String name=d.file.existsAsFile()?d.file.getFileName():"Carga una cancion o introduce año y Key.";
        reference.setText(name+"  |  "+yearSource+"  |  Key "+(keySource.isEmpty()?"sin dato":keySource)
            +"  |  BPM "+juce::String(d.bpm,1)+(d.pending?"  |  Analizando...":""),juce::dontSendNotification);
        search();
    }
    juce::File resolve(const Hit& h) const
    {
        if(!h.path.empty() && juce::File::isAbsolutePath(js(h.path)))
        {
            juce::File f(js(h.path)); if(f.existsAsFile()) return f;
        }
        for(const auto& f:libraryFiles)
            if(rbsmart::matchesFile(h,f.getFileNameWithoutExtension().toStdString())) return f;
        return {};
    }
    void search()
    {
        results.clear();
        if(enable.getToggleState())
        {
            auto all=localHits; all.insert(all.end(),onlineHits.begin(),onlineHits.end());
            if(releaseOnly.getToggleState()) all.erase(std::remove_if(all.begin(),all.end(),[](const Hit& h){return h.yearKind!="release";}),all.end());
            auto& d=decks[selected];
            auto artist=d.artist.toStdString(), title=d.title.toStdString();
            if(auto* h=identify(d)) {artist=h->artist;title=h->title;}
            results=rbsmart::recommend(all,year.getText().getIntValue(),rbsmart::key(tonic.getText().toStdString()),
                                      d.bpm,harmonic.getToggleState(),artist,title);
            if(all.empty()) status.setText(releaseOnly.getToggleState()?"Importa CSV con años de estreno.":"Importa CSV o activa INTERNET una vez.",juce::dontSendNotification);
            else if(year.getText().getIntValue()<1900 || rbsmart::key(tonic.getText().toStdString()).empty())
                status.setText("Indica año y Key si no se detectaron.",juce::dontSendNotification);
            else status.setText(juce::String(static_cast<int>(results.size()))+" coincidencias | "+(online.getToggleState()?"Online":"Offline"),juce::dontSendNotification);
        }
        else status.setText("Smart Mix desactivado.",juce::dontSendNotification);
        list.updateContent();list.deselectAllRows();
        if(onCount) onCount(static_cast<int>(results.size()));
    }
    int getNumRows() override { return static_cast<int>(results.size()); }
    void paintListBoxItem(int row,juce::Graphics& g,int w,int h,bool sel) override
    {
        if(row<0||static_cast<size_t>(row)>=results.size()) return;
        const auto& hit=results[static_cast<size_t>(row)];
        g.fillAll(sel?juce::Colour(30,92,105):(row%2?juce::Colour(23,30,40):juce::Colour(18,24,33)));
        g.setColour(juce::Colours::white); g.setFont(juce::Font(15.0f,juce::Font::bold));
        g.drawText(js(hit.artist)+" - "+js(hit.title),10,2,w-220,23,juce::Justification::centredLeft,true);
        g.setColour(juce::Colour(170,195,205)); g.setFont(juce::Font(12.0f));
        g.drawText(juce::String(hit.year)+(hit.yearKind=="chart"?" (año #1)":" (lanzamiento)")+
            "  |  Ranking #"+juce::String(hit.rank)+"  |  "+js(hit.genre),10,24,w-220,19,juce::Justification::centredLeft,true);
        g.setColour(juce::Colour(100,230,180)); g.setFont(juce::Font(15.0f,juce::Font::bold));
        g.drawText(js(hit.key)+"   "+(hit.bpm>0?juce::String(hit.bpm,0)+" BPM":"BPM ?"),w-200,0,190,h,juce::Justification::centredRight,true);
    }
    void loadSelected(int deck)
    {
        int row=list.getSelectedRow();
        if(row<0||static_cast<size_t>(row)>=results.size()) return;
        auto file=resolve(results[static_cast<size_t>(row)]);
        if(!file.existsAsFile()) {status.setText("No esta en tu biblioteca. Busca el titulo/artist y carga el archivo.",juce::dontSendNotification);return;}
        if(onLoad) onLoad(deck,file);
    }
};
