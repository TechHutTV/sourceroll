#include "cameraencoding.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStorageInfo>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <unistd.h>

using CameraEncoding::Encoder;

QStringList CameraEncoding::device(Encoder encoder) {
    return encoder == Encoder::Vaapi ? QStringList{"-init_hw_device", "vaapi=va", "-filter_hw_device", "va"} : QStringList{};
}

QStringList CameraEncoding::options(Encoder encoder, bool mjpeg) {
    const bool vaapi = encoder == Encoder::Vaapi, use422 = encoder == Encoder::Nvenc422;
    const QString format = use422 ? "nv16" : "nv12";
    QString filter = mjpeg ? "scale=out_range=full,format=" : "format=";
    filter += format;
    if (vaapi) filter += ",hwupload";
    QStringList args{"-vf", filter, "-fps_mode", "passthrough", "-enc_time_base", "demux"};
    if (mjpeg) args << "-color_range" << "pc";
    if (vaapi) args << "-c:v" << "hevc_vaapi" << "-rc_mode" << "CQP" << "-qp" << "18";
    else args << "-c:v" << "hevc_nvenc" << "-profile:v" << (use422 ? "rext" : "main")
              << "-preset" << "p6" << "-tune" << "hq" << "-rc" << "vbr" << "-cq" << "18" << "-b:v" << "0";
    return args;
}

Encoder CameraEncoding::detect(const QString &program, const QString &mode, QDeadlineTimer deadline, QString *log) {
    const bool mjpeg = mode.endsWith(":mjpeg");
    const QString pixel = mjpeg ? "yuvj422p" : mode.endsWith(":yuyv422") ? "yuyv422" : "yuv420p";
    const QString input = QString("color=s=%1:r=%2,format=%3").arg(mode.section('@', 0, 0),
        mode.section('@', 1).section(':', 0, 0), pixel);
    for (const auto encoder : {Encoder::Nvenc422, Encoder::Nvenc, Encoder::Vaapi}) {
        if (deadline.hasExpired()) break;
        if (encoder == Encoder::Nvenc422 && pixel == "yuv420p") continue;
        QProcess test;
        QStringList args{"-nostdin", "-v", "error"};
        args << device(encoder) << "-f" << "lavfi" << "-i" << input << "-frames:v" << "1"
             << options(encoder, mjpeg) << "-f" << "null" << "-";
        test.start(program, args);
        if (!test.waitForFinished(int(deadline.remainingTime()))) {
            test.kill(); test.waitForFinished(500);
            if (log) *log += test.errorString();
            break;
        }
        if (test.exitStatus() == QProcess::NormalExit && !test.exitCode()) return encoder;
        if (log) *log += QString::fromUtf8(test.readAllStandardError()).left(500);
    }
    return Encoder::None;
}

CameraTranscode::CameraTranscode(QObject *parent, const QString &program) : QObject(parent), m_program(program) {
    m_process.setChildProcessModifier([] { prctl(PR_SET_PDEATHSIG, SIGKILL); if (getppid() == 1) _exit(1); });
    m_timeout.setSingleShot(true);
    connect(&m_timeout, &QTimer::timeout, &m_process, &QProcess::kill);
    connect(&m_process, &QProcess::readyReadStandardOutput, this, &CameraTranscode::readProgress);
    connect(&m_process, &QProcess::readyReadStandardError, this, [this] { m_process.readAllStandardError(); });
    connect(&m_process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        processFinished(!code && status == QProcess::NormalExit);
    });
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) processFinished(false);
    });
}

CameraTranscode::~CameraTranscode() {
    m_process.disconnect(this);
    if (m_process.state() != QProcess::NotRunning) { m_process.kill(); m_process.waitForFinished(1000); }
}

void CameraTranscode::cancel() {
    m_cancelled = true;
    if (m_process.state() != QProcess::NotRunning) m_process.kill();
}

static qint64 modified(const struct stat &s) { return qint64(s.st_mtim.tv_sec) * 1000000000 + s.st_mtim.tv_nsec; }

void CameraTranscode::start(const QString &file, const QString &mode, const QJsonObject &original) {
    m_file = file; m_original = original; m_result = {}; m_progress = 0; m_cancelled = false;
    struct stat s{};
    if (lstat(QFile::encodeName(file).constData(), &s) || !S_ISREG(s.st_mode) || s.st_nlink != 1 ||
        s.st_size != original["format"].toObject()["size"].toString().toLongLong() || original["streams"].toArray().size() != 1)
        return finish(tr("The camera file changed."));
    m_inode = s.st_ino; m_device = s.st_dev; m_modified = modified(s);
    const auto encoder = CameraEncoding::detect(m_program, mode, QDeadlineTimer(3000), nullptr);
    if (encoder == Encoder::None) return finish(tr("No working H.265 hardware encoder was found."));
    m_work = std::make_unique<QTemporaryDir>(QFileInfo(file).absolutePath() + "/.hevc-XXXXXX");
    if (!m_work->isValid()) return finish(tr("Could not create a temporary folder."));
    emit workCreated(QFileInfo(m_work->path()).fileName());
    QStringList args{"-nostdin", "-n", "-v", "error", "-xerror", "-progress", "pipe:1"};
    args << CameraEncoding::device(encoder) << "-i" << file << "-map" << "0:v:0"
         << CameraEncoding::options(encoder, mode.endsWith(":mjpeg"))
         << "-stats_enc_pre" << "before" << "-stats_enc_pre_fmt" << "{pts} {tb}" << "new.mkv";
    run(Encoding, m_program, args);
}

