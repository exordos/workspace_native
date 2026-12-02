#include "native-message-dust.h"

#include <QPainter>
#include <QQuickItemGrabResult>
#include <algorithm>
#include <cmath>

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

bool NativeMessageDust::capture(QQuickItem *source, QPointF position)
{
    clear();
    if (!source || source->width() < 1 || source->height() < 1) return false;
    m_messageSize = source->size();
    const QSize target = m_messageSize.boundedTo(QSizeF(640, 320)).toSize();
    m_capture = source->grabToImage(target);
    if (!m_capture) return false;

    setPosition(position - QPointF(Margin, Margin));
    setSize(m_messageSize + QSizeF(2 * Margin, 2 * Margin));
    connect(m_capture.get(), &QQuickItemGrabResult::ready, this, [this] {
        m_snapshot = m_capture->image();
        m_capture.clear();
        update();
        emit snapshotReady(!m_snapshot.isNull());
    });
    return true;
}

void NativeMessageDust::clear()
{
    m_capture.clear();
    m_snapshot = {};
    setProgress(0);
    update();
}

void NativeMessageDust::paint(QPainter *painter)
{
    if (m_snapshot.isNull() || m_progress >= 1) return;
    const QRectF message(QPointF(Margin, Margin), m_messageSize);
    if (m_progress == 0) {
        painter->drawImage(message, m_snapshot);
        return;
    }

    // Sample a bounded grid from the actual bubble, including its text and
    // media. Tiles drift apart, shrink and fade with a slight spread in timing.
    const int columns = std::clamp(int(message.width() / 4), 1, 26);
    const int rows = std::clamp(int(message.height() / 4), 1, 13);
    const qreal width = message.width() / columns;
    const qreal height = message.height() / rows;
    for (int row = 0; row < rows; ++row) {
        for (int column = 0; column < columns; ++column) {
            const int seed = column * 71 + row * 173;
            const qreal delay = (seed % 11) * 0.02;
            const qreal elapsed = std::clamp((m_progress - delay) / (1 - delay), 0.0, 1.0);
            const qreal travel = std::sqrt(elapsed);
            const QPointF drift(travel * (seed % 91 - 39), -travel * (8 + seed % 42));
            const QSizeF size(width * (1 - elapsed * 0.84), height * (1 - elapsed * 0.84));
            const QPointF origin = message.topLeft() + QPointF(column * width, row * height);
            const QRectF fragment(origin + drift + QPointF((width - size.width()) / 2,
                                                           (height - size.height()) / 2), size);
            const QRectF sample(column * m_snapshot.width() / qreal(columns),
                                row * m_snapshot.height() / qreal(rows),
                                m_snapshot.width() / qreal(columns), m_snapshot.height() / qreal(rows));
            painter->setOpacity(1 - elapsed);
            painter->drawImage(fragment, m_snapshot, sample);
        }
    }
}
