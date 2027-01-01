#include <QCoreApplication>
#include <QGuiApplication>
#include <QIcon>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickImageProvider>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QThread>
#include <QFile>
#include <QSocketNotifier>
#include <QDir>
#include <cstdio>
#include <signal.h>
#include <fcntl.h>
#include <unistd.h>
#include "backend.h"
#include "theme.h"
#include "translator.h"

static int terminationPipe[2] = {-1, -1};
static void requestTermination(int) {
    const char byte = 1;
    if (terminationPipe[1] >= 0) { const auto ignored = ::write(terminationPipe[1], &byte, 1); (void)ignored; }
}

class PreviewProvider : public QQuickImageProvider {
public:
    explicit PreviewProvider(Backend *backend) : QQuickImageProvider(Image), m_backend(backend) {}
    QImage requestImage(const QString &id, QSize *size, const QSize &) override {
        // "<source id>/<frame number>"; the number only makes each frame a new address.
        auto image = m_backend->sourceImage(id.section('/', 0, 0));
        if (image.isNull()) { image = QImage(640, 360, QImage::Format_RGB32); image.fill(QColor("#12151a")); }
        *size = image.size(); return image;
    }
private:
    Backend *m_backend;
};

static QJsonObject send(const QJsonObject &request) {
    QLocalSocket socket;
    socket.connectToServer(Backend::socketPath());
    if (!socket.waitForConnected(300)) return {};
    socket.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
    socket.waitForBytesWritten(500);
    QByteArray response;
    while (!response.contains('\n') && response.size() < 1024 * 1024) {
        if (!socket.bytesAvailable() && !socket.waitForReadyRead(12000)) break;
        response += socket.readAll();
    }
    return QJsonDocument::fromJson(response.trimmed()).object();
}

