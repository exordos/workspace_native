#pragma once

#include <QNetworkAccessManager>
#include <QPointer>
#include <QUrl>
#include <QVariantMap>

class QHostAddress;
class QNetworkReply;

namespace workspace {

bool isPublicMailImageAddress(const QHostAddress &address);
QUrl allowedMailImageUrl(const QString &source);
QString mailRasterDataUrl(const QByteArray &bytes);

// This manager never shares Workspace authentication, cookies, proxies or cache.
class MailRemoteImages final : public QObject
{
    Q_OBJECT

public:
    explicit MailRemoteImages(QObject *parent = nullptr);
    ~MailRemoteImages() override;
    void start(const QStringList &urls);
    void retire();
    // Test seam: stand in for fetched rasters. The real fetch is SSRF-guarded
    // (public https only) and the test server is loopback, so QML-level
    // remote-image corridors inject their completed results instead.
    void preloadForTest(const QVariantMap &images);
    QVariantMap images() const { return m_images; }

signals:
    void changed();

private:
    void next();
    void fetch(const QUrl &url, int redirects, quint64 generation);
    QNetworkAccessManager m_manager;
    QPointer<QNetworkReply> m_reply;
    QUrl m_original;
    QList<QUrl> m_pending;
    QVariantMap m_images;
    qsizetype m_budget = 0;
    int m_dns = -1;
    quint64 m_generation = 0;
};

} // namespace workspace
