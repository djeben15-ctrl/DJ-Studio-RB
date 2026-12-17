#include <juce_audio_utils/juce_audio_utils.h>
#include "SmartMixPanel.h"
#include "LiveAssistProtocol.h"

class LiveAssistRoot final : public juce::Component, private juce::Timer
{
public:
    LiveAssistRoot()
    {
        addAndMakeVisible(panel);
        addAndMakeVisible(libraryButton);
        addAndMakeVisible(referenceButton);
        addAndMakeVisible(connection);

        libraryButton.setButtonText("BIBLIOTECA");
        referenceButton.setButtonText("ABRIR REFERENCIA");
        libraryButton.onClick = [this] { chooseLibrary(); };
        referenceButton.onClick = [this] { chooseReference(); };
        for (auto* button : { &libraryButton, &referenceButton })
        {
            button->setColour(juce::TextButton::buttonColourId, juce::Colour(39, 48, 64));
            button->setColour(juce::TextButton::textColourOffId, juce::Colour(224, 234, 242));
        }

        connection.setText("Esperando conexión con DJ Studio RB…", juce::dontSendNotification);
        connection.setFont(juce::Font(11.5f));
        connection.setColour(juce::Label::textColourId, juce::Colour(155, 190, 205));

        panel.onClose = [] {
            if (auto* app = juce::JUCEApplication::getInstance())
                app->systemRequestedQuit();
        };
        panel.onLoad = [this](int deck, const juce::File& file) {
            if (!connected)
            {
                connection.setText("Abre DJ Studio RB para enviar canciones a los platos.", juce::dontSendNotification);
                return;
            }
            auto message = juce::var(new juce::DynamicObject());
            auto* object = message.getDynamicObject();
            object->setProperty("type", "load");
            object->setProperty("deck", deck);
            object->setProperty("path", file.getFullPathName());
            sendMessage(message);
            connection.setText("Enviando a DECK " + juce::String(deck == 0 ? "A" : "B") + "…",
                               juce::dontSendNotification);
        };

        receiverReady = receiver.bindToPort(rbliveassist::smartMixPort, "127.0.0.1");
        startTimerHz(20);
        sendHello();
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
    }

    void resized() override
    {
        auto area = getLocalBounds();
        auto toolbar = area.removeFromTop(42).reduced(8, 5);
        libraryButton.setBounds(toolbar.removeFromLeft(112));
        toolbar.removeFromLeft(6);
        referenceButton.setBounds(toolbar.removeFromLeft(148));
        toolbar.removeFromLeft(8);
        connection.setBounds(toolbar);
        panel.setBounds(area);
    }

private:
    SmartMixPanel panel;
    juce::TextButton libraryButton, referenceButton;
    juce::Label connection;
    juce::DatagramSocket receiver, sender;
    juce::ThreadPool scanPool{ 1 };
    std::unique_ptr<juce::FileChooser> chooser;
    bool receiverReady = false;
    bool connected = false;
    int helloTicks = 0;

    void sendMessage(const juce::var& message)
    {
        if (!receiverReady)
            return;
        const auto json = juce::JSON::toString(message);
        sender.write("127.0.0.1", rbliveassist::djStudioPort,
                     json.toRawUTF8(), json.getNumBytesAsUTF8());
    }

    void sendHello()
    {
        auto message = juce::var(new juce::DynamicObject());
        message.getDynamicObject()->setProperty("type", "hello");
        message.getDynamicObject()->setProperty("protocol", 1);
        sendMessage(message);
    }

    void timerCallback() override
    {
        pollMessages();
        if (!connected && ++helloTicks >= 20)
        {
            helloTicks = 0;
            sendHello();
        }
    }

