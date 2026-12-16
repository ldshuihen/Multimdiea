#include "WhisperModelDownloader.hpp"

#include <QDir>
#include <QNetworkRequest>
#include <QStandardPaths>
#include <QUrl>

namespace mm {

WhisperModelDownloader::WhisperModelDownloader(QObject* parent)
    : QObject(parent) {}

WhisperModelDownloader::~WhisperModelDownloader() {
    cancel();
}

std::vector<WhisperModelCatalogEntry> WhisperModelDownloader::catalog() {
    return {
        {QStringLiteral("tiny"),           QStringLiteral("ggml-tiny.bin (多语言极速版 ~75 MB)"),              QStringLiteral("ggml-tiny.bin"),              QStringLiteral("75 MB")},
        {QStringLiteral("base"),           QStringLiteral("ggml-base.bin (多语言均衡版 ~142 MB)"),             QStringLiteral("ggml-base.bin"),              QStringLiteral("142 MB")},
        {QStringLiteral("small"),          QStringLiteral("ggml-small.bin (多语言高精度 ~466 MB)"),            QStringLiteral("ggml-small.bin"),             QStringLiteral("466 MB")},
        {QStringLiteral("medium"),         QStringLiteral("ggml-medium.bin (多语言高精专业版 ~1.5 GB)"),       QStringLiteral("ggml-medium.bin"),            QStringLiteral("1.5 GB")},
        {QStringLiteral("large-v3-turbo"), QStringLiteral("ggml-large-v3-turbo-q5_0.bin (最新高速高精 ~574 MB)"), QStringLiteral("ggml-large-v3-turbo-q5_0.bin"), QStringLiteral("574 MB")},
        {QStringLiteral("tiny.en"),        QStringLiteral("ggml-tiny.en.bin (纯英文极速 ~75 MB)"),             QStringLiteral("ggml-tiny.en.bin"),           QStringLiteral("75 MB")},
        {QStringLiteral("base.en"),        QStringLiteral("ggml-base.en.bin (纯英文均衡 ~142 MB)"),            QStringLiteral("ggml-base.en.bin"),           QStringLiteral("142 MB")}
    };
}

QString WhisperModelDownloader::modelsDirectory() {
    const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    const QString dir = QDir(appData).filePath(QStringLiteral("models"));
    QDir().mkpath(dir);
    return dir;
}

void WhisperModelDownloader::cancel() {
    m_cancelled = true;
    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
        m_reply->deleteLater();
        m_reply = nullptr;
    }
    if (m_outFile) {
        m_outFile->close();
        delete m_outFile;
        m_outFile = nullptr;
    }
    if (!m_tempPath.isEmpty()) {
        QFile::remove(m_tempPath);
        m_tempPath.clear();
    }
}

void WhisperModelDownloader::startDownload(const QString& fileName, bool useChinaMirror) {
    cancel();
    m_cancelled = false;

    const QString dir = modelsDirectory();
    m_finalPath = QDir(dir).filePath(fileName);
    m_tempPath = m_finalPath + QStringLiteral(".part");
    QFile::remove(m_tempPath);

    m_outFile = new QFile(m_tempPath, this);
    if (!m_outFile->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        delete m_outFile;
        m_outFile = nullptr;
        emit downloadFinished(false, {}, QStringLiteral("无法创建本地模型文件：%1").arg(m_tempPath));
        return;
    }

    const QString host = useChinaMirror
        ? QStringLiteral("https://hf-mirror.com")
        : QStringLiteral("https://huggingface.co");
    const QUrl url(QStringLiteral("%1/ggerganov/whisper.cpp/resolve/main/%2").arg(host, fileName));

    QNetworkRequest req(url);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(60000);

    m_reply = m_nam.get(req);
    connect(m_reply, &QNetworkReply::readyRead, this, [this]() {
        if (m_reply && m_outFile) {
            const QByteArray chunk = m_reply->readAll();
            if (!chunk.isEmpty() && m_outFile->write(chunk) != chunk.size()) {
                cancel();
                emit downloadFinished(false, {}, QStringLiteral("写入模型文件失败（磁盘空间不足或无写入权限）"));
            }
        }
    });
    connect(m_reply, &QNetworkReply::downloadProgress,
            this, &WhisperModelDownloader::downloadProgress);
    connect(m_reply, &QNetworkReply::finished, this, [this]() {
        QNetworkReply* reply = m_reply;
        m_reply = nullptr;
        if (m_outFile) {
            m_outFile->flush();
            m_outFile->close();
            delete m_outFile;
            m_outFile = nullptr;
        }
        if (reply) reply->deleteLater();

        if (m_cancelled) {
            QFile::remove(m_tempPath);
            emit downloadFinished(false, {}, QStringLiteral("下载已取消"));
            return;
        }

        if (!reply || reply->error() != QNetworkReply::NoError || !QFileInfo::exists(m_tempPath) ||
            QFileInfo(m_tempPath).size() < 1024 * 1024) {
            QFile::remove(m_tempPath);
            emit downloadFinished(false, {}, reply ? reply->errorString() : QStringLiteral("下载失败"));
            return;
        }

        QFile::remove(m_finalPath);
        if (!QFile::rename(m_tempPath, m_finalPath)) {
            QFile::remove(m_tempPath);
            emit downloadFinished(false, {}, QStringLiteral("重命名模型文件失败"));
            return;
        }
        emit downloadFinished(true, m_finalPath, QString());
    });
}

} // namespace mm
