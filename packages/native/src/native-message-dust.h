#pragma once

#include <QImage>
#include <QPointer>
#include <QQuickPaintedItem>
#include <vector>

class QQuickItemGrabResult;

class NativeMessageDust : public QQuickPaintedItem
{
    Q_OBJECT
    Q_PROPERTY(qreal progress READ progress WRITE setProgress NOTIFY progressChanged)

public:
    explicit NativeMessageDust(QQuickItem *parent = nullptr);

    qreal progress() const { return m_progress; }
    void setProgress(qreal progress);
    Q_INVOKABLE QSize snapshotSize(QSizeF sourceSize) const;
    Q_INVOKABLE bool capture(QQuickItem *source, QPointF position);
    Q_INVOKABLE void clear();
    void paint(QPainter *painter) override;

signals:
    void progressChanged();
    void snapshotReady(bool valid);

private:
    struct Grain {
        QPoint origin;
        QRgb color;
        float release;
        int drift;
        int rise;
    };

    void prepareGrains();

    static constexpr int Margin = 108;
    QPointer<QQuickItemGrabResult> m_capture;
    QImage m_snapshot;
    std::vector<Grain> m_grains;
    QSizeF m_messageSize;
    qreal m_scale = 1;
    int m_step = 1;
    qreal m_progress = 0;
};
