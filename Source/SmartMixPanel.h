#pragma once
#include "SmartMixCore.h"
#include "LiveGenreCore.h"
#include "NextTrackCore.h"
#include "DJLearningCore.h"
#include "DJRecognitionJobs.h"
#include "DJRecognitionReview.h"
#ifdef RB_SMART_MIX_BUNDLED
#include "RBHitsData.h"
#endif
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <memory>
#include <cstring>
#include <atomic>
#include <unordered_map>
#include <vector>
#include <cmath>
#include <chrono>
#if JUCE_MAC
#include <pthread.h>
#endif
#include <BPMDetect.h>

class SmartMixPanel final : public juce::Component, private juce::ListBoxModel
{
    using Hit = rbsmart::Hit;
    using Audio = juce::AudioBuffer<float>;
    struct Deck
    {
        juce::File file;
        std::shared_ptr<Audio> audio;
        double rate=0, bpm=0;
        juce::String artist, title, genre, year, key, keyOrigin, yearOrigin, manualYear, manualKey, manualGenre, genreOrigin;
        int serial=0;
        bool pending=false, analysed=false, lookupDone=false, tagsReady=false;
    };
    static constexpr int limitBytes=8*1024*1024;
    static constexpr int libraryLimitBytes=64*1024*1024;
    static constexpr const char* catalogUrl=
        "https://raw.githubusercontent.com/rfordatascience/tidytuesday/main/data/2025/2025-08-26/billboard.csv";
public:
    std::function<void()> onClose;
    std::function<void(int,const juce::File&)> onLoad;
    std::function<void(int)> onCount;
    SmartMixPanel()
    {
        heading.setText("RB SMART MIX",juce::dontSendNotification);
        heading.setFont(juce::Font(19.0f,juce::Font::bold));
        heading.setColour(juce::Label::textColourId,juce::Colour(230,240,248));
        addAndMakeVisible(heading);
        for(auto* b:{&enable,&online})
        {
            addAndMakeVisible(b); b->setClickingTogglesState(true);
            b->setColour(juce::ToggleButton::textColourId,juce::Colour(205,218,230));
        }
        enable.setButtonText("Activo"); enable.setToggleState(true,juce::dontSendNotification);
        online.setButtonText("Internet"); online.setToggleState(false,juce::dontSendNotification);
        for(auto* b:{&import,&refresh,&close,&apply,&loadA,&loadB,&settings,&exact,&wide,&harmonic,&keyOnly,&yearOnly,&harmonyOnly,&analyzeLibrary,&rankingsButton,&setPlanner,&backFilters,&pauseLibrary,&csvButton,&newSession,&djLab})
        {
            addAndMakeVisible(b);
            b->setColour(juce::TextButton::buttonColourId,juce::Colour(39,48,64));
            b->setColour(juce::TextButton::buttonOnColourId,juce::Colour(23,111,140));
            b->setColour(juce::TextButton::textColourOffId,juce::Colour(224,234,242));
            b->setColour(juce::TextButton::textColourOnId,juce::Colours::white);
        }
        import.setButtonText("Importar CSV"); refresh.setButtonText("Actualizar hits");
        close.setButtonText("Cerrar"); apply.setButtonText("Buscar");
        loadA.setButtonText("Cargar A"); loadB.setButtonText("Cargar B");
        settings.setButtonText("Ajustes"); exact.setButtonText("Anio + Key");
        harmonic.setButtonText("Anio + armonia"); wide.setButtonText("Cercanas (+/-2)");
        keyOnly.setButtonText("Solo Key"); keyOnly.setTooltip("Solo la misma tonalidad exacta, de cualquier anio.");
        yearOnly.setButtonText("Solo anio");yearOnly.setTooltip("Mismo anio de estreno informado, sin filtrar por Key. No requiere tonalidad.");
        harmonyOnly.setButtonText("Solo armonia");harmonyOnly.setTooltip("Tonalidades Camelot compatibles, sin restriccion de anio.");
        rankingsButton.setButtonText("Rankings"); rankingsButton.setTooltip("Abre las listas oficiales o importa CSV de Spotify y Shazam.");
        analyzeLibrary.setButtonText("Completar BPM / Key"); analyzeLibrary.setTooltip("Analiza solo las pistas nuevas o pendientes, sin repetir las guardadas.");
        pauseLibrary.setButtonText("Completar analisis");pauseLibrary.setEnabled(false);
        pauseLibrary.setTooltip("Pausa el analisis de carpeta al terminar el archivo actual. Las recomendaciones guardadas siguen disponibles.");
        csvButton.setButtonText("CSV");csvButton.setTooltip("Ver o exportar el analisis guardado en CSV, sin volver a analizar.");
        csvButton.onClick=[this]{showLibraryCsvMenu();};
        for(auto* b:{&exact,&harmonic,&wide,&keyOnly,&yearOnly,&harmonyOnly}) {b->setClickingTogglesState(true);b->setRadioGroupId(971);}
        exact.setToggleState(true,juce::dontSendNotification);
        wide.setTooltip("Amplia a dos anios antes o despues y usa tonalidades compatibles.");
        harmonic.setTooltip("Mismo anio, tonalidades Camelot compatibles.");
        exact.setTooltip("Mismo anio de estreno informado y exactamente la misma tonalidad. Nunca el anio del ranking.");
        addAndMakeVisible(sourceFilter); sourceFilter.addItem("Todas las fuentes",1); sourceFilter.addItem("Billboard",2); sourceFilter.addItem("Spotify",3); sourceFilter.addItem("Shazam",4); sourceFilter.addItem("Biblioteca local",5); sourceFilter.setSelectedId(1,juce::dontSendNotification);
        sourceFilter.onChange=[this]{search();};
        addAndMakeVisible(browseTop); browseTop.setButtonText("Ver Top"); browseTop.setTooltip("Muestra rankings sin filtro de anio ni tonalidad; no son recomendaciones armonicas.");
        browseTop.setColour(juce::ToggleButton::textColourId,juce::Colour(205,218,230));browseTop.onClick=[this]{if(browseTop.getToggleState()){nextModel.endSequence();setPlanner.setToggleState(false,juce::dontSendNotification);sourceFilter.setSelectedId(1,juce::dontSendNotification);resized();}search();};
        rankingsButton.onClick=[this]{showRankingsMenu();};
        setPlanner.setButtonText("SET INTELIGENTE");setPlanner.setTooltip("Motor local: genero, BPM, armonia, secuencias, perfiles DJ y memoria confirmada.");
        setPlanner.setClickingTogglesState(false);
        setPlanner.onClick=[this]{
            if(!setPlanner.getToggleState()){sourceFilter.setSelectedId(5,juce::dontSendNotification);nextModel.endSequence();decks[selected].manualGenre.clear();genreInput.setText({},false);}
            else decks[selected].manualGenre=genreInput.getText().trim();
            setPlanner.setToggleState(true,juce::dontSendNotification);enable.setToggleState(true,juce::dontSendNotification);
            browseTop.setToggleState(false,juce::dontSendNotification);syncButtons();startAnalysis(selected);
            if(lastPlayedDeck==selected&&lastPlayedSerial==decks[selected].serial)recordPlayingTrack(selected);
            resized();showReference();
        };
        backFilters.setButtonText("Filtros");backFilters.setTooltip("Volver a los filtros de anio, Key y armonia.");
        backFilters.onClick=[this]{nextModel.endSequence();sourceFilter.setSelectedId(1,juce::dontSendNotification);setPlanner.setToggleState(false,juce::dontSendNotification);browseTop.setToggleState(false,juce::dontSendNotification);resized();showReference();};
        addAndMakeVisible(alternatives);alternatives.setButtonText("Genero relacionado");alternatives.setToggleState(false,juce::dontSendNotification);
        alternatives.setTooltip("Permite familias musicales relacionadas solo con BPM y Key compatibles.");
        newSession.setButtonText("Nueva sesion");newSession.setTooltip("Permite recomendar canciones de nuevo; conserva las preferencias aprendidas.");
        newSession.onClick=[this]{nextModel.recentIds.clear();nextModel.recentPaths.clear();nextModel.endSequence();search();};
        alternatives.setColour(juce::ToggleButton::textColourId,juce::Colour(205,218,230));alternatives.onClick=[this]{search();};
        djLab.setButtonText("DJ LAB");djLab.setTooltip("Aprender sets, perfil de DJ, musica faltante y memoria.");
        djLab.onClick=[this]{showDJLab();};
        addAndMakeVisible(targetGenre);targetGenre.addItem("Genero: actual",1);
        const char* targets[]={"Cumbia","Salsa","Merengue","Reggaeton","Dembow","Bachata","House","Tech House","Electronica","Rock","Pop","Huayno","Trap latino"};
        for(int i=0;i<13;++i)targetGenre.addItem(targets[i],i+2);
        targetGenre.setSelectedId(1,juce::dontSendNotification);
        targetGenre.setTooltip("Puente: destino de genero. El cambio requiere BPM y Key compatibles.");
        addAndMakeVisible(energyChoice);energyChoice.addItem("Mantener",1);energyChoice.addItem("Subir energia",2);energyChoice.addItem("Bajar energia",3);
        energyChoice.setSelectedId(1,juce::dontSendNotification);
        energyChoice.setTooltip("Usa energia anotada (1-5) si ambos temas la tienen; si no, tendencia de BPM, no energia acustica.");
        addAndMakeVisible(sequenceChoice);sequenceChoice.addItem("Siguiente",1);sequenceChoice.addItem("3 temas",2);sequenceChoice.addItem("5 temas",3);sequenceChoice.addItem("10 temas",4);
        sequenceChoice.setSelectedId(1,juce::dontSendNotification);
        sequenceChoice.setTooltip("Secuencia sugerida: cada paso compatible con el anterior. Azul siempre significa coincidencia con la referencia actual.");
        targetGenre.onChange=energyChoice.onChange=sequenceChoice.onChange=[this]{search();};
        addAndMakeVisible(deckChoice); deckChoice.addItem("AUTO",1); deckChoice.addItem("A",2); deckChoice.addItem("B",3);
        deckChoice.setSelectedId(1,juce::dontSendNotification);
        for(auto* e:{&year,&tonic,&genreInput})
        {
            addAndMakeVisible(e);
            e->setColour(juce::TextEditor::backgroundColourId,juce::Colour(20,27,38));
            e->setColour(juce::TextEditor::textColourId,juce::Colours::white);
        }
        year.setTextToShowWhenEmpty("Anio",juce::Colours::grey); year.setInputRestrictions(4,"0123456789");
        tonic.setTextToShowWhenEmpty("Key (8A / Am)",juce::Colours::grey); tonic.setInputRestrictions(20);
        genreInput.setTextToShowWhenEmpty("Auto: genero o artista",juce::Colours::grey);genreInput.setInputRestrictions(80);
        genreInput.setTooltip("Genero manual o filtro por artista/titulo. En ambos casos exige compatibilidad musical. Borra el texto y pulsa Buscar para Auto.");
        libraryProgress.setFont(juce::Font(11.5f));libraryProgress.setColour(juce::Label::textColourId,juce::Colour(134,197,209));
        libraryProgress.setText("Analiza tu carpeta para buscar rapido",juce::dontSendNotification);addAndMakeVisible(libraryProgress);
        addAndMakeVisible(reference); addAndMakeVisible(status); addAndMakeVisible(trackName);
        trackName.setFont(juce::Font(16.0f,juce::Font::bold));
        trackName.setColour(juce::Label::textColourId,juce::Colour(244,247,250));
        reference.setFont(juce::Font(12.0f)); reference.setColour(juce::Label::textColourId,juce::Colour(115,213,230));
        status.setFont(juce::Font(12.0f)); status.setColour(juce::Label::textColourId,juce::Colour(193,207,222));
        list.setModel(this); list.setRowHeight(53);
        list.setColour(juce::ListBox::backgroundColourId,juce::Colour(17,24,35)); addAndMakeVisible(list);
        enable.onClick=[this]{
            if(enable.getToggleState()) {startAnalysis(selected); if(online.getToggleState()&&onlineHits.empty()) download();}
            else {++downloadGeneration;netToken->store(downloadGeneration);verificationFingerprint.clear();busy=false;online.setToggleState(false,juce::dontSendNotification);}
            syncButtons(); showReference();
        };
        online.onClick=[this]{
            if(online.getToggleState()&&enable.getToggleState())
            {
                if(onlineHits.empty()) download();
                decks[selected].lookupDone=false; maybeLookupRelease(selected);
            }
            else
            {
                ++downloadGeneration;netToken->store(downloadGeneration);verificationFingerprint.clear();busy=false;
                status.setText("Offline | catalogo guardado",juce::dontSendNotification);
            }
            syncButtons(); showReference(); repaint();
        };
        refresh.onClick=[this]{download();};
        import.onClick=[this]{chooseCatalog();};
        close.onClick=[this]{if(onClose) onClose();};
        deckChoice.onChange=[this]{
            if(deckChoice.getSelectedId()!=1) selected=deckChoice.getSelectedId()==3?1:0;
            else selected=lastActive;
            startAnalysis(selected); showReference(); maybeLookupRelease(selected);
        };
        exact.onClick=harmonic.onClick=wide.onClick=keyOnly.onClick=yearOnly.onClick=harmonyOnly.onClick=[this]{browseTop.setToggleState(false,juce::dontSendNotification);search();};
        analyzeLibrary.onClick=[this]{if(!libraryScanning&&libraryFiles.size()>0) scanLibraryTags(true);};
        pauseLibrary.onClick=[this]{
            if(!libraryScanning){if(libraryFiles.size()>0)scanLibraryTags(true);return;}
            const bool pause=!libraryPaused->load();libraryPaused->store(pause);
            pauseLibrary.setButtonText(pause?"Continuar":"Pausar");
            if(pause)libraryProgress.setText("Pausando al terminar la pista...",juce::dontSendNotification);
        };
        settings.onClick=[this]{settingsOpen=!settingsOpen; resized();};
        apply.onClick=[this]{applyManual();}; year.onReturnKey=[this]{applyManual();}; tonic.onReturnKey=[this]{applyManual();};genreInput.onReturnKey=[this]{applyManual();};
        loadA.onClick=[this]{loadSelected(0);}; loadB.onClick=[this]{loadSelected(1);};
        localHits=readCache("local.csv"); onlineHits=readCache("chart-cache.csv"); rankingHits=readCache("rankings.csv");
        for(auto& h:onlineHits) if(h.source.empty())h.source="Billboard";
#ifdef RB_SMART_MIX_BUNDLED
        bundledHits=rbsmart::parseCatalog(std::string(RBHitsData::billboard_hits_csv, static_cast<size_t>(RBHitsData::billboard_hits_csvSize)),true);
        for(auto& h:bundledHits)h.source="Billboard";
        datedHits=rbsmart::parseCatalog(std::string(RBHitsData::spotify_release_hits_csv,static_cast<size_t>(RBHitsData::spotify_release_hits_csvSize)),true);
#endif
        for(auto h:readCache("reference-index.csv")) referenceCache.emplace(h.path,std::move(h));
        loadReleaseCache();
        const auto modelFile=cache("set-learning.tsv");if(modelFile.existsAsFile()&&modelFile.getSize()<2*1024*1024)nextModel.restore(modelFile.loadFileAsString().toStdString());
        const auto djFile=cache("dj-learning.tsv");
        if(djFile.existsAsFile()&&djFile.getSize()<=8*1024*1024)djLearning.import(djFile.loadFileAsString().toStdString());
        const auto reviewFile=cache("dj-recognition-review-v1.txt");
        if(reviewFile.existsAsFile()&&reviewFile.getSize()<=8*1024*1024)
            recognitionReport=rbsmart::recognition::restoreReport(reviewFile.loadFileAsString().toStdString());
        syncButtons(); showReference();
    }
    ~SmartMixPanel() override
    {
        netToken->store(-1);
        verificationToken->store(-1);
        for(auto& token:analysisTokens) token->store(-1);
        libraryToken->store(-1);
        recognitionCancel->store(true);
        recognitionPool.removeAllJobs(true,10000);
        list.setModel(nullptr);
        libraryPool.removeAllJobs(true,5000);
        catalogPool.removeAllJobs(true,5000);
        analysisPool.removeAllJobs(true,5000);
        tempoPool.removeAllJobs(true,5000);
        downloadPool.removeAllJobs(true,12000);
        networkPool.removeAllJobs(true,12000);
    }
    bool isSmartEnabled() const {return enable.getToggleState();}
    void activateMixxxPlanner()
    {
        // Enter local SET mode by default, but respect an explicitly disabled assistant.
        // The user can return to the original filters at any time.
        if (enable.getToggleState() && !setPlanner.getToggleState() && setPlanner.onClick)
            setPlanner.onClick();
    }
    void trackLoaded(int deck,const juce::File& file,std::shared_ptr<Audio> audio,
                     double rate,double bpm,const juce::StringPairArray& metadata)
    {
        neutralDeck[deck]=false;
        auto& d=decks[deck]; ++d.serial; d.file=file;d.audio=std::move(audio);d.rate=rate;d.bpm=bpm;
        d.artist=metadata.getValue("artist",{}); d.title=metadata.getValue("title",{});d.genre=metadata.getValue("genre",{});
        d.year=metadata.getValue("date",metadata.getValue("year",{})).substring(0,4);
        d.yearOrigin=d.year.isNotEmpty()?"etiqueta":"";
        d.key=metadata.getValue("initialkey",metadata.getValue("key",{}));
        d.keyOrigin=d.key.isNotEmpty()?"etiqueta":"";
        d.pending=false;d.analysed=false;d.lookupDone=false;d.tagsReady=false;analysisTokens[deck]->store(d.serial);d.manualYear.clear();d.manualKey.clear();d.manualGenre.clear();d.genreOrigin=d.genre.isEmpty()?"":"tag";
        correctDeckIdentity(d);
        lastActive=deck;
        if(deckChoice.getSelectedId()==1) selected=deck;
        if(selected==deck) {startAnalysis(deck);showReference();maybeLookupRelease(deck);}
    }
    void trackLoadedFromFile(int deck, const juce::File& file, double bpm,
                             const juce::StringPairArray& metadata = juce::StringPairArray(), bool neutralMixxxDeck = false)
    {
        if (deck < 0 || deck > 1 || !file.existsAsFile())
            return;
        neutralDeck[deck]=neutralMixxxDeck;
        auto& d = decks[deck];
        ++d.serial;
        d.file = file;
        d.audio.reset();
        d.rate = 0.0;
        d.bpm = bpm;
        d.artist = metadata.getValue("artist", {});d.genre=metadata.getValue("genre",{});
        d.title = metadata.getValue("title", file.getFileNameWithoutExtension());
        if (d.title.isEmpty()) d.title = file.getFileNameWithoutExtension();
        d.year = metadata.getValue("date", metadata.getValue("year", {})).substring(0, 4);
        d.yearOrigin = d.year.isNotEmpty() ? "etiqueta" : "";
        d.key = metadata.getValue("initialkey", metadata.getValue("key", {}));
        d.keyOrigin = d.key.isNotEmpty() ? "etiqueta" : "";
        d.pending = false; d.analysed = false; d.lookupDone = false; d.tagsReady=false; analysisTokens[deck]->store(d.serial);
        d.manualYear.clear(); d.manualKey.clear(); d.manualGenre.clear();d.genreOrigin=d.genre.isEmpty()?"":"tag";
        correctDeckIdentity(d);
        lastActive = deck;
        if (deckChoice.getSelectedId() == 1)
            selected = deck;
        if (selected == deck)
        {
            startAnalysis(deck);
            showReference();
            maybeLookupRelease(deck);
        }
    }

