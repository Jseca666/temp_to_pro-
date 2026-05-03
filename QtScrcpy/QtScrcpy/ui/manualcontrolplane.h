#ifndef MANUALCONTROLPLANE_H
#define MANUALCONTROLPLANE_H

#include <atomic>

#include <QObject>
#include <QElapsedTimer>
#include <QPointF>
#include <QPointer>
#include <QRect>
#include <QSize>
#include <QString>

#include "../QtScrcpyCore/include/QtScrcpyCore.h"

struct ControlContextSnapshot
{
    QString serial;
    quint64 generation = 1;
    QPointer<qsc::IDevice> device;
    qsc::ControlSemanticsContext semantics;
    bool customActive = false;
    bool focused = true;
    QRect cursorClipRect;
    QString keymapPath;
};

class ManualControlPlane : public QObject
{
    Q_OBJECT

public:
    explicit ManualControlPlane(QObject *parent = nullptr);

    quint64 currentGeneration() const;
    quint64 invalidate(const QString &reason = QString());

public slots:
    void setContext(const ControlContextSnapshot &snapshot, const QString &reason = QString());
    void reset(quint64 generation, const QString &reason = QString());

    void forwardMouseInput(qsc::IDevice *device,
                           const qsc::MouseInputSnapshot &snapshot,
                           const qsc::ControlSemanticsContext &context,
                           quint64 generation);
    void forwardWheelInput(qsc::IDevice *device,
                           const qsc::WheelInputSnapshot &snapshot,
                           const qsc::ControlSemanticsContext &context,
                           quint64 generation);
    void forwardKeyInput(qsc::IDevice *device,
                         const qsc::KeyInputSnapshot &snapshot,
                         const qsc::ControlSemanticsContext &context,
                         quint64 generation);
    void forwardMouseRawRelativeDelta(qsc::IDevice *device,
                                      const QPointF &delta,
                                      const qsc::ControlSemanticsContext &context,
                                      quint64 generation);
    void enqueueRawRelativeDelta(const QPointF &delta, quint64 generation);

private:
    bool acceptsGeneration(quint64 generation) const;
    qsc::ControlSemanticsContext effectiveContext(const qsc::ControlSemanticsContext &fallback) const;
    void recordRawDeltaProbe(const QPointF &delta, bool accepted);
    void flushRawDeltaProbe(bool force = false);

private:
    std::atomic<quint64> m_generation{1};
    ControlContextSnapshot m_context;
    QElapsedTimer m_probeClock;
    qint64 m_probeLastFlushMs = 0;
    qint64 m_probeSamples = 0;
    qint64 m_probeAccepted = 0;
    qint64 m_probeDropped = 0;
    double m_probeDeltaTotal = 0.0;
    double m_probeDeltaMax = 0.0;
};

#endif // MANUALCONTROLPLANE_H
