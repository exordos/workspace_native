#include "native-message-dust.h"

#include <QPainter>
#include <QQuickItemGrabResult>
#include <QQuickWindow>
#include <QRandomGenerator>
#include <algorithm>
#include <cmath>

namespace {

constexpr QSizeF SnapshotLimit(640, 480);

QRgb blendGrain(QRgb destination, QRgb source, int opacity)
{
    const int alpha = qAlpha(source) * opacity / 255;
    const int background = 255 - alpha;
    return qRgba((qRed(source) * opacity + qRed(destination) * background) / 255,
                 (qGreen(source) * opacity + qGreen(destination) * background) / 255,
                 (qBlue(source) * opacity + qBlue(destination) * background) / 255,
                 alpha + qAlpha(destination) * background / 255);
}

}

NativeMessageDust::NativeMessageDust(QQuickItem *parent) : QQuickPaintedItem(parent)
{
    setAcceptedMouseButtons(Qt::NoButton);
}

void NativeMessageDust::setProgress(qreal progress)
{
    if (m_progress == progress) return;
    m_progress = progress;
    update();
    emit progressChanged();
}

bool NativeMessageDust::capture(QQuickItem *source, QPointF position, QRectF visibleRect)
{
    clear();
    if (!source || source->width() < 1 || source->height() < 1) return false;
    const auto sourceSize = source->size();
    visibleRect = visibleRect.intersected(source->boundingRect());
    if (visibleRect.isEmpty()) return false;
    m_messageSize = visibleRect.size();
    const bool cropped = visibleRect != source->boundingRect();
    const qreal scale = std::min({1.0, SnapshotLimit.width() / sourceSize.width(),
                                 SnapshotLimit.height() / sourceSize.height()});
    const auto captureSize = cropped ? sourceSize.boundedTo(SnapshotLimit) : sourceSize * scale;
    const QSize target = captureSize.toSize().expandedTo(QSize(1, 1));
    const auto result = source->grabToImage(target);
    if (!result) return false;
    m_capture = result.data();

    setPosition(position + visibleRect.topLeft() - QPointF(Margin, Margin));
    setSize(m_messageSize + QSizeF(2 * Margin, 2 * Margin));
    // Keep the grab result alive until the scene graph posts its completion.
    // A route change or a missed snapshot deadline only cancels presentation.
    auto *lifetime = new QObject(source->window());
    connect(result.data(), &QQuickItemGrabResult::ready, lifetime,
        [dust = QPointer<NativeMessageDust>(this), result, lifetime, cropped, sourceSize, visibleRect] {
            lifetime->deleteLater();
            if (!dust || dust->m_capture != result.data()) return;
            dust->m_capture.clear();
            auto image = result->image();
            if (cropped && !image.isNull()) {
                // Qt grabs the whole item into a bounded texture. Map the
                // viewport intersection to it and retain only those pixels.
                const qreal scaleX = image.width() / sourceSize.width();
                const qreal scaleY = image.height() / sourceSize.height();
                const QRectF sample(visibleRect.x() * scaleX, visibleRect.y() * scaleY,
                                    visibleRect.width() * scaleX, visibleRect.height() * scaleY);
                const qreal grainScale = std::min({image.devicePixelRatio(),
                    SnapshotLimit.width() / visibleRect.width(), SnapshotLimit.height() / visibleRect.height()});
                const auto grainSize = (visibleRect.size() * grainScale).toSize().expandedTo(QSize(1, 1));
                image = image.copy(sample.toAlignedRect().intersected(image.rect()))
                    .scaled(grainSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            }
            dust->m_snapshot = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
            dust->m_snapshot.setDevicePixelRatio(1);
            dust->m_scale = dust->m_snapshot.width() / dust->m_messageSize.width();
            dust->prepareGrains();
            dust->update();
            emit dust->snapshotReady(!dust->m_snapshot.isNull());
        });
    return true;
}

void NativeMessageDust::clear()
{
    m_capture.clear();
    m_snapshot = {};
    m_grains.clear();
    setProgress(0);
    update();
}

void NativeMessageDust::prepareGrains()
{
    if (m_snapshot.isNull()) return;
    constexpr int ParticleBudget = 18000;
    const int width = m_snapshot.width(), height = m_snapshot.height();
    m_step = std::max(1, qCeil(std::sqrt(qreal(width * height) / ParticleBudget)));
    m_grains.reserve(size_t(qCeil(qreal(width) / m_step) * qCeil(qreal(height) / m_step)));
    QRandomGenerator random(0xb24e19d6u);
    for (int y = 0; y < height; y += m_step) {
        for (int x = 0; x < width; x += m_step) {
            const int sampleX = std::min(width - 1, x + random.bounded(m_step));
            const int sampleY = std::min(height - 1, y + random.bounded(m_step));
            const QRgb color = m_snapshot.pixel(sampleX, sampleY);
            // Random release times break up the leading edge of the wave.
            const float release = float(0.31 * x / width + 0.32 * random.generateDouble());
            m_grains.push_back({{x, y}, color, release, random.bounded(79) - 46,
                                31 + random.bounded(70)});
        }
    }
}

void NativeMessageDust::paint(QPainter *painter)
{
    if (m_snapshot.isNull() || m_progress >= 1) return;
    const QRectF message(QPointF(Margin, Margin), m_messageSize);
    if (m_progress == 0) {
        painter->drawImage(message, m_snapshot);
        return;
    }

    const int margin = qCeil(Margin * m_scale);
    const auto frameSize = m_snapshot.size() + QSize(2 * margin, 2 * margin);
    QImage frame(frameSize, QImage::Format_ARGB32_Premultiplied);
    frame.fill(Qt::transparent);
    {
        QPainter background(&frame);
        background.setCompositionMode(QPainter::CompositionMode_Source);
        background.drawImage(QPoint(margin, margin), m_snapshot);
    }

    // Keep unreleased pixels in place. Erase every released tile before
    // compositing the drifting particles so overlaps are visible.
    for (const auto &grain : m_grains) {
        if (m_progress <= grain.release) continue;
        const int right = std::min(m_snapshot.width(), grain.origin.x() + m_step);
        const int bottom = std::min(m_snapshot.height(), grain.origin.y() + m_step);
        for (int y = grain.origin.y(); y < bottom; ++y) {
            auto *line = reinterpret_cast<QRgb *>(frame.scanLine(y + margin)) + margin;
            std::fill(line + grain.origin.x(), line + right, 0u);
        }
    }
    for (const auto &grain : m_grains) {
        if (m_progress <= grain.release || !qAlpha(grain.color)) continue;
        const qreal age = (m_progress - grain.release) / (1 - grain.release);
        const qreal travel = age * (0.32 + 0.68 * age) * m_scale;
        const int x = margin + grain.origin.x() + qRound(grain.drift * travel);
        const int y = margin + grain.origin.y() - qRound(grain.rise * travel);
        const int opacity = qRound(255 * (1 - age) * (1 - age));
        auto *line = reinterpret_cast<QRgb *>(frame.scanLine(y));
        line[x] = blendGrain(line[x], grain.color, opacity);
        if (m_step > 1 && age < 0.55) {
            line[x + 1] = blendGrain(line[x + 1], grain.color, opacity);
            auto *below = reinterpret_cast<QRgb *>(frame.scanLine(y + 1));
            below[x] = blendGrain(below[x], grain.color, opacity);
        }
    }
    const qreal scaleX = message.width() / m_snapshot.width();
    const qreal scaleY = message.height() / m_snapshot.height();
    painter->drawImage(QRectF(Margin - margin * scaleX, Margin - margin * scaleY,
                             frame.width() * scaleX, frame.height() * scaleY), frame);
}
