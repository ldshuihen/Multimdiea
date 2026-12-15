#pragma once

#include <QFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QObject>
#include <QPointer>
#include <QString>
#include <vector>

namespace mm {

struct WhisperModelCatalogEntry {
    QString id;
    QString displayName;
    QString fileName;
    QString sizeHint;
};

class WhisperModelDownloader : public QObject {
    Q_OBJECT
public:
    explicit WhisperModelDownloader(QObject* parent = nullptr);
    ~WhisperModelDownloader() override;

    [[nodiscard]] static std::vector<WhisperModelCatalogEntry> catalog();
    [[nodiscard]] static QString modelsDirectory();

    void startDownload(const QString& fileName, bool useChinaMirror = true);
    void cancel();

signals:
    void downloadProgress(qint64 bytesReceived, qint64 bytesTotal);
    void downloadFinished(bool success, const QString& savedPath, const QString& errorMessage);

private:
    QNetworkAccessManager m_nam;
    QPointer<QNetworkReply> m_reply;
    QFile* m_outFile = nullptr;
    QString m_tempPath;
    QString m_finalPath;
    bool m_cancelled = false;
};

} // namespace mm
