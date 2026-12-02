#pragma once

#include <QImage>
#include <QQuickPaintedItem>
#include <QSharedPointer>

class QQuickItemGrabResult;

class NativeMessageDust : public QQuickPaintedItem
{
    Q_OBJECT
    Q_PROPERTY(qreal progress READ progress WRITE setProgress NOTIFY progressChanged)

public:
    explicit NativeMessageDust(QQuickItem *parent = nullptr);

    qreal progress() const { return m_progress; }
    void setProgress(qreal progress);
    Q_INVOKABLE bool capture(QQuickItem *source, QPointF position);
    Q_INVOKABLE void clear();
    void paint(QPainter *painter) override;

signals:
    void progressChanged();
    void snapshotReady(bool valid);

private:
    static constexpr int Margin = 56;
    QSharedPointer<QQuickItemGrabResult> m_capture;
    QImage m_snapshot;
    QSizeF m_messageSize;
    qreal m_progress = 0;
};
