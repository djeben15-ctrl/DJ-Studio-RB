#include <juce_audio_utils/juce_audio_utils.h>
#include <array>
#include "SmartMixPanel.h"
#include "LiveAssistProtocol.h"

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
             static_cast<juce::Component*>(&connection), static_cast<juce::Component*>(&dropHint)})
            addAndMakeVisible(c);

        modeChoice.addItem("Automático", 1);
        modeChoice.addItem("Universal", 2);
        modeChoice.setSelectedId(1, juce::dontSendNotification);
        modeChoice.onChange = [this] { modeChanged(); };
        libraryButton.setButtonText("BIBLIOTECA");
        referenceButton.setButtonText("ABRIR REFERENCIA");
        libraryButton.onClick = [this] { chooseLibrary(); };
        referenceButton.onClick = [this] { chooseReference(); };
        pin.setButtonText("Fijar");
        pin.setColour(juce::ToggleButton::textColourId, juce::Colour(205, 218, 230));
        pin.onClick = [this] {
            if (auto* top = getTopLevelComponent()) top->setAlwaysOnTop(pin.getToggleState());
        };
        for (auto* button : { &libraryButton, &referenceButton })
        {
            button->setColour(juce::TextButton::buttonColourId, juce::Colour(39, 48, 64));
            button->setColour(juce::TextButton::textColourOffId, juce::Colour(224, 234, 242));
        }
        connection.setFont(juce::Font(12.0f));
        connection.setColour(juce::Label::textColourId, juce::Colour(155, 190, 205));
        dropHint.setText("Suelta una canción aquí · arrastra una sugerencia al plato",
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
    }

    ~LiveAssistRoot() override
    {
        stopTimer();
        receiver.shutdown();
        scanPool.removeAllJobs(true, 3000);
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
    juce::TextButton libraryButton, referenceButton;
    juce::ComboBox modeChoice;
    juce::ToggleButton pin;
    juce::Label connection, dropHint;
    juce::DatagramSocket receiver, sender;
    juce::ThreadPool scanPool{ 1 };
    std::unique_ptr<juce::FileChooser> chooser;
    bool receiverReady = false, connected = false, dropHover = false;
    int helloTicks = 0, lastActiveDeck = -1;
    juce::uint32 lastSeen = 0;
    std::array<juce::String, 2> lastTrackSignature;

    bool isAutomatic() const { return modeChoice.getSelectedId() == 1; }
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
        panel.setDirectLoadAvailable(false);
        if (isAutomatic())
        {
            connection.setText(receiverReady ? "Buscando DJ Studio RB…" : "Puerto ocupado · usa Universal",
                               juce::dontSendNotification);
            sendHello();
        }
        else
            connection.setText("Universal · referencia manual", juce::dontSendNotification);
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
        connection.setText("Universal · referencia local", juce::dontSendNotification);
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
            panel.setDirectLoadAvailable(true);
            connection.setText("Conectado a DJ Studio RB", juce::dontSendNotification);
        }
    }

    void timerCallback() override
    {
        pollMessages();
        if (!isAutomatic()) return;
        if (connected && juce::Time::getMillisecondCounter() - lastSeen > 7500u)
        {
            connected = false; lastTrackSignature = {}; lastActiveDeck = -1;
            panel.setDirectLoadAvailable(false);
            connection.setText("Sin conexión · arrastra una pista", juce::dontSendNotification);
        }
        if (++helloTicks >= (connected ? 50 : 20))
        {
            helloTicks = 0;
            sendHello();
            if (!connected && receiverReady)
                connection.setText("Sin conexión · usa Universal", juce::dontSendNotification);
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
                    panel.trackLoadedFromFile(deck, file, bpm, metadata);
                    connection.setText("Conectado · DECK " + juce::String(deck == 0 ? "A" : "B"),
                                       juce::dontSendNotification);
                }
            }
            else if (type == "active" && connected)
            {
                noteConnection();
                const int deck = juce::jlimit(0, 1, static_cast<int>(message.getProperty("deck", 0)));
                if (lastActiveDeck != deck)
                {
                    lastActiveDeck = deck;
                    panel.deckActivated(deck);
                }
            }
        }
    }

    void chooseLibrary()
    {
        chooser = std::make_unique<juce::FileChooser>(
            "Selecciona la carpeta de música",
            juce::File::getSpecialLocation(juce::File::userMusicDirectory));
        juce::Component::SafePointer<LiveAssistRoot> safe(this);
        chooser->launchAsync(juce::FileBrowserComponent::openMode |
            juce::FileBrowserComponent::canSelectDirectories,
            [safe](const juce::FileChooser& fileChooser) {
                const auto folder = fileChooser.getResult();
                if (auto* self = safe.getComponent())
                    if (folder.isDirectory()) self->scanLibrary(folder);
            });
    }

    void scanLibrary(const juce::File& folder)
    {
        connection.setText("Indexando biblioteca…", juce::dontSendNotification);
        juce::Component::SafePointer<LiveAssistRoot> safe(this);
        scanPool.addJob(std::function<void()>([safe, folder] {
            juce::Array<juce::File> allFiles, audioFiles;
            folder.findChildFiles(allFiles, juce::File::findFiles, true);
            for (const auto& file : allFiles)
                if (audioFile(file)) audioFiles.add(file);
            juce::MessageManager::callAsync([safe, audioFiles] {
                if (auto* self = safe.getComponent())
                {
                    self->panel.setLibrary(audioFiles);
                    self->connection.setText("Biblioteca lista · "
                        + juce::String(audioFiles.size()) + " canciones", juce::dontSendNotification);
                }
            });
        }));
    }

    void chooseReference()
    {
        chooser = std::make_unique<juce::FileChooser>(
            "Selecciona una canción de referencia",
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
    const juce::String getApplicationVersion() override { return "1.0.0"; }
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