    void deckActivated(int deck,bool playing=false)
    {
        lastActive=deck;
        if(playing&&deck>=0&&deck<2){lastPlayedDeck=deck;lastPlayedSerial=decks[deck].serial;
            if(setPlanner.getToggleState()&&enable.getToggleState())recordPlayingTrack(deck);}
        if(deckChoice.getSelectedId()==1 && decks[deck].file.existsAsFile())
        {
            selected=deck;startAnalysis(deck);showReference();maybeLookupRelease(deck);
        }
    }
    // Universal references stay on whichever virtual deck the user selected.
    void setManualReference(const juce::File& file)
    {
        trackLoadedFromFile(selected, file, 0.0);
    }
    void clearLegacyDeck(int deck)
    {
        if (deck<0 || deck>1) return;
        neutralDeck[deck]=false;
        const int serial=decks[deck].serial+1;
        decks[deck]=Deck{};
        decks[deck].serial=serial; analysisTokens[deck]->store(serial);
        if (selected==deck) showReference();
    }
    void setDirectLoadAvailable(bool connected)
    {
        loadA.setButtonText(connected ? "Cargar A" : "Ver en Finder");
        loadB.setButtonText(connected ? "Cargar B" : "Usar como referencia");
        loadA.setTooltip(connected ? "Envia al deck A" : "Muestra la pista para arrastrarla al DJ");
        loadB.setTooltip(connected ? "Envia al deck B" : "Analiza la sugerencia como nueva referencia");
    }
    void setLibrary(const juce::Array<juce::File>& files,bool estimate=false)
    {
        // Directory traversal and preparation are done by workers, not the message thread.
        const bool same=files==libraryFiles;
        djLibraryComplete=false;
        if(!same)
        {
            ++catalogEpoch;libraryIndex.clear();libraryByPath.clear();libraryTracks.clear();
            combinedCatalog.clear();genreIndex=rbsmart::LiveGenreIndex{};catalogDirty=true;
        }
        libraryFiles=files;scanLibraryTags(estimate);search();
    }
    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(17,23,34));
        g.setColour(juce::Colour(31,99,130));
        g.fillRect(0,0,getWidth(),3);
        g.setColour(juce::Colour(29,39,54));
        g.fillRoundedRectangle(juce::Rectangle<float>(12.0f,51.0f,static_cast<float>(getWidth()-24),65.0f),7.0f);
    }
    void resized() override
    {
        auto a=getLocalBounds().reduced(12);
        auto top=a.removeFromTop(31); online.setBounds(top.removeFromRight(80)); heading.setBounds(top);
        a.removeFromTop(10); auto current=a.removeFromTop(64).reduced(8,3);
        auto x=current.removeFromTop(30); deckChoice.setBounds(x.removeFromRight(76)); trackName.setBounds(x);
        reference.setBounds(current);
        a.removeFromTop(9);
        const bool live=setPlanner.getToggleState();
        for(auto* b:{&yearOnly,&keyOnly,&harmonyOnly,&exact,&harmonic,&wide})b->setVisible(!live);
        year.setVisible(!live);tonic.setVisible(!live);genreInput.setVisible(live);backFilters.setVisible(live);alternatives.setVisible(live);newSession.setVisible(live);sourceFilter.setEnabled(!live);
        targetGenre.setVisible(live);energyChoice.setVisible(live);sequenceChoice.setVisible(live);djLab.setVisible(live);
        if(!live)
        {
            auto first=a.removeFromTop(31);
            int w=(first.getWidth()-10)/3;
            yearOnly.setBounds(first.removeFromLeft(w));first.removeFromLeft(5);
            keyOnly.setBounds(first.removeFromLeft(w));first.removeFromLeft(5);harmonyOnly.setBounds(first);
            a.removeFromTop(5);auto modes=a.removeFromTop(31);
            exact.setBounds(modes.removeFromLeft(w));modes.removeFromLeft(5);
            harmonic.setBounds(modes.removeFromLeft(w));modes.removeFromLeft(5);wide.setBounds(modes);
            a.removeFromTop(5);auto f=a.removeFromTop(30);
            year.setBounds(f.removeFromLeft(88));f.removeFromLeft(5);
            tonic.setBounds(f.removeFromLeft(128));f.removeFromLeft(5);apply.setBounds(f);
        }
        else
        {
            auto f=a.removeFromTop(34);backFilters.setBounds(f.removeFromRight(73));f.removeFromRight(5);apply.setBounds(f.removeFromRight(76));f.removeFromRight(5);
            genreInput.setBounds(f);auto options=a.removeFromTop(25);newSession.setBounds(options.removeFromRight(110));alternatives.setBounds(options);
            auto lab=a.removeFromTop(30);djLab.setBounds(lab.removeFromRight(74));lab.removeFromRight(3);
            sequenceChoice.setBounds(lab.removeFromRight(82));lab.removeFromRight(3);
            energyChoice.setBounds(lab.removeFromRight(lab.getWidth()/2));lab.removeFromRight(3);targetGenre.setBounds(lab);
        }
        a.removeFromTop(7); auto sources=a.removeFromTop(29);
        browseTop.setBounds(sources.removeFromRight(90)); sources.removeFromRight(4);
        rankingsButton.setBounds(sources.removeFromRight(100)); sources.removeFromRight(5);sourceFilter.setBounds(sources);
        a.removeFromTop(5); auto controls=a.removeFromTop(29);
        settings.setBounds(controls.removeFromRight(88));close.setBounds(controls.removeFromRight(78));
        setPlanner.setBounds(controls.removeFromRight(135));enable.setBounds(controls);
        // Manual correction and catalog management are tucked away until requested.
        for(auto* c:{static_cast<juce::Component*>(&refresh),
                     static_cast<juce::Component*>(&import),static_cast<juce::Component*>(&analyzeLibrary)})
            c->setVisible(settingsOpen);
        if(settingsOpen)
        {
            auto m=a.removeFromTop(29);import.setBounds(m.removeFromLeft(m.getWidth()/2-3));m.removeFromLeft(6);refresh.setBounds(m);
            analyzeLibrary.setBounds(a.removeFromTop(29));
        }
        a.removeFromTop(3);auto progress=a.removeFromTop(25);csvButton.setBounds(progress.removeFromRight(52));progress.removeFromRight(5);pauseLibrary.setBounds(progress.removeFromRight(122));progress.removeFromRight(5);libraryProgress.setBounds(progress);
        a.removeFromTop(3);
        auto bottom=a.removeFromBottom(35); loadA.setBounds(bottom.removeFromLeft(bottom.getWidth()/2-3));bottom.removeFromLeft(6);loadB.setBounds(bottom);
        status.setBounds(a.removeFromBottom(34)); a.removeFromBottom(5);list.setBounds(a);
    }