static int cli(const QStringList &args) {
    QString command = args.value(1, "status");
    if (command == "--help" || command == "help") {
        puts("Source Roll — separate sources, one take\n\nsourceroll open\nsourceroll status|start|stop|toggle|settings|devices|ensure|recover [--json]\nsourceroll configure --audio SOURCE --directory PATH --microphone-enabled true|false --desktop-enabled true|false [--json]\nsourceroll source add screen|camera [OPTIONS] [--json]\nsourceroll source set ID [OPTIONS] [--json]\nsourceroll source remove ID [--json]\nsourceroll choose-screen [ID] [--json]\nsourceroll check [--json]\nsourceroll skill install\n\nSource options: --name NAME --enabled true|false (--name=NAME for a name starting with --)\n  screens: --target portal|MONITOR --fps 15-120 --quality high|very_high|ultra\n  cameras: --device PATH --mode MODE --encoding original|h264|hevc|hevc-after\n  hevc uses the GPU during recording, hevc-after converts on the GPU when saving.\nSource IDs are listed under videoSources by settings and status.\nconfigure also accepts --camera, --mode, --encoding, --camera-enabled, --screen-enabled,\n--screen-target, --screen-fps and --screen-quality for the first camera and screen.\n\nThe app and bar share one recorder. Closing the window keeps recording.\nRecordings use MKV; original MJPEG/H.264 camera streams are copied without re-encoding.");
        return 0;
    }
    if (command == "skill" && args.value(2) == "install") {
        const QString directory = QDir::homePath() + "/.codex/skills/sourceroll";
        QDir().mkpath(directory);
        QFile source(":/SKILL.md");
        if (!source.open(QIODevice::ReadOnly)) return 1;
        QFile target(directory + "/SKILL.md");
        if (target.exists()) { fputs("Skill already exists; refusing to overwrite.\n", stderr); return 1; }
        if (!target.open(QIODevice::WriteOnly) || target.write(source.readAll()) < 0) return 1;
        puts(qPrintable(target.fileName())); return 0;
    }
    if (command == "check") {
        auto tool = [](const QString &name) { return !QStandardPaths::findExecutable(name).isEmpty(); };
        QJsonObject result;
        bool ready = true;
        for (const QString &name : {QString("ffmpeg"), QString("ffprobe"), QString("pactl"), QString("gpu-screen-recorder")}) {
            const bool available = tool(name); result[name] = available; ready = ready && available;
        }
        result["ok"] = ready;
        puts(QJsonDocument(result).toJson(QJsonDocument::Compact).constData());
        return result["ok"].toBool() ? 0 : 1;
    }
    if (!QStringList{"open", "status", "start", "stop", "toggle", "settings", "devices", "configure", "ensure", "recover", "choose-screen", "source"}.contains(command)) {
        fputs("Unknown command. Run sourceroll --help.\n", stderr); return 1;
    }
    QJsonObject request{{"command", command}};
    if (command == "choose-screen" && args.size() > 2 && !args[2].startsWith("--")) request["id"] = args[2];
    if (command == "source") {
        // source add KIND [OPTIONS] | source set ID [OPTIONS] | source remove ID
        const QString verb = args.value(2), subject = args.value(3);
        if (!QStringList{"add", "set", "remove"}.contains(verb) || subject.isEmpty() || subject.startsWith("--")) {
            fputs("Use: source add screen|camera, source set ID, or source remove ID.\n", stderr); return 1;
        }
        request["command"] = "source-" + verb;
        request[verb == "add" ? "kind" : "id"] = subject;
        QJsonObject settings;
        for (int i = 4; i < args.size(); ++i) {
            if (args[i] == "--json") continue;
            // "--key VALUE", or "--key=VALUE" for a value that itself starts with "--".
            QString key = args[i].mid(2), value;
            const int equals = key.indexOf('=');
            if (equals >= 0) { value = key.mid(equals + 1); key = key.left(equals); }
            if (verb == "remove" || !args[i].startsWith("--") || !QStringList{"name", "enabled", "target", "fps", "quality", "device", "mode", "encoding"}.contains(key)) {
                fputs("Invalid source option.\n", stderr); return 1;
            }
            if (equals < 0) {
                // Another option where the value should be means the value was left out.
                if (i + 1 >= args.size() || args[i + 1].startsWith("--")) { fputs(qPrintable(QString("--%1 needs a value.\n").arg(key)), stderr); return 1; }
                value = args[++i];
            }
            if (key == "enabled") {
                if (value != "true" && value != "false") { fputs("Source switches require true or false.\n", stderr); return 1; }
                settings[key] = value == "true";
            } else if (key == "fps") {
                bool valid = false; const int rate = value.toInt(&valid);
                if (!valid || rate < 15 || rate > 120) { fputs("Frame rate must be between 15 and 120.\n", stderr); return 1; }
                settings[key] = rate;
            } else settings[key] = value;
        }
        request["settings"] = settings;
    }
    if (command == "configure") {
        QJsonObject settings;
        for (int i = 2; i < args.size(); ++i) {
            QString key = args[i].mid(2);
            const QMap<QString,QString> aliases{{"camera-enabled","cameraEnabled"},{"screen-enabled","screenEnabled"},{"microphone-enabled","microphoneEnabled"},{"desktop-enabled","desktopEnabled"},{"screen-target","screenTarget"},{"screen-fps","screenFps"},{"screen-quality","screenQuality"},{"desktop-audio","desktopAudio"}};
            key = aliases.value(key, key);
            if (args[i] == "--json") continue;
            if (!QStringList{"camera", "mode", "audio", "directory", "encoding", "cameraEnabled", "screenEnabled", "microphoneEnabled", "desktopEnabled", "screenTarget", "screenFps", "screenQuality", "desktopAudio"}.contains(key) || i + 1 >= args.size()) {
                fputs("Invalid configuration option.\n", stderr); return 1;
            }
            const QString value = args[++i];
            if (key.endsWith("Enabled")) {
                if (value != "true" && value != "false") { fputs("Source switches require true or false.\n", stderr); return 1; }
                settings[key] = value == "true";
            } else if (key == "screenFps") {
                bool valid = false; const int rate = value.toInt(&valid);
                if (!valid || rate < 15 || rate > 120) { fputs("Frame rate must be between 15 and 120.\n", stderr); return 1; }
                settings[key] = rate;
            } else settings[key] = value;
        }
        request["settings"] = settings;
    }
    auto response = send(request);
    if (response.isEmpty() && (command == "status" || command == "stop")) {
        response = {{"ok", true}, {"running", false}, {"recording", false}, {"state", "idle"}, {"elapsedSeconds", 0}, {"peakDb", -90}, {"error", ""}};
    } else if (response.isEmpty()) {
        QProcess resident;
        resident.setProgram(QCoreApplication::applicationFilePath());
        resident.setArguments({"--background"});
        // A resident must not inherit the CLI's stdout pipe, or bar collectors never finish.
        resident.setStandardInputFile(QProcess::nullDevice());
        resident.setStandardOutputFile(QProcess::nullDevice());
        const QString stateDir = QStandardPaths::writableLocation(QStandardPaths::GenericStateLocation) + "/sourceroll";
        QDir().mkpath(stateDir);
        resident.setStandardErrorFile(stateDir + "/app.log", QIODevice::Append);
        if (!resident.startDetached()) { fputs("Could not start Source Roll.\n", stderr); return 1; }
        for (int i = 0; i < 60 && response.isEmpty(); ++i) { QThread::msleep(100); response = send(request); }
    }
    if (response.isEmpty()) { fputs("Could not reach Source Roll.\n", stderr); return 1; }
    puts(QJsonDocument(response).toJson(QJsonDocument::Compact).constData());
    if (!response["ok"].toBool()) { fputs(qPrintable(response["error"].toString() + '\n'), stderr); return 1; }
    return 0;
}

