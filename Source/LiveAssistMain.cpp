#include <juce_audio_utils/juce_audio_utils.h>
#include <array>
#include <map>
#include "LegacyDeckReader.h"
#include "SmartMixPanel.h"
#include "LiveAssistProtocol.h"
#include "MixxxLiveMonitor.h"

class LiveAssistRoot final : public juce::Component,
                             public juce::DragAndDropContainer,
                             public juce::FileDragAndDropTarget,
                             private juce::Timer
{
public:
    LiveAssistRoot()
    {
        for (juce::Component* c : {static_cast<juce::Component*>(&panel),
             static_cast<juce::Component*>(&libraryButton), static_cast<juce::Component*>(&referenceButton),
             static_cast<juce::Component*>(&modeChoice), static_cast<juce::Component*>(&pin),
             static_cast<juce::Component*>(&permissionButton),
             static_cast<juce::Component*>(&connection), static_cast<juce::Component*>(&dropHint)})
            addAndMakeVisible(c);

        modeChoice.addItem("Automatico", 1);
        modeChoice.addItem("Universal", 2);
        modeChoice.addItem("Mixxx Live", 3);
        modeChoice.setSelectedId(1, juce::dontSendNotification);
        modeChoice.onChange = [this] { modeChanged(); };
        libraryButton.setButtonText("ANALIZAR CARPETA");
        libraryButton.setTooltip("Escanea carpeta y subcarpetas, guarda genero, BPM, tonalidad y metadatos.");
        referenceButton.setButtonText("ABRIR REFERENCIA");
        permissionButton.setButtonText("Permiso");
        permissionButton.setTooltip("Autorizar lectura del mezclador mediante Accesibilidad de macOS");
        permissionButton.onClick = [this] {
            if (isMixxx())
            {
                mixxxMonitor.open();
                updateMixxxStatus();
                return;
            }
            rblegacy::requestPermission();
            connection.setText("Autoriza Smart Mix en Accesibilidad", juce::dontSendNotification);
        };
        libraryButton.onClick = [this] { chooseLibrary(); };
        referenceButton.onClick = [this] { chooseReference(); };
        pin.setButtonText("Fijar");
        pin.setColour(juce::ToggleButton::textColourId, juce::Colour(205, 218, 230));
        pin.onClick = [this] {
            if (auto* top = getTopLevelComponent()) top->setAlwaysOnTop(pin.getToggleState());
        };
        for (auto* button : { &libraryButton, &referenceButton, &permissionButton })
        {
            button->setColour(juce::TextButton::buttonColourId, juce::Colour(39, 48, 64));
            button->setColour(juce::TextButton::textColourOffId, juce::Colour(224, 234, 242));
        }
        connection.setFont(juce::Font(12.0f));
        connection.setColour(juce::Label::textColourId, juce::Colour(155, 190, 205));
        dropHint.setText("Suelta una cancion aqui | arrastra una sugerencia al plato",
                         juce::dontSendNotification);
        dropHint.setColour(juce::Label::textColourId, juce::Colour(116, 215, 230));
        dropHint.setFont(juce::Font(12.0f));
        dropHint.setJustificationType(juce::Justification::centred);
        dropHint.setInterceptsMouseClicks(false, false);

        panel.onClose = [] {
            if (auto* app = juce::JUCEApplication::getInstance())
                app->systemRequestedQuit();
        };
        panel.onLoad = [this](int deck, const juce::File& file) {
            if (!isAutomatic() || !connected)
            {
                if (deck == 0)
                {
                    file.revealToUser();
                    connection.setText("Archivo mostrado en Finder", juce::dontSendNotification);
                }
                else
                    useManualReference(file);
                return;
            }
            auto message = juce::var(new juce::DynamicObject());
            auto* object = message.getDynamicObject();
            object->setProperty("type", "load");
            object->setProperty("deck", deck);
            object->setProperty("path", file.getFullPathName());
            sendMessage(message);
            connection.setText("Solicitud enviada a DECK " + juce::String(deck == 0 ? "A" : "B"),
                               juce::dontSendNotification);
        };
        receiverReady = receiver.bindToPort(rbliveassist::smartMixPort, "127.0.0.1");
        modeChanged();
        startTimerHz(20);
        const auto saved=libraryFolderFile();
        if(saved.existsAsFile())
        {
            const auto path=saved.loadFileAsString().trim();
            if(juce::File::isAbsolutePath(path)){juce::File folder(path);if(folder.isDirectory())scanLibrary(folder,false);}
        }
    }

    ~LiveAssistRoot() override
    {
        stopTimer();
        receiver.shutdown();
        scanPool.removeAllJobs(true, 3000);
        legacyPool.removeAllJobs(true, 3000);
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(17, 23, 34));
        g.setColour(dropHover ? juce::Colour(34, 87, 104) : juce::Colour(26, 43, 56));
        g.fillRoundedRectangle(getLocalBounds().removeFromTop(108).removeFromBottom(30).reduced(8, 2).toFloat(), 5.0f);
    }

    void resized() override
    {
        auto area = getLocalBounds();
        auto state = area.removeFromTop(37).reduced(8, 4);
        modeChoice.setBounds(state.removeFromLeft(126));
        pin.setBounds(state.removeFromRight(63));
        state.removeFromLeft(5);
        connection.setBounds(state);
        auto toolbar = area.removeFromTop(40).reduced(8, 4);
        permissionButton.setBounds(toolbar.removeFromRight(78));
        toolbar.removeFromRight(6);
        libraryButton.setBounds(toolbar.removeFromLeft(toolbar.getWidth()/2-4));
        toolbar.removeFromLeft(8);
        referenceButton.setBounds(toolbar);
        dropHint.setBounds(area.removeFromTop(31).reduced(8, 2));
        panel.setBounds(area);
    }

    bool isInterestedInFileDrag(const juce::StringArray& files) override
    {
        for (const auto& path : files)
            if (audioFile(juce::File(path))) return true;
        return false;
    }
    void fileDragEnter(const juce::StringArray&, int, int) override { dropHover = true; repaint(); }
    void fileDragExit(const juce::StringArray&) override { dropHover = false; repaint(); }
    void filesDropped(const juce::StringArray& files, int, int) override
    {
        dropHover = false;
        repaint();
        for (const auto& path : files)
        {
            juce::File f(path);
            if (audioFile(f)) { useManualReference(f); break; }
        }
    }

    bool shouldDropFilesWhenDraggedExternally(const juce::DragAndDropTarget::SourceDetails& details,
                                             juce::StringArray& files, bool& canMoveFiles) override
    {
        const auto path = details.description.toString();
        if (!juce::File::isAbsolutePath(path)) return false;
        juce::File file(path);
        if (!audioFile(file)) return false;
        files.add(file.getFullPathName());
        canMoveFiles = false; // The other program may read the music, never move the original.
        return true;
    }

