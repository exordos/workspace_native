#include "mail-remote-images.h"

#include <QBuffer>
#include <QHostAddress>
#include <QHostInfo>
#include <QImageReader>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSet>

#include <algorithm>
#include <memory>

namespace workspace {
namespace {

constexpr qsizetype ImageBytes = 2 * 1024 * 1024;
constexpr qsizetype BatchBytes = 8 * 1024 * 1024;

} // namespace

QUrl allowedMailImageUrl(const QString &source)
{
    const QUrl url(source, QUrl::StrictMode);
    const auto host = url.host();
    if (source.size() > 4096 || !url.isValid() || url.scheme() != QLatin1String("https")
        || url.port(443) != 443 || !url.userInfo().isEmpty() || !host.contains(QLatin1Char('.'))
        || QHostAddress(host).protocol() != QAbstractSocket::UnknownNetworkLayerProtocol) {
        return {};
    }
    return url.adjusted(QUrl::RemoveFragment);
}

bool isPublicMailImageAddress(const QHostAddress &address)
{
    if (!address.isGlobal() || address.isPrivateUse() || address.isMulticast())
        return false;
    bool ipv4 = false;
    address.toIPv4Address(&ipv4);
    if (ipv4) {
        if (address.protocol() != QAbstractSocket::IPv4Protocol)
            return false;
        static const QList<QPair<QHostAddress, int>> excluded{
            {QHostAddress("0.0.0.0"), 8}, {QHostAddress("100.64.0.0"), 10},
            {QHostAddress("192.0.0.0"), 24}, {QHostAddress("192.0.2.0"), 24},
            {QHostAddress("198.18.0.0"), 15}, {QHostAddress("198.51.100.0"), 24},
            {QHostAddress("203.0.113.0"), 24}, {QHostAddress("240.0.0.0"), 4}};
        for (const auto &subnet : excluded)
            if (address.isInSubnet(subnet))
                return false;
        return true;
    }
    return address.protocol() == QAbstractSocket::IPv6Protocol
        && address.isInSubnet(QHostAddress("2000::"), 3)
        && !address.isInSubnet(QHostAddress("2001::"), 23)
        && !address.isInSubnet(QHostAddress("2001:db8::"), 32)
        && !address.isInSubnet(QHostAddress("2002::"), 16)
        && !address.isInSubnet(QHostAddress("3fff::"), 20);
}

QString mailRasterDataUrl(const QByteArray &bytes)
{
    if (bytes.isEmpty() || bytes.size() > ImageBytes)
        return {};
    QBuffer buffer;
    buffer.setData(bytes);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    const auto format = reader.format().toLower();
    const auto dims = reader.size();
    if ((format != "png" && format != "jpeg" && format != "gif" && format != "webp")
        || !dims.isValid() || qint64(dims.width()) * dims.height() > 16'000'000) {
        return {};
    }
    return QStringLiteral("data:image/") + QString::fromLatin1(format)
        + QStringLiteral(";base64,") + QString::fromLatin1(bytes.toBase64());
}

MailRemoteImages::MailRemoteImages(QObject *parent) : QObject(parent)
{
    m_manager.setProxy(QNetworkProxy::NoProxy);
}

MailRemoteImages::~MailRemoteImages()
{
    blockSignals(true);
    retire();
}

void MailRemoteImages::retire()
{
    ++m_generation;
    if (m_dns >= 0)
        QHostInfo::abortHostLookup(m_dns);
    m_dns = -1;
    if (m_reply) {
        auto *reply = m_reply.data();
        m_reply.clear();
        reply->abort();
    }
    m_pending.clear();
    m_original.clear();
    m_budget = 0;
    if (!m_images.isEmpty()) {
        m_images.clear();
        emit changed();
    }
}

void MailRemoteImages::preloadForTest(const QVariantMap &images)
{
    if (images.isEmpty())
        return;
    for (auto entry = images.cbegin(); entry != images.cend(); ++entry)
        m_images.insert(entry.key(), entry.value());
    emit changed();
}

void MailRemoteImages::start(const QStringList &urls)
{
    retire();
    QSet<QUrl> seen;
    for (const auto &entry : urls.first(qMin(qsizetype(40), urls.size()))) {
        const auto url = allowedMailImageUrl(entry);
        if (!url.isEmpty() && !seen.contains(url)) {
            seen.insert(url);
            m_pending.append(url);
        }
    }
    next();
}

void MailRemoteImages::next()
{
    if (m_pending.isEmpty() || m_budget >= BatchBytes)
        return;
    m_original = m_pending.takeFirst();
    fetch(m_original, 0, m_generation);
}

void MailRemoteImages::fetch(const QUrl &url, int redirects, quint64 generation)
{
    m_dns = QHostInfo::lookupHost(url.host(), this, [this, url, redirects, generation](const QHostInfo &host) {
        if (generation != m_generation)
            return;
        m_dns = -1;
        const auto addresses = host.addresses();
        if (addresses.isEmpty()
            || std::any_of(addresses.cbegin(), addresses.cend(), [](const QHostAddress &ip) {
                return !isPublicMailImageAddress(ip);
            })) {
            next();
            return;
        }
        // Pin the validated address; still validate TLS against the original
        // host and send that host as the HTTP authority. Never follow a
        // redirect without repeating this validation.
        QUrl pinned = url;
        pinned.setHost(addresses.first().toString());
        QNetworkRequest request(pinned);
        const auto hostName = QUrl::toAce(url.host());
        request.setPeerVerifyName(QString::fromLatin1(hostName));
        request.setRawHeader("Host", hostName);
        request.setRawHeader("Accept", "image/png,image/jpeg,image/gif,image/webp");
        request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
        request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        request.setTransferTimeout(8000);
        request.setRawHeader("Connection", "close");
        m_manager.clearConnectionCache();
        auto *reply = m_manager.get(request);
        m_reply = reply;
        const auto limit = qMin(ImageBytes, BatchBytes - m_budget);
        reply->setReadBufferSize(limit + 1);
        auto bytes = std::make_shared<QByteArray>();
        connect(reply, &QNetworkReply::readyRead, this, [reply, bytes, limit] {
            bytes->append(reply->read(limit - bytes->size() + 1));
            if (bytes->size() > limit)
                reply->abort();
        });
        connect(reply, &QNetworkReply::finished, this, [this, reply, bytes, limit, url, redirects, generation] {
            reply->deleteLater();
            if (generation != m_generation)
                return;
            m_reply.clear();
            const auto code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (code >= 300 && code < 400 && redirects < 3) {
                const auto redirect = reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
                if (redirect.isValid() && !redirect.isEmpty()) {
                    const auto candidate = allowedMailImageUrl(url.resolved(redirect).toString(QUrl::FullyEncoded));
                    if (!candidate.isEmpty()) {
                        fetch(candidate, redirects + 1, generation);
                        return;
                    }
                }
            } else if (reply->error() == QNetworkReply::NoError && code == 200 && bytes->size() <= limit) {
                bytes->append(reply->read(limit - bytes->size() + 1));
                if (bytes->size() <= limit) {
                    const auto dataUrl = mailRasterDataUrl(*bytes);
                    if (!dataUrl.isEmpty()) {
                        m_budget += bytes->size();
                        m_images.insert(m_original.toString(QUrl::FullyEncoded), dataUrl);
                        const QPointer<MailRemoteImages> self(this);
                        emit changed();
                        if (!self || generation != m_generation)
                            return;
                    }
                }
            }
            next();
        });
    });
}

} // namespace workspace
