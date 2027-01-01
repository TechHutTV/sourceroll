#include <QtTest>
#include <QTemporaryDir>
#include <QFile>
#include <QSaveFile>
#include <QScopeGuard>
#include <QBuffer>
#include <QClipboard>
#include <QQmlComponent>
#include <QJsonDocument>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickImageProvider>
#include <QQuickWindow>
#include <QQuickItem>
#include <QQuickStyle>
#include <QDir>
#include <QUrl>
#include <sys/stat.h>
#include "backend.h"
#include "camerafeed.h"
#include "message.h"
#include "screenfeed.h"
#include "session.h"
#include "sources.h"
#include "theme.h"
#include "translator.h"

// Stands in for the recorder behind the real window: the same properties and
// calls, a list of sources that can be edited, and every preview "live".
class DemoBackend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList cameras READ cameras CONSTANT)
    Q_PROPERTY(QVariantList microphones READ microphones CONSTANT)
    Q_PROPERTY(QVariantList screens READ screens CONSTANT)
    Q_PROPERTY(QVariantList desktopSources READ desktopSources CONSTANT)
    Q_PROPERTY(double desktopPeakDb READ desktopPeakDb CONSTANT)
    Q_PROPERTY(QVariantMap settings READ settings NOTIFY settingsChanged)
    Q_PROPERTY(QVariantMap status READ status NOTIFY statusChanged)
    Q_PROPERTY(double peakDb READ peakDb CONSTANT)
    Q_PROPERTY(int sourceLimit READ sourceLimit CONSTANT)
public:
    QVariantList cameras() const {
        return {QVariantMap{{"id", "demo"}, {"label", "Studio Camera"}, {"modes", QVariantList{QVariantMap{{"id", "1080"}, {"label", "1920 × 1080 · 30 fps · MJPEG"}}}}},
            QVariantMap{{"id", "overhead"}, {"label", "Overhead Camera"}, {"modes", QVariantList{QVariantMap{{"id", "720"}, {"label", "1280 × 720 · 60 fps · MJPEG"}}, QVariantMap{{"id", "480"}, {"label", "640 × 480 · 30 fps · YUYV422"}}}}},
            QVariantMap{{"id", "refused"}, {"label", "Busy Camera"}, {"modes", QVariantList{}}}};
    }
    QVariantList microphones() const { return {QVariantMap{{"id", "mic"}, {"label", "Studio Microphone"}}}; }
    QVariantList screens() const { return {QVariantMap{{"id", "portal"}, {"label", "Screen/window picker"}}, QVariantMap{{"id", "DP-3"}, {"label", "DP-3 · Direct monitor capture"}}}; }
    QVariantList desktopSources() const { return {QVariantMap{{"id", "desktop"}, {"label", "Desktop audio"}}}; }
    double desktopPeakDb() const { return -28; }
    int sourceLimit() const { return Sources::maximum; }
    QVariantMap settings() const { return {{"audio", "mic"}, {"directory", "/Videos/Sourceroll"}, {"microphoneEnabled", true}, {"desktopEnabled", false}, {"monitorLayout", monitorLayout}, {"videoSources", sources}}; }
    QVariantMap status() const {
        QVariantList video;
        for (const auto &value : sources) {
            const auto source = value.toMap(); const bool on = source["enabled"].toBool();
            video.append(QVariantMap{{"id", source["id"]}, {"kind", source["kind"]}, {"name", source["name"]}, {"enabled", on}, {"previewState", on ? "live" : "inactive"},
                {"previewError", source["id"] == "camera" ? previewError : QString()}, {"selected", true}, {"selecting", false}, {"recording", recording && on}});
        }
        return {{"state", recording ? "recording" : "preview"}, {"recording", recording}, {"preview", true}, {"videoSources", video}, {"screenSelecting", selecting}, {"elapsedSeconds", 83}, {"bytes", 155000000}, {"peakDb", -18}, {"error", error}, {"warning", warning}, {"displayWarning", displayWarning}, {"output", "/Videos/Sourceroll/take-demo"}};
    }
    double peakDb() const { return -18; }
    QVariantMap source(const QString &id) const { for (const auto &value : sources) if (value.toMap()["id"] == id) return value.toMap(); return {}; }
    Q_INVOKABLE int frame(const QString &) const { return 1; }
    Q_INVOKABLE void setWindowVisible(bool) {}
    Q_INVOKABLE void toggle() { recording = !recording; emit statusChanged(); }
    Q_INVOKABLE void stop() { recording = false; emit statusChanged(); }
    Q_INVOKABLE void openFolder() {}
    Q_INVOKABLE void copyText(const QString &text) { copied = text; }
    Q_INVOKABLE void refreshDevices() {}
    Q_INVOKABLE void rescanCameras() { ++rescans; }
    Q_INVOKABLE bool recoverSession() { return true; }
    Q_INVOKABLE bool chooseScreen(const QString &id = {}) { chosen << id; emit screenChoiceRequested(); return true; }
    Q_INVOKABLE void shutdown() {}
    Q_INVOKABLE bool setSetting(const QString &key, const QVariant &value) { if (key == "monitorLayout") { monitorLayout = value.toString(); emit settingsChanged(); } return true; }
    Q_INVOKABLE QString addSource(const QString &kind) {
        const QString id = Sources::newId(QJsonArray::fromVariantList(sources), kind);
        if (kind == "screen") sources.append(QVariantMap{{"id", id}, {"kind", kind}, {"name", ""}, {"enabled", true}, {"target", "portal"}, {"fps", 60}, {"quality", "very_high"}});
        else sources.append(QVariantMap{{"id", id}, {"kind", kind}, {"name", ""}, {"enabled", true}, {"device", "overhead"}, {"mode", "720"}, {"encoding", "original"}});
        emit settingsChanged(); emit statusChanged(); return id;
    }
    Q_INVOKABLE bool removeSource(const QString &id) {
        for (int i = 0; i < sources.size(); ++i) if (sources[i].toMap()["id"] == id) { sources.removeAt(i); emit settingsChanged(); emit statusChanged(); return true; }
        return false;
    }
    Q_INVOKABLE bool setSourceSetting(const QString &id, const QString &key, const QVariant &value) {
        // A device the recorder turns down, so the list has to fall back to the stored one.
        if (value == "refused") return false;
        for (int i = 0; i < sources.size(); ++i) {
            auto source = sources[i].toMap();
            if (source["id"] != id) continue;
            source[key] = key == "name" ? QVariant(Sources::cleanName(value.toString())) : value;
            if (key == "device") source["mode"] = value == "overhead" ? "720" : "1080";
            sources[i] = source; emit settingsChanged(); emit statusChanged(); return true;
        }
        return false;
    }
    bool recording = false, selecting = false;
    QString warning, displayWarning, monitorLayout, error, previewError, copied;
    QStringList chosen;
    int rescans = 0;
    QVariantList sources{
        QVariantMap{{"id", "screen"}, {"kind", "screen"}, {"name", ""}, {"enabled", true}, {"target", "portal"}, {"fps", 60}, {"quality", "very_high"}},
        QVariantMap{{"id", "camera"}, {"kind", "camera"}, {"name", ""}, {"enabled", true}, {"device", "demo"}, {"mode", "1080"}, {"encoding", "original"}}};
signals:
    void statusChanged();
    void settingsChanged();
    void screenChoiceRequested();
    void sourceFrame(const QString &source, int number);
};

class DemoPreview : public QQuickImageProvider {
public:
    DemoPreview() : QQuickImageProvider(Image) {}
    QImage requestImage(const QString &id, QSize *size, const QSize &) override {
        QImage image(640, 360, QImage::Format_RGB32);
        for (int y = 0; y < 360; ++y) for (int x = 0; x < 640; ++x) {
            const bool circle = (x - 320)*(x - 320)+(y - 180)*(y - 180) < 95*95;
            image.setPixelColor(x,y,id.startsWith("screen") ? ((x / 80 + y / 45) % 2 ? QColor("#343944") : QColor("#20242b")) : circle ? QColor("#ffd60a") : QColor(18+x/18, 24+y/15, 38+x/25));
        }
        *size = image.size(); return image;
    }
};

// The app's own preview provider lives in main.cpp; this serves the same images to the window under test.
class BackendPreview : public QQuickImageProvider {
public:
    explicit BackendPreview(Backend *backend) : QQuickImageProvider(Image), m_backend(backend) {}
    QImage requestImage(const QString &id, QSize *size, const QSize &) override {
        auto image = m_backend->sourceImage(id.section('/', 0, 0));
        if (image.isNull()) { image = QImage(64, 36, QImage::Format_RGB32); image.fill(Qt::black); }
        *size = image.size(); return image;
    }
private:
    Backend *m_backend;
};