    void pollMessages()
    {
        if (!receiverReady)
            return;

        for (int attempt = 0; attempt < 32; ++attempt)
        {
            char buffer[32768]{};
            juce::String senderAddress;
            int senderPort = 0;
            const int bytes = receiver.read(buffer, static_cast<int>(sizeof(buffer)) - 1,
                                            false, senderAddress, senderPort);
            if (bytes <= 0)
                break;
            if (senderAddress != "127.0.0.1")
                continue;

            const auto message = juce::JSON::parse(juce::String::fromUTF8(buffer, bytes));
            const auto type = message.getProperty("type", {}).toString();

            if (type == "helloAck")
            {
                connected = true;
                connection.setText("Conectado a DJ Studio RB", juce::dontSendNotification);
            }
            else if (type == "track")
            {
                const int deck = juce::jlimit(0, 1, static_cast<int>(message.getProperty("deck", 0)));
                const juce::File file(message.getProperty("path", {}).toString());
                const double bpm = message.getProperty("bpm", 0.0);
                if (file.existsAsFile())
                {
                    connected = true;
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
            else if (type == "active")
            {
                const int deck = juce::jlimit(0, 1, static_cast<int>(message.getProperty("deck", 0)));
                panel.deckActivated(deck);
            }
        }
    }

    void chooseLibrary()
    {
        chooser = std::make_unique<juce::FileChooser>(
            "Selecciona la carpeta de música",
            juce::File::getSpecialLocation(juce::File::userMusicDirectory));
        juce::Component::SafePointer<LiveAssistRoot> safe(this);
        chooser->launchAsync(
            juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
            [safe](const juce::FileChooser& fileChooser) {
                const auto folder = fileChooser.getResult();
                if (auto* self = safe.getComponent())
                    if (folder.isDirectory())
                        self->scanLibrary(folder);
            });
    }

    void scanLibrary(const juce::File& folder)
    {
        connection.setText("Analizando biblioteca…", juce::dontSendNotification);
        juce::Component::SafePointer<LiveAssistRoot> safe(this);
        scanPool.addJob(std::function<void()>([safe, folder] {
            juce::Array<juce::File> allFiles, audioFiles;
            folder.findChildFiles(allFiles, juce::File::findFiles, true);
            for (const auto& file : allFiles)
            {
                const auto ext = file.getFileExtension().toLowerCase();
                if (ext == ".mp3" || ext == ".wav" || ext == ".aif" || ext == ".aiff"
                    || ext == ".flac" || ext == ".ogg" || ext == ".m4a")
                    audioFiles.add(file);
            }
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
        chooser->launchAsync(
            juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
            [safe](const juce::FileChooser& fileChooser) {
                const auto file = fileChooser.getResult();
                if (auto* self = safe.getComponent())
                    if (file.existsAsFile())
                    {
                        self->panel.trackLoadedFromFile(0, file, 0.0);
                        self->connection.setText("Referencia local · " + file.getFileName(),
                                                 juce::dontSendNotification);
                    }
            });
    }

public:
    void openLibraryChooser() { chooseLibrary(); }
    void openReferenceChooser() { chooseReference(); }
};

class LiveAssistApplication final : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override { return "RB Smart Mix"; }
    const juce::String getApplicationVersion() override { return "1.0.0"; }

    void initialise(const juce::String&) override { window.reset(new MainWindow()); }
    void shutdown() override { window = nullptr; }

private:
    class MainWindow final : public juce::DocumentWindow
    {
    public:
        MainWindow()
            : juce::DocumentWindow("RB Smart Mix", juce::Colour(17, 23, 34),
                                   juce::DocumentWindow::allButtons)
        {
            setUsingNativeTitleBar(true);
            setContentOwned(new LiveAssistRoot(), true);
            setResizable(true, true);
            setResizeLimits(440, 620, 760, 1100);
            centreWithSize(520, 790);
            setVisible(true);
        }

        void closeButtonPressed() override
        {
            juce::JUCEApplication::getInstance()->systemRequestedQuit();
        }
    };

    std::unique_ptr<MainWindow> window;
};

START_JUCE_APPLICATION(LiveAssistApplication)
