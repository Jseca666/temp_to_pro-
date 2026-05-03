#include "manualcontrolplane.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QtMath>
#include <QtGlobal>

#include "asyncboundedlogwriter.h"
#include "diagnosticsloggate.h"

namespace {

bool manualControlPlaneProbeEnabled()
{
    return qsc::diagnostics::systemLogEnabled();
}

} // namespace

ManualControlPlane::ManualControlPlane(QObject *parent)
    : QObject(parent)
{
    m_context.generation = currentGeneration();
    m_context.semantics.controlGeneration = m_context.generation;
    m_probeClock.start();
}

quint64 ManualControlPlane::currentGeneration() const
{
    return m_generation.load(std::memory_order_acquire);
}

quint64 ManualControlPlane::invalidate(const QString &reason)
{
    Q_UNUSED(reason);
    return m_generation.fetch_add(1, std::memory_order_acq_rel) + 1;
}

void ManualControlPlane::setContext(const ControlContextSnapshot &snapshot, const QString &reason)
{
    Q_UNUSED(reason);
    if (!acceptsGeneration(snapshot.generation)) {
        return;
    }
    m_context = snapshot;
    if (!m_context.semantics.controlGeneration) {
        m_context.semantics.controlGeneration = snapshot.generation;
    }
    if (!m_context.semantics.inputEpoch) {
        m_context.semantics.inputEpoch = m_context.semantics.controlGeneration;
    }
}

void ManualControlPlane::reset(quint64 generation, const QString &reason)
{
    Q_UNUSED(reason);
    if (!acceptsGeneration(generation)) {
        return;
    }
    m_context.generation = generation;
    m_context.semantics.controlGeneration = generation;
    flushRawDeltaProbe(true);
}

void ManualControlPlane::forwardMouseInput(qsc::IDevice *device,
                                           const qsc::MouseInputSnapshot &snapshot,
                                           const qsc::ControlSemanticsContext &context,
                                           quint64 generation)
{
    if (!device || !acceptsGeneration(generation)) {
        return;
    }

    device->mouseEvent(snapshot, effectiveContext(context));
}

void ManualControlPlane::forwardWheelInput(qsc::IDevice *device,
                                           const qsc::WheelInputSnapshot &snapshot,
                                           const qsc::ControlSemanticsContext &context,
                                           quint64 generation)
{
    if (!device || !acceptsGeneration(generation)) {
        return;
    }

    device->wheelEvent(snapshot, effectiveContext(context));
}

void ManualControlPlane::forwardKeyInput(qsc::IDevice *device,
                                         const qsc::KeyInputSnapshot &snapshot,
                                         const qsc::ControlSemanticsContext &context,
                                         quint64 generation)
{
    if (!device || !acceptsGeneration(generation)) {
        return;
    }

    device->keyEvent(snapshot, effectiveContext(context));
}

void ManualControlPlane::forwardMouseRawRelativeDelta(qsc::IDevice *device,
                                                      const QPointF &delta,
                                                      const qsc::ControlSemanticsContext &context,
                                                      quint64 generation)
{
    const bool accepted = device
        && acceptsGeneration(generation)
        && !(qAbs(delta.x()) < 1e-9 && qAbs(delta.y()) < 1e-9);
    recordRawDeltaProbe(delta, accepted);
    if (!accepted) {
        return;
    }

    device->postManualRawRelativeDelta(delta, effectiveContext(context));
}

void ManualControlPlane::enqueueRawRelativeDelta(const QPointF &delta, quint64 generation)
{
    const bool accepted = m_context.device
        && acceptsGeneration(generation)
        && !(qAbs(delta.x()) < 1e-9 && qAbs(delta.y()) < 1e-9);
    recordRawDeltaProbe(delta, accepted);
    if (!accepted) {
        return;
    }

    m_context.device->postManualRawRelativeDelta(delta, effectiveContext(qsc::ControlSemanticsContext()));
}

bool ManualControlPlane::acceptsGeneration(quint64 generation) const
{
    return generation != 0 && generation == currentGeneration();
}

qsc::ControlSemanticsContext ManualControlPlane::effectiveContext(const qsc::ControlSemanticsContext &fallback) const
{
    qsc::ControlSemanticsContext merged = fallback;
    const qsc::ControlSemanticsContext &current = m_context.semantics;
    if (current.controlFrameSize.isValid()) {
        merged.controlFrameSize = current.controlFrameSize;
    }
    if (current.hostInputSize.isValid()) {
        merged.hostInputSize = current.hostInputSize;
    }
    if (current.gestureBasisSize.isValid()) {
        merged.gestureBasisSize = current.gestureBasisSize;
    }
    if (current.sensitivityBasisSize.isValid()) {
        merged.sensitivityBasisSize = current.sensitivityBasisSize;
    }
    merged.controlGeneration = current.controlGeneration != 0
        ? current.controlGeneration
        : (fallback.controlGeneration != 0 ? fallback.controlGeneration : currentGeneration());
    merged.inputEpoch = current.inputEpoch != 0
        ? current.inputEpoch
        : (fallback.inputEpoch != 0 ? fallback.inputEpoch : merged.controlGeneration);
    return merged;
}

void ManualControlPlane::recordRawDeltaProbe(const QPointF &delta, bool accepted)
{
    if (!manualControlPlaneProbeEnabled()) {
        return;
    }
    if (!m_probeClock.isValid()) {
        m_probeClock.start();
    }
    ++m_probeSamples;
    accepted ? ++m_probeAccepted : ++m_probeDropped;
    const double distance = qSqrt(delta.x() * delta.x() + delta.y() * delta.y());
    m_probeDeltaTotal += distance;
    m_probeDeltaMax = qMax(m_probeDeltaMax, distance);
    flushRawDeltaProbe(false);
}

void ManualControlPlane::flushRawDeltaProbe(bool force)
{
    if (!manualControlPlaneProbeEnabled() || m_probeSamples <= 0) {
        return;
    }
    if (!m_probeClock.isValid()) {
        m_probeClock.start();
    }

    const qint64 nowMs = m_probeClock.elapsed();
    if (!force && nowMs - m_probeLastFlushMs < 1000) {
        return;
    }
    m_probeLastFlushMs = nowMs;

    const QString line =
        QStringLiteral("%1 MANUAL_CONTROL_PLANE_PROBE samples=%2 accepted=%3 dropped=%4 gen=%5 custom=%6 focus=%7 deltaAvg=%8 deltaMax=%9 frame=%10x%11 host=%12x%13")
            .arg(QDateTime::currentDateTime().toString(Qt::ISODateWithMs))
            .arg(m_probeSamples)
            .arg(m_probeAccepted)
            .arg(m_probeDropped)
            .arg(currentGeneration())
            .arg(m_context.customActive ? 1 : 0)
            .arg(m_context.focused ? 1 : 0)
            .arg(m_probeDeltaTotal / qMax<qint64>(1, m_probeSamples), 0, 'f', 2)
            .arg(m_probeDeltaMax, 0, 'f', 2)
            .arg(m_context.semantics.controlFrameSize.width())
            .arg(m_context.semantics.controlFrameSize.height())
            .arg(m_context.semantics.effectiveHostInputSize().width())
            .arg(m_context.semantics.effectiveHostInputSize().height());
    qsc::diagnostics::enqueueLine(QCoreApplication::applicationDirPath() + QStringLiteral("/transport_probe_live.log"),
                                  line,
                                  force);

    m_probeSamples = 0;
    m_probeAccepted = 0;
    m_probeDropped = 0;
    m_probeDeltaTotal = 0.0;
    m_probeDeltaMax = 0.0;
}