private:
    juce::Label heading, reference, status, trackName, libraryProgress;
    juce::ToggleButton enable,online,browseTop,alternatives;
    juce::TextButton import,refresh,close,apply,loadA,loadB,settings,exact,harmonic,wide,keyOnly,yearOnly,harmonyOnly,analyzeLibrary,rankingsButton,setPlanner,backFilters,pauseLibrary,csvButton,newSession,djLab;
    juce::ComboBox deckChoice,sourceFilter,targetGenre,energyChoice,sequenceChoice;
    juce::TextEditor year,tonic,genreInput;
    juce::ListBox list;
    juce::ThreadPool analysisPool{1},tempoPool{1},networkPool{1},downloadPool{1},libraryPool{1},catalogPool{1},recognitionPool{1};
    std::unique_ptr<juce::FileChooser> chooser,csvChooser;
    std::vector<Hit> localHits,onlineHits,bundledHits,datedHits,libraryTracks,rankingHits,results,combinedCatalog;
    bool catalogDirty=true,catalogBuilding=false;
    int catalogEpoch=0;
    rbsmart::LiveGenreIndex genreIndex;
    rbsmart::NextTrackModel nextModel;
    std::vector<juce::String> nextReasons;
    std::vector<bool> nextBlue;
    rbsmart::DJLearning djLearning;
    int djProfile=0;
    bool djLibraryComplete=false;
    std::unique_ptr<juce::FileChooser> djChooser;
    rbsmart::recognition::Report recognitionReport;
    bool recognitionBusy=false;
    juce::String recognitionMessage;
    std::shared_ptr<std::atomic<bool>> recognitionCancel=std::make_shared<std::atomic<bool>>(false);
    int genreEditorDeck=-1,genreEditorSerial=-1;
    std::unordered_map<std::string,size_t> libraryByPath;
    std::unordered_map<std::string,Hit> referenceCache;
    std::array<std::shared_ptr<std::atomic<int>>,2> analysisTokens{{std::make_shared<std::atomic<int>>(0),std::make_shared<std::atomic<int>>(0)}};
    juce::Array<juce::File> libraryFiles;
    int libraryGeneration=0;
    bool libraryScanning=false;
    std::shared_ptr<std::atomic<bool>> libraryPaused=std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<std::atomic<int>> libraryToken=std::make_shared<std::atomic<int>>(0);
    std::unordered_map<std::string,juce::File> libraryIndex;
    std::unordered_map<std::string,int> releases;
    std::string verificationFingerprint;
    std::shared_ptr<std::atomic<int>> verificationToken=std::make_shared<std::atomic<int>>(0);
    std::vector<juce::File> resolvedFiles;
    std::array<Deck,2> decks;
    std::array<bool,2> neutralDeck{};
    int selected=0,lastActive=0,downloadGeneration=0,lastPlayedDeck=-1,lastPlayedSerial=-1;
    bool busy=false,settingsOpen=false;
    std::shared_ptr<std::atomic<int>> netToken=std::make_shared<std::atomic<int>>(0);
    static juce::File cache(const juce::String& name)
    {
        auto dir=juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("RBSmartMix");
        dir.createDirectory(); return dir.getChildFile(name);
    }
    static std::vector<Hit> readCache(const juce::String& name)
    {
        auto file=cache(name);
        if(!file.existsAsFile() || file.getSize()>(name=="library-index.csv"?libraryLimitBytes:limitBytes)) return {};
        return rbsmart::parseCatalog(file.loadFileAsString().toStdString());
    }
    static juce::String js(const std::string& s) { return juce::String::fromUTF8(s.c_str()); }
    static void correctDeckIdentity(Deck& d)
    {
        auto artist=d.artist.toStdString(),title=d.title.toStdString();
        rbsmart::correctIdentity(d.file.getFileNameWithoutExtension().toStdString(),artist,title);
        d.artist=js(artist);d.title=js(title);
    }
    static Hit provisionalHit(const juce::File& f)
    {
        const auto parsed=rbsmart::parseDjFileName(f.getFileNameWithoutExtension().toStdString());
        Hit h;h.artist=parsed.artist.empty()?"Artista sin etiqueta":parsed.artist;h.title=parsed.title;
        h.path=f.getFullPathName().toStdString();h.yearKind="library";h.rank=999999;rbsmart::improveFolderGenre(h);return h;
    }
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
                if(std::memcmp(frame,"TCON",4)==0) {d.genre=value;d.genreOrigin="tag";}
                if((std::memcmp(frame,"TYER",4)==0||std::memcmp(frame,"TDRC",4)==0)&&d.yearOrigin!="original etiqueta") { d.year=value.substring(0,4); d.yearOrigin="etiqueta"; }
                if(std::memcmp(frame,"TORY",4)==0||std::memcmp(frame,"TDOR",4)==0)
                { const auto y=rbsmart::knownYear(value.toStdString()); if(y>0){d.year=juce::String(y);d.yearOrigin="original etiqueta";} }
                if(std::memcmp(frame,"TKEY",4)==0 && value.isNotEmpty()) { d.key=value; d.keyOrigin="etiqueta"; }
                if(std::memcmp(frame,"TBPM",4)==0 && d.bpm<=0.0) {const auto v=value.getDoubleValue(); if(v>=40&&v<=300) d.bpm=v;}
            }
            i+=len;
        }
    }
    static void finishGenre(Deck& d)
    {
        correctDeckIdentity(d);
        Hit h;h.genre=d.genre.toStdString();h.genreOrigin=d.genreOrigin.toStdString();h.path=d.file.getFullPathName().toStdString();rbsmart::improveFolderGenre(h);
        d.genre=js(h.genre);d.genreOrigin=js(h.genreOrigin);
        if(rbsmart::genreCodes(h.genre).empty()){d.genre.clear();d.genreOrigin.clear();}
        else if(d.genreOrigin.isEmpty())d.genreOrigin="tag";
    }
    static void readID3v1Genre(Deck& d)
    {
        if(!rbsmart::genreCodes(d.genre.toStdString()).empty())return;
        juce::FileInputStream in(d.file);unsigned char tag[128]{};
        if(!in.openedOk()||in.getTotalLength()<128||!in.setPosition(in.getTotalLength()-128)||in.read(tag,128)!=128||std::memcmp(tag,"TAG",3)!=0)return;
        auto genre=rbsmart::namedGenre(std::to_string(tag[127]));
        if(!genre.empty()){d.genre=js(genre);d.genreOrigin="tag";}
    }
    static void readTags(Deck& d)
    {
        readID3(d);
        if (d.file.getFileExtension().equalsIgnoreCase(".mp3")) {readID3v1Genre(d);finishGenre(d);return;}
        juce::AudioFormatManager formats; formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> r(formats.createReaderFor(d.file));
        if (!r) {finishGenre(d);return;}
        auto& m=r->metadataValues;
        auto get=[&](const juce::String& name) {return m.getValue(name,{}).trim();};
        if (d.artist.isEmpty()) d.artist=get("artist");
        if (d.genre.isEmpty()||d.genreOrigin=="folder") {auto g=get("genre");if(g.isNotEmpty()){d.genre=g;d.genreOrigin="tag";}}
        if (d.title.isEmpty()||d.title==d.file.getFileNameWithoutExtension())
            if (get("title").isNotEmpty()) d.title=get("title");
        for(const auto* field:{"originaldate","originalyear","original_release_date","original_release_year"})
        {
            const auto y=rbsmart::knownYear(get(field).toStdString());
            if(y>0){d.year=juce::String(y);d.yearOrigin="original etiqueta";break;}
        }
        if (d.year.getIntValue()<1900)
        {
            auto y=get("date"); if(y.isEmpty()) y=get("year");
            if(y.substring(0,4).getIntValue()>=1900) {d.year=y.substring(0,4);d.yearOrigin="etiqueta";}
        }
        if (rbsmart::key(d.key.toStdString()).empty())
        {
            auto k=get("initialkey"); if(k.isEmpty()) k=get("key");
            if(k.isNotEmpty()) {d.key=k;d.keyOrigin="etiqueta";}
        }
        if(d.bpm<=0.0) {auto v=get("bpm").getDoubleValue();if(v>=40&&v<=300)d.bpm=v;}
        finishGenre(d);
    }
    // Index construction and statistics are prepared on the low-priority worker.
    struct LibrarySnapshot
    {
        std::vector<Hit> tracks;
        std::unordered_map<std::string,size_t> byPath;
        std::unordered_map<std::string,juce::File> byName;
        int genreCount=0,bpmCount=0,keyCount=0;
        explicit LibrarySnapshot(const std::vector<Hit>& source):tracks(source)
        {
            byPath.reserve(tracks.size());byName.reserve(tracks.size()*3);
            for(size_t i=0;i<tracks.size();++i)
            {
                const auto& h=tracks[i];byPath[h.path]=i;
                juce::File file(js(h.path));
                byName.emplace(rbsmart::normal(file.getFileNameWithoutExtension().toStdString()),file);
                const auto a=rbsmart::normal(h.artist),t=rbsmart::normal(h.title);
                if(!a.empty()&&!t.empty()){byName.emplace(a+t,file);byName.emplace(t+a,file);}
                if(!rbsmart::genreCodes(h.genre).empty())++genreCount;
                if(rbsmart::hasBpm(h.bpm))++bpmCount;
                if(!h.key.empty())++keyCount;
            }
        }
    };
    void publishLibrary(LibrarySnapshot snapshot,bool done,const juce::String& progress)
    {
        libraryTracks=std::move(snapshot.tracks);libraryByPath=std::move(snapshot.byPath);libraryIndex=std::move(snapshot.byName);
        catalogDirty=true;
        const auto detail="BPM: "+juce::String(snapshot.bpmCount)+" | Key: "+juce::String(snapshot.keyCount)
            +" | Genero: "+juce::String(snapshot.genreCount);
        libraryProgress.setText(progress,juce::dontSendNotification);
        libraryProgress.setTooltip(progress+" | "+detail);
        if(done){
            djLibraryComplete=!libraryFiles.isEmpty()&&static_cast<int>(libraryTracks.size())>=libraryFiles.size();
            if(!djLearning.rows.empty()&&!saveDJNotebook())libraryProgress.setTooltip(progress+" | No se pudo guardar el bloc");
            libraryScanning=false;analyzeLibrary.setEnabled(!libraryFiles.isEmpty());
            pauseLibrary.setEnabled(!libraryFiles.isEmpty());pauseLibrary.setButtonText("Completar analisis");
            libraryProgress.setText("BPM "+juce::String(snapshot.bpmCount)+" | Key "+juce::String(snapshot.keyCount)+(progress.contains("no guardado")?" | No guardado":" | Guardado"),juce::dontSendNotification);
        }
        for(auto& d:decks)if(d.file.existsAsFile())useReferenceCache(d);
        showReference();
    }
    void scanLibraryTags(bool estimate)
    {
        const int gen=++libraryGeneration;libraryToken->store(gen);libraryScanning=true;djLibraryComplete=false;
        // Each scan has its own pause state; superseded scans cannot affect it.
        libraryPaused=std::make_shared<std::atomic<bool>>(false);
        analyzeLibrary.setEnabled(false);pauseLibrary.setEnabled(true);pauseLibrary.setButtonText("Pausar");
        libraryProgress.setText("Cargando indice guardado...",juce::dontSendNotification);
        const auto files=libraryFiles;
        juce::Component::SafePointer<SmartMixPanel> safe(this);
        libraryPool.addJob(std::function<void()>([safe,gen,estimate,files,token=libraryToken,paused=libraryPaused] {
#if JUCE_MAC
            // Audio playback in DJ Studio RB takes precedence over background indexing.
            pthread_set_qos_class_self_np(QOS_CLASS_BACKGROUND,0);
#endif
            using Clock=std::chrono::steady_clock;
            auto cancelled=[&]{return token->load()!=gen;};
            if(cancelled())return;
            std::unordered_map<std::string,Hit> previous;
            for(auto h:readCache("library-index.csv"))previous.emplace(h.path,std::move(h));
            std::vector<Hit> tracks;tracks.reserve(static_cast<size_t>(files.size()));
            auto lastPublish=Clock::now(),lastProgress=lastPublish,lastSave=lastPublish;
            bool saved=false,dirty=false;
            auto publish=[&](bool done,const juce::String& message){
                if(cancelled())return;
                auto snapshot=std::make_shared<LibrarySnapshot>(tracks);
                lastPublish=Clock::now();
                juce::MessageManager::callAsync([safe,gen,done,message,snapshot]()mutable{
                    if(auto* self=safe.getComponent())if(self->libraryGeneration==gen)self->publishLibrary(std::move(*snapshot),done,message);
                });
            };
            auto progress=[&](const juce::String& message){
                lastProgress=Clock::now();
                juce::MessageManager::callAsync([safe,gen,message]{
                    if(auto* self=safe.getComponent())if(self->libraryGeneration==gen)
                        self->libraryProgress.setText(message,juce::dontSendNotification);
                });
            };
            auto save=[&]{
                if(cancelled())return false;
                auto data=rbsmart::serialize(tracks);
                saved=data.size()<=libraryLimitBytes&&cache("library-index.csv").replaceWithText(js(data));
                if(saved)dirty=false;
                lastSave=Clock::now();return saved;
            };
            auto checkpoint=[&](const juce::String& message,bool allowSave){
                if(cancelled())return false;
                if(paused->load()){
                    if(allowSave&&dirty)save();
                    if(allowSave)publish(false,"En pausa | "+message);
                    progress("En pausa | "+message);
                    while(paused->load()&&!cancelled())juce::Thread::sleep(100);
                    if(cancelled())return false;
                    progress(message);
                }
                const auto now=Clock::now();
                if(allowSave&&dirty&&now-lastSave>=std::chrono::seconds(30))save();
                if(allowSave&&now-lastPublish>=std::chrono::seconds(20))publish(false,message);
                else if(now-lastProgress>=std::chrono::seconds(1))progress(message);
                return !cancelled();
            };
            // Restore matching cached rows before reading any audio or tags; newly
            // discovered paths have provisional metadata until their tag pass.
            int located=0;
            for(const auto& f:files)
            {
                if(!checkpoint("Preparando indice: "+juce::String(located)+"/"+juce::String(files.size()),false))return;
                if(!f.existsAsFile())continue;
                const auto path=f.getFullPathName().toStdString();
                const auto raw=revisionOf(f),stamp=raw+":genre3";
                auto old=previous.find(path);
                if(old!=previous.end()&&(old->second.revision==stamp||old->second.revision==stamp+":full"))
                    tracks.push_back(old->second);
                else tracks.push_back(provisionalHit(f));
                ++located;
            }
            if(cancelled())return;
            publish(false,"Indice disponible | "+juce::String(located)+" pistas");
            int processed=0;
            for(auto& h:tracks)
            {
                const auto message="Etiquetas: "+juce::String(processed)+"/"+juce::String(located);
                if(!checkpoint(message,true))return;
                const juce::File f(js(h.path));const auto raw=revisionOf(f),stamp=raw+":genre3";
                if(h.revision!=stamp&&h.revision!=stamp+":full")
                {
                    const auto old=previous.find(h.path);
                    Deck d;d.file=f;readTags(d);correctDeckIdentity(d);
                    if(d.title.isEmpty())d.title=f.getFileNameWithoutExtension();
                    h.artist=(d.artist.isEmpty()?juce::String("Artista sin etiqueta"):d.artist).toStdString();
                    h.title=d.title.toStdString();h.genre=d.genre.toStdString();h.genreOrigin=d.genreOrigin.toStdString();
                    h.year=rbsmart::knownYear(d.year.toStdString());h.key=rbsmart::key(d.key.toStdString());h.bpm=d.bpm;
                    h.revision=stamp;h.yearKind=d.yearOrigin=="original etiqueta"?"release":"library";h.rank=999999;
                    if(old!=previous.end()&&(old->second.revision==raw||old->second.revision==raw+":setgenre1"||old->second.revision==raw+":genre2"||old->second.revision==raw+":genre2:full"))
                    {if(h.key.empty())h.key=old->second.key;if(!rbsmart::hasBpm(h.bpm))h.bpm=old->second.bpm;if(old->second.revision==raw+":genre2:full")h.revision=stamp+":full";}
                    rbsmart::correctIdentity(f.getFileNameWithoutExtension().toStdString(),h.artist,h.title);rbsmart::improveFolderGenre(h);
                    dirty=true;
                }
                ++processed;
            }
            if(cancelled())return;
            // Save a complete metadata index, including all paths in this folder.
            save();previous.clear();
            if(!estimate)
            {
                publish(true,"Biblioteca: "+juce::String(processed)+(saved?" | guardado":" | no guardado"));
                return;
            }
            publish(false,"Etiquetas listas | analizando BPM / Key");
            int done=0;
            for(auto& h:tracks)
            {
                const auto message="Analisis: "+juce::String(done)+"/"+juce::String(processed);
                if(!checkpoint(message,true))return;
                const auto currentStamp=revisionOf(juce::File(js(h.path)))+":genre3",full=currentStamp+":full";
                if(h.revision!=currentStamp&&h.revision!=full){++done;continue;}
                if(h.revision!=full)
                {
                    const bool needsAudio=h.key.empty()||!rbsmart::hasBpm(h.bpm);
                    if(h.key.empty())
                    {
                        Deck d;d.file=juce::File(js(h.path));
                        h.key=rbsmart::key(estimateKeyFromFile(d,12,cancelled).toStdString());
                        if(h.key.empty()&&!cancelled())h.key=rbsmart::key(estimateKeyFromFile(d,40,cancelled).toStdString());
                    }
                    if(!rbsmart::hasBpm(h.bpm)&&!cancelled())h.bpm=estimateBpmFromFile(juce::File(js(h.path)),cancelled);
                    if(cancelled())return;
                    if(revisionOf(juce::File(js(h.path)))+":genre3"==currentStamp)h.revision=full;
                    dirty=true;
                    if(needsAudio)juce::Thread::sleep(15);
                }
                ++done;
            }
            if(cancelled())return;
            if(dirty||!saved)save();
            publish(true,"Analizadas: "+juce::String(done)+(saved?" | guardado":" | no guardado"));
        }));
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
    static juce::String estimateKeyFromFile(const Deck& d, int windows=40, const std::function<bool()>& cancelled={})
    {
        constexpr int order = 13, n = 1 << order;
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(d.file));
        if (!reader || reader->sampleRate < 8000.0 || reader->lengthInSamples < n)
            return {};

        juce::dsp::FFT fft(order);
        juce::AudioBuffer<float> sample(2, n);
        std::vector<float> buffer(2 * n), window(n);
        for (int i = 0; i < n; ++i)
            window[static_cast<size_t>(i)] = 0.5f - 0.5f * std::cos(
                juce::MathConstants<float>::twoPi * i / (n - 1));

        std::array<double, 12> chroma{};
        for (int part = 0; part < windows; ++part)
        {
            if(cancelled&&cancelled()) return {};
            const auto pos = static_cast<juce::int64>((reader->lengthInSamples - n)
                * (0.12 + 0.76 * part / static_cast<double>(windows-1)));
            sample.clear();
            if (!reader->read(&sample, 0, n, pos, true, true))
                continue;
            std::fill(buffer.begin(), buffer.end(), 0.0f);
            for (int i = 0; i < n; ++i)
            {
                float x = sample.getSample(0, i);
                if (sample.getNumChannels() > 1)
                    x = 0.5f * (x + sample.getSample(1, i));
                buffer[static_cast<size_t>(i)] = x * window[static_cast<size_t>(i)];
            }
            fft.performFrequencyOnlyForwardTransform(buffer.data(), true);
            const int first = juce::jmax(2, static_cast<int>(90 * n / reader->sampleRate));
            const int last = juce::jmin(n / 2 - 2, static_cast<int>(3000 * n / reader->sampleRate));
            std::array<double, 12> frame{};
            for (int i = first; i <= last; ++i)
            {
                const float v = buffer[static_cast<size_t>(i)];
                if (v < buffer[static_cast<size_t>(i - 1)]
                    || v < buffer[static_cast<size_t>(i + 1)] || v < 1.0e-5f)
                    continue;
                const double denom = buffer[static_cast<size_t>(i - 1)] - 2.0 * v
                                   + buffer[static_cast<size_t>(i + 1)];
                const double offset = std::abs(denom) > 1.0e-12
                    ? 0.5 * (buffer[static_cast<size_t>(i - 1)]
                           - buffer[static_cast<size_t>(i + 1)]) / denom : 0.0;
                const double midi = 69.0 + 12.0 * std::log2(
                    ((i + juce::jlimit(-0.5, 0.5, offset)) * reader->sampleRate / n) / 440.0);
                const int note = static_cast<int>(std::round(midi));
                if (std::abs(midi - note) < 0.42)
                    frame[static_cast<size_t>((note % 12 + 12) % 12)] += std::sqrt(v);
            }
            double total = 0.0;
            for (double v : frame) total += v;
            if (total > 0.0)
                for (int k = 0; k < 12; ++k) chroma[static_cast<size_t>(k)] += frame[static_cast<size_t>(k)] / total;
        }

        static const double major[] = { 6.35,2.23,3.48,2.33,4.38,4.09,2.52,5.19,2.39,3.66,2.29,2.88 };
        static const double minor[] = { 6.33,2.68,3.52,5.38,2.60,3.53,2.54,4.75,3.98,2.69,3.34,3.17 };
        double average = 0.0;
        for (double v : chroma) average += v / 12.0;
        double best = -2.0, second = -2.0;
        int root = -1;
        bool isMinor = false;
        for (int mode = 0; mode < 2; ++mode)
            for (int k = 0; k < 12; ++k)
            {
                const auto* profile = mode ? minor : major;
                double mean = 0.0;
                for (int j = 0; j < 12; ++j) mean += profile[j] / 12.0;
                double numerator = 0.0, a = 0.0, b = 0.0;
                for (int j = 0; j < 12; ++j)
                {
                    const double x = chroma[static_cast<size_t>((j + k) % 12)] - average;
                    const double y = profile[j] - mean;
                    numerator += x * y; a += x * x; b += y * y;
                }
                if (a * b <= 1.0e-12) continue;
                const double score = numerator / std::sqrt(a * b);
                if (score > best) { second = best; best = score; root = k; isMinor = mode != 0; }
                else if (score > second) second = score;
            }
        return best >= 0.5 && best - second >= 0.035
            ? js(rbsmart::camelot(root, isMinor)) : juce::String{};
    }

    static double estimateBpmFromFile(const juce::File& file, const std::function<bool()>& cancelled)
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
        if (!reader || reader->sampleRate <= 0.0 || reader->lengthInSamples < 4096)
            return 0.0;
        const int channels = juce::jmin(2, static_cast<int>(reader->numChannels));
        if (channels <= 0) return 0.0;
        soundtouch::BPMDetect detector(channels, static_cast<int>(reader->sampleRate));
        constexpr int chunk = 4096;
        juce::AudioBuffer<float> block(channels, chunk);
        std::vector<soundtouch::SAMPLETYPE> interleaved(static_cast<size_t>(chunk) * channels);
        // A short continuous excerpt is sufficient for a useful tempo estimate.
        const auto limit=juce::jmin(reader->lengthInSamples,static_cast<juce::int64>(reader->sampleRate*30.0));
        const auto start=juce::jmin(static_cast<juce::int64>(reader->sampleRate*8.0),reader->lengthInSamples-limit);
        const auto end=start+limit;
        for (juce::int64 offset = start; offset < end; offset += chunk)
        {
            if(cancelled()) return 0.0;
            const int count = static_cast<int>(juce::jmin<juce::int64>(
                chunk, end - offset));
            block.clear();
            if (!reader->read(&block, 0, count, offset, true, true))
                break;
            for (int i = 0; i < count; ++i)
                for (int ch = 0; ch < channels; ++ch)
                    interleaved[static_cast<size_t>(i) * channels + ch] = block.getSample(ch, i);
            detector.inputSamples(interleaved.data(), count);
        }
        const double bpm = detector.getBpm();
        return std::isfinite(bpm) && bpm >= 60.0 && bpm <= 200.0 ? bpm : 0.0;
    }

    static std::string revisionOf(const juce::File& f)
    {
        return (juce::String(f.getLastModificationTime().toMilliseconds())+":"+juce::String(f.getSize())).toStdString();
    }
    void rememberReference(const Deck& d)
    {
        // Cache actual file tags and estimates only, not chart dates or manual overrides.
        if(!d.file.existsAsFile())return;
        Hit h; h.path=d.file.getFullPathName().toStdString(); h.revision=revisionOf(d.file);
        h.artist=(d.artist.isEmpty()?juce::String("Artista sin etiqueta"):d.artist).toStdString();
        h.title=(d.title.isEmpty()?d.file.getFileNameWithoutExtension():d.title).toStdString();
        h.year=d.yearOrigin=="etiqueta"||d.yearOrigin=="cache local"||d.yearOrigin=="original etiqueta"?d.year.getIntValue():0;
        if(h.year<1900||h.year>2100)h.year=0;
        h.key=rbsmart::key(d.key.toStdString());h.bpm=d.bpm;h.genre=d.genre.toStdString();h.genreOrigin=d.genreOrigin.toStdString();h.yearKind=d.yearOrigin=="original etiqueta"?"release":"library";h.rank=999999;
        if(h.key.empty()&&h.year==0&&h.bpm<=0.0&&h.genre.empty())return;
        if(referenceCache.size()>=512&&referenceCache.find(h.path)==referenceCache.end())referenceCache.erase(referenceCache.begin());
        const auto path=h.path; referenceCache[path]=std::move(h);
        std::vector<Hit> saved;saved.reserve(referenceCache.size());
        for(const auto& entry:referenceCache)saved.push_back(entry.second);
        auto data=rbsmart::serialize(saved);if(data.size()<=limitBytes)cache("reference-index.csv").replaceWithText(js(data));
    }
    void useReferenceCache(Deck& d)
    {
        const auto path=d.file.getFullPathName().toStdString(), stamp=revisionOf(d.file);
        auto it=referenceCache.find(path);
        const Hit* cached=it!=referenceCache.end()&&it->second.revision==stamp?&it->second:nullptr;
        if(auto found=libraryByPath.find(path);found!=libraryByPath.end()&&found->second<libraryTracks.size())
        {
            const auto& track=libraryTracks[found->second];
            if(track.revision==stamp+":genre3"||track.revision==stamp+":genre3:full")cached=&track;
        }
        if(!cached)return;
        const auto& h=*cached;
        if(d.artist.isEmpty()&&h.artist!="Artista sin etiqueta")d.artist=js(h.artist);
        if(d.title.isEmpty()||d.title==d.file.getFileNameWithoutExtension())d.title=js(h.title);
        if(d.year.getIntValue()<1900&&h.year>=1900){d.year=juce::String(h.year);d.yearOrigin=h.yearKind=="release"?"original etiqueta":"cache local";}
        if(rbsmart::key(d.key.toStdString()).empty()&&!h.key.empty()){d.key=js(h.key);d.keyOrigin="cache local";}
        if(d.bpm<=0)d.bpm=h.bpm;
        if(d.genre.isEmpty()||d.genreOrigin=="folder"){if(!h.genre.empty()){d.genre=js(h.genre);d.genreOrigin=js(h.genreOrigin);}}
        d.tagsReady=h.yearKind=="release"||h.revision==stamp+":genre3"||h.revision==stamp+":genre3:full";
        if(h.revision==stamp+":genre3:full"&&!d.pending)d.analysed=true;
    }
    // Update only the stage that completed; do not overwrite a manual correction
    // or a release lookup which completed while the worker was running.
    void acceptAnalysis(const Deck& copy,int deck,bool finalKey)
    {
        auto& d=decks[deck];
        if(d.serial!=copy.serial)return;
        d.artist=copy.artist;d.title=copy.title;if(copy.genre.isNotEmpty()&&(d.genre.isEmpty()||d.genreOrigin!="tag"||copy.genreOrigin=="tag")){d.genre=copy.genre;d.genreOrigin=copy.genreOrigin;}d.tagsReady=true;
        if(copy.year.getIntValue()>=1900){d.year=copy.year;d.yearOrigin=copy.yearOrigin;}
        if(!rbsmart::key(copy.key.toStdString()).empty()){d.key=copy.key;d.keyOrigin=copy.keyOrigin;}
        if(copy.bpm>0)d.bpm=copy.bpm;
        d.pending=!finalKey;d.analysed=finalKey;
        if(finalKey)rememberReference(copy);
        if(selected==deck){showReference();maybeLookupRelease(deck);}
    }
    void startAnalysis(int deck)
    {
        auto& d=decks[deck];
        if(!enable.getToggleState() || !d.file.existsAsFile() || d.pending || d.analysed) return;
        useReferenceCache(d);
        if(d.analysed)return;
        if(d.tagsReady&&!rbsmart::key(d.key.toStdString()).empty()&&rbsmart::hasBpm(d.bpm)){d.analysed=true;return;}
        d.pending=true;
        juce::Component::SafePointer<SmartMixPanel> safe(this);
        const auto* match=identify(d);
        auto catalogKey=match?match->key:std::string{};
        auto copy=d;
        auto token=analysisTokens[deck];
        analysisPool.addJob(std::function<void()>([safe,copy,deck,catalogKey,token]() mutable {
            auto cancelled=[&]{return token->load()!=copy.serial;};
            if(cancelled()) return;
            const auto before=releaseKey(copy);
            if(!copy.tagsReady)readTags(copy);
            const bool sameIdentity=before==releaseKey(copy);
            auto k=rbsmart::key(copy.key.toStdString());
            if(!k.empty())copy.key=js(k);
            // Publish tags before any FFT or BPM decoding.
            juce::MessageManager::callAsync([safe,copy,deck]{
                if(auto* self=safe.getComponent())self->acceptAnalysis(copy,deck,false);
            });
            if(k.empty()&&(catalogKey.empty()||!sameIdentity)&&!cancelled())
            {
                copy.key=copy.audio?estimateKey(copy):estimateKeyFromFile(copy,12,cancelled);
                if(copy.key.isEmpty()&&!copy.audio&&!cancelled())copy.key=estimateKeyFromFile(copy,40,cancelled);
                copy.keyOrigin=copy.key.isEmpty()?"":"estimada";
            }
            if(cancelled())return;
            juce::MessageManager::callAsync([safe,copy,deck,token]{
                if(auto* self=safe.getComponent())
                {
                    if(token->load()!=copy.serial)return;
                    self->acceptAnalysis(copy,deck,true);
                    // Tempo is optional for recommendations: run it separately,
                    // after the first useful suggestions have already appeared.
                    if(copy.bpm<=0.0)
                        self->tempoPool.addJob(std::function<void()>([safe,copy,deck,token]() mutable {
                            auto cancelled=[&]{return token->load()!=copy.serial;};
                            if(cancelled())return;
                            copy.bpm=estimateBpmFromFile(copy.file,cancelled);
                            if(cancelled()||copy.bpm<=0)return;
                            juce::MessageManager::callAsync([safe,copy,deck]{
                                if(auto* s=safe.getComponent())if(s->decks[deck].serial==copy.serial)
                                {
                                    auto& d=s->decks[deck];if(d.bpm<=0)d.bpm=copy.bpm;
                                    s->rememberReference(copy);
                                    if(s->selected==deck)s->showReference();
                                }
                            });
                        }));
                }
            });
        }));
    }
    static std::string releaseKey(const Deck& d)
    {
        if(d.artist.isEmpty()||d.title.isEmpty()) return {};
        return rbsmart::normal(d.artist.toStdString())+"|"+rbsmart::normal(d.title.toStdString());
    }
    void loadReleaseCache()
    {
        auto f=cache("release-years.tsv");
        if(!f.existsAsFile()||f.getSize()>1024*1024) return;
        for(const auto& line:juce::StringArray::fromLines(f.loadFileAsString()))
        {
            auto at=line.lastIndexOfChar('\t');
            auto y=line.substring(at+1).getIntValue();
            if(at>0&&y>=1900&&y<=2100) releases[line.substring(0,at).toStdString()]=y;
        }
    }
    bool applyCachedRelease(Deck& d)
    {
        auto it=releases.find(releaseKey(d));
        if(it==releases.end()) return false;
        d.year=juce::String(it->second);d.yearOrigin="MusicBrainz";return true;
    }
    static int lookupMusicBrainz(const juce::String& artist,const juce::String& title)
    {
        auto escaped=[](juce::String x){return x.replace("\\","\\\\").replace("\"","\\\"");};
        auto query="recording:\""+escaped(title)+"\" AND artist:\""+escaped(artist)+"\"";
        auto url=juce::URL("https://musicbrainz.org/ws/2/recording").withParameter("query",query)
            .withParameter("fmt","json").withParameter("limit","8");
        int code=0, found=0;
        auto options=juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
            .withExtraHeaders("User-Agent: DJStudioRB/0.2 (https://github.com/djeben15-ctrl/DJ-Studio-RB)\r\nAccept: application/json\r\n")
            .withConnectionTimeoutMs(6000).withNumRedirectsToFollow(0).withStatusCode(&code);
        if(auto stream=url.createInputStream(options))
        {
            juce::MemoryBlock data; stream->readIntoMemoryBlock(data,1024*1024+1);
            if(code==200&&data.getSize()>0&&data.getSize()<=1024*1024)
            {
                auto json=juce::JSON::parse(juce::String::fromUTF8(static_cast<const char*>(data.getData()),static_cast<int>(data.getSize())));
                auto listVar=json.getProperty("recordings",{});
                if(auto* recordings=listVar.getArray())
                    for(const auto& item:*recordings)
                    {
                        if(rbsmart::normal(item.getProperty("title",{}).toString().toStdString())!=rbsmart::normal(title.toStdString())) continue;
                        if(item.getProperty("score",0).toString().getIntValue()<90) continue;
                        juce::String credit;auto creditsVar=item.getProperty("artist-credit",{});
                        if(auto* credits=creditsVar.getArray())
                            for(const auto& c:*credits) credit+=c.getProperty("name",{}).toString()+c.getProperty("joinphrase",{}).toString();
                        if(rbsmart::normal(credit.toStdString())!=rbsmart::normal(artist.toStdString())) continue;
                        auto y=item.getProperty("first-release-date",{}).toString().substring(0,4).getIntValue();
                        if(y>=1900&&y<=2100&&(found==0||y<found)) found=y;
                    }
            }
        }
        return found;
    }
    void maybeLookupRelease(int deck)
    {
        auto& d=decks[deck];
        if(!enable.getToggleState()||!online.getToggleState()||!d.tagsReady||d.lookupDone
            ||d.manualYear.getIntValue()>=1900||applyCachedRelease(d)||d.yearOrigin=="original etiqueta"||releaseKey(d).empty()) return;
        d.lookupDone=true;
        int serial=d.serial,generation=downloadGeneration;
        auto artist=d.artist,title=d.title;
        juce::Component::SafePointer<SmartMixPanel> safe(this);
        networkPool.addJob(std::function<void()>([safe,token=netToken,generation,serial,deck,artist,title]{
            // All metadata requests are serialized and spaced for the public MusicBrainz API.
            if(token->load()!=generation) return;
            juce::Thread::sleep(1100);
            if(token->load()!=generation) return;
            const int found=lookupMusicBrainz(artist,title);
            juce::MessageManager::callAsync([safe,generation,serial,deck,found]{
                if(auto* self=safe.getComponent())
                {
                    auto& d=self->decks[deck];
                    if(d.serial!=serial||self->downloadGeneration!=generation||!self->online.getToggleState()) return;
                    if(found>0)
                    {
                        self->saveRelease(releaseKey(d),found);
                        d.year=juce::String(found);d.yearOrigin="MusicBrainz";
                    }
                    if(deck==self->selected) self->showReference();
                }
            });
        }));
    }
    void saveRelease(const std::string& id,int found)
    {
        if(id.empty()||found<1900||found>2100)return;
        releases[id]=found;catalogDirty=true;
        juce::String data;
        for(const auto& entry:releases)data+=js(entry.first)+"\t"+juce::String(entry.second)+"\n";
        if(data.getNumBytesAsUTF8()<1024*1024)cache("release-years.tsv").replaceWithText(data);
    }
    // Optional online enrichment. A small bounded batch runs after the reference
    // lookup and never blocks the visible offline matches. Only exact matches
    // returned by MusicBrainz are persisted; chart dates are not promoted.
    void verifyCandidates(const std::vector<Hit>& catalog,int refYear,const std::string& keyCode,
                          rbsmart::TonalFilter tonal,int tolerance)
    {
        auto& d=decks[selected];
        if(!enable.getToggleState()||!online.getToggleState()||(!d.tagsReady&&d.manualYear.isEmpty())||refYear<1900||
           (tonal!=rbsmart::TonalFilter::any&&keyCode.empty())||tolerance<0||!(d.lookupDone||d.yearOrigin=="MusicBrainz"||
                d.yearOrigin=="original etiqueta"||d.manualYear.isNotEmpty()))
        {
            if(!verificationFingerprint.empty()){verificationFingerprint.clear();++(*verificationToken);}
            return;
        }
        const auto fingerprint=std::to_string(selected)+"|"+std::to_string(d.serial)+"|"+std::to_string(refYear)+"|"+
            (tonal==rbsmart::TonalFilter::any?std::string{}:keyCode)+"|"+std::to_string(tolerance)+"|"+std::to_string(static_cast<int>(tonal))+"|"+std::to_string(sourceFilter.getSelectedId());
        if(fingerprint==verificationFingerprint)return;
        verificationFingerprint=fingerprint;
        const int verification=++(*verificationToken);
        std::vector<Hit> candidates;
        std::unordered_set<std::string> seen;
        for(const auto& h:catalog)
        {
            if(!matchesSource(h)||h.source.empty()||h.yearKind=="musicbrainz"||h.year<=0||
                !rbsmart::tonalMatches(tonal,keyCode,h.key)) continue;
            // Most hits chart shortly after release. Never assume these years
            // are the same; the window is solely a lookup-priority heuristic.
            if(h.year<refYear-tolerance||h.year>refYear+tolerance+(h.yearKind=="chart"?1:0))continue;
            const auto id=hitId(h);
            if(id==releaseKey(d)||releases.find(id)!=releases.end()||!seen.insert(id).second)continue;
            candidates.push_back(h);
        }
        std::stable_sort(candidates.begin(),candidates.end(),[&](const Hit& a,const Hit& b){
            if((a.yearKind=="chart")!=(b.yearKind=="chart"))return a.yearKind=="chart";
            if(std::abs(a.year-refYear)!=std::abs(b.year-refYear))return std::abs(a.year-refYear)<std::abs(b.year-refYear);
            return a.rank<b.rank;
        });
        if(candidates.size()>8)candidates.resize(8);
        if(candidates.empty())return;
        const int generation=downloadGeneration;
        juce::Component::SafePointer<SmartMixPanel> safe(this);
        networkPool.addJob(std::function<void()>([safe,net=netToken,generation,token=verificationToken,verification,candidates=std::move(candidates)]{
            for(const auto& h:candidates)
            {
                if(net->load()!=generation||token->load()!=verification)return;
                juce::Thread::sleep(1100);
                if(net->load()!=generation||token->load()!=verification)return;
                const int found=lookupMusicBrainz(js(h.artist),js(h.title));
                if(found>0)juce::MessageManager::callAsync([safe,generation,verification,id=hitId(h),found]{
                    if(auto* self=safe.getComponent())
                        if(self->downloadGeneration==generation&&self->verificationToken->load()==verification&&self->online.getToggleState())
                        {self->saveRelease(id,found);self->showReference();}
                });
            }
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
        downloadPool.addJob(std::function<void()>([safe,generation,token=netToken]{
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
                    if(hits.empty()) { self->showReference(); self->status.setText("Sin descarga | catalogo local disponible",juce::dontSendNotification); return; }
                    bool saved=cache("chart-cache.csv").replaceWithText(js(rbsmart::serialize(hits)));
                    self->onlineHits=std::move(hits); self->catalogDirty=true; self->showReference();
                    self->maybeLookupRelease(self->selected);
                    if(!saved) self->status.setText("Catalogo disponible; no se pudo guardar para Offline.",juce::dontSendNotification);
                }
            });
        }));
    }
    // Imported tracklists are user-confirmed metadata only, not downloaded audio.
    bool saveDJNotebook()
    {
        const auto wants=rbsmart::djWishlist(djLearning,libraryTracks,djLibraryComplete);
        const bool txt=cache("musica-faltante.txt").replaceWithText(js(rbsmart::djExportWishlist(wants,false)));
        const bool csv=cache("musica-faltante.csv").replaceWithText(js(rbsmart::djExportWishlist(wants,true)));
        return txt&&csv;
    }
    void recognitionProgress(const juce::String& text)
    {
        recognitionMessage=text;djLab.setTooltip(text+" | DJ LAB > Detener reconocimiento");
        status.setText(text,juce::dontSendNotification);
    }
    void recognitionFinished(const juce::String& text)
    {
        recognitionBusy=false;recognitionMessage.clear();djLab.setButtonText("DJ LAB");
        djLab.setTooltip("Aprender sets, perfiles DJ, reconocimiento local y musica faltante.");
        status.setText(text,juce::dontSendNotification);
    }
    void startRecognitionIndex(std::vector<Hit> tracks)
    {
        if(recognitionBusy)return;
        if(tracks.empty()){status.setText("No hay pistas en la carpeta seleccionada.",juce::dontSendNotification);return;}
        if(libraryScanning){status.setText("Espera a que termine el analisis de biblioteca antes de indexar huellas.",juce::dontSendNotification);return;}
        recognitionBusy=true;recognitionCancel=std::make_shared<std::atomic<bool>>(false);
        djLab.setButtonText("DJ LAB *");recognitionProgress("Preparando huellas locales...");
        const auto db=cache("dj-acoustic-v1.sqlite");
        juce::Component::SafePointer<SmartMixPanel> safe(this);
        const auto token=recognitionCancel;
        recognitionPool.addJob(std::function<void()>([safe,token,tracks=std::move(tracks),db]{
#if JUCE_MAC
            pthread_set_qos_class_self_np(QOS_CLASS_BACKGROUND,0);
#endif
            auto progress=[safe,token](const juce::String& msg){
                juce::MessageManager::callAsync([safe,token,msg]{if(auto* self=safe.getComponent())if(self->recognitionCancel==token&&self->recognitionBusy)self->recognitionProgress(msg);});
            };
            const auto result=rbsmart::recognition::indexLibrary(tracks,db,[token]{return token->load();},progress);
            juce::MessageManager::callAsync([safe,token,result]{
                if(auto* self=safe.getComponent())if(self->recognitionCancel==token){
                    const auto text="Huellas: "+juce::String(result.added)+" nuevas, "+juce::String(result.saved)+" previas, "+juce::String(result.skipped)+" omitidas";
                    self->recognitionFinished(text+(result.error.empty()?juce::String{}:" | "+js(result.error)));
                    juce::AlertWindow::showMessageBoxAsync(result.complete?juce::MessageBoxIconType::InfoIcon:juce::MessageBoxIconType::WarningIcon,
                        "Indice acustico local",text+(result.error.empty()?juce::String{}:"\n"+js(result.error))+"\nPuedes reanudar el indice sin repetir los archivos guardados. Ahora usa DJ LAB > Reconocer video.");
                }
            });
        }));
    }
    void chooseRecognitionFolder()
    {
        if(recognitionBusy)return;
        djChooser=std::make_unique<juce::FileChooser>("Elige una subcarpeta de tu biblioteca ya analizada",juce::File{},"");
        juce::Component::SafePointer<SmartMixPanel> safe(this);
        djChooser->launchAsync(juce::FileBrowserComponent::openMode|juce::FileBrowserComponent::canSelectDirectories,[safe](const juce::FileChooser& fc){
            if(auto* self=safe.getComponent()){
                const auto folder=fc.getResult();if(!folder.isDirectory())return;
                std::vector<Hit> selected;
                for(const auto& h:self->libraryTracks)if(juce::File(js(h.path)).isAChildOf(folder))selected.push_back(h);
                self->startRecognitionIndex(std::move(selected));
            }
        });
    }
    void confirmRecognitionIndex()
    {
        if(recognitionBusy||libraryTracks.empty())return;
        juce::Component::SafePointer<SmartMixPanel> safe(this);
        juce::AlertWindow::showOkCancelBox(juce::MessageBoxIconType::QuestionIcon,"Indexar biblioteca completa",
            "Se procesaran "+juce::String(int(libraryTracks.size()))+" archivos locales. Puede tardar horas y ocupar varios GB en bibliotecas grandes. Empieza por una carpeta pequena; no lo hagas durante una sesion en vivo. El avance se guarda por archivo.",
            "Indexar","Cancelar",this,juce::ModalCallbackFunction::create([safe](int result){if(result)if(auto* self=safe.getComponent())self->startRecognitionIndex(self->libraryTracks);}));
    }
    void chooseRecognitionVideo()
    {
        if(recognitionBusy)return;
        if(libraryTracks.empty()||!cache("dj-acoustic-v1.sqlite").existsAsFile()){
            status.setText("Primero indexa huellas de tu biblioteca desde DJ LAB.",juce::dontSendNotification);return;
        }
        djChooser=std::make_unique<juce::FileChooser>("Selecciona video o audio local",juce::File{},"*.mp4;*.mov;*.m4a;*.mp3;*.wav");
        juce::Component::SafePointer<SmartMixPanel> safe(this);
        djChooser->launchAsync(juce::FileBrowserComponent::openMode|juce::FileBrowserComponent::canSelectFiles,[safe](const juce::FileChooser& fc){
            if(auto* self=safe.getComponent()){
                const auto f=fc.getResult();if(f.existsAsFile())self->startRecognitionVideo(f);
            }
        });
    }
    void startRecognitionVideo(const juce::File& file)
    {
        if(recognitionBusy)return;
        if(libraryScanning){status.setText("Espera a que termine el analisis de biblioteca.",juce::dontSendNotification);return;}
        recognitionBusy=true;recognitionCancel=std::make_shared<std::atomic<bool>>(false);
        djLab.setButtonText("DJ LAB *");recognitionProgress("Abriendo video local...");const auto db=cache("dj-acoustic-v1.sqlite");
        const auto reviewFile=cache("dj-recognition-review-v1.txt"), csv=cache("dj-reconocimiento.csv");
        const auto token=recognitionCancel;juce::Component::SafePointer<SmartMixPanel> safe(this);
        recognitionPool.addJob(std::function<void()>([safe,token,tracks=libraryTracks,file,db,reviewFile,csv]{
#if JUCE_MAC
            pthread_set_qos_class_self_np(QOS_CLASS_BACKGROUND,0);
#endif
            auto progress=[safe,token](const juce::String& msg){
                juce::MessageManager::callAsync([safe,token,msg]{if(auto* self=safe.getComponent())if(self->recognitionCancel==token&&self->recognitionBusy)self->recognitionProgress(msg);});
            };
            std::string error;auto report=rbsmart::recognition::recognizeVideo(tracks,file,db,[token]{return token->load();},progress,error);
            bool saved=false;
            if(!report.segments.empty()){
                saved=reviewFile.replaceWithText(js(rbsmart::recognition::serializeReport(report)));
                if(!csv.replaceWithText(js(rbsmart::recognition::reportCsv(report))))saved=false;
            }
            juce::MessageManager::callAsync([safe,token,report=std::move(report),saved,error]()mutable{
                if(auto* self=safe.getComponent())if(self->recognitionCancel==token){
                    const int candidates=int(std::count_if(report.segments.begin(),report.segments.end(),[](const auto& s){return s.candidate;}));
                    const auto msg="Reconocimiento: "+juce::String(candidates)+" candidatos | "+juce::String(int(report.segments.size())-candidates)+" tramos sin identificar";
                    const bool hasReport=!report.segments.empty();
                    if(hasReport)self->recognitionReport=std::move(report);
                    self->recognitionFinished(msg+(error.empty()?juce::String{}:" | "+js(error))+(hasReport&&!saved?" | Informe no guardado":""));
                    if(hasReport)self->showRecognitionReview();
                    else juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,"No se pudo reconocer el video",error.empty()?juce::String("No se obtuvieron tramos."):js(error));
                }
            });
        }));
    }
    void showRecognitionReview()
    {
        if(recognitionReport.segments.empty())return;
        std::unordered_set<int> initial;
        for(size_t i=0;i<recognitionReport.segments.size();++i){
            const auto& segment=recognitionReport.segments[i];if(!segment.candidate)continue;
            const auto it=djLearning.rows.find({recognitionReport.source,int(i)+1});
            if(it!=djLearning.rows.end()&&rbsmart::djIdentity(it->second)==rbsmart::djIdentity(segment.track.artist,segment.track.title))initial.insert(int(i));
        }
        juce::Component::SafePointer<SmartMixPanel> safe(this);
        juce::DialogWindow::LaunchOptions dialog;
        dialog.dialogTitle="DJ Track Recognition | Revisar coincidencias";
        dialog.dialogBackgroundColour=juce::Colour(17,23,34);
        dialog.content.setOwned(new DJRecognitionReview(recognitionReport,std::move(initial),[safe](const auto& report,const auto& ids){
            if(auto* self=safe.getComponent())self->learnRecognitionReport(report,ids);
        }));
        dialog.componentToCentreAround=this;dialog.escapeKeyTriggersCloseButton=true;
        dialog.useNativeTitleBar=true;dialog.resizable=true;dialog.launchAsync();
    }
    void learnRecognitionReport(const rbsmart::recognition::Report& report,const std::vector<int>& ids)
    {
        if(ids.empty())return;
        const auto text=rbsmart::recognition::confirmedTracklist(report,ids);
        auto model=djLearning;for(auto it=model.rows.begin();it!=model.rows.end();){
            if(it->first.first==report.source)it=model.rows.erase(it);else ++it;
        }
        const auto imported=model.import(text);
        if(imported.added!=int(ids.size())||imported.rejected){
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,"No se guardo el aprendizaje","Hay filas no validas o se alcanzo el limite de DJ LAB. No se cambio tu aprendizaje.");return;
        }
        if(!cache("dj-learning.tsv").replaceWithText(js(model.serialize()))){
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,"No se guardo el aprendizaje","No se pudo escribir el archivo de aprendizaje. No se cambio tu memoria.");return;
        }
        djLearning=std::move(model);const bool saved=saveDJNotebook();search();
        status.setText(juce::String(imported.added)+" temas confirmados | DJ Learning actualizado"+(saved?"":" | Bloc no guardado"),juce::dontSendNotification);
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon,"DJ Learning actualizado",
            juce::String(imported.added)+" temas confirmados. Las transiciones solo se aprenden entre tramos consecutivos confirmados. Los tramos desconocidos quedan sin identificar.");
    }
    void showDJLab()
    {
        juce::PopupMenu menu;
        menu.addSectionHeader("DJ LEARNING | "+juce::String(static_cast<int>(djLearning.rows.size()))+" temas anotados");
        menu.addItem(1,"Importar tracklist TSV verificado...");
        menu.addItem(2,"Guardar plantilla TSV...");
        menu.addItem(3,"Abrir bloc de musica faltante");
        menu.addItem(4,"Exportar pendientes TXT...");
        menu.addItem(5,"Exportar pendientes CSV...");
        menu.addItem(6,"Confirmar pista sonando (memoria)",!liveReference().path.empty());
        menu.addSeparator();
        menu.addSectionHeader(recognitionBusy?"RECONOCIMIENTO | "+recognitionMessage:juce::String("DJ TRACK RECOGNITION"));
        menu.addItem(20,"Indexar huellas de una carpeta...",!recognitionBusy&&!libraryScanning&&!libraryTracks.empty());
        menu.addItem(21,"Indexar huellas de toda la biblioteca...",!recognitionBusy&&!libraryScanning&&!libraryTracks.empty());
        menu.addItem(22,"Reconocer video MP4 / audio local...",!recognitionBusy&&!libraryScanning&&!libraryTracks.empty());
        menu.addItem(23,"Detener reconocimiento / indice",recognitionBusy);
        menu.addItem(24,"Revisar ultimo informe",!recognitionBusy&&!recognitionReport.segments.empty());
        menu.addItem(25,"Ver informe CSV de coincidencias",cache("dj-reconocimiento.csv").existsAsFile());

        menu.addSeparator();
        menu.addSectionHeader("Perfiles DJ (pulso estimado y estilo declarado)");
        menu.addItem(10,"Sin perfil",true,djProfile==0);
        for(int i=1;i<=rbsmart::djProfileCount;++i)
        {
            const auto* profile=rbsmart::djProfileAt(i);
            menu.addItem(10+i,juce::String(profile->name)+" | "+juce::String(profile->median,0)+" BPM aprox.",true,djProfile==i);
        }
        menu.addItem(99,"Ver perfiles y limites");
        juce::Component::SafePointer<SmartMixPanel> safe(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&djLab),[safe](int id){
            if(auto* self=safe.getComponent())
            {
                if(id==1)self->importDJTracklist();
                else if(id==2)self->exportDJFile("RB-DJ-tracklist.tsv",rbsmart::djTrackHeader());
                else if(id==3){if(self->saveDJNotebook())cache("musica-faltante.txt").startAsProcess();else self->status.setText("No se pudo guardar el bloc.",juce::dontSendNotification);}
                else if(id==4||id==5)self->exportDJFile(id==4?"RB-Musica-faltante.txt":"RB-Musica-faltante.csv",
                    rbsmart::djExportWishlist(rbsmart::djWishlist(self->djLearning,self->libraryTracks,self->djLibraryComplete),id==5));
                else if(id==6){if(self->liveReference().path.empty())return;self->recordPlayingTrack(self->selected);self->search();self->status.setText("Referencia confirmada en memoria local.",juce::dontSendNotification);}
                else if(id==20)self->chooseRecognitionFolder();
                else if(id==21)self->confirmRecognitionIndex();
                else if(id==22)self->chooseRecognitionVideo();
                else if(id==23){self->recognitionCancel->store(true);self->recognitionProgress("Deteniendo ...");}
                else if(id==24)self->showRecognitionReview();
                else if(id==25)cache("dj-reconocimiento.csv").revealToUser();
                else if(id>=10&&id<=10+rbsmart::djProfileCount){self->djProfile=id-10;self->search();}
                else if(id==99)
                {
                    juce::String details;
                    for(const auto& profile:rbsmart::djProfiles)
                    {
                        details+=juce::String(profile.name)+": "+juce::String(profile.seconds/60)+" min "+juce::String(profile.seconds%60)+" s, "+
                            juce::String(profile.windows)+" ventanas. P25/mediana/P75: "+juce::String(profile.low,1)+" / "+
                            juce::String(profile.median,1)+" / "+juce::String(profile.high,1)+" BPM.\n";
                        if(juce::String(profile.declaredGenre).isNotEmpty())
                            details+="Estilo y artistas mencionados en el titulo: "+juce::String(profile.declaredGenre)+" | "+juce::String(profile.declaredArtists)+"\n";
                        details+="\n";
                    }
                    details+="Pulso estimado: puede ser mitad/doble. El perfil favorece el pulso y metadatos declarados, nunca cambia las reglas BPM/Key. No identifica canciones ni secuencias. Importa un TSV confirmado para aprender transiciones reales.";
                    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon,"Perfiles DJ de referencia",details);
                }
            }
        });
    }
    void importDJTracklist()
    {
        djChooser=std::make_unique<juce::FileChooser>("Importar tracklist confirmado (TSV)",juce::File{},"*.tsv");
        juce::Component::SafePointer<SmartMixPanel> safe(this);
        djChooser->launchAsync(juce::FileBrowserComponent::openMode|juce::FileBrowserComponent::canSelectFiles,[safe](const juce::FileChooser& fc){
            if(auto* self=safe.getComponent()){
                const auto f=fc.getResult();if(f==juce::File{})return;
                if(!f.existsAsFile()||f.getSize()>8*1024*1024){self->status.setText("TSV no valido o mayor de 8 MB.",juce::dontSendNotification);return;}
                auto candidate=self->djLearning;auto imported=candidate.import(f.loadFileAsString().toStdString());
                if(!cache("dj-learning.tsv").replaceWithText(js(candidate.serialize()))){self->status.setText("No se pudo guardar el aprendizaje.",juce::dontSendNotification);return;}
                self->djLearning=std::move(candidate);const bool saved=self->saveDJNotebook();self->search();
                self->status.setText(juce::String(imported.added)+" nuevos | "+juce::String(imported.duplicates)+" repetidos | "+juce::String(imported.rejected)+" rechazados"+(saved?"":" | Bloc no guardado"),juce::dontSendNotification);
            }
        });
    }
    void exportDJFile(const juce::String& name,const std::string& content)
    {
        const auto initial=juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile(name);
        djChooser=std::make_unique<juce::FileChooser>("Guardar archivo DJ LAB",initial,"*"+initial.getFileExtension());
        juce::Component::SafePointer<SmartMixPanel> safe(this);
        djChooser->launchAsync(juce::FileBrowserComponent::saveMode|juce::FileBrowserComponent::canSelectFiles|juce::FileBrowserComponent::warnAboutOverwriting,
            [safe,content](const juce::FileChooser& fc){
                if(auto* self=safe.getComponent()){
                    const auto f=fc.getResult();if(f==juce::File{})return;
                    const bool ok=f.replaceWithText(js(content));self->status.setText(ok?"Guardado: "+f.getFileName():juce::String("No se pudo guardar."),juce::dontSendNotification);
                    if(ok)f.revealToUser();
                }
            });
    }
    void showLibraryCsvMenu()
    {
        const auto saved=cache("library-index.csv");
        juce::PopupMenu menu;
        menu.addSectionHeader("Analisis guardado automaticamente");
        const bool hasCsv=saved.existsAsFile();
        menu.addItem(1,"Ver CSV guardado en Finder",hasCsv);
        menu.addItem(2,"Guardar copia CSV...",hasCsv);
        if(!hasCsv)menu.addSectionHeader("Analiza una carpeta para generar el CSV");
        else if(libraryScanning)menu.addSectionHeader("Copia del ultimo avance guardado");
        juce::Component::SafePointer<SmartMixPanel> safe(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&csvButton),[safe,saved](int id){
            if(auto* self=safe.getComponent())
            {
                if(id==1&&saved.existsAsFile())saved.revealToUser();
                else if(id==2)self->exportLibraryCsv();
            }
        });
    }
    void exportLibraryCsv()
    {
        const auto initial=juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
            .getChildFile("RB-Smart-Mix-Biblioteca.csv");
        csvChooser=std::make_unique<juce::FileChooser>("Guardar copia del analisis CSV",initial,"*.csv");
        juce::Component::SafePointer<SmartMixPanel> safe(this);
        csvChooser->launchAsync(juce::FileBrowserComponent::saveMode|juce::FileBrowserComponent::canSelectFiles|
            juce::FileBrowserComponent::warnAboutOverwriting,[safe](const juce::FileChooser& fc){
                const auto dest=fc.getResult();
                if(auto* self=safe.getComponent())
                {
                    if(dest==juce::File{})return;
                    if(!dest.hasFileExtension("csv"))
                    {
                        self->status.setText("Elige un nombre terminado en .csv",juce::dontSendNotification);
                        return;
                    }
                    const auto source=cache("library-index.csv");
                    if(dest==source)
                    {
                        self->status.setText("CSV ya guardado en esa ubicacion.",juce::dontSendNotification);
                        return;
                    }
                    self->status.setText("Guardando copia CSV...",juce::dontSendNotification);
                    // Copy the persisted checkpoint, not the music files; do not
                    // serialize on the GUI thread or restart any audio analysis.
                    self->catalogPool.addJob(std::function<void()>([safe,source,dest]{
                        juce::TemporaryFile temp(dest);
                        const bool ok=source.existsAsFile()&&source.copyFileTo(temp.getFile())&&
                            temp.overwriteTargetFileWithTemporary();
                        juce::MessageManager::callAsync([safe,dest,ok]{
                            if(auto* panel=safe.getComponent())
                            {
                                panel->status.setText(ok?"CSV guardado: "+dest.getFileName():
                                    juce::String("No se pudo guardar la copia CSV."),juce::dontSendNotification);
                                if(ok)dest.revealToUser();
                            }
                        });
                    }));
                }
            });
    }
    void showRankingsMenu()
    {
        juce::PopupMenu menu;
        menu.addSectionHeader("Abrir listas oficiales (Internet)");
        menu.addItem(1,"Spotify Peru"); menu.addItem(2,"Spotify Global");
        menu.addItem(3,"Shazam Peru"); menu.addItem(4,"Shazam Global");
        menu.addSeparator();menu.addSectionHeader("Importar CSV descargado");
        menu.addItem(11,"Spotify Peru..."); menu.addItem(12,"Spotify Global...");
        menu.addItem(13,"Shazam Peru..."); menu.addItem(14,"Shazam Global...");
        juce::Component::SafePointer<SmartMixPanel> safe(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&rankingsButton),[safe](int id){
            if(auto* self=safe.getComponent())
            {
                if(id>=1&&id<=4)
                {
                    const char* urls[]={
                        "https://charts.spotify.com/charts/view/regional-pe-weekly/latest",
                        "https://charts.spotify.com/charts/view/regional-global-weekly/latest",
                        "https://www.shazam.com/charts/top-200/peru",
                        "https://www.shazam.com/charts/top-200/world"
                    };
                    if(!juce::URL(urls[id-1]).launchInDefaultBrowser())
                        self->status.setText("No se pudo abrir la web. Abrela en tu navegador.",juce::dontSendNotification);
                }
                else if(id>=11&&id<=14)
                    self->importRanking(id<=12?"Spotify":"Shazam",(id==11||id==13)?"PE":"Global");
            }
        });
    }
    void importRanking(const std::string& source,const std::string& market)
    {
        chooser=std::make_unique<juce::FileChooser>("Selecciona CSV de "+js(source)+" "+js(market),juce::File{},"*.csv");
        juce::Component::SafePointer<SmartMixPanel> safe(this);
        chooser->launchAsync(juce::FileBrowserComponent::openMode|juce::FileBrowserComponent::canSelectFiles,
            [safe,source,market](const juce::FileChooser& fc){
                auto file=fc.getResult();
                if(auto* self=safe.getComponent())
                {
                    if(!file.existsAsFile())return;
                    if(file.getSize()>limitBytes){self->status.setText("CSV mayor de 8 MB.",juce::dontSendNotification);return;}
                    auto newHits=rbsmart::parseRanking(file.loadFileAsString().toStdString(),source,market,file.getFileName().toStdString());
                    if(newHits.empty()){self->status.setText("No se encontraron columnas de puesto, artista y cancion.",juce::dontSendNotification);return;}
                    // Same source/market/period is replaced; separate weeks remain available offline.
                    auto all=self->rankingHits;
                    all.erase(std::remove_if(all.begin(),all.end(),[&](const Hit& old){
                        return old.source==source&&old.market==market&&std::any_of(newHits.begin(),newHits.end(),[&](const Hit& h){return old.period==h.period;});
                    }),all.end());
                    all.insert(all.end(),newHits.begin(),newHits.end());
                    auto serialized=rbsmart::serialize(all);
                    if(serialized.size()>limitBytes){self->status.setText("Limite de catalogo: no se reemplazo la lista.",juce::dontSendNotification);return;}
                    const bool saved=cache("rankings.csv").replaceWithText(js(serialized));
                    self->rankingHits=std::move(all); self->catalogDirty=true;
                    self->sourceFilter.setSelectedId(source=="Spotify"?3:4,juce::dontSendNotification);
                    self->browseTop.setToggleState(true,juce::dontSendNotification);
                    self->search();
                    if(!saved)self->status.setText("Ranking importado, no se pudo guardar para Offline.",juce::dontSendNotification);
                }
            });
    }
    static std::string hitId(const Hit& h){return rbsmart::normal(h.artist)+"|"+rbsmart::normal(h.title);}
    const std::vector<Hit>& searchCatalog()
    {
        if(catalogDirty&&!catalogBuilding)
        {
            catalogDirty=false;catalogBuilding=true;
            const int epoch=catalogEpoch;
            // Only one pending rebuild. The old, complete snapshot stays searchable.
            std::vector<Hit> catalog;
            size_t count=0;
            for(auto* entries:{&rankingHits,&localHits,&onlineHits,&bundledHits,&datedHits,&libraryTracks})count+=entries->size();
            catalog.reserve(count);
            for(auto* entries:{&rankingHits,&localHits,&onlineHits,&bundledHits,&datedHits,&libraryTracks})
                catalog.insert(catalog.end(),entries->begin(),entries->end());
            juce::Component::SafePointer<SmartMixPanel> safe(this);
            catalogPool.addJob(std::function<void()>([safe,epoch,catalog=std::move(catalog),releaseSnapshot=releases]()mutable{
#if JUCE_MAC
                pthread_set_qos_class_self_np(QOS_CLASS_UTILITY,0);
#endif
            std::unordered_map<std::string,Hit> metadata;
            std::unordered_set<std::string> conflictingYears;
            for(auto& h:catalog)
            {
                const auto id=hitId(h);
                if(auto verified=releaseSnapshot.find(id);verified!=releaseSnapshot.end())
                {h.year=verified->second;h.yearKind="musicbrainz";}
                auto inserted=metadata.emplace(id,h);
                if(!inserted.second)
                {
                    auto& best=inserted.first->second;
                    const int before=rbsmart::releaseConfidence(best),after=rbsmart::releaseConfidence(h);
                    if(after>before)conflictingYears.erase(id);
                    else if(after>0&&after==before&&h.year!=best.year)conflictingYears.insert(id);
                    rbsmart::enrichRanking(best,h);
                }
            }
            for(auto& h:catalog)
            {
                const auto it=metadata.find(hitId(h));
                if(it!=metadata.end())rbsmart::enrichRanking(h,it->second);
                // If equally credible release sources disagree, do not classify
                // this recording as a same-year match until resolved online.
                if(conflictingYears.count(hitId(h))){h.year=h.chartYear;h.yearKind="chart";}
            }
            for(auto& h:catalog)rbsmart::improveFolderGenre(h);

                rbsmart::LiveGenreIndex index;index.rebuild(catalog);
                juce::MessageManager::callAsync([safe,epoch,catalog=std::move(catalog),index=std::move(index)]()mutable{
                    if(auto* self=safe.getComponent())
                    {
                        self->catalogBuilding=false;
                        if(self->catalogEpoch==epoch){self->combinedCatalog=std::move(catalog);self->genreIndex=std::move(index);}
                        else self->catalogDirty=true;
                        self->showReference();
                    }
                });
            }));
        }
        return combinedCatalog;
    }
    bool matchesSource(const Hit& h) const
    {
        switch(sourceFilter.getSelectedId())
        {
            case 2:return h.source=="Billboard";
            case 3:return h.source=="Spotify";
            case 4:return h.source=="Shazam";
            case 5:return h.rank==999999&&h.source.empty();
            default:return true;
        }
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
                    self->localHits=std::move(hits); self->catalogDirty=true; self->showReference();
                    if(!saved) self->status.setText("Importado, pero no se pudo guardar el catalogo.",juce::dontSendNotification);
                }
            });
    }
    const Hit* identify(const Deck& d) const
    {
        if(!d.file.existsAsFile()) return nullptr;
        const auto path=d.file.getFullPathName().toStdString();
        if(setPlanner.getToggleState())if(auto it=libraryByPath.find(path);it!=libraryByPath.end()&&it->second<libraryTracks.size())return &libraryTracks[it->second];
        const auto artist=rbsmart::normal(d.artist.toStdString()),
            title=rbsmart::normal(d.title.toStdString()), name=rbsmart::normal(d.file.getFileNameWithoutExtension().toStdString());
        auto equal=[&](const Hit& h){
            if(!h.path.empty()&&h.path==path)return true;
            const auto a=rbsmart::normal(h.artist),t=rbsmart::normal(h.title);
            if(!artist.empty()&&!title.empty())return a==artist&&t==title;
            return !a.empty()&&!t.empty()&&(name==a+t||name==t+a);
        };
        for(auto* entries:{&localHits,&onlineHits,&bundledHits,&datedHits,&rankingHits}) for(const auto& h:*entries) if(equal(h)) return &h;
        if(auto it=libraryByPath.find(path);it!=libraryByPath.end()&&it->second<libraryTracks.size())return &libraryTracks[it->second];
        return nullptr;
    }
    void applyManual()
    {
        auto& d=decks[selected];
        if(setPlanner.getToggleState()){d.manualGenre=genreInput.getText().trim();showReference();return;}
        auto v=year.getText().getIntValue();
        if(!keyOnly.getToggleState()&&!harmonyOnly.getToggleState())d.manualYear=v>=1900&&v<=2100?juce::String(v):juce::String{};
        if(!yearOnly.getToggleState())d.manualKey=js(rbsmart::key(tonic.getText().toStdString()));
        browseTop.setToggleState(false,juce::dontSendNotification);
        showReference();
    }
    void showReference()
    {
        auto& d=decks[selected]; applyCachedRelease(d);
        auto y=d.year,k=d.key;
        if(rbsmart::knownYear(y.toStdString())<=0)y=juce::String{};
        juce::String yearSource=y.isNotEmpty()?d.yearOrigin:"anio ?";
        auto keySource=d.keyOrigin;
        const auto* matched=identify(d);
        if(matched&&rbsmart::key(k.toStdString()).empty()&&!matched->key.empty()) {k=js(matched->key);keySource="catalogo";}
        int best=y.isEmpty()?0:(yearSource=="MusicBrainz"?4:(yearSource=="original etiqueta"?3:1));
        // A chart's week/year is never a reference release year.
        if(d.file.existsAsFile()&&best<4)
        {
            const auto id=matched?hitId(*matched):releaseKey(d);
            const auto path=d.file.getFullPathName().toStdString();
            for(const auto& h:searchCatalog())
            {
                const int confidence=rbsmart::releaseConfidence(h);
                if(confidence<=best)continue;
                if((!id.empty()&&hitId(h)==id)||(!path.empty()&&path==h.path))
                {
                    best=confidence;y=juce::String(h.year);
                    yearSource=h.yearKind=="musicbrainz"?"MusicBrainz":(h.yearKind=="release"?"estreno informado":(h.yearKind=="reported"?"dato declarado":"etiqueta"));
                }
            }
        }
        if(d.manualYear.isNotEmpty()) {y=d.manualYear;yearSource="manual";}
        if(d.manualKey.isNotEmpty()) {k=d.manualKey;keySource="manual";}
        auto code=js(rbsmart::key(k.toStdString()));
        year.setText(y,false);tonic.setText(code,false);
        if(genreEditorDeck!=selected||genreEditorSerial!=d.serial){genreEditorDeck=selected;genreEditorSerial=d.serial;genreInput.setText(d.manualGenre,false);}
        juce::String name=d.title.isNotEmpty()?d.title:(d.file.existsAsFile()?d.file.getFileNameWithoutExtension():"Busqueda manual / Carga una cancion");
        if(d.artist.isNotEmpty()) name=d.artist+" | "+name;
        trackName.setText(name,juce::dontSendNotification);
        reference.setText(juce::String(neutralDeck[selected]?"MIX":(selected==0?"A":"B"))+" | "+(y.isNotEmpty()?y+" "+yearSource:"Anio ?")
            +" | "+(code.isNotEmpty()?code:"Key ?")+" | "+
            (d.bpm>0?juce::String(d.bpm,0)+" BPM":"BPM ?")+(d.pending?" | analizando":""),juce::dontSendNotification);
        reference.setTooltip("Anio: "+yearSource+" | Key: "+keySource);
        search();
    }
    juce::File resolve(const Hit& h) const
    {
        if(!h.path.empty()&&juce::File::isAbsolutePath(js(h.path)))
        {
            juce::File f(js(h.path));if(f.existsAsFile()) return f;
        }
        auto artist=rbsmart::normal(h.artist),title=rbsmart::normal(h.title);
        if(artist.empty()||title.empty()) return {};
        for(const auto& k:{artist+title,title+artist})
        {
            auto it=libraryIndex.find(k);
            if(it!=libraryIndex.end()&&it->second.existsAsFile()) return it->second;
        }
        return {};
    }
    void recordPlayingTrack(int deck)
    {
        if(deck<0||deck>1)return;
        auto& d=decks[deck];if(!d.file.existsAsFile())return;
        useReferenceCache(d);
        Hit played;
        if(auto it=libraryByPath.find(d.file.getFullPathName().toStdString());it!=libraryByPath.end()&&it->second<libraryTracks.size())played=libraryTracks[it->second];
        played.path=d.file.getFullPathName().toStdString();
        if(played.artist.empty()||played.artist=="Artista sin etiqueta")played.artist=d.artist.toStdString();
        if(played.title.empty())played.title=(d.title.isEmpty()?d.file.getFileNameWithoutExtension():d.title).toStdString();
        if(nextModel.observe(played))
        {
            auto data=nextModel.serialize();
            catalogPool.addJob(std::function<void()>([data=std::move(data)]{
                if(data.size()<2*1024*1024)cache("set-learning.tsv").replaceWithText(js(data));
            }));
        }
    }
    Hit liveReference()
    {
        auto& d=decks[selected];Hit seed;
        if(!d.file.existsAsFile())return seed;
        if(const auto* known=identify(d))seed=*known;
        seed.path=d.file.getFullPathName().toStdString();
        if(seed.artist.empty())seed.artist=d.artist.toStdString();
        if(seed.title.empty())seed.title=(d.title.isEmpty()?d.file.getFileNameWithoutExtension():d.title).toStdString();
        if(!rbsmart::genreCodes(d.genre.toStdString()).empty()){seed.genre=d.genre.toStdString();seed.genreOrigin=d.genreOrigin.toStdString();}
        if(rbsmart::genreCodes(seed.genre).empty())
        {
            // Search enriched exact matches for genre; a chart may lack the tag.
            const auto id=hitId(seed);
            for(const auto& h:searchCatalog())if((h.path==seed.path||hitId(h)==id)&&!rbsmart::genreCodes(h.genre).empty())
            {seed.genre=h.genre;seed.genreOrigin=h.genreOrigin;break;}
        }
        if(rbsmart::genreCodes(seed.genre).empty())
        {seed.genre=rbsmart::genreFromFolder(seed.path);seed.genreOrigin="folder";}
        rbsmart::improveFolderGenre(seed);
        if(d.manualGenre.isEmpty())
        {
            const auto current=rbsmart::genreCodes(seed.genre);const auto guess=genreIndex.estimatedArtistGenre(seed.artist);
            if(!guess.empty()&&(current.empty()||(std::all_of(current.begin(),current.end(),rbsmart::broadGenre)&&rbsmart::relatedGenre(current,{guess}))))
            {seed.genre=guess;seed.genreOrigin="artist";}
        }
        if(d.manualGenre.isNotEmpty()&&rbsmart::isGenreQuery(d.manualGenre.toStdString(),genreIndex)){seed.genre=d.manualGenre.toStdString();seed.genreOrigin="manual";}
        if(rbsmart::hasBpm(d.bpm))seed.bpm=d.bpm;
        auto k=rbsmart::key(tonic.getText().toStdString());if(!k.empty())seed.key=k;
        auto y=rbsmart::knownYear(year.getText().toStdString());if(y>0){seed.year=y;seed.yearKind="reported";}
        return seed;
    }
    void search()
    {
        juce::File oldSelection;
        if(setPlanner.getToggleState()&&list.getSelectedRow()>=0&&static_cast<size_t>(list.getSelectedRow())<resolvedFiles.size())oldSelection=resolvedFiles[static_cast<size_t>(list.getSelectedRow())];
        results.clear();resolvedFiles.clear();nextReasons.clear();nextBlue.clear();
        if(enable.getToggleState())
        {
            const auto& catalog=searchCatalog();
            if(setPlanner.getToggleState())
            {
                if(!verificationFingerprint.empty()){verificationFingerprint.clear();++(*verificationToken);}
                const auto seed=liveReference();
                const auto manual=decks[selected].manualGenre.toStdString();
                const auto text=rbsmart::isGenreQuery(manual,genreIndex)?std::string{}:manual;
                rbsmart::DJOptions opts;opts.text=text;opts.related=alternatives.getToggleState();
                if(targetGenre.getSelectedId()>1)opts.target=targetGenre.getText().toStdString();
                opts.energy=energyChoice.getSelectedId()==2?1:(energyChoice.getSelectedId()==3?-1:0);
                opts.length=sequenceChoice.getSelectedId()==2?3:(sequenceChoice.getSelectedId()==3?5:(sequenceChoice.getSelectedId()==4?10:1));
                opts.profile=rbsmart::djProfileAt(djProfile);
                const auto plan=rbsmart::djPlan(catalog,genreIndex,seed,nextModel,djLearning,opts,[&](const Hit& h){
                    return libraryByPath.find(h.path)!=libraryByPath.end();
                });
                bool reached=rbsmart::genreIntersects(rbsmart::genreCodes(seed.genre),rbsmart::genreCodes(opts.target));
                for(const auto& step:plan.steps)
                {
                    const auto& option=step.choice;const auto& h=catalog[option.index];
                    const juce::File file(js(h.path));if(!file.existsAsFile()){if(opts.length>1)break;continue;}
                    results.push_back(h);resolvedFiles.push_back(file);nextBlue.push_back(step.blue);
                    reached=reached||step.target;
                    auto reason=step.target?juce::String("Destino "+js(opts.target)):
                        (step.cross?juce::String("Puente "+js(h.genre)):
                        (option.fit==rbsmart::NextFit::exact?juce::String("Mismo genero"):
                        (option.fit==rbsmart::NextFit::partial?juce::String("Parcial, mismo genero"):juce::String("Genero por verificar"))));
                    if(opts.length>1)reason="Paso "+juce::String(static_cast<int>(results.size()))+" | "+reason;
                    if(option.estimatedGenre)reason+=" (estimado)";
                    reason+=option.keyMatch?(option.keyExact?" | Key igual":" | Armonia"):" | Falta Key";
                    reason+=option.bpmMatch?" | BPM "+juce::String(option.tempoPercent,1)+"%":" | Falta BPM";
                    if(step.referenceDJ)reason+=" | DJ Learning";
                    if(option.learned>0)reason+=" | Memoria";
                    nextReasons.push_back(reason);
                    if(results.size()>=60)break;
                }
                const auto genre=rbsmart::genreCodes(seed.genre).empty()?juce::String("Genero ?"):js(seed.genre);
                genreInput.setTextToShowWhenEmpty(seed.genreOrigin!="manual"&&!rbsmart::genreCodes(seed.genre).empty()?"Auto: "+genre:juce::String("Auto: genero o artista"),juce::Colours::grey);
                juce::String description;
                if(seed.path.empty())description="Reproduce una pista de referencia";
                else if(libraryTracks.empty())description="Selecciona el disco externo con ANALIZAR CARPETA";
                else if(results.empty()&&catalogBuilding)description="Preparando indice inteligente...";
                else if(results.empty()&&(!rbsmart::hasBpm(seed.bpm)||rbsmart::key(seed.key).empty()))
                    description="Sin coincidencias | completa BPM / Key";
                else if(results.empty())description="Sin coincidencias compatibles | revisa genero o analisis";
                else if(opts.length>1)description="Secuencia "+juce::String(static_cast<int>(results.size()))+"/"+juce::String(static_cast<int>(opts.length))+" | "+genre;
                else description="SIGUIENTE | "+juce::String(static_cast<int>(results.size()))+" sugerencias | "+genre;
                if(!opts.target.empty()&&!seed.path.empty())description+=reached?" | Destino alcanzable":" | Sin ruta al destino";
                if(opts.profile)description+=" | Perfil DJ";
                status.setText(description,juce::dontSendNotification);
                status.setTooltip("Azul = BPM y Key compatibles con referencia actual | Pasos: respecto al anterior | +/-8% | sin repetir recientes | "+description+(opts.profile?" | "+juce::String(opts.profile->name):juce::String{}));

            }
            else if(browseTop.getToggleState())
            {
                std::vector<Hit> all;
                for(const auto& h:catalog)if(matchesSource(h)&&!h.source.empty()&&h.rank>0)all.push_back(h);
                std::stable_sort(all.begin(),all.end(),[](const Hit& a,const Hit& b){
                    if(a.source!=b.source)return a.source<b.source;
                    if(a.market!=b.market)return a.market<b.market;
                    if(a.period!=b.period)return a.period>b.period;
                    if(a.source=="Billboard"&&a.chartYear!=b.chartYear)return a.chartYear>b.chartYear;
                    return a.rank<b.rank;
                });
                if(all.size()>600)all.resize(600);
                results=std::move(all);
                for(const auto& h:results)resolvedFiles.push_back(resolve(h));
                status.setText(results.empty()?"Importa un ranking CSV en Rankings.":juce::String(static_cast<int>(results.size()))+" puestos | Sin filtro de anio/Key",juce::dontSendNotification);
                if(!verificationFingerprint.empty()){verificationFingerprint.clear();++(*verificationToken);}
                list.updateContent();list.deselectAllRows();if(onCount)onCount(static_cast<int>(results.size()));return;
            }
            else
            {
            auto& d=decks[selected];
            const auto currentPath=d.file.getFullPathName().toStdString();
            auto artist=d.artist.toStdString(),title=d.title.toStdString();
            if(auto* h=identify(d)){artist=h->artist;title=h->title;}
            const auto tonicKey=rbsmart::key(tonic.getText().toStdString());
            const int refYear=year.getText().getIntValue();
            const auto tonal=yearOnly.getToggleState()?rbsmart::TonalFilter::any:
                ((harmonic.getToggleState()||wide.getToggleState()||harmonyOnly.getToggleState())?rbsmart::TonalFilter::harmonic:rbsmart::TonalFilter::exact);
            const int tolerance=(keyOnly.getToggleState()||harmonyOnly.getToggleState())?-1:(wide.getToggleState()?2:0);
            const auto allowed=[&](const Hit& h){
                return matchesSource(h)&&(currentPath.empty()||h.path!=currentPath);
            };
            results=rbsmart::recommendByRelease(catalog,refYear,tonicKey,d.bpm,tonal,artist,title,tolerance,allowed);
            for(const auto& h:results)resolvedFiles.push_back(resolve(h));
            if(tonal!=rbsmart::TonalFilter::any&&tonicKey.empty())
                status.setText(d.pending?"Buscando Key...":"Completa Key y pulsa Buscar.",juce::dontSendNotification);
            else if(tolerance>=0&&refYear<1900)
                status.setText("Falta anio de estreno. Activa Internet o escribe el anio.",juce::dontSendNotification);
            else if(results.empty()&&!std::any_of(catalog.begin(),catalog.end(),allowed))
                status.setText("Sin datos de esta fuente. Importa un ranking o selecciona Todas.",juce::dontSendNotification);
            else if(results.empty()) status.setText(libraryScanning?"Indexando biblioteca...":(tolerance>=0?(tonal==rbsmart::TonalFilter::any?"Sin estrenos de ese anio. Internet puede completar fechas.":"Sin estrenos de ese anio/Key. Internet puede completar fechas."):"Sin coincidencias de Key en esta fuente."),juce::dontSendNotification);
            else
            {
                juce::String description=tolerance<0?juce::String("Cualquier anio"):(tolerance>0?juce::String("Estreno +/-2 de ")+juce::String(refYear):juce::String("Estreno ")+juce::String(refYear));
                description+=tonal==rbsmart::TonalFilter::any?" | Cualquier Key":(tonal==rbsmart::TonalFilter::harmonic?" | Armonia":" | Key exacta");
                status.setText(juce::String(static_cast<int>(results.size()))+" sugerencias | "+description,juce::dontSendNotification);
            }
            verifyCandidates(catalog,refYear,tonicKey,tonal,tolerance);
            }
        }
        else {if(!verificationFingerprint.empty()){verificationFingerprint.clear();++(*verificationToken);} status.setText("Asistente desactivado.",juce::dontSendNotification);}
        list.updateContent();list.deselectAllRows();
        if(oldSelection!=juce::File{})for(size_t i=0;i<resolvedFiles.size();++i)if(resolvedFiles[i]==oldSelection){list.selectRow(static_cast<int>(i));break;}
        if(onCount)onCount(static_cast<int>(results.size()));
    }
    int getNumRows() override {return static_cast<int>(results.size());}
    juce::String getTooltipForRow(int row) override
    {
        if(setPlanner.getToggleState()&&row>=0&&static_cast<size_t>(row)<nextReasons.size())return nextReasons[static_cast<size_t>(row)];
        return {};
    }
    // JUCE ListBox starts a native external file drag via the root container.
    juce::var getDragSourceDescription(const juce::SparseSet<int>& rows) override
    {
        if(rows.size()!=1) return {};
        const int row=rows[0];
        if(row<0 || static_cast<size_t>(row)>=resolvedFiles.size()) return {};
        const auto& f=resolvedFiles[static_cast<size_t>(row)];
        if(!f.existsAsFile()) return {};
        return f.getFullPathName();
    }
    void paintListBoxItem(int row,juce::Graphics& g,int w,int h,bool sel) override
    {
        if(row<0||static_cast<size_t>(row)>=results.size())return;
        const auto& hit=results[static_cast<size_t>(row)];
        const bool local=static_cast<size_t>(row)<resolvedFiles.size()&&resolvedFiles[static_cast<size_t>(row)]!=juce::File{};
        const bool blue=setPlanner.getToggleState()&&local&&static_cast<size_t>(row)<nextBlue.size()&&nextBlue[static_cast<size_t>(row)];
        g.fillAll(blue?(sel?juce::Colour(32,78,140):juce::Colour(22,45,79)):(sel?juce::Colour(30,70,89):(row%2?juce::Colour(25,34,47):juce::Colour(19,27,39))));
        g.setColour(blue?juce::Colour(64,150,255):(local?juce::Colour(84,211,224):juce::Colour(79,95,116)));
        g.fillRoundedRectangle(4.0f,9.0f,3.0f,static_cast<float>(h-18),1.5f);
        g.setColour(juce::Colours::white);g.setFont(juce::Font(13.5f,juce::Font::bold));
        g.drawText(js(hit.title),13,3,w-115,21,juce::Justification::centredLeft,true);
        g.setColour(juce::Colour(172,188,205));g.setFont(juce::Font(11.5f));
        g.drawText(js(hit.artist),13,23,w-115,15,juce::Justification::centredLeft,true);
        juce::String detail;
        if(rbsmart::releaseConfidence(hit)>0)
        {
            detail=juce::String(hit.year)+(hit.yearKind=="musicbrainz"?" estreno MB":(hit.yearKind=="release"?" estreno informado":(hit.yearKind=="reported"?" anio declarado":" anio etiqueta")));
        }
        else detail=hit.chartYear>0?juce::String("Estreno ? | Lista ")+juce::String(hit.chartYear):juce::String("Estreno ?");
        if(setPlanner.getToggleState())
        {
            detail=static_cast<size_t>(row)<nextReasons.size()?nextReasons[static_cast<size_t>(row)]:juce::String("Compatible");

        }
        if(!hit.source.empty())
            detail+=" | "+js(hit.source)+(hit.market.empty()?juce::String{}:" "+js(hit.market))+" #"+juce::String(hit.rank);
        else if(hit.rank==999999)detail+=" | LOCAL (sin ranking)";
        else detail+=" | #"+juce::String(hit.rank);
        g.drawText(detail,
                   13,37,w-115,14,juce::Justification::centredLeft,true);
        g.setColour(juce::Colour(114,213,232));g.setFont(juce::Font(14.0f,juce::Font::bold));
        g.drawText((hit.key.empty()?juce::String("Key ?"):js(hit.key))+" | "+(hit.bpm>0?juce::String(hit.bpm,0):"?"),w-100,4,92,22,juce::Justification::centredRight,true);
        g.setColour(local?juce::Colour(114,213,232):juce::Colour(157,171,188));g.setFont(juce::Font(11.0f));
        g.drawText(blue?"AZUL | LOCAL":(local?"EN BIBLIOTECA":"CATALOGO"),w-100,29,92,18,juce::Justification::centredRight,true);
    }
    void loadSelected(int deck)
    {
        int row=list.getSelectedRow();
        if(row<0||static_cast<size_t>(row)>=results.size()) return;
        auto file=resolvedFiles[static_cast<size_t>(row)];
        if(!file.existsAsFile()) {status.setText("No esta en tu biblioteca. Busca el titulo/artist y carga el archivo.",juce::dontSendNotification);return;}
        if(onLoad) onLoad(deck,file);
    }
};