int main(int argc, char *argv[]) {
    const QString command = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString("open");
    const bool gui = command == "open" || command == "--background" || argc == 1;
    if (!gui) {
        QCoreApplication app(argc, argv);
        app.setApplicationName("sourceroll");
        return cli(app.arguments());
    }
    QGuiApplication app(argc, argv);
    app.setApplicationName("sourceroll"); app.setApplicationVersion("0.6.1");
    app.setDesktopFileName("sourceroll");
    app.setWindowIcon(QIcon::fromTheme("sourceroll"));
    app.setQuitOnLastWindowClosed(false);
    // Deliver termination on Qt's event loop so the recorder can finish its file.
    if (pipe2(terminationPipe, O_NONBLOCK | O_CLOEXEC) != 0) return 1;
    struct sigaction action{};
    action.sa_handler = requestTermination; sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, nullptr); sigaction(SIGTERM, &action, nullptr);
    QSocketNotifier termination(terminationPipe[0], QSocketNotifier::Read);
    if (!send({{"command", "open"}}).isEmpty()) return 0;
    QLockFile lock(Backend::socketPath() + ".lock");
    if (!lock.tryLock(100)) return 0;
    QLocalServer server;
    server.setSocketOptions(QLocalServer::UserAccessOption);
    QLocalServer::removeServer(Backend::socketPath());
    if (!server.listen(Backend::socketPath())) return 1;
    QQuickStyle::setStyle("Material");
    Translator translator; app.installTranslator(&translator);
    Theme theme;
    Backend backend;
    QQmlApplicationEngine engine;
    engine.addImageProvider("preview", new PreviewProvider(&backend));
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("initialVisible", command != "--background");
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    QObject::connect(&server, &QLocalServer::newConnection, &backend, [&] {
        while (auto socket = server.nextPendingConnection()) {
            QObject::connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            QObject::connect(socket, &QLocalSocket::readyRead, &backend, [&, socket] {
                if (socket->bytesAvailable() > 65536) { socket->abort(); return; }
                // Several requests can arrive together, such as a subscription and then a
                // change of source. Take every complete line in order.
                while (socket->canReadLine()) {
                const auto request = QJsonDocument::fromJson(socket->readLine(65536)).object();
                if (request["command"] == "subscribe-preview") {
                    // A viewer shows one source at a time. Naming it, here or in a later
                    // message on the same connection, keeps the others off the wire.
                    socket->setProperty("previewSource", request["source"].toString());
                    if (socket->property("previewSubscribed").toBool()) continue;
                    socket->setProperty("previewSubscribed", true);
                    backend.addPreviewClient();
                    QObject::connect(socket, &QLocalSocket::disconnected, &backend, &Backend::removePreviewClient);
                    QObject::connect(&backend, &Backend::sourceFrame, socket, [&, socket](const QString &source) {
                        // Skip busy clients instead of queuing frames behind a slow shell.
                        if (socket->state() != QLocalSocket::ConnectedState || socket->bytesToWrite() > 0) return;
                        const QString wanted = socket->property("previewSource").toString();
                        if (!wanted.isEmpty() && wanted != source) return;
                        const auto jpeg = backend.sourceJpeg(source);
                        if (jpeg.isEmpty() || jpeg.size() > 750000) return;
                        const QJsonObject event{{"event", "preview"}, {"source", source}, {"jpeg", QString::fromLatin1(jpeg.toBase64())}};
                        socket->write(QJsonDocument(event).toJson(QJsonDocument::Compact) + '\n');
                        socket->flush();
                    });
                    continue;
                }
                if (request["command"] == "subscribe-meter") {
                    if (socket->property("meterSubscribed").toBool()) continue;
                    socket->setProperty("meterSubscribed", true);
                    auto push = [&, socket] {
                        // A paused shell gets the next live reading, never a growing stale queue.
                        if (socket->state() != QLocalSocket::ConnectedState || socket->bytesToWrite() > 2048) return;
                        const QJsonObject event{{"event", "meter"}, {"peakDb", backend.peakDb()}, {"desktopPeakDb", backend.desktopPeakDb()}};
                        socket->write(QJsonDocument(event).toJson(QJsonDocument::Compact) + '\n');
                        socket->flush();
                    };
                    QObject::connect(&backend, &Backend::peakChanged, socket, push);
                    push();
                    continue;
                }
                // Anything else is answered once, and that ends the connection.
                const auto response = backend.handle(request);
                socket->write(QJsonDocument(response).toJson(QJsonDocument::Compact) + '\n');
                socket->flush(); socket->disconnectFromServer();
                return;
                }
            });
        }
    });
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty()) return 1;
    auto window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    QObject::connect(&termination, &QSocketNotifier::activated, &app, [&] {
        termination.setEnabled(false);
        char pending[64];
        while (::read(terminationPipe[0], pending, sizeof(pending)) > 0) {}
        window->setProperty("allowQuit", true);
        backend.shutdown();
        app.quit();
    });
    QObject::connect(&backend, &Backend::openRequested, window, [window] { window->show(); window->raise(); window->requestActivate(); });
    return app.exec();
}
