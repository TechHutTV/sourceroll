#pragma once

#include <QDeadlineTimer>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QTimer>
#include <memory>

namespace CameraEncoding {
enum class Encoder { None, Nvenc422, Nvenc, Vaapi };
QStringList device(Encoder encoder);
QStringList options(Encoder encoder, bool mjpeg);
// A listed FFmpeg encoder may have no usable device. Try an actual frame at the selected size.
Encoder detect(const QString &program, const QString &mode, QDeadlineTimer deadline, QString *log);
}

// One validated camera file at a time. Only a smaller, verified file can replace it.
class CameraTranscode : public QObject {
    Q_OBJECT
public:
    explicit CameraTranscode(QObject *parent = nullptr, const QString &program = "ffmpeg");
    ~CameraTranscode() override;
    void start(const QString &file, const QString &mode, const QJsonObject &original);
    void cancel();
    int progress() const { return m_progress; }
signals:
    void workCreated(const QString &name);
    void finished(const QJsonObject &probe, const QString &warning);
private:
    enum Stage { Encoding, Probing, Decoding };
    void run(Stage stage, const QString &program, const QStringList &args);
    void readProgress();
    void processFinished(bool ok);
    void finish(const QString &warning);
    bool matches() const;
    QString m_program, m_file;
    QJsonObject m_original, m_result;
    std::unique_ptr<QTemporaryDir> m_work;
    QProcess m_process;
    QTimer m_timeout;
    Stage m_stage = Encoding;
    int m_progress = 0;
    qint64 m_lastTimeUs = -1;
    bool m_cancelled = false;
    QByteArray m_lines;
    quint64 m_inode = 0, m_device = 0;
    qint64 m_modified = 0;
};