private:
    SmartMixPanel panel;
    juce::TextButton libraryButton, referenceButton, permissionButton;
    juce::ComboBox modeChoice;
    juce::ToggleButton pin;
    juce::Label connection, dropHint;
    juce::DatagramSocket receiver, sender;
    MixxxLiveMonitor mixxxMonitor;
    bool previousMixxxMode = false;
    juce::ThreadPool scanPool{ 1 }, legacyPool{ 1 };
    std::map<juce::String, juce::File> legacyFiles;
    std::array<juce::String,2> legacyLastNames;
    std::array<bool,2> legacyPlaying{};
    bool legacyPending=false;
    int playbackDeck=-1;juce::uint32 playbackSeen=0;
    std::array<bool,2> connectedPlaying{};
    int legacyTicks=0, legacyActive=-1;
    std::unique_ptr<juce::FileChooser> chooser;
    bool receiverReady = false, connected = false, dropHover = false;
    int helloTicks = 0, lastActiveDeck = -1, folderScanGeneration=0;
    juce::uint32 lastSeen = 0;
    std::array<juce::String, 2> lastTrackSignature;

    bool isAutomatic() const { return modeChoice.getSelectedId() == 1; }
    bool isMixxx() const { return modeChoice.getSelectedId() == 3; }
    static bool audioFile(const juce::File& f)
    {
        const auto ext = f.getFileExtension().toLowerCase();
        return f.existsAsFile() && (ext == ".mp3" || ext == ".wav" || ext == ".aif"
                                || ext == ".aiff" || ext == ".flac" || ext == ".ogg" || ext == ".m4a");
    }

    void modeChanged()
    {
        connected = false; helloTicks = 0; lastActiveDeck = -1;
        lastTrackSignature = {};
        legacyLastNames = {}; legacyPlaying = {}; legacyActive = -1; legacyTicks = 40;
        playbackDeck=-1;playbackSeen=0;connectedPlaying={};
        panel.setDirectLoadAvailable(false);
        if (isMixxx() != previousMixxxMode)
        {
            // Old deck identity is not evidence that Mixxx plays that file.
            panel.clearLegacyDeck(0);
            panel.clearLegacyDeck(1);
            mixxxMonitor.reset();
        }
        previousMixxxMode = isMixxx();
        permissionButton.setButtonText(isMixxx() ? "Reintentar" : "Permiso");
        permissionButton.setTooltip(isMixxx()
            ? "Crear el puerto MIDI virtual si no esta disponible"
            : "Autorizar lectura del mezclador mediante Accesibilidad de macOS");
        dropHint.setText("Suelta una cancion aqui | arrastra una sugerencia al plato",
                         juce::dontSendNotification);
        if (isMixxx())
        {
            mixxxMonitor.open();
            updateMixxxStatus();
        }
        else if (isAutomatic())
        {
            connection.setText(receiverReady ? "Buscando DJ Studio RB..." : "Puerto ocupado | usa Universal",
                               juce::dontSendNotification);
            sendHello();
        }
        else
            connection.setText("Universal | referencia manual", juce::dontSendNotification);
    }

    void useManualReference(const juce::File& file)
    {
        if (!audioFile(file)) return;
        if (isAutomatic())
        {
            modeChoice.setSelectedId(2, juce::dontSendNotification);
            modeChanged();
        }
        panel.setManualReference(file);
        if (!isMixxx())
            connection.setText("Universal | referencia local", juce::dontSendNotification);
    }

    void sendMessage(const juce::var& message)
    {
        if (!receiverReady) return;
        const auto json = juce::JSON::toString(message);
        sender.write("127.0.0.1", rbliveassist::djStudioPort,
                     json.toRawUTF8(), json.getNumBytesAsUTF8());
    }

    void sendHello()
    {
        if (!isAutomatic()) return;
        auto message = juce::var(new juce::DynamicObject());
        message.getDynamicObject()->setProperty("type", "hello");
        message.getDynamicObject()->setProperty("protocol", 1);
        sendMessage(message);
    }

    void noteConnection()
    {
        lastSeen = juce::Time::getMillisecondCounter();
        if (!connected)
        {
            connected = true; helloTicks = 0;
            legacyLastNames={}; legacyActive=-1;
            panel.setDirectLoadAvailable(true);
            connection.setText("Conectado a DJ Studio RB", juce::dontSendNotification);
        }
    }

    void timerCallback() override
    {
        pollMessages();
        if (isMixxx())
        {
            updateMixxxStatus();
            return;
        }
        if (!isAutomatic()) return;
        if (connected && juce::Time::getMillisecondCounter() - lastSeen > 7500u)
        {
            connected = false; lastTrackSignature = {}; lastActiveDeck = -1;playbackDeck=-1;connectedPlaying={};
            panel.setDirectLoadAvailable(false);
            connection.setText("Sin conexion | arrastra una pista", juce::dontSendNotification);
        }
        if (++legacyTicks >= 50)
        {
            legacyTicks=0;
            queryLegacy();
        }
        if (++helloTicks >= (connected ? 50 : 20))
        {
            helloTicks = 0;
            sendHello();
            
        }
    }

    void updateMixxxStatus()
    {
        const auto live = mixxxMonitor.snapshot();
        const auto& state = live.state;
        using Transport = MixxxLiveMonitor::Transport;
        if (live.transport == Transport::none)
        {
            connection.setText(live.midiMessages > 0 ? "Mixxx | MIDI sin trama valida"
                : (!mixxxMonitor.ready() ? "Mixxx | Puerto no disponible" : "Mixxx | Esperando datos"),
                juce::dontSendNotification);
            dropHint.setText(live.logFound ? "Sin latido RB | Activa mapeo V2.3.1"
                : "Sin latido RB | Revisa mapeo y log", juce::dontSendNotification);
            return;
        }
        const auto name = [](const rbmixxx::Deck& deck) -> juce::String {
            return !deck.loaded ? "VACIO" : (deck.playing ? "PLAY" : "PAUSA");
        };
        const auto metrics = [](const rbmixxx::Deck& deck) -> juce::String {
            if (!deck.loaded) return "-- / ?";
            const juce::String bpm = deck.liveBpm10 > 0
                ? juce::String(deck.liveBpm10 / 10.0, 1) : "--";
            return bpm + "/" + juce::String(rbmixxx::camelot(deck.liveKey));
        };
        const auto& a = state.frame.decks[0];
        const auto& b = state.frame.decks[1];
        const juce::String source = live.transport == Transport::log ? "LOG"
            : (live.transport == Transport::cc ? "CC" : "MIDI");
        connection.setText(source + " | A " + name(a) + " B " + name(b), juce::dontSendNotification);
        const juce::String active = state.active >= 0
            ? (state.active == 0 ? "A" : "B") : (a.playing && b.playing ? "A+B" : "--");
        dropHint.setText("AUTO " + active + " | A " + metrics(a) + " | B " + metrics(b)
                         + " | Ref. manual", juce::dontSendNotification);
        // This first phase has no verified track identity from the 2.4.2 API.
        // Do NOT call deckActivated(..., true) or claim confirmed playback of a
        // manual reference; that would teach the recommender incorrect history.
    }

    void queryLegacy()
    {
        if (legacyPending || !isAutomatic()) return;
        if (!rblegacy::permissionGranted())
        {
            if(!connected)connection.setText("Sin puente | pulsa Permiso", juce::dontSendNotification);
            return;
        }
        legacyPending=true;
        juce::Component::SafePointer<LiveAssistRoot> safe(this);
        legacyPool.addJob(std::function<void()>([safe] {
            const auto result=rblegacy::readDJStudio();
            juce::MessageManager::callAsync([safe,result] {
                if (auto* self=safe.getComponent())
                {
                    self->legacyPending=false;
                    if(self->isAutomatic())
                    {
                        if(self->connected)self->applyConnectedPlayback(result);
                        else self->applyLegacy(result);
                    }
                }
            });
        }));
    }
    int actualPlaybackDeck()const
    {
        return playbackDeck>=0&&juce::Time::getMillisecondCounter()-playbackSeen<6000u?playbackDeck:-1;
    }
    void applyConnectedPlayback(const rblegacy::Snapshot& snapshot)
    {
        if(!snapshot.running||!snapshot.readable){playbackDeck=-1;connectedPlaying={};return;}
        int newlyPlaying=-1;
        for(int d=0;d<2;++d)if(snapshot.decks[d].playing&&!connectedPlaying[d])newlyPlaying=d;
        connectedPlaying={snapshot.decks[0].playing,snapshot.decks[1].playing};
        int active=-1;
        if(connectedPlaying[0]!=connectedPlaying[1])active=connectedPlaying[0]?0:1;
        else if(connectedPlaying[0]&&connectedPlaying[1])active=newlyPlaying>=0?newlyPlaying:(playbackDeck>=0?playbackDeck:lastActiveDeck);
        const int previous=playbackDeck;playbackDeck=active;playbackSeen=juce::Time::getMillisecondCounter();
        if(active>=0&&active!=previous)panel.deckActivated(active,true);
        if(active>=0)connection.setText("Conectado | DECK "+juce::String(active==0?"A":"B")+" PLAYING",juce::dontSendNotification);
    }
    void applyLegacy(const rblegacy::Snapshot& snapshot)
    {
        if (!snapshot.running)
        {
            connection.setText("Abre DJ Studio RB", juce::dontSendNotification);
            legacyLastNames={}; legacyPlaying={}; legacyActive=-1; return;
        }
        if (!snapshot.readable)
        {
            connection.setText("No se pudo leer los platos", juce::dontSendNotification);
            return;
        }
        if (legacyFiles.empty())
        {
            connection.setText("Pantalla | ANALIZAR CARPETA", juce::dontSendNotification);
            return;
        }
        int changed=-1, newPlaying=-1;
        std::array<bool,2> found{};
        for (int d=0;d<2;++d)
        {
            auto& view=snapshot.decks[d];
            if (view.playing && !legacyPlaying[d]) newPlaying=d;
            legacyPlaying[d]=view.playing;
            const auto name=view.filename.toLowerCase();
            const auto it=legacyFiles.find(name);
            found[d]=it!=legacyFiles.end() && it->second.existsAsFile();
            if (!found[d])
            {
                if (legacyLastNames[d].isNotEmpty()) panel.clearLegacyDeck(d);
                legacyLastNames[d].clear();
                continue;
            }
            if (legacyLastNames[d]!=name)
            {
                legacyLastNames[d]=name;
                panel.trackLoadedFromFile(d,it->second,0.0);
                changed=d;
            }
        }
        int active=legacyActive;
        if (legacyPlaying[0] != legacyPlaying[1]) active=legacyPlaying[0]?0:1;
        else if (newPlaying>=0) active=newPlaying;
        else if (active<0 || !found[active] || (!legacyPlaying[0] && !legacyPlaying[1]))
            active=changed>=0?changed:(found[0]?0:(found[1]?1:-1));
        if (active>=0 && found[active])
        {
            // A new track in the other deck must not steal the playing reference.
            if (changed>=0 || legacyActive!=active || newPlaying>=0) panel.deckActivated(active,legacyPlaying[active]);
            legacyActive=active;
            connection.setText("Pantalla | DECK "+juce::String(active==0?"A":"B")
                +(legacyPlaying[active]?" PLAYING":" cargado"), juce::dontSendNotification);
        }
        else
        {
            legacyActive=-1;
            connection.setText("Pista no localizada | revisa biblioteca", juce::dontSendNotification);
        }
    }
    void pollMessages()
    {
        if (!receiverReady) return;
        for (int attempt = 0; attempt < 32; ++attempt)
        {
            char buffer[32768]{};
            juce::String senderAddress;
            int senderPort = 0;
            const int bytes = receiver.read(buffer, static_cast<int>(sizeof(buffer)) - 1,
                                            false, senderAddress, senderPort);
            if (bytes <= 0) break;
            if (senderAddress != "127.0.0.1" || !isAutomatic()) continue;
            const auto message = juce::JSON::parse(juce::String::fromUTF8(buffer, bytes));
            const auto type = message.getProperty("type", {}).toString();
            if (type == "helloAck")
                noteConnection();
            else if (type == "track")
            {
                const int deck = juce::jlimit(0, 1, static_cast<int>(message.getProperty("deck", 0)));
                const juce::File file(message.getProperty("path", {}).toString());
                const double bpm = message.getProperty("bpm", 0.0);
                if (audioFile(file))
                {
                    noteConnection();
                    // Periodic legacy snapshots must not restart analysis for unchanged tracks.
                    const auto fingerprint = juce::JSON::toString(message);
                    if (lastTrackSignature[static_cast<size_t>(deck)] == fingerprint) continue;
                    lastTrackSignature[static_cast<size_t>(deck)] = fingerprint;
                    lastActiveDeck = -1;
                    juce::StringPairArray metadata;
                    metadata.set("artist", message.getProperty("artist", {}).toString());
                    metadata.set("title", message.getProperty("title", {}).toString());
                    metadata.set("date", message.getProperty("date", {}).toString());
                    metadata.set("initialkey", message.getProperty("initialkey", {}).toString());
                    metadata.set("genre", message.getProperty("genre", {}).toString());
                    panel.trackLoadedFromFile(deck, file, bpm, metadata);
                    if(actualPlaybackDeck()>=0)panel.deckActivated(actualPlaybackDeck(),true);
                    connection.setText("Conectado | DECK " + juce::String(deck == 0 ? "A" : "B"),
                                       juce::dontSendNotification);
                }
            }
            else if (type == "active" && connected)
            {
                noteConnection();
                const int reportedDeck = juce::jlimit(0, 1, static_cast<int>(message.getProperty("deck", 0)));
                const int deck=actualPlaybackDeck()>=0?actualPlaybackDeck():reportedDeck;
                if (lastActiveDeck != deck)
                {
                    lastActiveDeck = deck;
                    panel.deckActivated(deck,actualPlaybackDeck()>=0);
                }
            }
        }
    }

    static juce::File libraryFolderFile()
    {
        auto dir=juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("RBSmartMix");
        dir.createDirectory();return dir.getChildFile("library-folder.txt");
    }
    void chooseLibrary()
    {
        chooser = std::make_unique<juce::FileChooser>(
            "Selecciona la carpeta de musica",
            juce::File::getSpecialLocation(juce::File::userMusicDirectory));
        juce::Component::SafePointer<LiveAssistRoot> safe(this);
        chooser->launchAsync(juce::FileBrowserComponent::openMode |
            juce::FileBrowserComponent::canSelectDirectories,
            [safe](const juce::FileChooser& fileChooser) {
                const auto folder = fileChooser.getResult();
                if (auto* self = safe.getComponent())
                    if (folder.isDirectory()) {libraryFolderFile().replaceWithText(folder.getFullPathName());self->scanLibrary(folder,true);}
            });
    }

    void scanLibrary(const juce::File& folder,bool estimate)
    {
        const int generation=++folderScanGeneration;
        libraryButton.setEnabled(false);libraryButton.setButtonText("Buscando archivos...");
        connection.setText("Indexando biblioteca...", juce::dontSendNotification);
        juce::Component::SafePointer<LiveAssistRoot> safe(this);
        scanPool.addJob(std::function<void()>([safe,folder,estimate,generation] {
            juce::Array<juce::File> allFiles, audioFiles;
            folder.findChildFiles(allFiles, juce::File::findFiles, true);
            for (const auto& file : allFiles)
                if (audioFile(file)) audioFiles.add(file);
            std::map<juce::String,juce::File> names;
            for(const auto& f:audioFiles)
            {
                const auto name=f.getFileName().toLowerCase();
                auto inserted=names.emplace(name,f);
                if(!inserted.second&&inserted.first->second!=f)inserted.first->second=juce::File{};
            }
            juce::MessageManager::callAsync([safe,audioFiles,estimate,generation,names=std::move(names)]()mutable {
                if (auto* self = safe.getComponent())
                {
                    if(self->folderScanGeneration!=generation)return;
                    self->libraryButton.setEnabled(true);self->libraryButton.setButtonText("ANALIZAR CARPETA");
                    self->panel.setLibrary(audioFiles,estimate);
                    self->legacyFiles=std::move(names);
                    self->legacyLastNames={}; self->legacyTicks=50;
                    self->connection.setText("Biblioteca lista | "
                        + juce::String(audioFiles.size()) + " canciones", juce::dontSendNotification);
                }
            });
        }));
    }

    void chooseReference()
    {
        chooser = std::make_unique<juce::FileChooser>(
            "Selecciona una cancion de referencia",
            juce::File::getSpecialLocation(juce::File::userMusicDirectory),
            "*.mp3;*.wav;*.aif;*.aiff;*.flac;*.ogg;*.m4a");
        juce::Component::SafePointer<LiveAssistRoot> safe(this);
        chooser->launchAsync(juce::FileBrowserComponent::openMode |
            juce::FileBrowserComponent::canSelectFiles,
            [safe](const juce::FileChooser& fileChooser) {
                if (auto* self = safe.getComponent()) self->useManualReference(fileChooser.getResult());
            });
    }
};

class LiveAssistApplication final : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override { return "RB Smart Mix Universal"; }
    const juce::String getApplicationVersion() override { return "2.3.1-mixxx-preview"; }
    void initialise(const juce::String&) override { window.reset(new MainWindow()); }
    void shutdown() override { window = nullptr; }

private:
    class MainWindow final : public juce::DocumentWindow
    {
    public:
        MainWindow()
            : juce::DocumentWindow("RB Smart Mix Universal", juce::Colour(17, 23, 34),
                                   juce::DocumentWindow::allButtons)
        {
            setUsingNativeTitleBar(true);
            setContentOwned(new LiveAssistRoot(), true);
            setResizable(true, true);
            setResizeLimits(440, 670, 760, 1100);
            centreWithSize(520, 840);
            setVisible(true);
        }
        void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }
    };
    std::unique_ptr<MainWindow> window;
};
START_JUCE_APPLICATION(LiveAssistApplication)