void CameraTranscode::run(Stage stage, const QString &program, const QStringList &args) {
    m_stage = stage; m_lines.clear(); m_lastTimeUs = -1;
    m_process.setWorkingDirectory(m_work->path());
    m_timeout.start(30000);
    m_process.start(program, args);
}

void CameraTranscode::readProgress() {
    if (m_stage == Probing) return;
    m_lines += m_process.readAllStandardOutput();
    int end;
    while ((end = m_lines.indexOf('\n')) >= 0) {
        const auto line = m_lines.left(end); m_lines.remove(0, end + 1);
        if (!line.startsWith("out_time_us=")) continue;
        const auto timeUs = line.mid(12).toLongLong();
        if (timeUs <= m_lastTimeUs) continue;
        m_lastTimeUs = timeUs;
        const double duration = m_original["format"].toObject()["duration"].toString().toDouble();
        const int percent = int(qBound(0.0, 50.0 * timeUs / (duration * 1e6), 49.0));
        m_progress = (m_stage == Decoding ? 50 : 0) + percent;
        m_timeout.start();
        if (m_stage == Encoding && QStorageInfo(m_file).bytesAvailable() < 256LL * 1024 * 1024) m_process.kill();
    }
}

// Compare the actual presentation times, including gaps, without keeping a long take in memory.
static bool sameFrames(const QTemporaryDir &work) {
    QFile before(work.filePath("before")), after(work.filePath("after"));
    if (!before.open(QIODevice::ReadOnly) || !after.open(QIODevice::ReadOnly) ||
        !before.size() || before.size() != after.size()) return false;
    while (!before.atEnd()) {
        const auto chunk = before.read(65536);
        if (chunk.isEmpty() || chunk != after.read(chunk.size())) return false;
    }
    return after.atEnd() && before.error() == QFile::NoError && after.error() == QFile::NoError;
}

bool CameraTranscode::matches() const {
    const auto streams = m_result["streams"].toArray();
    if (streams.size() != 1) return false;
    const auto before = m_original["streams"].toArray().first().toObject(), after = streams.first().toObject();
    if (after["codec_name"] != "hevc" || after["codec_type"] != "video") return false;
    for (const char *key : {"width", "height", "r_frame_rate"}) if (before[key] != after[key]) return false;
    const auto a = m_original["format"].toObject(), b = m_result["format"].toObject();
    return a["start_time"] == b["start_time"] && a["duration"] == b["duration"];
}

void CameraTranscode::processFinished(bool ok) {
    m_timeout.stop();
    if (m_cancelled) return finish(tr("Conversion cancelled."));
    if (!ok) return finish(tr("H.265 conversion or verification failed."));
    if (m_stage == Encoding) {
        const auto bytes = QFileInfo(m_work->filePath("new.mkv")).size();
        if (bytes <= 0 || bytes >= QFileInfo(m_file).size()) return finish(tr("The H.265 file was not smaller."));
        return run(Probing, "ffprobe", {"-v", "error", "-show_entries", "stream=codec_type,codec_name,width,height,r_frame_rate:format=duration,start_time,size", "-of", "json", "new.mkv"});
    }
    if (m_stage == Probing) {
        m_result = QJsonDocument::fromJson(m_process.readAllStandardOutput()).object();
        if (!matches()) return finish(tr("The H.265 file did not match the recording."));
        return run(Decoding, m_program, {"-nostdin", "-v", "error", "-xerror", "-progress", "pipe:1", "-i", "new.mkv",
            "-fps_mode", "passthrough", "-enc_time_base", "demux", "-stats_enc_pre", "after", "-stats_enc_pre_fmt", "{pts} {tb}", "-f", "null", "-"});
    }
    if (!sameFrames(*m_work)) return finish(tr("The frame timestamps changed."));
    // Only replace the validated file we started from. A crash before this rename leaves it intact.
    struct stat s{};
    QFile output(m_work->filePath("new.mkv"));
    if (!output.open(QIODevice::ReadOnly) || output.size() != m_result["format"].toObject()["size"].toString().toLongLong() ||
        fsync(output.handle()) != 0 ||
        lstat(QFile::encodeName(m_file).constData(), &s) || s.st_ino != m_inode || s.st_dev != m_device ||
        modified(s) != m_modified || s.st_nlink != 1 || s.st_size != m_original["format"].toObject()["size"].toString().toLongLong() ||
        rename(QFile::encodeName(output.fileName()).constData(), QFile::encodeName(m_file).constData()))
        return finish(tr("Could not replace the camera file safely."));
    finish({});
}

void CameraTranscode::finish(const QString &warning) {
    m_work.reset();
    emit finished(warning.isEmpty() ? m_result : QJsonObject{}, warning);
}