class RecorderTests : public QObject {
    Q_OBJECT
private:
    QJsonObject settings() {
        return {{"camera", "/dev/video0"}, {"mode", "1920x1080@30/1:mjpeg"}, {"audio", "studio mic;$(false)"}, {"directory", "/tmp/my clips"}, {"encoding", "original"}};
    }
    QJsonObject camera() {
        return {{"id", "camera"}, {"kind", "camera"}, {"name", ""}, {"enabled", true}, {"device", "/dev/video0"}, {"mode", "1920x1080@30/1:mjpeg"}, {"encoding", "original"}};
    }
    void write(const QString &path, const QByteArray &contents) {
        QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly)); QCOMPARE(file.write(contents), contents.size());
    }
    void createInterruptedTake(const QString &take, const QByteArray &manifest) {
        QVERIFY(QDir().mkdir(take, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QFile file(take + "/session.json");
        QVERIFY(file.open(QIODevice::WriteOnly, QFile::ReadOwner | QFile::WriteOwner));
        QCOMPARE(file.write(manifest), manifest.size());
    }
    // Items made by a Repeater are in the visual tree but not the object tree, so findChild misses them.
    static QQuickItem *visualChild(QQuickItem *root, const QString &name) {
        if (!root) return nullptr;
        if (root->objectName() == name) return root;
        for (const auto child : root->childItems()) if (const auto found = visualChild(child, name)) return found;
        return nullptr;
    }
    bool script(const QString &path, const QByteArray &contents) {
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size() && file.flush()
            && file.setPermissions(QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner);
    }
    // Stands in for FFmpeg on a camera: JPEG frames on stdout, a device timestamp when recording,
    // and "q" to quit. A device named "broken" logs why and exits at once; one named "stubborn" ignores "q".
    QString fakeFfmpeg(const QTemporaryDir &dir) {
        QImage picture(64, 36, QImage::Format_RGB32); picture.fill(QColor("#e68e0d"));
        if (!picture.save(dir.filePath("frame.jpg"), "JPEG")) return {};
        const auto program = dir.filePath("fake-ffmpeg");
        return script(program, QByteArray(R"(#!/usr/bin/python3
import sys,time,threading
args=sys.argv[1:]; recording='matroska' in args; device=args[args.index('-i')+1]
jpeg=open(')") + dir.filePath("frame.jpg").toUtf8() + R"(','rb').read()
if 'broken' in device: sys.exit(sys.stderr.write('[in#0] Cannot open video device\nError opening input files\n') and 4)
if recording: open(args[args.index('matroska')+1],'wb').write(b'video')
def frames():
    first=True
    while True:
        sys.stdout.buffer.write(jpeg); sys.stdout.buffer.flush()
        if recording and first: sys.stderr.write('demuxer -> ist_index:0:0 type:video pkt_pts_time:%f\n' % time.time()); sys.stderr.flush()
        first=False; time.sleep(.05)
threading.Thread(target=frames,daemon=True).start()
for line in sys.stdin:
    if line.strip() == 'q' and 'stubborn' not in device: sys.exit(0)
while True: time.sleep(1)
)") ? program : QString();
    }
    // A recording-only stand-in for GPU Screen Recorder whose captures follow a plan by file name:
    // "delay" seconds before the first frame, and "exitAfter" seconds until it drops out.
    QString scriptedScreenRecorder(const QTemporaryDir &dir, const QJsonObject &plan) {
        const auto fixture = dir.filePath("fixture.mkv"), planFile = dir.filePath("plan.json");
        QProcess encoder;
        encoder.start("ffmpeg", {"-v","error","-f","lavfi","-i","testsrc2=size=64x64:rate=10","-t","0.5","-c:v","libx264",fixture});
        if (!encoder.waitForFinished(5000) || encoder.exitCode()) return {};
        QFile planned(planFile);
        if (!planned.open(QIODevice::WriteOnly) || planned.write(QJsonDocument(plan).toJson()) < 0) return {};
        planned.close();
        const auto program = dir.filePath("scripted-screen-recorder");
        return script(program, QByteArray(R"(#!/usr/bin/python3
import sys,time,pathlib,shutil,signal,json
args=sys.argv[1:]; out=args[args.index('-o')+1]; name=out.split(']')[1].split('|')[0]
plan=json.load(open(')") + planFile.toUtf8() + R"(')).get(name,{})
signal.signal(signal.SIGINT,lambda *a: sys.exit(0))
pathlib.Path(name+'.launched').write_text(str(time.monotonic_ns()//1000))
time.sleep(plan.get('delay',0))
shutil.copyfile(')" + fixture.toUtf8() + R"(',name)
pathlib.Path(out+'.ts').write_text(str(time.monotonic_ns()//1000)+' '+str(time.time_ns()//1000))
if 'exitAfter' in plan:
    time.sleep(plan['exitAfter']); sys.exit(1)
while True: time.sleep(.05)
)") ? program : QString();
    }
    // Stands in for GPU Screen Recorder. As a preview it writes an encoded stream to
    // stdout, after a pause and a restore token when asked for the picker. As a
    // recording it also saves a playable file and its first-frame timestamp.
    QString fakeScreenRecorder(const QTemporaryDir &dir) {
        const auto fixture = dir.filePath("fixture.mkv"), stream = dir.filePath("stream.ts");
        QProcess encoder;
        encoder.start("ffmpeg", {"-v","error","-f","lavfi","-i","testsrc2=size=64x64:rate=10","-t","0.5","-c:v","libx264",fixture});
        if (!encoder.waitForFinished(5000) || encoder.exitCode()) return {};
        encoder.start("ffmpeg", {"-v","error","-f","lavfi","-i","testsrc2=size=320x180:rate=15","-t","2","-c:v","libx264","-preset","ultrafast","-g","15","-f","mpegts",stream});
        if (!encoder.waitForFinished(5000) || encoder.exitCode()) return {};
        const auto program = dir.filePath("fake-gpu-screen-recorder");
        return script(program, QByteArray(R"(#!/usr/bin/python3
import sys,time,pathlib,shutil,signal
args=sys.argv[1:]; out=args[args.index('-o')+1]; target=args[args.index('-w')+1]
signal.signal(signal.SIGINT,lambda *a: sys.exit(0))
stream=open(')") + stream.toUtf8() + R"(','rb').read()
if out == '/dev/stdout':
    if target == 'portal' and not pathlib.Path(args[args.index('-portal-session-token-filepath')+1]).exists():
        time.sleep(.6)
        pathlib.Path(args[args.index('-portal-session-token-filepath')+1]).write_text('token')
    if target == 'BROKEN': sys.exit(3)
else:
    name=out.split(']')[1].split('|')[0]
    if name.startswith('slow'): time.sleep(1.5)
    shutil.copyfile(')" + fixture.toUtf8() + R"(',name)
    pathlib.Path(out+'.ts').write_text(str(time.monotonic_ns()//1000)+' '+str(time.time_ns()//1000))
while True:
    sys.stdout.buffer.write(stream); sys.stdout.buffer.flush()
    time.sleep(1.5)
)") ? program : QString();
    }
private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); } // once, before any window loads
    void recordingTimecodesIncludeMillisecondsAndLongTakes() {
        QCOMPARE(SessionRecorder::recordingTimecode(689.123), "00:11:29.123");
        QCOMPARE(SessionRecorder::recordingTimecode(59.9999), "00:01:00.000");
        QCOMPARE(SessionRecorder::recordingTimecode(90061.007), "25:01:01.007");
        QCOMPARE(SessionRecorder::recordingTimecode(-1), "00:00:00.000");
    }
    void pipewireHealthTracksOnlyRecorderAndHandlesSplitUpdates() {
        CaptureHealth health; health.reset(1234); QSignalSpy failures(&health, &CaptureHealth::failed);
        const QByteArray graph = R"([{"id":10,"type":"PipeWire:Interface:Client","info":{"props":{"application.process.id":1234}}},{"id":20,"type":"PipeWire:Interface:Node","info":{"props":{"client.id":10},"state":"running"}},{"id":30,"type":"PipeWire:Interface:Link","info":{"input-node-id":20,"output-node-id":50,"state":"active"}},{"id":31,"type":"PipeWire:Interface:Link","info":{"input-node-id":99,"output-node-id":50,"state":"error"}}])";
        for (char c : graph) health.ingest(QByteArray(1, c));
        QVERIFY(health.linked()); QCOMPARE(failures.count(), 0);
        // Encoded pictures can remain identical indefinitely. Graph updates,
        // including unrelated failures, must not restart a healthy still desktop.
        health.ingest(R"([{"id":31,"info":{"state":"error"}}][{"id":20,"info":{"state":"running"}}])");
        QCOMPARE(failures.count(), 0);
        health.ingest(R"json([{"id":30,"info":{"state":"error","error":"alloc buffers: Invalid argument (-22)"}}])json");
        QCOMPARE(failures.count(), 1); QVERIFY(failures[0][0].toString().contains("buffers"));
        health.ingest(R"([{"id":30,"info":null}])"); QCOMPARE(failures.count(), 1);
        health.reset(1234); health.ingest(graph); QVERIFY(health.linked());
        health.ingest(R"([{"id":30,"info":null}])"); QCOMPARE(failures.count(), 2);
        health.reset(7777); health.ingest(graph); QVERIFY(!health.linked());
    }
    void omaControlWarningRecognizesLayerSurface() {
        QVERIFY(Backend::omaControlOpen(R"({"DP-3":{"levels":{"3":[{"namespace":"omacontrol"}]}}})"));
        QVERIFY(!Backend::omaControlOpen(R"({"DP-3":{"levels":{"3":[{"namespace":"omarchy-bar"}]}}})"));
        QVERIFY(!Backend::omaControlOpen("invalid"));
        QVERIFY(!Backend::omaControlOpen(QByteArray(1024 * 1024 + 1, 'x')));
    }
    void screenSegmentsShareTrackWithMeasuredGap() {
        QJsonObject manifest{{"sources", QJsonArray{
            QJsonObject{{"id","screen"},{"kind","Video"},{"file","screen.mkv"},{"state","saved"},{"firstMonotonicUs",10000000},{"durationSeconds",3}},
            QJsonObject{{"id","camera"},{"kind","Video"},{"file","camera.mkv"},{"state","saved"},{"firstMonotonicUs",10000000},{"durationSeconds",10}},
            QJsonObject{{"id","screen-002"},{"kind","Video"},{"file","screen-002.mkv"},{"state","saved"},{"firstMonotonicUs",15000000},{"durationSeconds",5}},
            QJsonObject{{"id","screen-003"},{"kind","Video"},{"file","screen-003.partial.mkv"},{"state","incomplete"}}
        }}};
        const auto tracks = SessionRecorder::timeline(manifest, "/tmp/take")["tracks"].toObject()["children"].toArray();
        QCOMPARE(tracks.size(), 2);
        const auto children = tracks[0].toObject()["children"].toArray(); QCOMPARE(children.size(), 3);
        QCOMPARE(children[1].toObject()["OTIO_SCHEMA"].toString(), "Gap.1");
        QCOMPARE(children[1].toObject()["source_range"].toObject()["duration"].toObject()["value"].toDouble(), 120.0);
        QCOMPARE(children[2].toObject()["name"].toString(), "screen-002");
    }
    void screenRecoveryPreservesCameraAndCanBeStopped_data() {
        QTest::addColumn<bool>("stopDuringRetry"); QTest::addColumn<bool>("linkFailure");
        QTest::newRow("resume") << false << false;
        QTest::newRow("user-stop") << true << false;
        QTest::newRow("live-process-link-failure") << false << true;
    }
    void screenRecoveryPreservesCameraAndCanBeStopped() {
        QFETCH(bool, stopDuringRetry); QFETCH(bool, linkFailure);
        QTemporaryDir dir;
        QProcess encoder; const auto fixture = dir.filePath("fixture.mkv");
        encoder.start("ffmpeg", {"-v","error","-f","lavfi","-i","testsrc2=size=64x64:rate=10","-t","0.5","-c:v","libx264",fixture});
        QVERIFY(encoder.waitForFinished(5000)); QCOMPARE(encoder.exitCode(), 0);
        const auto program = dir.filePath("fake-screen");
        write(program, QByteArray("#!/usr/bin/python3\nimport sys,time,pathlib,shutil,signal\nargs=sys.argv[1:]\nout=args[args.index('-o')+1]\nname=out.split(']')[1].split('|')[0]\nshutil.copyfile('") + fixture.toUtf8() + R"(',name)
pathlib.Path(out+'.ts').write_text(str(time.monotonic_ns()//1000)+' '+str(time.time_ns()//1000))
signal.signal(signal.SIGINT,lambda *a: sys.exit(0))
if name == 'screen.partial.mkv':
 time.sleep(1)
 sys.exit(1)
while True: time.sleep(.05)
)");
        QVERIFY(QFile::setPermissions(program,QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
        const auto monitor = dir.filePath("fake-pw-dump");
        if (linkFailure) {
            QFile script(program); QVERIFY(script.open(QIODevice::ReadOnly)); auto code = script.readAll(); script.close();
            code.replace("import sys,time,pathlib,shutil,signal", "import sys,time,pathlib,shutil,signal,os");
            code.replace("if name == 'screen.partial.mkv':", "if False:");
            code.replace("while True:", QByteArray("pathlib.Path('") + dir.filePath("pid").toUtf8() + "').write_text(str(os.getpid())+' '+name)\nwhile True:");
            write(program, code);
            write(monitor, QByteArray("#!/usr/bin/python3\nimport json,time,pathlib,os\np=pathlib.Path('") + dir.filePath("pid").toUtf8() + R"(')
while True:
 try:
  pid,name=p.read_text().split()
  os.kill(int(pid),0)
  break
 except (FileNotFoundError,ProcessLookupError,ValueError): time.sleep(.02)
print(json.dumps([{'id':20,'type':'PipeWire:Interface:Node','info':{'props':{'application.process.id':int(pid)},'state':'running'}},{'id':30,'type':'PipeWire:Interface:Link','info':{'input-node-id':20,'output-node-id':50,'state':'active'}}]),flush=True)
if name == 'screen.partial.mkv':
 time.sleep(.6)
 print(json.dumps([{'id':30,'info':{'state':'error','error':'alloc buffers: Invalid argument (-22)'}}]),flush=True)
while True: time.sleep(.1)
)");
            QVERIFY(QFile::setPermissions(monitor,QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
        }
        SessionRecorder session(nullptr, program, "ffmpeg", linkFailure ? monitor : QString("pw-dump"));
        QSignalSpy starts(&session, &SessionRecorder::cameraStartRequested), stops(&session, &SessionRecorder::cameraStopRequested);
        connect(&session, &SessionRecorder::cameraStartRequested, this, [&](const QString &source, const QString &file) {
            QVERIFY(QFile::copy(fixture, file)); session.cameraTimestamp(source, QDateTime::currentMSecsSinceEpoch()*1000);
        });
        connect(&session, &SessionRecorder::cameraStopRequested, this, [&](const QString &source) { session.cameraFinished(source, 0, {}); });
        QJsonObject selected{{"directory",dir.path()},{"cameraEnabled",true},{"screenEnabled",true},
            {"microphoneEnabled",false},{"desktopEnabled",false},{"screenTarget",linkFailure ? "portal" : "DP-3"}};
        QVERIFY(session.start(selected));
        QTRY_COMPARE_WITH_TIMEOUT(session.status()["screenRecoveryAttempts"].toInt(),1,5000);
        QCOMPARE(starts.count(), 1); QCOMPARE(stops.count(), 0);
        QVERIFY(session.status()["warning"].toString().contains("Reconnecting"));
        const auto event = session.status()["session"].toMap()["screenInterruptions"].toList().first().toMap();
        const auto timecode = event["recordingTimecode"].toString();
        QVERIFY(!timecode.isEmpty()); QVERIFY(event["recordingOffsetSeconds"].toDouble() > 0);
        QVERIFY(QDateTime::fromString(event["detectedAtUtc"].toString(), Qt::ISODateWithMs).isValid());
        QVERIFY(session.status()["warning"].toString().contains(timecode));
        if (!stopDuringRetry) {
            QTRY_COMPARE_WITH_TIMEOUT(session.status()["screenHealth"].toString(),"live",5000);
            QCOMPARE(session.status()["sources"].toList().size(), 3);
        }
        session.stop(); QTRY_VERIFY_WITH_TIMEOUT(!session.busy(),5000);
        QCOMPARE(starts.count(), 1); QCOMPARE(stops.count(), 1);
        QCOMPARE(session.status()["state"].toString(), "saved");
        QVERIFY(QFileInfo::exists(session.status()["output"].toString()+"/screen.mkv"));
        QVERIFY(session.status()["session"].toMap()["hasScreenGaps"].toBool());
        QVERIFY(session.status()["warning"].toString().contains(timecode));
        if (!stopDuringRetry) QVERIFY(QFileInfo::exists(session.status()["output"].toString()+"/screen-002.mkv"));
        const auto count = session.status()["sources"].toList().size(); QTest::qWait(1200);
        QCOMPARE(session.status()["sources"].toList().size(), count); // no delayed restart after Stop
    }
    void bufferedFileWithLiveEncodedOutputIsNotAStall() {
        QTemporaryDir dir; const auto program = dir.filePath("buffered-screen");
        write(program, R"(#!/usr/bin/python3
import sys,time,pathlib,signal
args=sys.argv[1:]; out=args[args.index('-o')+1]
pathlib.Path(out+'.ts').write_text(str(time.monotonic_ns()//1000)+' '+str(time.time_ns()//1000))
signal.signal(signal.SIGINT,lambda *a:sys.exit(0))
while True:
 sys.stdout.buffer.write(b'encoded-packet')
 sys.stdout.buffer.flush()
 time.sleep(.1)
)");
        QVERIFY(QFile::setPermissions(program,QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
        SessionRecorder session(nullptr,program);
        QVERIFY(session.start({{"directory",dir.path()},{"cameraEnabled",false},{"screenEnabled",true},
            {"microphoneEnabled",false},{"desktopEnabled",false},{"screenTarget","DP-3"}}));
        QTRY_COMPARE(session.status()["state"].toString(),"recording");
        QTest::qWait(11000);
        QVERIFY(session.busy()); QCOMPARE(session.status()["screenRecoveryAttempts"].toInt(),0);
        session.stop(); QTRY_VERIFY_WITH_TIMEOUT(!session.busy(),5000);
    }
    void recoveryRetriesAreBounded() {
        QTemporaryDir dir; const auto program = dir.filePath("fake-screen");
        write(program, R"(#!/usr/bin/python3
import sys,time,pathlib
args=sys.argv[1:]; out=args[args.index('-o')+1]
pathlib.Path(out+'.ts').write_text(str(time.monotonic_ns()//1000)+' '+str(time.time_ns()//1000))
time.sleep(.3)
sys.exit(1)
)");
        QVERIFY(QFile::setPermissions(program,QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
        SessionRecorder session(nullptr,program);
        QVERIFY(session.start({{"directory",dir.path()},{"cameraEnabled",false},{"screenEnabled",true},
            {"microphoneEnabled",false},{"desktopEnabled",false},{"screenTarget","DP-3"}}));
        QTRY_VERIFY_WITH_TIMEOUT(!session.busy(),10000);
        QCOMPARE(session.status()["screenRecoveryAttempts"].toInt(),3);
        QCOMPARE(session.status()["screenHealth"].toString(),"failed");
        QVERIFY(session.status()["error"].toString().contains("three retries"));
        QCOMPARE(session.status()["session"].toMap()["screenInterruptions"].toList().size(),4);
    }
    void videoSourcesMigrateAndNameTheirFiles() {
        const QJsonObject old{{"camera","/dev/video0"},{"mode","1920x1080@30/1:mjpeg"},{"encoding","h264"},{"cameraEnabled",false},
            {"screenEnabled",true},{"screenTarget","DP-3"},{"screenFps",30},{"screenQuality","ultra"},{"audio","mic"},{"directory","/tmp"}};
        const auto migrated = Sources::migrated(old);
        QVERIFY(!migrated.contains("camera")); QVERIFY(!migrated.contains("screenTarget")); QCOMPARE(migrated["audio"].toString(), "mic");
        const auto list = Sources::list(migrated); QCOMPARE(list.size(), 2);
        const auto screen = Sources::find(list, "screen"), camera = Sources::find(list, "camera");
        QCOMPARE(screen["target"].toString(), "DP-3"); QCOMPARE(screen["fps"].toInt(), 30); QCOMPARE(screen["quality"].toString(), "ultra");
        QVERIFY(screen["enabled"].toBool()); QVERIFY(!camera["enabled"].toBool());
        QCOMPARE(camera["device"].toString(), "/dev/video0"); QCOMPARE(camera["encoding"].toString(), "h264");
        QCOMPARE(Sources::migrated(migrated), migrated);
        QCOMPARE(Sources::enabled(migrated).size(), 1); QCOMPARE(Sources::enabled(migrated, "camera").size(), 0);
        QCOMPARE(Sources::newId(list, "screen"), "screen-2"); QCOMPARE(Sources::newId(list, "camera"), "camera-2");
        QCOMPARE(Sources::label(QJsonObject{{"id","camera-3"},{"kind","camera"},{"name",""}}), "Camera 3");
        QCOMPARE(Sources::label(QJsonObject{{"id","screen"},{"kind","screen"},{"name","Left"}}), "Left");
        QCOMPARE(Sources::cleanName("  ../Left\tmonitor\n "), ".. Left monitor");
        QCOMPARE(Sources::cleanName(QString(60, 'x')).size(), 40);
        QCOMPARE(Sources::uniqueName(list, "camera"), "camera 2");
        QCOMPARE(Sources::uniqueName(list, "camera", "camera"), "camera");
        // Names become file names: unique, safe, and clear of audio files and reconnected segments.
        auto named = [](const QString &id, const QString &name) { return QJsonObject{{"id",id},{"kind",id.startsWith("screen") ? "screen" : "camera"},{"name",name}}; };
        const auto stems = Sources::fileStems({named("screen","Left monitor"), named("screen-2","Left Monitor!"), named("camera",""),
            named("camera-2","Camera 002"), named("screen-3","Microphone"), named("screen-4","../.."), named("camera-3","Skærm 2")});
        QCOMPARE(stems, (QStringList{"left-monitor","left-monitor-2","camera","camera-002-2","microphone-2","screen-4","skærm-2"}));
        // A hand-edited list is repaired rather than trusted.
        const auto repaired = Sources::sanitized({QJsonObject{{"id","screen"},{"kind","screen"}},
            QJsonObject{{"id","screen"},{"kind","screen"},{"fps",999},{"quality","custom;unsafe"}},
            QJsonObject{{"id","../x"},{"kind","camera"},{"name","a/b"}}, QJsonObject{{"id","mic"},{"kind","microphone"}}});
        QCOMPARE(repaired.size(), 3);
        QCOMPARE(repaired[1].toObject()["id"].toString(), "screen-2"); QCOMPARE(repaired[1].toObject()["fps"].toInt(), 120);
        QCOMPARE(repaired[1].toObject()["quality"].toString(), "very_high"); QCOMPARE(repaired[1].toObject()["target"].toString(), "portal");
        QCOMPARE(repaired[2].toObject()["id"].toString(), "camera"); QCOMPARE(repaired[2].toObject()["name"].toString(), "a b");
        QJsonArray many; for (int i = 0; i < 20; ++i) many.append(QJsonObject{{"id",QString("camera-%1").arg(i + 2)},{"kind","camera"}});
        QCOMPARE(Sources::sanitized(many).size(), Sources::maximum);
    }
    void severalScreensAndCamerasRecordAsSeparateNamedFiles() {
        QTemporaryDir dir;
        QProcess encoder; const auto fixture = dir.filePath("fixture.mkv");
        encoder.start("ffmpeg", {"-v","error","-f","lavfi","-i","testsrc2=size=64x64:rate=10","-t","0.5","-c:v","libx264",fixture});
        QVERIFY(encoder.waitForFinished(5000)); QCOMPARE(encoder.exitCode(), 0);
        // Each fake capture records its arguments; only "Left monitor" drops out, once.
        const auto program = dir.filePath("fake-screen");
        write(program, QByteArray("#!/usr/bin/python3\nimport sys,time,pathlib,shutil,signal\nargs=sys.argv[1:]\nout=args[args.index('-o')+1]\nname=out.split(']')[1].split('|')[0]\nshutil.copyfile('") + fixture.toUtf8() + R"(',name)
pathlib.Path(name+'.args').write_text('\n'.join(args))
pathlib.Path(out+'.ts').write_text(str(time.monotonic_ns()//1000)+' '+str(time.time_ns()//1000))
signal.signal(signal.SIGINT,lambda *a: sys.exit(0))
if name == 'left-monitor.partial.mkv':
 time.sleep(1)
 sys.exit(1)
while True: time.sleep(.05)
)");
        QVERIFY(QFile::setPermissions(program,QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
        SessionRecorder session(nullptr, program);
        QStringList cameraFiles, screenData;
        connect(&session, &SessionRecorder::cameraStartRequested, this, [&](const QString &source, const QString &file) {
            cameraFiles << source + "=" + QFileInfo(file).fileName();
            QVERIFY(QFile::copy(fixture, file)); session.cameraTimestamp(source, QDateTime::currentMSecsSinceEpoch()*1000);
        });
        connect(&session, &SessionRecorder::cameraStopRequested, this, [&](const QString &source) { session.cameraFinished(source, 0, {}); });
        connect(&session, &SessionRecorder::screenStarting, this, [&](const QString &source) { screenData << source; });
        const QJsonObject settings{{"directory",dir.path()},{"microphoneEnabled",false},{"desktopEnabled",false},{"videoSources",QJsonArray{
            QJsonObject{{"id","screen"},{"kind","screen"},{"name",""},{"enabled",true},{"target","DP-3"},{"fps",30},{"quality","high"}},
            QJsonObject{{"id","screen-2"},{"kind","screen"},{"name","Left monitor"},{"enabled",true},{"target","HDMI-A-1"},{"fps",60},{"quality","very_high"}},
            QJsonObject{{"id","camera"},{"kind","camera"},{"name",""},{"enabled",true}},
            QJsonObject{{"id","camera-2"},{"kind","camera"},{"name","Overhead"},{"enabled",true}},
            QJsonObject{{"id","camera-3"},{"kind","camera"},{"name","Unused"},{"enabled",false}}}}};
        QVERIFY(session.start(settings));
        QTRY_COMPARE_WITH_TIMEOUT(session.status()["screenRecoveryAttempts"].toInt(), 1, 5000);
        QCOMPARE(cameraFiles, (QStringList{"camera=camera.partial.mkv", "camera-2=overhead.partial.mkv"}));
        QVERIFY(session.status()["warning"].toString().startsWith("Left monitor capture interrupted"));
        QTRY_COMPARE_WITH_TIMEOUT(session.status()["screenHealth"].toString(), "live", 5000);
        QCOMPARE(session.status()["state"].toString(), "recording"); QVERIFY(!session.status()["screenReconnecting"].toBool());
        QVERIFY(session.status()["warning"].toString().startsWith("Left monitor capture resumed"));
        // Only the interrupted screen was restarted; the other kept its first capture.
        QCOMPARE(screenData, (QStringList{"screen", "screen-2", "screen-2"}));
        QHash<QString, int> attempts;
        for (const auto &value : session.status()["screens"].toList()) attempts[value.toMap()["source"].toString()] = value.toMap()["recoveryAttempts"].toInt();
        QCOMPARE(attempts.value("screen"), 0); QCOMPARE(attempts.value("screen-2"), 1);
        const auto take = session.status()["output"].toString();
        auto arguments = [&](const QString &name) { QFile file(take + "/" + name + ".args"); return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()).split('\n') : QStringList(); };
        const auto first = arguments("screen.partial.mkv"), second = arguments("left-monitor.partial.mkv");
        QCOMPARE(first[first.indexOf("-w") + 1], "DP-3"); QCOMPARE(first[first.indexOf("-f") + 1], "30"); QCOMPARE(first[first.indexOf("-q") + 1], "high");
        QCOMPARE(second[second.indexOf("-w") + 1], "HDMI-A-1"); QCOMPARE(second[second.indexOf("-f") + 1], "60");
        session.stop(); QTRY_VERIFY_WITH_TIMEOUT(!session.busy(), 5000);
        QCOMPARE(session.status()["state"].toString(), "saved");
        for (const QString &file : {QString("camera.mkv"), QString("overhead.mkv"), QString("screen.mkv"), QString("left-monitor.mkv"), QString("left-monitor-002.mkv")})
            QVERIFY2(QFileInfo::exists(take + "/" + file), qPrintable(file));
        QVERIFY(!QFileInfo::exists(take + "/unused.mkv"));
        // With two screens the saved warning says which one each time belongs to.
        QVERIFY(session.status()["warning"].toString().contains("at Left monitor 00:"));
        QFile otio(take + "/timeline.otio"); QVERIFY(otio.open(QIODevice::ReadOnly));
        const auto tracks = QJsonDocument::fromJson(otio.readAll()).object()["tracks"].toObject()["children"].toArray();
        QStringList names; for (const auto &track : tracks) names << track.toObject()["name"].toString();
        QCOMPARE(names, (QStringList{"Camera", "Overhead", "Screen", "Left monitor"}));
        const auto left = tracks[3].toObject()["children"].toArray();
        QCOMPARE(left.last().toObject()["name"].toString(), "left-monitor-002");
        QCOMPARE(tracks[2].toObject()["children"].toArray().last().toObject()["name"].toString(), "screen");
    }
    void portalScreensAskForPermissionOneAtATime() {
        QTemporaryDir dir;
        QProcess encoder; const auto fixture = dir.filePath("fixture.mkv");
        encoder.start("ffmpeg", {"-v","error","-f","lavfi","-i","testsrc2=size=64x64:rate=10","-t","0.5","-c:v","libx264",fixture});
        QVERIFY(encoder.waitForFinished(5000)); QCOMPARE(encoder.exitCode(), 0);
        // Stands in for a capture that waits on the picker before its first frame.
        const auto program = dir.filePath("fake-portal-screen");
        write(program, QByteArray("#!/usr/bin/python3\nimport sys,time,pathlib,shutil,signal\nargs=sys.argv[1:]\nout=args[args.index('-o')+1]\nname=out.split(']')[1].split('|')[0]\n") + R"(pathlib.Path(name+'.args').write_text('\n'.join(args))
pathlib.Path(name+'.launched').write_text(str(time.monotonic_ns()//1000))
signal.signal(signal.SIGINT,lambda *a: sys.exit(0))
time.sleep(.7)
shutil.copyfile(')" + fixture.toUtf8() + R"(',name)
pathlib.Path(out+'.ts').write_text(str(time.monotonic_ns()//1000)+' '+str(time.time_ns()//1000))
while True: time.sleep(.05)
)");
        QVERIFY(QFile::setPermissions(program,QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
        const auto monitor = dir.filePath("fake-pw-dump");
        write(monitor, "#!/bin/sh\nexec sleep 60\n");
        QVERIFY(QFile::setPermissions(monitor,QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
        SessionRecorder session(nullptr, program, "ffmpeg", monitor);
        const QJsonObject settings{{"directory",dir.path()},{"microphoneEnabled",false},{"desktopEnabled",false},{"videoSources",QJsonArray{
            QJsonObject{{"id","screen"},{"kind","screen"},{"name",""},{"enabled",true},{"target","portal"},{"fps",60},{"quality","very_high"}},
            QJsonObject{{"id","screen-2"},{"kind","screen"},{"name",""},{"enabled",true},{"target","portal"},{"fps",60},{"quality","very_high"}}}}};
        QVERIFY(session.start(settings, {{"screen", dir.filePath("token-a")}, {"screen-2", dir.filePath("token-b")}}));
        QCOMPARE(session.status()["state"].toString(), "waiting-screen");
        const auto take = session.status()["output"].toString();
        auto text = [&](const QString &name) { QFile file(take + "/" + name); return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString(); };
        QTRY_VERIFY_WITH_TIMEOUT(!text("screen.partial.mkv.launched").isEmpty(), 3000);
        QVERIFY(text("screen-2.partial.mkv.launched").isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(session.status()["state"].toString(), "recording", 8000);
        qint64 firstFrame = 0;
        for (const auto &value : session.status()["sources"].toList()) if (value.toMap()["id"] == "screen") firstFrame = value.toMap()["firstMonotonicUs"].toLongLong();
        QVERIFY(firstFrame > 0); QVERIFY(text("screen-2.partial.mkv.launched").toLongLong() >= firstFrame);
        QVERIFY(text("screen.partial.mkv.args").split('\n').contains(dir.filePath("token-a")));
        QVERIFY(text("screen-2.partial.mkv.args").split('\n').contains(dir.filePath("token-b")));
        session.stop(); QTRY_VERIFY_WITH_TIMEOUT(!session.busy(), 5000);
        QCOMPARE(session.status()["state"].toString(), "saved");
        QVERIFY(QFileInfo::exists(take + "/screen.mkv")); QVERIFY(QFileInfo::exists(take + "/screen-2.mkv"));
    }
    void cameraFeedSharesOneCaptureBetweenPreviewAndRecording() {
        QTemporaryDir dir; const auto program = fakeFfmpeg(dir); QVERIFY(!program.isEmpty());
        CameraFeed feed(nullptr, program);
        QSignalSpy stamps(&feed, &CameraFeed::timestamp), ended(&feed, &CameraFeed::finished);
        QCOMPARE(feed.state(), "inactive");
        feed.preview(camera());
        QTRY_COMPARE_WITH_TIMEOUT(feed.state(), "live", 5000);
        QVERIFY(feed.frameNumber() > 0); QCOMPARE(feed.image().width(), 64); QVERIFY(!feed.recording());
        feed.stop();
        QCOMPARE(feed.state(), "inactive"); QCOMPARE(ended.count(), 1); QVERIFY(!ended[0][1].toBool()); QVERIFY(!ended[0][3].toBool());
        QCOMPARE(stamps.count(), 0);
        feed.record(camera(), dir.filePath("take.mkv"));
        QVERIFY(feed.recording()); QCOMPARE(feed.frameNumber(), 0);
        QTRY_VERIFY_WITH_TIMEOUT(stamps.count() > 0, 5000);
        QVERIFY(stamps[0][0].toLongLong() > 1000000000000000LL); QVERIFY(QFileInfo::exists(dir.filePath("take.mkv")));
        feed.requestStop();
        QTRY_COMPARE_WITH_TIMEOUT(ended.count(), 2, 5000);
        QCOMPARE(ended[1][0].toInt(), 0); QVERIFY(!ended[1][1].toBool()); QVERIFY(ended[1][3].toBool()); QVERIFY(!feed.recording());
        // A capture that ends by itself is reported as a failure, with what it was doing.
        auto broken = camera(); broken["device"] = "/dev/broken";
        feed.preview(broken);
        QTRY_COMPARE_WITH_TIMEOUT(ended.count(), 3, 5000);
        QCOMPARE(ended[2][0].toInt(), 4); QVERIFY(ended[2][1].toBool()); QVERIFY(!ended[2][3].toBool());
    }
    void repeatedStopRequestsKeepTheFirstDeadline() {
        // The recorder repeats its stop request while it waits. A capture that ignores it must
        // still be ended eight seconds after the first request, not eight seconds after the last.
        QTemporaryDir dir; const auto program = fakeFfmpeg(dir); QVERIFY(!program.isEmpty());
        CameraFeed feed(nullptr, program);
        QSignalSpy ended(&feed, &CameraFeed::finished);
        auto stubborn = camera(); stubborn["device"] = "/dev/stubborn";
        feed.record(stubborn, dir.filePath("take.mkv"));
        QTRY_COMPARE_WITH_TIMEOUT(feed.state(), "live", 5000);
        QElapsedTimer clock; clock.start();
        QTimer again; again.setInterval(100);
        connect(&again, &QTimer::timeout, &feed, &CameraFeed::requestStop);
        feed.requestStop(); again.start();
        QTRY_COMPARE_WITH_TIMEOUT(ended.count(), 1, 14000);
        QVERIFY2(clock.elapsed() > 7000 && clock.elapsed() < 10500, qPrintable(QString::number(clock.elapsed())));
        QVERIFY(ended[0][1].toBool()); QVERIFY(ended[0][3].toBool()); QVERIFY(!feed.running());
    }
    void cameraSourcesAreCheckedOneByOne() {
        QString error; auto source = camera();
        QVERIFY(CameraFeed::valid(source, &error));
        source["name"] = "Overhead"; source["device"] = "video0";
        QVERIFY(!CameraFeed::valid(source, &error)); QVERIFY(error.startsWith("Overhead:"));
        source = camera(); source["mode"] = "1080p; rm anything"; QVERIFY(!CameraFeed::valid(source, &error));
        source = camera(); source["encoding"] = "raw"; QVERIFY(!CameraFeed::valid(source, &error));
        // Two enabled sources cannot share one device; a disabled one does not count.
        auto second = camera(); second["id"] = "camera-2"; second["name"] = "Overhead";
        QJsonObject shared{{"audio","mic"},{"directory","/tmp"},{"videoSources",QJsonArray{camera(), second}}};
        QVERIFY(!Backend::validSettings(shared, &error)); QVERIFY(error.startsWith("Overhead uses a camera"));
        second["enabled"] = false; shared["videoSources"] = QJsonArray{camera(), second};
        QVERIFY(Backend::validSettings(shared, &error));
        second["enabled"] = true; second["device"] = "/dev/video1"; shared["videoSources"] = QJsonArray{camera(), second};
        QVERIFY(Backend::validSettings(shared, &error));
    }
    void screenFeedPreviewsAMonitorOrAnApprovedSelection() {
        QTemporaryDir dir; const auto program = fakeScreenRecorder(dir); QVERIFY(!program.isEmpty());
        const auto token = dir.filePath("restore-token");
        const auto portal = ScreenFeed::arguments("portal", token), direct = ScreenFeed::arguments("DP-3", token);
        QCOMPARE(portal[portal.indexOf("-portal-session-token-filepath") + 1], token);
        QCOMPARE(direct[direct.indexOf("-w") + 1], "DP-3"); QVERIFY(!direct.contains(token)); QCOMPARE(direct.last(), "/dev/stdout");
        ScreenFeed feed(token, nullptr, program);
        // Nothing has been approved, so restoring must not open the picker by itself.
        feed.start("portal", false); QVERIFY(!feed.running()); QVERIFY(!feed.selected());
        // A monitor needs no approval and previews straight away.
        feed.start("DP-3", false); QVERIFY(feed.running()); QVERIFY(!feed.selecting());
        QTRY_VERIFY_WITH_TIMEOUT(feed.monitor().frameNumber() > 0, 8000);
        QCOMPARE(feed.state(), "live"); QVERIFY(feed.selected());
        // Choosing opens the picker; once approved, the same selection restores without it.
        feed.start("portal", true); QVERIFY(feed.selecting()); QVERIFY(!feed.selected());
        QTRY_VERIFY_WITH_TIMEOUT(!feed.selecting(), 5000);
        QVERIFY(feed.selected()); QVERIFY(QFileInfo::exists(token));
        feed.stop(); QVERIFY(!feed.running()); QVERIFY(feed.selected());
        feed.start("portal", false); QVERIFY(feed.running());
        QTRY_VERIFY_WITH_TIMEOUT(feed.monitor().frameNumber() > 0, 8000);
        feed.forget(); QVERIFY(!feed.running()); QVERIFY(!feed.selected()); QVERIFY(!QFileInfo::exists(token));
        // A capture that exits by itself leaves an error instead of a blank pane.
        feed.start("BROKEN", false);
        QTRY_COMPARE_WITH_TIMEOUT(feed.state(), "error", 5000); QVERIFY(feed.error().contains("stopped"));
    }
    void settingsBecomeASourceListAndEarlierKeysStillWork() {
        QTemporaryDir dir; const auto path = dir.filePath("settings.json");
        write(path, R"({"camera":"/dev/video7","mode":"1280x720@30/1:mjpeg","encoding":"h264","cameraEnabled":true,"screenEnabled":true,
            "screenTarget":"DP-3","screenFps":30,"screenQuality":"ultra","audio":"mic","microphoneEnabled":false,"directory":"/tmp/takes"})");
        auto sourceOf = [](const Backend &backend, const QString &id) {
            for (const auto &value : backend.settings()["videoSources"].toList()) if (value.toMap()["id"] == id) return value.toMap();
            return QVariantMap();
        };
        {
            Backend backend(path);
            QCOMPARE(backend.settings()["videoSources"].toList().size(), 2);
            QCOMPARE(sourceOf(backend, "screen")["target"].toString(), "DP-3"); QCOMPARE(sourceOf(backend, "screen")["fps"].toInt(), 30);
            QCOMPARE(sourceOf(backend, "screen")["quality"].toString(), "ultra"); QVERIFY(sourceOf(backend, "screen")["enabled"].toBool());
            QCOMPARE(sourceOf(backend, "camera")["device"].toString(), "/dev/video7"); QCOMPARE(sourceOf(backend, "camera")["encoding"].toString(), "h264");
            // Scripts that read the earlier keys still find the first screen and camera.
            QCOMPARE(backend.settings()["screenTarget"].toString(), "DP-3"); QCOMPARE(backend.settings()["camera"].toString(), "/dev/video7");
            QCOMPARE(backend.settings()["mode"].toString(), "1280x720@30/1:mjpeg"); QVERIFY(backend.settings()["screenEnabled"].toBool());
            // Opening the app does not rewrite the file; the first change does.
            QFile untouched(path); QVERIFY(untouched.open(QIODevice::ReadOnly)); QVERIFY(untouched.readAll().contains("screenTarget")); untouched.close();

            const auto second = backend.addSource("screen"); QCOMPARE(second, "screen-2");
            QVERIFY(sourceOf(backend, second)["enabled"].toBool()); QCOMPARE(sourceOf(backend, second)["target"].toString(), "portal");
            QVERIFY(backend.setSourceSetting(second, "name", "  Left/monitor\n")); QCOMPARE(sourceOf(backend, second)["name"].toString(), "Left monitor");
            QVERIFY(backend.setSourceSetting(second, "target", "HDMI-A-1"));
            QVERIFY(backend.setSourceSetting(second, "fps", 500)); QCOMPARE(sourceOf(backend, second)["fps"].toInt(), 120);
            QVERIFY(!backend.setSourceSetting(second, "quality", "custom;unsafe"));
            QVERIFY(!backend.setSourceSetting(second, "target", ""));
            QVERIFY(!backend.setSourceSetting(second, "device", "/dev/video0"));
            QVERIFY(!backend.setSourceSetting("missing", "enabled", true));
            QVERIFY(!backend.setSourceSetting("camera", "encoding", "raw"));
            QCOMPARE(backend.addSource("microphone"), QString());
            const auto third = backend.addSource("screen");
            QVERIFY(backend.setSourceSetting(third, "name", "left monitor")); QCOMPARE(sourceOf(backend, third)["name"].toString(), "left monitor 2");
            QVERIFY(backend.setSourceSetting(third, "name", "")); QCOMPARE(sourceOf(backend, third)["name"].toString(), "");

            // The earlier single-source keys act on the first of each kind.
            QVERIFY(backend.setSetting("screenFps", 60));
            QCOMPARE(sourceOf(backend, "screen")["fps"].toInt(), 60); QCOMPARE(sourceOf(backend, second)["fps"].toInt(), 120);
            QVERIFY(backend.setSetting("screenEnabled", false));
            for (const QString &id : {QString("screen"), second, third}) QVERIFY(!sourceOf(backend, id)["enabled"].toBool());
            QVERIFY(!backend.status()["screenEnabled"].toBool());
            QVERIFY(backend.setSetting("screenEnabled", true));
            QVERIFY(sourceOf(backend, "screen")["enabled"].toBool()); QVERIFY(!sourceOf(backend, second)["enabled"].toBool());
            QVERIFY(backend.setSetting("encoding", "original")); QCOMPARE(sourceOf(backend, "camera")["encoding"].toString(), "original");

            // What each source is doing is reported in list order, under its shown name.
            const auto states = backend.status()["videoSources"].toList(); QCOMPARE(states.size(), 4);
            QStringList names; for (const auto &state : states) names << state.toMap()["name"].toString();
            QCOMPARE(names, (QStringList{"Screen", "Camera", "Left monitor", "Screen 3"}));
            QCOMPARE(states[0].toMap()["previewState"].toString(), "inactive"); QVERIFY(!states[0].toMap()["recording"].toBool());
            QVERIFY(states[2].toMap()["selected"].toBool()); QVERIFY(!states[3].toMap()["selected"].toBool());
            QVERIFY(!states[2].toMap()["picker"].toBool()); QVERIFY(states[3].toMap()["picker"].toBool());

            // The command line reaches the same operations.
            auto reply = backend.handle({{"command","source-add"},{"kind","screen"},{"settings",QJsonObject{{"name","Right"},{"target","DP-3"},{"enabled",false}}}});
            QVERIFY(reply["ok"].toBool()); const auto added = reply["id"].toString(); QCOMPARE(added, "screen-4");
            QCOMPARE(sourceOf(backend, added)["name"].toString(), "Right"); QVERIFY(!sourceOf(backend, added)["enabled"].toBool());
            QVERIFY(backend.handle({{"command","source-set"},{"id",added},{"settings",QJsonObject{{"quality","high"}}}})["ok"].toBool());
            QCOMPARE(sourceOf(backend, added)["quality"].toString(), "high");
            QVERIFY(!backend.handle({{"command","source-set"},{"id",added},{"settings",QJsonObject{{"colour","red"}}}})["ok"].toBool());
            QVERIFY(!backend.handle({{"command","source-set"},{"id",added}})["ok"].toBool());
            QVERIFY(backend.handle({{"command","source-remove"},{"id",added}})["ok"].toBool());
            QVERIFY(!backend.handle({{"command","source-remove"},{"id",added}})["ok"].toBool());
            QVERIFY(backend.removeSource(third)); QVERIFY(sourceOf(backend, third).isEmpty());

            // A camera source is only added for a camera that is connected and free. However many
            // this machine has, adding stops with an explanation rather than an empty source.
            QVERIFY(backend.status()["error"].toString().isEmpty());
            for (int i = 0; i < Sources::maximum && !backend.addSource("camera").isEmpty(); ++i) {}
            if (backend.settings()["videoSources"].toList().size() < Sources::maximum) QVERIFY(backend.status()["error"].toString().contains("amera"));
            for (const auto &value : backend.settings()["videoSources"].toList()) if (value.toMap()["kind"] == "camera") QVERIFY(!value.toMap()["device"].toString().isEmpty());
            // The command line may name the device outright, and a first device switches a source on.
            if (backend.settings()["videoSources"].toList().size() < Sources::maximum) {
                reply = backend.handle({{"command","source-add"},{"kind","camera"},{"settings",QJsonObject{{"device","/dev/video9"},{"name","Overhead"}}}});
                QVERIFY(reply["ok"].toBool()); QCOMPARE(sourceOf(backend, reply["id"].toString())["device"].toString(), "/dev/video9");
                QVERIFY(sourceOf(backend, reply["id"].toString())["enabled"].toBool());
                QVERIFY(backend.removeSource(reply["id"].toString()));
            }
            while (!backend.addSource("screen").isEmpty()) {}
            QCOMPARE(backend.settings()["videoSources"].toList().size(), Sources::maximum);
        }
        QFile saved(path); QVERIFY(saved.open(QIODevice::ReadOnly));
        const auto stored = QJsonDocument::fromJson(saved.readAll()).object();
        QVERIFY(!stored.contains("screenTarget")); QVERIFY(!stored.contains("camera")); QCOMPARE(stored["videoSources"].toArray().size(), Sources::maximum);
        Backend reloaded(path);
        QCOMPARE(reloaded.settings()["videoSources"].toList().size(), Sources::maximum);
        QCOMPARE(sourceOf(reloaded, "screen-2")["name"].toString(), "Left monitor"); QCOMPARE(sourceOf(reloaded, "screen-2")["target"].toString(), "HDMI-A-1");
    }
    void sourceChangesAreSavedBeforeTheyTakeEffect() {
        QTemporaryDir dir; const auto program = fakeScreenRecorder(dir); QVERIFY(!program.isEmpty());
        QVERIFY(QDir(dir.path()).mkdir("config"));
        const auto path = dir.filePath("config/settings.json");
        write(path, QJsonDocument(QJsonObject{{"directory",dir.filePath("takes")},{"audio","none"},{"microphoneEnabled",false},{"desktopEnabled",false},{"videoSources",QJsonArray{
            QJsonObject{{"id","screen"},{"kind","screen"},{"name",""},{"enabled",true},{"target","DP-3"},{"fps",60},{"quality","very_high"}},
            QJsonObject{{"id","screen-2"},{"kind","screen"},{"name","Left"},{"enabled",false},{"target","HDMI-A-1"},{"fps",60},{"quality","very_high"}}}}}).toJson());
        Backend backend(path, nullptr, program);
        QSignalSpy changes(&backend, &Backend::settingsChanged);
        auto sourceOf = [&](const QString &id) {
            for (const auto &value : backend.settings()["videoSources"].toList()) if (value.toMap()["id"] == id) return value.toMap();
            return QVariantMap();
        };
        // A request with an option the source cannot take adds nothing at all.
        for (const auto &options : {QJsonObject{{"name","Right"},{"quality","custom;unsafe"}}, QJsonObject{{"device","/dev/video0"}}, QJsonObject{{"colour","red"}}})
            QVERIFY(!backend.handle({{"command","source-add"},{"kind","screen"},{"settings",options}})["ok"].toBool());
        QVERIFY(!backend.handle({{"command","source-add"},{"kind","camera"},{"settings",QJsonObject{{"device","/dev/video9"},{"encoding","raw"}}}})["ok"].toBool());
        QCOMPARE(backend.settings()["videoSources"].toList().size(), 2); QCOMPARE(changes.count(), 0);
        // A valid one is saved once, with everything asked for.
        const auto reply = backend.handle({{"command","source-add"},{"kind","screen"},{"settings",QJsonObject{{"name","Right"},{"target","DP-3"},{"fps",30},{"enabled",false}}}});
        QVERIFY(reply["ok"].toBool()); QCOMPARE(reply["id"].toString(), "screen-3"); QCOMPARE(changes.count(), 1);
        QCOMPARE(sourceOf("screen-3")["name"].toString(), "Right"); QCOMPARE(sourceOf("screen-3")["fps"].toInt(), 30); QVERIFY(!sourceOf("screen-3")["enabled"].toBool());
        QVERIFY(backend.removeSource("screen-3")); changes.clear();

        // With the settings folder read-only nothing can be saved, so nothing may change.
        QVERIFY(QFile::setPermissions(dir.filePath("config"), QFile::ReadOwner | QFile::ExeOwner));
        const auto before = backend.settings();
        QCOMPARE(backend.addSource("screen"), QString());
        QVERIFY(backend.status()["error"].toString().contains("Could not save settings"));
        QVERIFY(!backend.removeSource("screen-2"));
        QVERIFY(!backend.setSourceSetting("screen", "fps", 30));
        // Choosing would switch "Left" on and over to the picker; neither half may stick, and no picker opens.
        QVERIFY(!backend.chooseScreen("screen-2"));
        QVERIFY(!backend.status()["screenSelecting"].toBool());
        QCOMPARE(backend.settings(), before); QCOMPARE(changes.count(), 0);
        QVERIFY(!sourceOf("screen-2")["enabled"].toBool()); QCOMPARE(sourceOf("screen-2")["target"].toString(), "HDMI-A-1");
        QCOMPARE(backend.status()["videoSources"].toList().size(), 2);

        // Once saving works again the same requests go through; choosing is a single change.
        QVERIFY(QFile::setPermissions(dir.filePath("config"), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(backend.chooseScreen("screen-2"));
        QCOMPARE(changes.count(), 1);
        QVERIFY(sourceOf("screen-2")["enabled"].toBool()); QCOMPARE(sourceOf("screen-2")["target"].toString(), "portal");
        QVERIFY(backend.status()["screenSelecting"].toBool());
        // Already on and on the picker: choosing again saves nothing more.
        QTRY_VERIFY_WITH_TIMEOUT(!backend.status()["screenSelecting"].toBool(), 5000);
        QVERIFY(backend.chooseScreen("screen-2")); QCOMPARE(changes.count(), 1);
        QVERIFY(backend.removeSource("screen-2")); QVERIFY(sourceOf("screen-2").isEmpty());
        QFile saved(path); QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(QJsonDocument::fromJson(saved.readAll()).object()["videoSources"].toArray().size(), 1);
    }
    void aCameraPluggedInLaterIsListedAndCanRecord() {
        // The recorder starts with the desktop, often before the camera is plugged in.
        QTemporaryDir dir; const auto program = fakeFfmpeg(dir); QVERIFY(!program.isEmpty());
        write(dir.filePath("language"), "en\n");
        const auto path = dir.filePath("settings.json");
        write(path, QJsonDocument(QJsonObject{{"directory",dir.filePath("takes")},{"audio","none"},{"microphoneEnabled",false},{"desktopEnabled",false},{"videoSources",QJsonArray{camera()}}}).toJson());
        const QVariantList plugged{QVariantMap{{"id","/dev/video0"},{"label","Studio Camera"},{"modes",QVariantList{QVariantMap{{"id","1920x1080@30/1:mjpeg"},{"label","1920 × 1080 · 30 fps · MJPEG"}}}}}};
        QVariantList connected;
        auto records = [](Backend &backend) {
            QVERIFY2(backend.start(), qPrintable(backend.status()["error"].toString()));
            QTRY_COMPARE_WITH_TIMEOUT(backend.status()["state"].toString(), "recording", 5000);
            backend.stop(); QTRY_VERIFY_WITH_TIMEOUT(!backend.status()["recording"].toBool(), 15000);
        };
        {
            Theme theme(dir.path()); Translator translator(dir.filePath("language"));
            Backend backend(path, nullptr, "gpu-screen-recorder", program, [&] { return connected; });
            QQmlApplicationEngine engine;
            engine.addImageProvider("preview", new BackendPreview(&backend));
            engine.rootContext()->setContextProperty("backend", &backend);
            engine.rootContext()->setContextProperty("theme", &theme);
            engine.rootContext()->setContextProperty("translator", &translator);
            engine.rootContext()->setContextProperty("initialVisible", false);
            engine.load(QUrl("qrc:/Main.qml")); QVERIFY(!engine.rootObjects().isEmpty());
            auto window = qobject_cast<QQuickWindow *>(engine.rootObjects().first()); QVERIFY(window);
            auto choice = visualChild(window->contentItem(), "cameraChoice-camera"); QVERIFY(choice);
            QCOMPARE(choice->property("displayText").toString(), "Select camera");
            // Opening the window previews the saved camera, so its list has to show that camera too.
            connected = plugged; window->show();
            QTRY_COMPARE_WITH_TIMEOUT(visualChild(window->contentItem(), "monitor-camera")->property("feedState").toString(), "live", 8000);
            QCOMPARE(choice->property("displayText").toString(), "Studio Camera");
            records(backend);
            window->setProperty("allowQuit", true); QVERIFY(window->close());
        }
        // Recording from the bar or a script, with no preview open, finds it as well.
        connected.clear();
        Backend backend(path, nullptr, "gpu-screen-recorder", program, [&] { return connected; });
        connected = plugged;
        records(backend);
    }
    void aCameraThatIsNotSetUpHoldsNoDevice() {
        QTemporaryDir dir; const auto ffmpeg = fakeFfmpeg(dir); QVERIFY(!ffmpeg.isEmpty());
        const auto path = dir.filePath("settings.json");
        // Both sources name the same device, but the first has no usable mode.
        write(path, QJsonDocument(QJsonObject{{"directory",dir.filePath("takes")},{"audio","none"},{"microphoneEnabled",false},{"desktopEnabled",false},{"videoSources",QJsonArray{
            QJsonObject{{"id","camera"},{"kind","camera"},{"name",""},{"enabled",true},{"device","/dev/video-shared"},{"mode","unset"},{"encoding","original"}},
            QJsonObject{{"id","camera-2"},{"kind","camera"},{"name","Overhead"},{"enabled",true},{"device","/dev/video-shared"},{"mode","1920x1080@30/1:mjpeg"},{"encoding","original"}}}}}).toJson());
        Backend backend(path, nullptr, "gpu-screen-recorder", ffmpeg);
        auto state = [&](const QString &id) {
            for (const auto &value : backend.status()["videoSources"].toList()) if (value.toMap()["id"] == id) return value.toMap();
            return QVariantMap();
        };
        backend.setWindowVisible(true);
        // The working camera previews; the report is about the one that is not set up.
        QTRY_COMPARE_WITH_TIMEOUT(state("camera-2")["previewState"].toString(), "live", 8000);
        QCOMPARE(state("camera")["previewState"].toString(), "inactive");
        QVERIFY2(backend.status()["error"].toString().startsWith("Camera: select a supported resolution"), qPrintable(backend.status()["error"].toString()));
        // Set up after all, it finds the device in use and says so, without disturbing the other.
        QVERIFY(backend.setSourceSetting("camera", "mode", "1920x1080@30/1:mjpeg"));
        QTRY_VERIFY_WITH_TIMEOUT(backend.status()["error"].toString().startsWith("Camera uses a camera that another source already records"), 3000);
        QCOMPARE(state("camera")["previewState"].toString(), "inactive"); QCOMPARE(state("camera-2")["previewState"].toString(), "live");
        // A take that would record one device twice is still refused outright.
        QVERIFY(!backend.start()); QVERIFY(backend.status()["error"].toString().contains("another source already records"));
        backend.setWindowVisible(false);
    }
    void aFailedCameraIsReportedInOneLineWithItsLogBelow() {
        QTemporaryDir dir; const auto program = fakeFfmpeg(dir); QVERIFY(!program.isEmpty());
        // An unplugged camera has no device node; the other one is there, but does not open.
        write(dir.filePath("broken-camera"), {});
        const QList<QPair<QString, QString>> cases{
            {"/dev/broken-sourceroll-camera", "Camera is not connected. Connect it, then refresh devices or choose another camera."},
            {"/dev/.." + dir.filePath("broken-camera"), "Camera preview failed."}};
        for (const auto &[device, summary] : cases) {
            auto source = camera(); source["device"] = device;
            const auto path = dir.filePath("settings.json");
            write(path, QJsonDocument(QJsonObject{{"directory",dir.filePath("takes")},{"audio","none"},{"microphoneEnabled",false},{"desktopEnabled",false},{"videoSources",QJsonArray{source}}}).toJson());
            Backend backend(path, nullptr, "gpu-screen-recorder", program);
            backend.setWindowVisible(true);
            QTRY_COMPARE_WITH_TIMEOUT(backend.status()["state"].toString(), "error", 5000);
            QCOMPARE(backend.status()["error"].toString(), summary + "\n[in#0] Cannot open video device\nError opening input files");
            QCOMPARE(firstLine(backend.status()["error"].toString()), summary);
        }
        QCOMPARE(withDetails("Screen preview stopped.", " \n"), "Screen preview stopped.");
    }
    void aFreeCameraIsNotOneAlreadyUsedUnderAnotherPath() {
        // Needs a real camera whose stable /dev/v4l/by-id path differs from its /dev/video node.
        QTemporaryDir dir; const auto path = dir.filePath("settings.json");
        write(path, QJsonDocument(QJsonObject{{"directory",dir.filePath("takes")},{"audio","none"},{"microphoneEnabled",false},{"desktopEnabled",false},{"videoSources",QJsonArray{}}}).toJson());
        Backend backend(path);
        QString listed, node;
        for (const auto &camera : backend.cameras()) {
            const auto id = camera.toMap()["id"].toString(), resolved = QFileInfo(id).canonicalFilePath();
            if (!resolved.isEmpty() && resolved != id) { listed = id; node = resolved; break; }
        }
        if (listed.isEmpty()) QSKIP("No connected camera has a stable path that differs from its device node.");
        // A source holds the camera by its plain device node...
        QVERIFY(backend.handle({{"command","source-add"},{"kind","camera"},{"settings",QJsonObject{{"device",node},{"enabled",false}}}})["ok"].toBool());
        // ...so the next source must get a different camera, or none: never the same one by its other path.
        const auto next = backend.addSource("camera");
        for (const auto &value : backend.settings()["videoSources"].toList())
            if (value.toMap()["id"] == next) QVERIFY(QFileInfo(value.toMap()["device"].toString()).canonicalFilePath() != node);
        if (next.isEmpty()) QVERIFY(backend.status()["error"].toString().contains("already has a source"));
    }
    void aScreenAlreadyWritingShowsAsRecordingWhileAnotherIsChosen() {
        QTemporaryDir dir; const auto program = fakeScreenRecorder(dir); QVERIFY(!program.isEmpty());
        const auto path = dir.filePath("settings.json");
        write(path, QJsonDocument(QJsonObject{{"directory",dir.filePath("takes")},{"audio","none"},{"microphoneEnabled",false},{"desktopEnabled",false},{"videoSources",QJsonArray{
            QJsonObject{{"id","screen"},{"kind","screen"},{"name",""},{"enabled",true},{"target","DP-3"},{"fps",60},{"quality","very_high"}},
            QJsonObject{{"id","screen-2"},{"kind","screen"},{"name","Slow"},{"enabled",true},{"target","portal"},{"fps",60},{"quality","very_high"}}}}}).toJson());
        Backend backend(path, nullptr, program);
        auto state = [&](const QString &id) {
            for (const auto &value : backend.status()["videoSources"].toList()) if (value.toMap()["id"] == id) return value.toMap();
            return QVariantMap();
        };
        QVERIFY(backend.start());
        // The monitor is being saved while the take still waits for the picked screen's approval.
        QTRY_VERIFY_WITH_TIMEOUT(backend.status()["state"].toString() == "waiting-screen" && state("screen")["recording"].toBool(), 1400);
        QVERIFY(state("screen-2")["selecting"].toBool()); QVERIFY(!state("screen-2")["recording"].toBool());
        QTRY_COMPARE_WITH_TIMEOUT(backend.status()["state"].toString(), "recording", 10000);
        QVERIFY(state("screen")["recording"].toBool());
        backend.stop(); QTRY_VERIFY_WITH_TIMEOUT(!backend.status()["recording"].toBool(), 10000);
    }
    void twoScreensPreviewAndRecordThroughTheBackend() {
        QTemporaryDir dir; const auto program = fakeScreenRecorder(dir); QVERIFY(!program.isEmpty());
        const auto path = dir.filePath("settings.json");
        write(path, QJsonDocument(QJsonObject{{"directory",dir.filePath("takes")},{"audio","none"},{"microphoneEnabled",false},{"desktopEnabled",false},{"videoSources",QJsonArray{
            QJsonObject{{"id","screen"},{"kind","screen"},{"name",""},{"enabled",true},{"target","DP-3"},{"fps",60},{"quality","very_high"}},
            QJsonObject{{"id","screen-2"},{"kind","screen"},{"name","Left monitor"},{"enabled",true},{"target","HDMI-A-1"},{"fps",60},{"quality","very_high"}},
            QJsonObject{{"id","camera"},{"kind","camera"},{"name",""},{"enabled",false},{"device",""},{"mode",""},{"encoding","original"}}}}}).toJson());
        QHash<QString, int> frames; // outlives the backend, which still reports frames while shutting down
        Backend backend(path, nullptr, program);
        auto state = [&](const QString &id) {
            for (const auto &value : backend.status()["videoSources"].toList()) if (value.toMap()["id"] == id) return value.toMap();
            return QVariantMap();
        };
        connect(&backend, &Backend::sourceFrame, this, [&](const QString &id, int number) { frames[id] = qMax(frames[id], number); });
        // Opening the window previews both monitors without asking for anything.
        backend.setWindowVisible(true);
        QTRY_VERIFY_WITH_TIMEOUT(backend.frame("screen") > 0 && backend.frame("screen-2") > 0, 10000);
        QCOMPARE(state("screen")["previewState"].toString(), "live"); QCOMPARE(state("screen-2")["previewState"].toString(), "live");
        QVERIFY(!state("screen")["selecting"].toBool()); QVERIFY(!backend.status()["screenSelecting"].toBool());
        QCOMPARE(backend.status()["state"].toString(), "preview");
        QVERIFY(!backend.sourceImage("screen-2").isNull()); QVERIFY(backend.sourceJpeg("screen").startsWith(QByteArray::fromHex("ffd8")));
        QVERIFY(frames.value("screen") > 0); QVERIFY(frames.value("screen-2") > 0);

        QVERIFY(backend.start());
        // Sources are locked while a take is running.
        QVERIFY(!backend.setSourceSetting("screen-2", "name", "Other")); QCOMPARE(backend.addSource("screen"), QString()); QVERIFY(!backend.removeSource("screen"));
        QTRY_COMPARE_WITH_TIMEOUT(backend.status()["state"].toString(), "recording", 10000);
        QTRY_VERIFY_WITH_TIMEOUT(state("screen")["recording"].toBool() && state("screen-2")["recording"].toBool(), 5000);
        QCOMPARE(state("screen-2")["health"].toString(), "live"); QVERIFY(!state("camera")["recording"].toBool());
        // Each preview now shows the stream its own recorder is saving.
        QTRY_VERIFY_WITH_TIMEOUT(backend.frame("screen") > 0 && backend.frame("screen-2") > 0, 10000);
        backend.stop();
        QTRY_VERIFY_WITH_TIMEOUT(!backend.status()["recording"].toBool(), 10000);
        QCOMPARE(backend.status()["state"].toString(), "saved");
        const auto take = backend.status()["output"].toString();
        QVERIFY(QFileInfo::exists(take + "/screen.mkv")); QVERIFY(QFileInfo::exists(take + "/left-monitor.mkv"));
        QVERIFY(!state("screen")["recording"].toBool()); QCOMPARE(state("screen")["health"].toString(), "inactive");
        // Afterwards the previews come back by themselves.
        QTRY_VERIFY_WITH_TIMEOUT(state("screen")["previewState"].toString() == "live" && state("screen-2")["previewState"].toString() == "live", 10000);
        // A camera that is not set up yet is reported, without holding back the other previews;
        // switching it off again clears the report.
        const auto unset = backend.handle({{"command","source-add"},{"kind","camera"},{"settings",QJsonObject{{"device","not-a-device"}}}})["id"].toString();
        QVERIFY(!unset.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(backend.status()["error"].toString().contains("select a camera"), 3000);
        QCOMPARE(state("screen")["previewState"].toString(), "live");
        QVERIFY(backend.setSourceSetting(unset, "enabled", false));
        QTRY_VERIFY_WITH_TIMEOUT(backend.status()["error"].toString().isEmpty(), 3000);
        QVERIFY(backend.removeSource(unset));
        // Turning one source off stops only its preview.
        QVERIFY(backend.setSourceSetting("screen-2", "enabled", false));
        QCOMPARE(state("screen-2")["previewState"].toString(), "inactive"); QCOMPARE(state("screen")["previewState"].toString(), "live");
        backend.setWindowVisible(false);
        QCOMPARE(state("screen")["previewState"].toString(), "inactive");
    }
    void lateTimestampDoesNotReviveAStoppingTake() {
        QTemporaryDir dir;
        QProcess encoder; const auto fixture = dir.filePath("fixture.mkv");
        encoder.start("ffmpeg", {"-v","error","-f","lavfi","-i","testsrc2=size=64x64:rate=10","-t","0.5","-c:v","libx264",fixture});
        QVERIFY(encoder.waitForFinished(5000)); QCOMPARE(encoder.exitCode(), 0);
        SessionRecorder session;
        connect(&session, &SessionRecorder::cameraStartRequested, this, [&](const QString &, const QString &file) { QVERIFY(QFile::copy(fixture, file)); });
        QVERIFY(session.start({{"directory",dir.path()},{"microphoneEnabled",false},{"desktopEnabled",false},{"videoSources",QJsonArray{
            QJsonObject{{"id","camera"},{"kind","camera"},{"name",""},{"enabled",true}}}}}));
        QCOMPARE(session.status()["state"].toString(), "starting");
        session.stop();
        QCOMPARE(session.status()["state"].toString(), "stopping");
        // The camera's first timestamp turns up after the stop: it is kept, and the take keeps stopping.
        session.cameraTimestamp("camera", QDateTime::currentMSecsSinceEpoch() * 1000);
        QCOMPARE(session.status()["state"].toString(), "stopping");
        QCOMPARE(session.status()["session"].toMap()["state"].toString(), "stopping");
        QVERIFY(session.status()["sources"].toList().first().toMap().contains("firstMonotonicUs"));
        session.cameraFinished("camera", 0, {});
        QTRY_VERIFY_WITH_TIMEOUT(!session.busy(), 5000);
        QCOMPARE(session.status()["state"].toString(), "saved");
    }
    void replacementPortalCaptureWaitsItsTurn() {
        // "Screen" drops out while "Slow" is still being approved. Its replacement may ask for
        // permission again, so it must not start until the first prompt has been answered.
        QTemporaryDir dir;
        const auto program = scriptedScreenRecorder(dir, {{"screen.partial.mkv", QJsonObject{{"exitAfter", 0.3}}}, {"slow.partial.mkv", QJsonObject{{"delay", 3}}}});
        QVERIFY(!program.isEmpty());
        const auto monitor = dir.filePath("fake-pw-dump");
        QVERIFY(script(monitor, "#!/bin/sh\nexec sleep 60\n"));
        SessionRecorder session(nullptr, program, "ffmpeg", monitor);
        QVERIFY(session.start({{"directory",dir.path()},{"microphoneEnabled",false},{"desktopEnabled",false},{"videoSources",QJsonArray{
            QJsonObject{{"id","screen"},{"kind","screen"},{"name",""},{"enabled",true},{"target","portal"},{"fps",60},{"quality","very_high"}},
            QJsonObject{{"id","screen-2"},{"kind","screen"},{"name","Slow"},{"enabled",true},{"target","portal"},{"fps",60},{"quality","very_high"}}}}}));
        const auto take = session.status()["output"].toString();
        auto launched = [&](const QString &name) { QFile file(take + "/" + name + ".launched"); return file.open(QIODevice::ReadOnly) ? file.readAll().toLongLong() : 0; };
        auto firstFrame = [&](const QString &id) {
            for (const auto &value : session.status()["sources"].toList()) if (value.toMap()["id"] == id) return value.toMap()["firstMonotonicUs"].toLongLong();
            return qlonglong(0);
        };
        QTRY_COMPARE_WITH_TIMEOUT(session.status()["screenRecoveryAttempts"].toInt(), 1, 5000);
        // More than the one-second pause before a retry has passed, and it is still held back.
        QTest::qWait(1600);
        QVERIFY(launched("slow.partial.mkv") > 0); QCOMPARE(firstFrame("slow"), 0); QCOMPARE(launched("screen-002.partial.mkv"), 0);
        QCOMPARE(session.status()["state"].toString(), "waiting-screen");
        QTRY_COMPARE_WITH_TIMEOUT(session.status()["state"].toString(), "recording", 10000);
        QVERIFY(firstFrame("slow") > 0); QVERIFY(launched("screen-002.partial.mkv") >= firstFrame("slow"));
        session.stop(); QTRY_VERIFY_WITH_TIMEOUT(!session.busy(), 5000);
        QVERIFY(QFileInfo::exists(take + "/screen-002.mkv")); QVERIFY(QFileInfo::exists(take + "/slow.mkv"));
    }
    void otherSourcesWaitUntilEveryScreenDelivers() {
        // "Screen" drops out before "Slow" has its first frame. When "Slow" arrives, the camera must
        // still wait: one screen is reconnecting, so not every screen is delivering yet.
        QTemporaryDir dir;
        const auto program = scriptedScreenRecorder(dir, {{"screen.partial.mkv", QJsonObject{{"exitAfter", 0.5}}}, {"slow.partial.mkv", QJsonObject{{"delay", 1}}}});
        QVERIFY(!program.isEmpty());
        SessionRecorder session(nullptr, program);
        QStringList healthAtStart; bool reconnectingAtStart = true; qint64 slowFirst = 0;
        connect(&session, &SessionRecorder::cameraStartRequested, this, [&](const QString &source, const QString &file) {
            healthAtStart << session.status()["screenHealth"].toString(); reconnectingAtStart = session.status()["screenReconnecting"].toBool();
            QVERIFY(QFile::copy(dir.filePath("fixture.mkv"), file)); session.cameraTimestamp(source, QDateTime::currentMSecsSinceEpoch() * 1000);
        });
        connect(&session, &SessionRecorder::cameraStopRequested, this, [&](const QString &source) { session.cameraFinished(source, 0, {}); });
        QVERIFY(session.start({{"directory",dir.path()},{"microphoneEnabled",false},{"desktopEnabled",false},{"videoSources",QJsonArray{
            QJsonObject{{"id","screen"},{"kind","screen"},{"name",""},{"enabled",true},{"target","DP-3"},{"fps",60},{"quality","very_high"}},
            QJsonObject{{"id","screen-2"},{"kind","screen"},{"name","Slow"},{"enabled",true},{"target","HDMI-A-1"},{"fps",60},{"quality","very_high"}},
            QJsonObject{{"id","camera"},{"kind","camera"},{"name",""},{"enabled",true}}}}}));
        auto firstFrame = [&](const QString &id) {
            for (const auto &value : session.status()["sources"].toList()) if (value.toMap()["id"] == id) return value.toMap()["firstMonotonicUs"].toLongLong();
            return qlonglong(0);
        };
        // "Slow" delivers while "Screen" is between captures; nothing else may have started yet.
        QTRY_VERIFY_WITH_TIMEOUT((slowFirst = firstFrame("slow")) > 0, 5000);
        QCOMPARE(session.status()["screenRecoveryAttempts"].toInt(), 1); QCOMPARE(firstFrame("screen-002"), 0);
        QVERIFY(healthAtStart.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(session.status()["state"].toString(), "recording", 10000);
        QCOMPARE(healthAtStart, QStringList{"live"}); QVERIFY(!reconnectingAtStart);
        QVERIFY(firstFrame("screen-002") > 0); QVERIFY(firstFrame("camera") >= firstFrame("screen-002"));
        session.stop(); QTRY_VERIFY_WITH_TIMEOUT(!session.busy(), 5000);
        QCOMPARE(session.status()["state"].toString(), "saved");
    }
    void screenMonitorDecodesActualStreamAndDetectsStaleness() {
        QTemporaryDir dir; const auto file = dir.filePath("screen.ts");
        QProcess encoder; encoder.start("ffmpeg", {"-v", "error", "-f", "lavfi", "-i", "testsrc2=size=320x180:rate=15", "-t", "3", "-c:v", "libx264", "-preset", "ultrafast", "-g", "15", "-f", "mpegts", file});
        QVERIFY(encoder.waitForFinished(5000)); QCOMPARE(encoder.exitCode(), 0);
        QFile stream(file); QVERIFY(stream.open(QIODevice::ReadOnly));
        ScreenMonitor monitor; monitor.setEnabled(true); monitor.start();
        QCOMPARE(monitor.state(), "waiting");
        monitor.feed(stream.readAll());
        QTRY_VERIFY_WITH_TIMEOUT(monitor.frameNumber() > 5, 5000);
        QCOMPARE(monitor.image().width(), 640); QVERIFY(monitor.jpeg().startsWith(QByteArray::fromHex("ffd8")));
        QCOMPARE(monitor.state(), "live");
        QTRY_COMPARE_WITH_TIMEOUT(monitor.state(), "stalled", 5000);
        monitor.setEnabled(false); QCOMPARE(monitor.state(), "inactive"); QVERIFY(monitor.jpeg().isEmpty());
        monitor.stop(); monitor.start(); QCOMPARE(monitor.frameNumber(), 0); QVERIFY(monitor.image().isNull());
        monitor.stop();
    }
    void migrationKeepsExistingPreferences() {
        QTemporaryDir dir;
        const auto old = dir.filePath("old.json"), target = dir.filePath("new/settings.json");
        write(old, "{\"directory\":\"/Videos/My takes\",\"audio\":\"custom-microphone\"}");
        QVERIFY(Backend::importLegacySettings(old, target));
        QFile imported(target); QVERIFY(imported.open(QIODevice::ReadOnly));
        QCOMPARE(QJsonDocument::fromJson(imported.readAll()).object()["directory"].toString(), "/Videos/My takes"); imported.close();
        write(old, "{\"directory\":\"/different\"}");
        QVERIFY(Backend::importLegacySettings(old, target));
        QVERIFY(imported.open(QIODevice::ReadOnly)); QVERIFY(imported.readAll().contains("My takes")); imported.close();
        write(dir.filePath("broken.json"), "not json"); QString error;
        QVERIFY(!Backend::importLegacySettings(dir.filePath("broken.json"), dir.filePath("bad.json"), &error));
        QVERIFY(!QFileInfo::exists(dir.filePath("bad.json")));
    }
    void sourceSelectionAndDeviceTimestamps() {
        QJsonObject selected{{"cameraEnabled",false},{"screenEnabled",false},{"microphoneEnabled",false},{"desktopEnabled",false}};
        QString error; QVERIFY(!SessionRecorder::validateSources(selected,&error));
        selected["screenEnabled"] = true; selected["screenTarget"] = "portal";
        QVERIFY(SessionRecorder::validateSources(selected,&error));
        selected["screenQuality"] = "custom;unsafe"; QVERIFY(!SessionRecorder::validateSources(selected,&error));
        selected["screenQuality"] = "ultra"; QVERIFY(SessionRecorder::validateSources(selected,&error));
        selected["microphoneEnabled"] = true; selected["audio"] = "none";
        QVERIFY(!SessionRecorder::validateSources(selected,&error));
        QCOMPARE(SessionRecorder::packetTimestamp("[video] demuxer -> ist_index:0:0 type:video pkt_pts_time:1795556332.248325"),1795556332248325LL);
        QCOMPARE(SessionRecorder::packetTimestamp("demuxer+ffmpeg -> pkt_pts_time:0.2"),0LL);
    }
    void editingTimelinePreservesIndependentOffsets() {
        QJsonObject manifest{{"sources",QJsonArray{
            QJsonObject{{"id","screen"},{"kind","Video"},{"file","screen.mkv"},{"state","saved"},{"firstMonotonicUs",10000000},{"durationSeconds",3}},
            QJsonObject{{"id","camera"},{"kind","Video"},{"file","camera.mkv"},{"state","saved"},{"firstMonotonicUs",10200000},{"durationSeconds",2.8}}
        }}};
        const auto timeline = SessionRecorder::timeline(manifest,"/tmp/test take");
        const auto tracks=timeline["tracks"].toObject()["children"].toArray(); QCOMPARE(tracks.size(),2);
        const auto gap=tracks[1].toObject()["children"].toArray()[0].toObject(); QCOMPARE(gap["OTIO_SCHEMA"].toString(),"Gap.1");
        QCOMPARE(gap["source_range"].toObject()["duration"].toObject()["value"].toDouble(),12.0);
    }
    void screenPermissionFailureKeepsSessionMetadata() {
        QTemporaryDir dir; auto program=dir.filePath("screen-denied");
        write(program,"#!/bin/sh\necho 'Screen sharing permission denied' >&2\nexit 2\n");
        QVERIFY(QFile::setPermissions(program,QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
        SessionRecorder session(nullptr,program);
        QJsonObject selected{{"directory",dir.path()},{"cameraEnabled",false},{"screenEnabled",true},{"microphoneEnabled",false},{"desktopEnabled",false},{"screenTarget","portal"}};
        QVERIFY(session.start(selected)); QTRY_VERIFY(!session.busy());
        QCOMPARE(session.status()["state"].toString(),"error");
        QVERIFY(session.status()["error"].toString().contains("permission denied"));
        QFile metadata(session.status()["output"].toString()+"/session.json"); QVERIFY(metadata.open(QIODevice::ReadOnly));
        QCOMPARE(QJsonDocument::fromJson(metadata.readAll()).object()["state"].toString(),"incomplete");
    }
    void cameraFailureStopsOtherSelectedWorkers() {
        QTemporaryDir dir; const auto program = dir.filePath("fake-audio");
        write(program, "#!/bin/sh\nwhile read -r line; do [ \"$line\" = q ] && exit 0; done\n");
        QVERIFY(QFile::setPermissions(program, QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
        SessionRecorder session(nullptr, "gpu-screen-recorder", program);
        QSignalSpy camera(&session, &SessionRecorder::cameraStartRequested);
        QJsonObject selected{{"directory",dir.path()},{"cameraEnabled",true},{"screenEnabled",false},
            {"microphoneEnabled",true},{"audio","fake-mic"},{"desktopEnabled",true},{"desktopAudio","fake-monitor"}};
        QVERIFY(session.start(selected)); QCOMPARE(camera.count(), 1);
        session.cameraFinished("camera", 1, "Camera disconnected");
        QTRY_VERIFY_WITH_TIMEOUT(!session.busy(), 5000);
        QCOMPARE(session.status()["state"].toString(), "error");
        QCOMPARE(session.status()["error"].toString(), "Camera capture stopped unexpectedly.\nCamera disconnected");
        QCOMPARE(session.status()["sources"].toList().size(), 3);
    }
    void recoversTakeCreatedWithGroupWritableUmask() {
        QTemporaryDir dir;
        const auto program = scriptedScreenRecorder(dir, {});
        QVERIFY(!program.isEmpty());
        SessionRecorder session(nullptr, program);
        const auto previousMask = umask(0002);
        const auto restoreMask = qScopeGuard([previousMask] { umask(previousMask); });
        QVERIFY(session.start({{"directory", dir.path()}, {"cameraEnabled", false}, {"microphoneEnabled", false},
                               {"screenEnabled", true}, {"screenTarget", "DP-3"}}));
        QTRY_COMPARE(session.status()["state"].toString(), "recording");
        session.stop("Interrupted");
        QTRY_VERIFY(!session.busy());
        const auto take = session.status()["output"].toString();
        for (const auto &path : {take, take + "/session.json", take + "/timeline.otio"}) {
            QVERIFY2(QFileInfo::exists(path), qPrintable(path));
            QVERIFY2(!(QFile::permissions(path) & (QFile::WriteGroup | QFile::WriteOther)), qPrintable(path));
        }
        SessionRecorder recovery;
        QVERIFY(recovery.recover(dir.path()));
        QTRY_VERIFY(!recovery.busy());
        QCOMPARE(recovery.status()["state"].toString(), "saved");
    }
    void validatesAndRecoversAnInterruptedTake_data() {
        QTest::addColumn<bool>("moveTake");
        QTest::newRow("unchanged directory") << false;
        QTest::newRow("renamed directory") << true;
    }
    void validatesAndRecoversAnInterruptedTake() {
        QFETCH(bool, moveTake);
        QTemporaryDir dir;
        const QString video=dir.filePath("fixture.mkv");
        QProcess ffmpeg; ffmpeg.start("ffmpeg",{"-v","error","-f","lavfi","-i","testsrc2=size=64x64:rate=10","-t","0.5","-c:v","libx264",video});
        QVERIFY(ffmpeg.waitForFinished(5000)); QCOMPARE(ffmpeg.exitCode(),0);
        const QString take=dir.filePath("take-interrupted");
        QJsonObject manifest{{"schemaVersion",1},{"state","recording"},{"ownerPid",0},{"sources",QJsonArray{QJsonObject{{"id","screen"},{"kind","Video"},{"state","recording"},{"file","screen.partial.mkv"},{"firstMonotonicUs",1000000}}}}};
        createInterruptedTake(take, QJsonDocument(manifest).toJson());
        QVERIFY(QFile::copy(video,take+"/screen.partial.mkv"));
        SessionRecorder recovery; QVERIFY(recovery.recover(dir.path()));
        const QString recovered = moveTake ? dir.filePath("moved take #1") : take;
        if (moveTake) {
            QVERIFY(QDir().rename(take, recovered));
            QVERIFY(QDir().mkdir(take));
            write(take+"/session.json", "replacement");
            QCOMPARE(recovery.status()["output"].toString(), QDir(recovered).canonicalPath());
            QCOMPARE(recovery.status()["bytes"].toLongLong(), QFileInfo(video).size());
        }
        QTRY_VERIFY(!recovery.busy());
        QCOMPARE(recovery.status()["state"].toString(),"saved");
        QVERIFY(QFileInfo::exists(recovered+"/screen.mkv"));
        QFile timeline(recovered + "/timeline.otio");
        QVERIFY(timeline.open(QIODevice::ReadOnly));
        const auto tracks = QJsonDocument::fromJson(timeline.readAll()).object()["tracks"].toObject()["children"].toArray();
        QCOMPARE(tracks.size(), 1);
        const auto clips = tracks.first().toObject()["children"].toArray();
        QCOMPARE(clips.size(), 1);
        const auto media = clips.first().toObject()["media_references"].toObject()["DEFAULT_MEDIA"].toObject();
        const auto folder = QDir(recovered).canonicalPath();
        QCOMPARE(QUrl(media["target_url"].toString()).toLocalFile(), folder + "/screen.mkv");
        QCOMPARE(recovery.status()["output"].toString(), folder);
        QCOMPARE(recovery.status()["bytes"].toLongLong(), QFileInfo(video).size());
        QFile checkpoint(recovered+"/session.json");
        QVERIFY(checkpoint.open(QIODevice::ReadOnly));
        QCOMPARE(QJsonDocument::fromJson(checkpoint.readAll()).object()["state"].toString(), "complete");
        if (moveTake) {
            QFile replacement(take+"/session.json");
            QVERIFY(replacement.open(QIODevice::ReadOnly));
            QCOMPARE(replacement.readAll(), QByteArray("replacement"));
            QVERIFY(!QFileInfo::exists(take+"/timeline.otio"));
        }
    }
    void recoveryCleansOnlyAbandonedCameraConversions() {
        QTemporaryDir dir;
        const auto take = dir.filePath("take-interrupted");
        const QJsonObject source{{"id","camera"},{"type","camera"},{"kind","Video"},{"state","transcoding"},
            {"file","camera.mkv"},{"firstMonotonicUs",1000000}};
        const QJsonObject manifest{{"schemaVersion",1},{"state","transcoding"},{"sources",QJsonArray{source}}};
        createInterruptedTake(take, QJsonDocument(manifest).toJson());
        QProcess ffmpeg;
        ffmpeg.start("ffmpeg", {"-v","error","-f","lavfi","-i","testsrc2=size=64x64:rate=10",
            "-t","0.5","-c:v","libx264",take + "/camera.mkv"});
        QVERIFY(ffmpeg.waitForFinished(5000)); QCOMPARE(ffmpeg.exitCode(), 0);
        const auto bytes = QFileInfo(take + "/camera.mkv").size();
        // Simulate a crash while checking a conversion and one just after the rename.
        QTemporaryDir work(take + "/.hevc-XXXXXX"), renamed(take + "/.hevc-XXXXXX");
        QVERIFY(work.isValid() && renamed.isValid());
        work.setAutoRemove(false); renamed.setAutoRemove(false);
        for (const auto file : {"new.mkv", "before", "after"}) write(work.filePath(file), "scratch");
        write(renamed.filePath("before"), "scratch");
        const auto outside = dir.filePath("outside");
        QVERIFY(QDir().mkdir(outside));
        write(outside + "/new.mkv", "keep");
        QVERIFY(QFile::link(outside, take + "/.hevc-AbCdEf"));
        for (const auto folder : {".hevc-Aaaaaa", ".hevc-Bbbbbb", ".hevc-Cccccc", ".hevc-unrelated"}) {
            const auto path = take + "/" + folder;
            QVERIFY(QDir().mkdir(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
            write(path + "/new.mkv", "keep");
            if (QString(folder) != ".hevc-Aaaaaa") write(path + "/before", "keep");
        }
        QVERIFY(QFile::link(outside + "/new.mkv", take + "/.hevc-Aaaaaa/before"));
        write(take + "/.hevc-Bbbbbb/.notes", "keep");
        const auto shared = take + "/.hevc-Cccccc";
        QVERIFY(QFile::setPermissions(shared, QFile::permissions(shared) | QFile::WriteGroup));

        SessionRecorder recovery;
        QVERIFY(recovery.recover(dir.path()));
        // Recovery stays attached to the adopted directory even when the user moves it.
        const auto moved = dir.filePath("moved");
        QVERIFY(QDir().rename(take, moved));
        QTRY_VERIFY(!recovery.busy());
        QCOMPARE(recovery.status()["state"].toString(), "saved");
        QCOMPARE(QFileInfo(moved + "/camera.mkv").size(), bytes);
        QVERIFY(!QFileInfo::exists(moved + "/" + QFileInfo(work.path()).fileName()));
        QVERIFY(!QFileInfo::exists(moved + "/" + QFileInfo(renamed.path()).fileName()));
        QVERIFY(QFileInfo(moved + "/.hevc-AbCdEf").isSymLink());
        QVERIFY(QFileInfo(moved + "/.hevc-Aaaaaa/before").isSymLink());
        QVERIFY(QFileInfo::exists(outside + "/new.mkv"));
        for (const auto folder : {".hevc-Aaaaaa", ".hevc-Bbbbbb", ".hevc-Cccccc", ".hevc-unrelated"})
            QVERIFY(QFileInfo::exists(moved + "/" + folder + "/new.mkv"));
    }
    void recoveryUsesTheExactTranscodeFolder() {
        QTemporaryDir dir;
        const auto take = dir.filePath("take-interrupted");
        createInterruptedTake(take, R"({"schemaVersion":1,"state":"transcoding","transcodeFolder":".hevc-XyZ123","sources":[{"id":"camera","type":"camera","kind":"Video","file":"camera.mkv","firstMonotonicUs":1000000}]})");
        QProcess encoder;
        encoder.start("ffmpeg", {"-v","error","-f","lavfi","-i","testsrc2=size=64x64:rate=10",
            "-t","0.5","-c:v","libx264",take + "/camera.mkv"});
        QVERIFY(encoder.waitForFinished(5000)); QCOMPARE(encoder.exitCode(), 0);
        for (const auto name : {".hevc-XyZ123", ".hevc-backup"}) {
            const auto path = take + "/" + name;
            QVERIFY(QDir().mkdir(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
            write(path + "/new.mkv", "original");
            write(path + "/before", "timestamps");
        }
        SessionRecorder session;
        QVERIFY(session.recover(dir.path()));
        QTRY_VERIFY(!session.busy());
        QCOMPARE(session.status()["state"].toString(), "saved");
        QVERIFY(!QFileInfo::exists(take + "/.hevc-XyZ123"));
        QVERIFY(QFileInfo::exists(take + "/.hevc-backup/new.mkv"));
        QVERIFY(!session.status()["session"].toMap().contains("transcodeFolder"));
    }
    void failedRecoveryKeepsPartialConversion() {
        QTemporaryDir dir;
        const auto take = dir.filePath("take-interrupted");
        createInterruptedTake(take, R"({"schemaVersion":1,"state":"transcoding","sources":[{"id":"camera","kind":"Video","type":"camera","state":"transcoding","file":"camera.mkv"}]})");
        QTemporaryDir work(take + "/.hevc-XXXXXX");
        QVERIFY(work.isValid());
        write(work.filePath("new.mkv"), "only surviving copy");
        write(work.filePath("before"), "timestamps");
        SessionRecorder recovery;
        QVERIFY(recovery.recover(dir.path()));
        QTRY_VERIFY(!recovery.busy());
        QCOMPARE(recovery.status()["state"].toString(), "error");
        QVERIFY(QFileInfo::exists(work.filePath("new.mkv")));
    }
    void recoverySkipsUntrustedTakes_data() {
        QTest::addColumn<QString>("untrustedEntry");
        QTest::newRow("take link") << QString("take");
        QTest::newRow("manifest link") << QString("session.json");
        QTest::newRow("timeline link") << QString("timeline.otio");
        QTest::newRow("group writable take") << QString("permissions");
    }
    void recoverySkipsUntrustedTakes() {
        QFETCH(QString, untrustedEntry);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto take = dir.filePath(untrustedEntry == "take" ? "original" : "take-interrupted");
        const auto manifest = QJsonDocument(QJsonObject{{"schemaVersion",1},{"state","recording"},
            {"sources",QJsonArray{QJsonObject{{"file","screen.partial.mkv"},{"kind","Video"}}}}}).toJson();
        const auto metadata = take+"/session.json";
        createInterruptedTake(take, manifest);
        if (untrustedEntry == "take") QVERIFY(QFile::link(take, dir.filePath("take-link")));
        else if (untrustedEntry == "permissions")
            QVERIFY(QFile::setPermissions(take, QFile::permissions(take) | QFile::WriteGroup));
        else if (untrustedEntry == "session.json") {
            QVERIFY(QFile::rename(metadata, take+"/manifest"));
            QVERIFY(QFile::link(take+"/manifest", metadata));
        } else {
            write(take+"/note", "keep");
            QVERIFY(QFile::link(take+"/note", take+"/timeline.otio"));
        }
        SessionRecorder recovery;
        QVERIFY(!recovery.recover(dir.path()));
        QFile checkpoint(metadata);
        QVERIFY(checkpoint.open(QIODevice::ReadOnly));
        QCOMPARE(checkpoint.readAll(), manifest);
    }
    void validatesModesAndPaths() {
        auto s = settings(); QString error;
        QVERIFY(Backend::validSettings(s, &error));
        s["mode"] = "1920x1080@30/0:mjpeg"; QVERIFY(!Backend::validSettings(s, &error));
        s["mode"] = "1080p; rm anything"; QVERIFY(!Backend::validSettings(s, &error));
        s = settings(); s["directory"] = "relative"; QVERIFY(!Backend::validSettings(s, &error));
    }
    void nativeVideoCopiedAndInputsRemainLiteral() {
        auto args = CameraFeed::arguments(camera(), "/tmp/my clips/a.mkv", true);
        QVERIFY(args.contains("-n"));
        QCOMPARE(args[args.indexOf("-c:v") + 1], "copy");
        QVERIFY(args.contains("/tmp/my clips/a.mkv"));
        QVERIFY(!args.contains("pulse"));
        QVERIFY(args.contains("abs"));
        const auto audio = SessionRecorder::audioArguments("studio mic;$(false)", "/tmp/audio.wav", true);
        QVERIFY(audio.contains("studio mic;$(false)"));
        QVERIFY(audio.contains("pcm_s16le"));
        QCOMPARE(args.count("/dev/video0"), 1);
        QCOMPARE(args[args.indexOf("-vf") + 1], "fps=30,scale=640:-2");
    }
    void installedFfmpegAcceptsCameraOptions() {
        // FFmpeg checks every option against its file before opening the device,
        // so a camera that is not there still shows an option it would refuse.
        QTemporaryDir dir; auto source = camera(); source["device"] = dir.filePath("missing-camera");
        for (const bool recording : {false, true}) {
            QProcess ffmpeg; ffmpeg.setProcessChannelMode(QProcess::MergedChannels);
            ffmpeg.start("ffmpeg", CameraFeed::arguments(source, recording ? dir.filePath("a.mkv") : QString(), recording));
            QVERIFY(ffmpeg.waitForFinished(10000));
            const QString log = QString::fromUtf8(ffmpeg.readAll());
            QVERIFY2(log.contains("No such file or directory"), qPrintable(log));
            QVERIFY2(!log.contains("Error parsing options"), qPrintable(log));
        }
    }
    void silentRecordingHasNoAudioInput() {
        auto args = CameraFeed::arguments(camera(), "/tmp/a.mkv", true);
        QVERIFY(!args.contains("pulse")); QVERIFY(!args.contains("1:a:0"));
        auto preview = CameraFeed::arguments(camera(), {}, false);
        QVERIFY(!preview.contains("matroska")); QVERIFY(preview.contains("image2pipe"));
    }
    void meterParsesLiveMetadata() {
        QVERIFY(!Backend::parsePeak("not a meter"));
        QCOMPARE(*Backend::parsePeak("[Parsed_ametadata_1 @ 0xabcd] lavfi.astats.Overall.Peak_level=-18.25"), -18.25);
        QCOMPARE(*Backend::parsePeak("lavfi.astats.Overall.Peak_level=-inf"), -90.0);
        QCOMPARE(*Backend::parsePeak("lavfi.astats.Overall.Peak_level=2"), 0.0);
        QVERIFY(!Backend::parsePeak("lavfi.astats.Overall.Peak_level=nan"));
        QVERIFY(!Backend::parsePeak("lavfi.astats.Overall.Peak_level=invalid"));
    }
    void fullPaletteFollowsThemeReplacements() {
        QTemporaryDir dir; QDir(dir.path()).mkpath("theme");
        const QString path = dir.filePath("theme/colors.toml");
        write(path, "mode = \"dark\"\naccent = \"#e68e0d\"\nbackground = \"#121212\"\nforeground = \"#bebebe\"\n");
        write(dir.filePath("theme/shell.toml"), "[font]\nbase-size = 14\n[controls]\nnormal-fill-alpha = 0.12\n");
        Theme theme(dir.path());
        QCOMPARE(theme.colors()["background"].value<QColor>(), QColor("#121212"));
        QCOMPARE(theme.style()["fontSize"].toDouble(), 14.0);
        QSignalSpy spy(&theme, &Theme::changed);
        QSaveFile replacement(path); QVERIFY(replacement.open(QIODevice::WriteOnly));
        replacement.write("mode = \"light\"\naccent = \"#e68e0d\"\nbackground = \"#fafafa\"\nforeground = \"#242424\"\n"); QVERIFY(replacement.commit());
        QTRY_VERIFY(!theme.dark());
        QCOMPARE(theme.colors()["background"].value<QColor>(), QColor("#fafafa"));
        QCOMPARE(theme.colors()["foreground"].value<QColor>(), QColor("#242424"));
        QVERIFY(spy.count() > 0);
        write(dir.filePath("theme/shell.toml"), "[font]\nbase-size = 16\n");
        QTRY_COMPARE(theme.style()["fontSize"].toDouble(), 16.0);
    }
    void sharedPreviewDataCanRenderWithoutAnotherCamera() {
        QImage image(64, 36, QImage::Format_RGB32); image.fill(QColor("#e68e0d"));
        QByteArray jpeg; QBuffer buffer(&jpeg); QVERIFY(buffer.open(QIODevice::WriteOnly));
        QVERIFY(image.save(&buffer, "JPEG"));
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("cameraFrame", "data:image/jpeg;base64," + QString::fromLatin1(jpeg.toBase64()));
        QQmlComponent component(&engine);
        component.setData("import QtQuick\nImage { source: cameraFrame; cache: false }", QUrl());
        QScopedPointer<QObject> output(component.create()); QVERIFY2(output, qPrintable(component.errorString()));
        QTRY_COMPARE(output->property("status").toInt(), 1);
        QCOMPARE(output->property("implicitWidth").toInt(), 64);
    }
    void hardwareRecordingAndPreview() {
        using CameraEncoding::Encoder;
        auto s = camera();
        for (const auto &encoding : {QString("hevc"), QString("hevc-after")}) {
            s["encoding"] = encoding;
            QVERIFY(CameraFeed::valid(s, nullptr));
            QCOMPARE(Sources::sanitized({s}).first().toObject()["encoding"].toString(), encoding);
            QCOMPARE(CameraFeed::arguments(s, {}, false), CameraFeed::arguments(camera(), {}, false));
        }
        QCOMPARE(CameraFeed::arguments(s, "test.mkv", true), CameraFeed::arguments(camera(), "test.mkv", true));
        s["encoding"] = "hevc";
        QVERIFY(CameraFeed::arguments(s, "test.mkv", true).isEmpty());
        const auto preview = CameraFeed::arguments(camera(), {}, false);
        for (auto encoder : {Encoder::Nvenc422, Encoder::Nvenc, Encoder::Vaapi}) {
            const auto args = CameraFeed::arguments(s, "test.mkv", true, encoder);
            QCOMPARE(args.count("/dev/video0"), 1);
            QCOMPARE(args[args.indexOf("-c:v") + 1], encoder == Encoder::Vaapi ? "hevc_vaapi" : "hevc_nvenc");
            QVERIFY(args.contains("-debug_ts") && args.contains("passthrough") && args.contains("demux"));
            QVERIFY(args[args.indexOf("-vf") + 1].contains(encoder == Encoder::Nvenc422 ? "nv16" : "nv12"));
            QCOMPARE(args.mid(args.indexOf("test.mkv") + 1), preview.mid(preview.indexOf("-map")));
        }
    }
    void hardwareSelectionAndSettings() {
        using CameraEncoding::Encoder;
        QTemporaryDir dir;
        const auto program = dir.filePath("no-encoder"), path = dir.filePath("settings.json");
        const auto mode = camera()["mode"].toString();
        QVERIFY(script(program, "#!/bin/sh\ncase \"$*\" in *hevc_vaapi*) exit 0;; *) exit 1;; esac\n"));
        QVERIFY(CameraEncoding::detect(program, mode, QDeadlineTimer(3000), nullptr) == Encoder::Vaapi);
        QVERIFY(script(program, "#!/bin/sh\necho 'device unavailable' >&2\nexit 1\n"));
        const QVariantList plugged{QVariantMap{{"id","/dev/video0"},{"label","Camera"},{"modes",QVariantList{QVariantMap{{"id",mode}}}}}};
        write(path, QJsonDocument(QJsonObject{{"directory", dir.filePath("takes")}, {"audio","none"},
            {"microphoneEnabled",false},{"videoSources",QJsonArray{camera()}}}).toJson());
        {
            Backend backend(path, nullptr, "gpu-screen-recorder", program, [&] { return plugged; });
            QVERIFY(backend.handle({{"command","source-set"},{"id","camera"},{"settings",QJsonObject{{"encoding","hevc"}}}})["ok"].toBool());
            QVERIFY(!backend.start());
            const auto error = backend.status()["error"].toString();
            QVERIFY2(firstLine(error).contains("H.265") && error.contains("device unavailable"), qPrintable(error));
            QVERIFY(!QFileInfo::exists(dir.filePath("takes")));
            QVERIFY(backend.setSetting("encoding", "hevc-after"));
        }
        Backend again(path);
        QCOMPARE(again.settings()["encoding"].toString(), "hevc-after");
    }
    void postCaptureConversion_data() {
        QTest::addColumn<QString>("scenario");
        for (const auto name : {"success","multiple","unavailable","larger","corrupt","changed-pts","cancel","quit","incomplete"})
            QTest::newRow(name) << QString(name);
        if (qEnvironmentVariable("SOURCEROLL_HARDWARE") == "hevc") QTest::newRow("gpu") << QString("gpu");
    }
    void postCaptureConversion() {
        QFETCH(QString, scenario);
        QTemporaryDir dir;
        const auto fixture = dir.filePath("original.mkv");
        QProcess encoder;
        encoder.start("ffmpeg", {"-v","error","-f","lavfi","-i","testsrc2=size=320x180:rate=30",
            "-frames:v","36","-c:v","mjpeg","-pix_fmt","yuvj422p",fixture});
        QVERIFY(encoder.waitForFinished(10000)); QCOMPARE(encoder.exitCode(), 0);
        if (scenario == "gpu") {
            // Exercise both outputs of the live command with a real GPU but no camera.
            auto live = camera(); live["mode"] = "320x180@30/1:mjpeg"; live["encoding"] = "hevc";
            QString log;
            auto hardware = CameraEncoding::detect("ffmpeg", live["mode"].toString(), QDeadlineTimer(3500), &log);
            QVERIFY2(hardware != CameraEncoding::Encoder::None, qPrintable(log));
            auto args = CameraFeed::arguments(live, dir.filePath("live.mkv"), true, hardware);
            args = args.mid(0, args.indexOf("-timestamps")) + QStringList{"-i", fixture} + args.mid(args.indexOf("-map"));
            encoder.start("ffmpeg", args);
            QVERIFY(encoder.waitForFinished(10000));
            QVERIFY2(!encoder.exitCode(), encoder.readAllStandardError().constData());
            QVERIFY(encoder.readAllStandardOutput().startsWith(QByteArray::fromHex("ffd8")));
            QVERIFY(QFileInfo(dir.filePath("live.mkv")).size() > 0);
        }
        // Run real FFmpeg, replacing just NVENC with x265 on machines without a GPU.
        const auto program = dir.filePath("test-ffmpeg");
        QVERIFY(script(program, QByteArray("#!/usr/bin/python3\nscenario='") + scenario.toUtf8() + R"('
import os,sys,shutil,time
args=sys.argv[1:]
if "lavfi" in args:
    sys.exit(1 if scenario == 'unavailable' else 0)
if "hevc_nvenc" in args:
    if scenario in ('cancel','quit'): time.sleep(60)
    if scenario == 'corrupt':
        with open(args[-1],'wb') as f: f.write(b'invalid video')
        sys.exit(0)
    if scenario == 'larger':
        shutil.copyfile(args[args.index('-i')+1],args[-1])
        sys.exit(0)
    args[args.index('-vf')+1]='format=yuvj422p'
    args[args.index('-c:v'):args.index('-stats_enc_pre')]=['-c:v','libx265','-preset','ultrafast','-x265-params','pools=2']
elif scenario == 'changed-pts':
    with open('before','ab') as f: f.write(b'9999 1/1000\n')
os.execvp('ffmpeg',['ffmpeg']+args)
)"));
        SessionRecorder session(nullptr, "gpu-screen-recorder", "ffmpeg", "pw-dump", scenario == "gpu" ? "ffmpeg" : program);
        auto main = camera(); main["name"] = "Side view"; main["mode"] = "320x180@30/1:mjpeg"; main["encoding"] = "hevc-after";
        auto other = camera(); other["id"] = "camera-2"; other["device"] = "/dev/video1";
        if (scenario == "multiple" || scenario == "cancel") other["encoding"] = "hevc-after";
        connect(&session, &SessionRecorder::cameraStartRequested, this, [&](const QString &id, const QString &file) {
            QVERIFY(QFile::copy(fixture, file)); session.cameraTimestamp(id, QDateTime::currentMSecsSinceEpoch()*1000);
        });
        connect(&session, &SessionRecorder::cameraStopRequested, this, [&](const QString &id) { session.cameraFinished(id,0,{}); });
        QVERIFY(session.start({{"directory",dir.path()},{"microphoneEnabled",false},{"videoSources",QJsonArray{main, other}}}));
        session.stop(scenario == "incomplete" ? "Interrupted" : "");
        if (scenario == "cancel" || scenario == "quit") {
            QTRY_COMPARE_WITH_TIMEOUT(session.status()["state"].toString(), "transcoding", 5000);
            const auto folder = session.status()["session"].toMap()["transcodeFolder"].toString();
            QVERIFY(folder.startsWith(".hevc-"));
            QVERIFY(QDir(session.status()["output"].toString()).exists(folder));
            if (scenario == "quit") session.shutdown(); else session.stop();
        }
        QTRY_VERIFY_WITH_TIMEOUT(!session.busy(), 15000);
        const QDir take(session.status()["output"].toString());
        auto read = [](const QString &file) { QFile f(file); return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray(); };
        const auto manifest = QJsonDocument::fromJson(read(take.filePath("session.json"))).object();
        const auto source = manifest["sources"].toArray().first().toObject();
        QCOMPARE(manifest["state"].toString(), scenario == "incomplete" ? "incomplete" : "complete");
        QCOMPARE(source["file"].toString(), "side-view.mkv");
        QVERIFY(read(take.filePath("timeline.otio")).contains("side-view.mkv"));
        const auto second = read(take.filePath("camera-2.mkv"));
        if (scenario == "multiple") QVERIFY(!second.isEmpty() && second.size() < QFileInfo(fixture).size());
        else QCOMPARE(second, read(fixture));
        const auto output = read(take.filePath("side-view.mkv"));
        QVERIFY(!output.isEmpty());
        const auto probe = source["probe"].toObject();
        QCOMPARE(probe["format"].toObject()["size"].toString().toLongLong(), output.size());
        QVERIFY(!manifest.contains("transcodeFolder"));
        const bool converted = scenario == "success" || scenario == "multiple" || scenario == "gpu";
        if (converted) {
            QVERIFY2(output.size() < QFileInfo(fixture).size(), qPrintable(manifest["warning"].toString()));
        } else {
            QCOMPARE(output, read(fixture));
            if (scenario != "incomplete") QVERIFY(manifest["warning"].toString().contains("kept its original"));
            if (scenario == "changed-pts") QVERIFY(manifest["warning"].toString().contains("timestamps"));
        }
        QCOMPARE(probe["streams"].toArray().first().toObject()["codec_name"].toString(), converted ? "hevc" : "mjpeg");
        QVERIFY(take.entryList({".hevc-*"}, QDir::Hidden | QDir::Dirs).isEmpty());
    }
    void rawAndCompressedModesEncodeCorrectly() {
        auto s = camera(); s["mode"] = "1920x1080@30/1:yuyv422";
        auto args = CameraFeed::arguments(s, "/tmp/a.mkv", true);
        QCOMPARE(args[args.indexOf("-c:v") + 1], "libx264");
        s = camera(); s["encoding"] = "h264";
        args = CameraFeed::arguments(s, "/tmp/a.mkv", true);
        QVERIFY(args.contains("18")); QVERIFY(!args.contains("copy"));
    }
    void settingsAreAtomicAndMissingDeviceFails() {
        QTemporaryDir dir; Backend backend(dir.filePath("settings.json"));
        QVERIFY(backend.setSetting("audio", "none"));
        QFile file(dir.filePath("settings.json")); QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(QJsonDocument::fromJson(file.readAll()).object()["audio"].toString(), "none");
        QVERIFY(!backend.setSetting("unknown", "value"));
        QVERIFY(!backend.setSetting("monitorLayout", "diagonal")); QVERIFY(backend.setSetting("monitorLayout", "stacked"));
        QCOMPARE(backend.settings()["monitorLayout"].toString(), "stacked");
        QVERIFY(backend.setSetting("camera", "/dev/sourceroll-does-not-exist"));
        QVERIFY(!backend.start()); QCOMPARE(backend.status()["state"].toString(), "error");
        QVERIFY(!backend.status()["recording"].toBool());
    }
    void themeAndLanguageFollowFiles() {
        QTemporaryDir dir; QDir(dir.path()).mkpath("theme");
        write(dir.filePath("theme/colors.toml"), "accent = \"#112233\"\n");
        Theme theme(dir.path()); QCOMPARE(theme.accent(), "#112233");
        write(dir.filePath("language"), "da\n");
        write(dir.filePath("da.json"), "{\"Open\":\"Åbn\"}");
        Translator translator(dir.filePath("language"), dir.path());
        QCOMPARE(translator.language(), "da"); QCOMPARE(translator.translate("Main", "Open"), "Åbn");
        write(dir.filePath("language"), "en\n");
        QTRY_COMPARE(translator.language(), "en");
        QVERIFY(translator.translate("Main", "Open").isNull());
    }
    void twoRealMonitorsRecordTogether() {
        // Opt-in, because it captures this machine's own monitors: a few seconds of each,
        // into a temporary folder that is removed when the test ends.
        if (qEnvironmentVariable("SOURCEROLL_HARDWARE") != "monitors") QSKIP("Set SOURCEROLL_HARDWARE=monitors to record two real monitors for a few seconds.");
        QTemporaryDir dir; const auto path = dir.filePath("settings.json");
        write(path, QJsonDocument(QJsonObject{{"directory",dir.filePath("takes")},{"audio","none"},{"microphoneEnabled",false},{"desktopEnabled",false},{"videoSources",QJsonArray{}}}).toJson());
        Backend backend(path);
        QStringList monitors;
        for (const auto &screen : backend.screens()) if (screen.toMap()["id"] != "portal") monitors << screen.toMap()["id"].toString();
        if (monitors.size() < 2) QSKIP("Needs two connected monitors.");
        const auto first = backend.addSource("screen"), second = backend.addSource("screen");
        QVERIFY(backend.setSourceSetting(first, "target", monitors[0])); QVERIFY(backend.setSourceSetting(second, "target", monitors[1]));
        QVERIFY(backend.setSourceSetting(second, "name", "Second monitor")); QVERIFY(backend.setSourceSetting(second, "fps", 30));
        auto state = [&](const QString &id) {
            for (const auto &value : backend.status()["videoSources"].toList()) if (value.toMap()["id"] == id) return value.toMap();
            return QVariantMap();
        };
        // Both monitors preview without a permission prompt.
        backend.setWindowVisible(true);
        QTRY_VERIFY_WITH_TIMEOUT(backend.frame(first) > 0 && backend.frame(second) > 0, 20000);
        QVERIFY(!backend.status()["screenSelecting"].toBool());
        QVERIFY(backend.start());
        QTRY_COMPARE_WITH_TIMEOUT(backend.status()["state"].toString(), "recording", 30000);
        QTest::qWait(3000);
        QVERIFY2(backend.status()["warning"].toString().isEmpty(), qPrintable(backend.status()["warning"].toString()));
        QVERIFY(state(first)["recording"].toBool()); QVERIFY(state(second)["recording"].toBool());
        QCOMPARE(state(first)["health"].toString(), "live"); QCOMPARE(state(second)["health"].toString(), "live");
        QVERIFY(backend.frame(first) > 0); QVERIFY(backend.frame(second) > 0);
        backend.stop();
        QTRY_VERIFY_WITH_TIMEOUT(!backend.status()["recording"].toBool(), 30000);
        QVERIFY2(backend.status()["error"].toString().isEmpty(), qPrintable(backend.status()["error"].toString()));
        QCOMPARE(backend.status()["state"].toString(), "saved");
        const auto take = backend.status()["output"].toString();
        QVERIFY(QFileInfo::exists(take + "/screen.mkv")); QVERIFY(QFileInfo::exists(take + "/second-monitor.mkv")); QVERIFY(QFileInfo::exists(take + "/timeline.otio"));
        for (const auto &value : backend.status()["sources"].toList()) {
            const auto source = value.toMap(); const auto video = source["probe"].toMap()["streams"].toList().value(0).toMap();
            QCOMPARE(source["state"].toString(), "saved"); QVERIFY(source["durationSeconds"].toDouble() > 2);
            qInfo().noquote() << QString("%1: %2 x %3, %4 s, starts at %5 s").arg(source["file"].toString()).arg(video["width"].toInt()).arg(video["height"].toInt())
                .arg(source["durationSeconds"].toDouble(), 0, 'f', 2).arg(source["startOffsetSeconds"].toDouble(), 0, 'f', 3);
        }
        backend.setWindowVisible(false);
    }
    void realWindowDrivesTheRealBackend() {
        // The window's other test runs against a stand-in. This one checks the window
        // and the real backend agree on names, calls and signals, end to end.
        QTemporaryDir dir; const auto program = fakeScreenRecorder(dir); QVERIFY(!program.isEmpty());
        write(dir.filePath("language"), "en\n");
        const auto path = dir.filePath("settings.json");
        write(path, QJsonDocument(QJsonObject{{"directory",dir.filePath("takes")},{"audio","none"},{"microphoneEnabled",false},{"desktopEnabled",false},{"videoSources",QJsonArray{
            QJsonObject{{"id","screen"},{"kind","screen"},{"name",""},{"enabled",true},{"target","DP-3"},{"fps",60},{"quality","very_high"}},
            QJsonObject{{"id","camera"},{"kind","camera"},{"name",""},{"enabled",false},{"device",""},{"mode",""},{"encoding","original"}}}}}).toJson());
        Theme theme(dir.path()); Translator translator(dir.filePath("language"));
        Backend backend(path, nullptr, program);
        QQmlApplicationEngine engine;
        engine.addImageProvider("preview", new BackendPreview(&backend));
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("initialVisible", true);
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) { for (const auto &e : errors) warnings << e.toString(); });
        engine.load(QUrl("qrc:/Main.qml")); QVERIFY(!engine.rootObjects().isEmpty());
        auto window = qobject_cast<QQuickWindow *>(engine.rootObjects().first()); QVERIFY(window);
        window->requestActivate(); QTest::qWait(300);
        auto item = [&](const QString &name) { return visualChild(window->contentItem(), name); };
        auto press = [&](const QString &name) { auto button = item(name); QVERIFY2(button, qPrintable(name)); QVERIFY(QMetaObject::invokeMethod(button, "clicked")); };
        // Showing the window starts the preview of the enabled monitor; the camera is off and has no pane.
        QVERIFY(item("monitor-screen")); QVERIFY(item("monitor-screen")->isVisible()); QVERIFY(!item("monitor-camera")->isVisible());
        QTRY_VERIFY_WITH_TIMEOUT(item("monitor-screen")->property("imageSource").toString().startsWith("image://preview/screen/"), 10000);
        QTRY_COMPARE(item("monitor-screen")->property("feedState").toString(), "live");
        QCOMPARE(item("cameraChoice-camera")->property("count").toInt(), backend.cameras().size());
        // Adding a screen opens its picker and, once approved, shows it next to the first.
        press("addScreen");
        QTRY_VERIFY(item("monitor-screen-2"));
        QVERIFY(backend.status()["screenSelecting"].toBool());
        QTRY_VERIFY_WITH_TIMEOUT(!item("monitor-screen-2")->property("imageSource").toString().isEmpty(), 10000);
        QVERIFY(!backend.status()["screenSelecting"].toBool());
        // A name typed in the window reaches the settings, the pane and, later, the file.
        item("name-screen-2")->forceActiveFocus();
        for (const char key : QByteArray("Left monitor")) QTest::keyClick(window, key);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_COMPARE(item("monitor-screen-2")->property("sourceLabel").toString(), "Left monitor");
        QTRY_VERIFY(!window->property("typing").toBool());
        // Point it at a monitor instead: the preview follows without another prompt. (A picked
        // screen only counts as recording once PipeWire shows its link, which a stand-in never has.)
        QVERIFY(backend.setSourceSetting("screen-2", "target", "HDMI-A-1"));
        QTRY_COMPARE_WITH_TIMEOUT(item("monitor-screen-2")->property("feedState").toString(), "live", 10000);
        QVERIFY(!backend.status()["screenSelecting"].toBool());
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_COMPARE_WITH_TIMEOUT(backend.status()["state"].toString(), "recording", 15000);
        QTRY_VERIFY_WITH_TIMEOUT(item("monitor-screen")->property("recording").toBool() && item("monitor-screen-2")->property("recording").toBool(), 5000);
        QVERIFY(!item("name-screen-2")->isEnabled()); QVERIFY(!item("addScreen")->isEnabled());
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_VERIFY_WITH_TIMEOUT(!backend.status()["recording"].toBool(), 15000);
        QCOMPARE(backend.status()["state"].toString(), "saved");
        const auto take = backend.status()["output"].toString();
        QVERIFY(QFileInfo::exists(take + "/screen.mkv")); QVERIFY(QFileInfo::exists(take + "/left-monitor.mkv"));
        QTRY_VERIFY(item("name-screen-2")->isEnabled());
        press("remove-screen-2");
        QTRY_VERIFY(!item("monitor-screen-2")); QVERIFY(backend.settings()["videoSources"].toList().size() == 2);
        QVERIFY(QMetaObject::invokeMethod(&backend, "copyText", Q_ARG(QString, "Camera preview failed. <full log>")));
        QCOMPARE(QGuiApplication::clipboard()->text(), "Camera preview failed. <full log>");
        window->setProperty("allowQuit", true); QVERIFY(window->close());
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }
    void realQmlKeyboardHideAndScreenshots() {
        QTemporaryDir dir; write(dir.filePath("language"), "en\n");
        Theme theme(dir.path()); Translator translator(dir.filePath("language"));
        qApp->installTranslator(&translator);
        DemoBackend backend;
        QQmlApplicationEngine engine;
        engine.addImageProvider("preview", new DemoPreview);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("initialVisible", true);
        connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) { for (const auto &e : errors) warnings << e.toString(); });
        engine.load(QUrl("qrc:/Main.qml")); QVERIFY(!engine.rootObjects().isEmpty());
        auto window = qobject_cast<QQuickWindow *>(engine.rootObjects().first()); QVERIFY(window);
        window->requestActivate(); QTest::qWait(300);
        auto item = [&](const QString &name) { return visualChild(window->contentItem(), name); };
        auto click = [&](QQuickItem *target) { QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, target->mapToScene(QPointF(target->width()/2, target->height()/2)).toPoint()); };
        // Controls further down the source list can sit below the fold, so they are pressed directly.
        auto press = [&](const QString &name) { auto button = item(name); QVERIFY2(button, qPrintable(name)); QVERIFY(QMetaObject::invokeMethod(button, "clicked")); };
        auto screenMonitor = item("monitor-screen"); QVERIFY2(screenMonitor, qPrintable(warnings.join('\n')));
        auto cameraMonitor = item("monitor-camera"); QVERIFY(cameraMonitor);
        QVERIFY(screenMonitor->isVisible()); QVERIFY(cameraMonitor->isVisible()); QVERIFY(!item("monitorEmpty")->isVisible());
        QCOMPARE(screenMonitor->property("imageSource").toString(), "image://preview/screen/1");
        const auto screenImage = screenMonitor->property("imageSource");
        screenMonitor->setProperty("imageSource", "");
        QSignalSpy selection(&backend, &DemoBackend::screenChoiceRequested);
        click(screenMonitor);
        QCOMPARE(selection.count(), 1); QCOMPARE(backend.chosen.last(), "screen");
        screenMonitor->setProperty("imageSource", screenImage);
        for (const QString &view : {QString("screen"), QString("camera"), QString("all")}) {
            auto button = item("monitor" + view.left(1).toUpper() + view.mid(1)); QVERIFY(button);
            click(button);
            QTRY_COMPARE(window->property("monitorView").toString(), view);
            QCOMPARE(screenMonitor->isVisible(), view != "camera");
            QCOMPARE(cameraMonitor->isVisible(), view != "screen");
        }
        auto layoutButton = item("monitorLayout"); QVERIFY(layoutButton);
        QVERIFY(screenMonitor->y() == cameraMonitor->y()); // wide window starts side by side
        for (const QString &layout : {QString("stacked"), QString("side")}) {
            click(layoutButton);
            QTRY_COMPARE(backend.monitorLayout, layout);
            QTRY_COMPARE(screenMonitor->y() == cameraMonitor->y(), layout == "side");
            QCOMPARE(screenMonitor->x() == cameraMonitor->x(), layout == "stacked");
        }
        // Each camera source lists the devices and, below, the modes of the one it uses.
        auto cameraChoice = item("cameraChoice-camera"); QVERIFY(cameraChoice);
        QCOMPARE(cameraChoice->property("currentIndex").toInt(), 0);
        QCOMPARE(backend.rescans, 0);
        click(cameraChoice);
        QTRY_COMPARE(backend.rescans, 1); // opening the list looks for cameras plugged in since
        QTest::qWait(50); QTest::keyClick(window, Qt::Key_Down); QTest::keyClick(window, Qt::Key_Return);
        auto popup = cameraChoice->property("popup").value<QObject *>(); QVERIFY(popup);
        QTRY_VERIFY(!popup->property("visible").toBool());
        QTRY_COMPARE(backend.source("camera")["device"].toString(), "overhead");
        QTRY_COMPARE(cameraChoice->property("currentIndex").toInt(), 1);
        QCOMPARE(backend.source("camera")["mode"].toString(), "720");
        // A choice the recorder turns down falls back to the stored one.
        QTest::qWait(250); click(cameraChoice);
        QTest::qWait(50); QTest::keyClick(window, Qt::Key_Down); QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!popup->property("visible").toBool());
        QTRY_COMPARE(cameraChoice->property("currentIndex").toInt(), 1);
        QCOMPARE(backend.source("camera")["device"].toString(), "overhead");
        QTest::qWait(250); window->contentItem()->forceActiveFocus();

        auto encoding = item("cameraEncoding-camera"); QVERIFY(encoding);
        QCOMPARE(encoding->property("count").toInt(), 4);
        for (const auto &choice : {QString("hevc"), QString("hevc-after")}) {
            const int index = Sources::cameraEncodings.indexOf(choice);
            encoding->setProperty("currentIndex", index);
            QVERIFY(QMetaObject::invokeMethod(encoding, "activated", Q_ARG(int, index)));
            QTRY_COMPARE(backend.source("camera")["encoding"].toString(), choice);
            QCOMPARE(encoding->property("selected").toInt(), index);
        }

        // Add a second screen: it gets a pane, a switch and its own settings, and opens its picker.
        press("addScreen");
        QTRY_VERIFY(item("monitor-screen-2"));
        QCOMPARE(backend.chosen.last(), "screen-2");
        QCOMPARE(item("monitor-screen-2")->property("sourceLabel").toString(), "Screen 2");
        QCOMPARE(item("switch-screen-2")->property("text").toString(), "Screen 2");
        QVERIFY(item("source-screen-2")); QVERIFY(item("monitor-screen-2")->isVisible());
        screenMonitor = item("monitor-screen"); cameraMonitor = item("monitor-camera"); QVERIFY(screenMonitor); QVERIFY(cameraMonitor);
        // Typing a name is not a shortcut: Space, Q and ? stay in the field.
        auto name = item("name-screen-2"); QVERIFY(name);
        QCOMPARE(name->property("hint").toString(), "Screen 2");
        name->forceActiveFocus(); QTRY_VERIFY(window->property("typing").toBool());
        for (const char key : QByteArray("Left monitor Q?")) QTest::keyClick(window, key);
        QVERIFY(!backend.recording); QVERIFY(!window->property("helpVisible").toBool());
        QVERIFY(!window->findChild<QObject *>("quitDialog")->property("visible").toBool());
        QCOMPARE(name->property("text").toString(), "Left monitor Q?");
        for (int i = 0; i < 3; ++i) QTest::keyClick(window, Qt::Key_Backspace);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_COMPARE(backend.source("screen-2")["name"].toString(), "Left monitor");
        QTRY_COMPARE(item("monitor-screen-2")->property("sourceLabel").toString(), "Left monitor");
        QCOMPARE(item("switch-screen-2")->property("text").toString(), "Left monitor");
        QTRY_VERIFY(!window->property("typing").toBool()); // Enter gave the keyboard back
        // Its switch takes it out of the take and the monitor, and brings it back.
        click(item("switch-screen-2"));
        QTRY_VERIFY(!backend.source("screen-2")["enabled"].toBool()); QTRY_VERIFY(!item("monitor-screen-2")->isVisible());
        // While another source's picker is open, a picked screen cannot be switched on, since that
        // would leave it on without a selection. Other switches stay usable.
        backend.selecting = true; emit backend.statusChanged();
        QTRY_VERIFY(!item("switch-screen-2")->isEnabled()); QVERIFY(item("switch-camera")->isEnabled()); QVERIFY(item("switch-screen")->isEnabled());
        backend.selecting = false; emit backend.statusChanged();
        QTRY_VERIFY(item("switch-screen-2")->isEnabled());
        const int picks = backend.chosen.size();
        click(item("switch-screen-2"));
        QTRY_VERIFY(backend.source("screen-2")["enabled"].toBool()); QTRY_VERIFY(item("monitor-screen-2")->isVisible());
        QCOMPARE(backend.chosen.size(), picks + 1); // a picked screen has to be approved again
        // The view buttons filter by kind, whatever the number of sources.
        click(item("monitorScreen"));
        QTRY_VERIFY(!cameraMonitor->isVisible()); QVERIFY(screenMonitor->isVisible()); QVERIFY(item("monitor-screen-2")->isVisible());
        click(item("monitorAll")); QTRY_VERIFY(cameraMonitor->isVisible());

        QTest::keyClick(window, Qt::Key_Space); QTRY_VERIFY(backend.recording);
        QTRY_VERIFY(item("monitor-screen-2")->property("recording").toBool());
        auto displayWarning = item("displayWarning"); QVERIFY(displayWarning);
        auto captureWarning = item("captureWarning"); QVERIFY(captureWarning);
        QVERIFY(!displayWarning->isVisible());
        backend.displayWarning = "OmaControl is open during screen recording.";
        backend.warning = "Screen capture interrupted. Reconnecting…"; emit backend.statusChanged();
        QTRY_VERIFY(displayWarning->isVisible()); QTRY_VERIFY(captureWarning->isVisible());
        QCOMPARE(displayWarning->property("text").toString(), backend.displayWarning);
        backend.displayWarning.clear(); backend.warning.clear(); emit backend.statusChanged();
        QTRY_VERIFY(!displayWarning->isVisible()); QTRY_VERIFY(!captureWarning->isVisible());
        // An error shows its first line; the log below it waits behind Details, and Copy takes both.
        auto copyError = item("errorCopy"); QVERIFY(copyError); QVERIFY(!copyError->isVisible());
        const QString log = QString("Option rejected by this FFmpeg; move it before the file it belongs to.\n").repeated(30);
        backend.error = "Camera preview failed.\n" + log;
        emit backend.statusChanged();
        QTRY_VERIFY(copyError->isVisible()); QCOMPARE(item("errorText")->property("text").toString(), "Camera preview failed.");
        QVERIFY(item("errorDetails")->isVisible()); QVERIFY(!item("errorLog")->isVisible());
        QTest::qWait(50); click(item("errorDetails"));
        QTRY_VERIFY(item("errorLog")->isVisible());
        QTRY_VERIFY(item("errorLog")->height() > 0 && item("errorLog")->height() <= 120);
        QVERIFY(item("errorLog")->property("contentHeight").toReal() > item("errorLog")->height());
        // Even in the smallest window the open log leaves the record button in view.
        const int height = window->height(); window->setHeight(window->minimumHeight());
        auto bottom = [&] { auto record = item("record"); return record->mapToScene(QPointF(0, record->height())).y(); };
        QTRY_COMPARE(window->height(), window->minimumHeight());
        QTRY_VERIFY2(bottom() <= window->height(), qPrintable(QString::number(bottom())));
        const auto detailsShot = qEnvironmentVariable("SOURCE_RECORD_SCREENSHOT");
        if (!detailsShot.isEmpty()) QVERIFY(window->grabWindow().save(QFileInfo(detailsShot).absolutePath() + "/error-details.png"));
        window->setHeight(height); QTRY_COMPARE(window->height(), height); QTest::qWait(50);
        click(copyError);
        QCOMPARE(backend.copied, backend.error);
        QCOMPARE(copyError->property("text").toString(), "Copied");
        QTRY_COMPARE_WITH_TIMEOUT(copyError->property("text").toString(), QString("Copy"), 3000);
        // Another error starts folded, one without a log has nothing to unfold, and a long one is still cut.
        backend.error = QString("The output folder cannot be used. ").repeated(60); emit backend.statusChanged();
        QTRY_VERIFY(!item("errorLog")->isVisible()); QVERIFY(!item("errorDetails")->isVisible());
        QTRY_VERIFY(item("errorText")->property("truncated").toBool());
        backend.previewError = "Screen preview stopped.\nThe decoder exited.";
        emit backend.statusChanged();
        QTRY_VERIFY(item("previewError-cameraCopy")->isVisible());
        QCOMPARE(item("previewError-cameraText")->property("text").toString(), "Screen preview stopped.");
        press("previewError-cameraDetails"); QTRY_VERIFY(item("previewError-cameraLog")->isVisible());
        press("previewError-cameraCopy");
        QCOMPARE(backend.copied, backend.previewError);
        backend.error.clear(); backend.previewError.clear(); emit backend.statusChanged();
        QTRY_VERIFY(!copyError->isVisible()); QTRY_VERIFY(!item("previewError-cameraCopy")->isVisible());
        QTest::keyClick(window, Qt::Key_Space); QTRY_VERIFY(!backend.recording);
        auto screenshot = window->grabWindow(); QVERIFY(!screenshot.isNull());
        QString path = qEnvironmentVariable("SOURCE_RECORD_SCREENSHOT");
        if (!path.isEmpty()) QVERIFY(screenshot.save(path));
        write(dir.filePath("language"), "da\n"); QTRY_COMPARE(translator.language(), "da"); QTest::qWait(150);
        QCOMPARE(item("switch-camera")->property("text").toString(), "Kamera"); // unnamed sources follow the language
        QCOMPARE(item("switch-screen-2")->property("text").toString(), "Left monitor");
        if (!path.isEmpty()) QVERIFY(window->grabWindow().save(QFileInfo(path).absolutePath() + "/screenshot-da.png"));
        // Removing sources takes their panes with them, down to an empty monitor.
        press("remove-screen-2");
        QTRY_VERIFY(!item("monitor-screen-2")); QVERIFY(!item("source-screen-2")); QVERIFY(item("monitor-screen"));
        press("remove-screen"); press("remove-camera");
        QTRY_VERIFY(!item("monitor-camera")); QTRY_VERIFY(item("monitorEmpty")->isVisible());
        QVERIFY(!item("monitorLayout")->isVisible());
        press("addCamera");
        QTRY_VERIFY(item("monitor-camera")); QVERIFY(!item("monitorEmpty")->isVisible());
        QTest::keyClick(window, Qt::Key_Escape); QTRY_VERIFY(!window->isVisible());
        window->show(); QTest::qWait(50);
        QVERIFY(!window->close()); QVERIFY(!window->isVisible());
        window->show(); window->setProperty("allowQuit", true);
        QVERIFY(window->close());
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        qApp->removeTranslator(&translator);
        QGuiApplication::setLayoutDirection(Qt::LeftToRight);
    }
};

QTEST_MAIN(RecorderTests)
#include "sourceroll_tests.moc"
