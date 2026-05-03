#include "tapmodel.h"

#include <QRandomGenerator>
#include <QtMath>

namespace {

qreal randRange(qreal minValue, qreal maxValue)
{
    return minValue + (maxValue - minValue) * QRandomGenerator::global()->generateDouble();
}

qreal gaussianPulse(qreal x, qreal center, qreal width)
{
    if (width <= 0.0) {
        return 0.0;
    }
    const qreal normalized = (x - center) / width;
    return qExp(-0.5 * normalized * normalized);
}

}

namespace TapModel {

OffsetSeed makeOffsetSeed(const TapStyle &style)
{
    OffsetSeed seed;
    seed.phaseX = QRandomGenerator::global()->bounded(6.28318530717958647692);
    seed.phaseY = QRandomGenerator::global()->bounded(6.28318530717958647692);
    seed.biasX = (QRandomGenerator::global()->bounded(2001) - 1000) / 100000.0;
    seed.biasY = (QRandomGenerator::global()->bounded(2001) - 1000) / 100000.0;
    const qreal driftVariance = qMax<qreal>(0.2, 0.18 * style.timingVariance);
    const qreal recoilVariance = qMax<qreal>(0.2, 0.22 * style.releaseSoftness);
    seed.driftScale = randRange(1.0 - driftVariance, 1.0 + driftVariance) * style.driftGain;
    seed.recoilScale = randRange(1.0 - recoilVariance, 1.0 + recoilVariance) * style.recoilGain;
    return seed;
}

QPointF offsetAt(qreal elapsedMs, const OffsetSeed &seed, const TapStyle &style)
{
    const PressureSeed pressureSeed{};
    const qreal pressure = pressureAt(elapsedMs, pressureSeed, style);
    const qreal envelope = qBound<qreal>(0.0, pressure, 1.0);
    const qreal tSec = elapsedMs / 1000.0;
    const qreal settle = smoothStep(qBound<qreal>(0.0, elapsedMs / 24.0, 1.0));
    const qreal releaseThreshold = qMax<qreal>(0.10, 0.22 / qMax<qreal>(0.55, style.releaseSoftness));
    const qreal release = smoothStep(qBound<qreal>(0.0, (releaseThreshold - envelope) / releaseThreshold, 1.0));

    const qreal slipX = seed.biasX * seed.driftScale * (0.14 + 0.86 * settle) * envelope;
    const qreal slipY = seed.biasY * seed.driftScale * (0.12 + 0.88 * settle) * envelope;

    const qreal fineX =
        envelope * style.fineTremorGain * (0.0018 * qSin(2.0 * M_PI * 4.6 * tSec + seed.phaseX)
            + 0.0009 * qSin(2.0 * M_PI * 9.7 * tSec + seed.phaseY * 0.73));
    const qreal fineY =
        envelope * style.fineTremorGain * (0.0015 * qSin(2.0 * M_PI * 4.1 * tSec + seed.phaseY)
            + 0.0010 * qSin(2.0 * M_PI * 8.8 * tSec + seed.phaseX * 0.81));

    const qreal recoilX = -seed.biasX * seed.recoilScale * release * 0.58;
    const qreal recoilY = -seed.biasY * seed.recoilScale * release * 0.52;

    return QPointF(slipX + fineX + recoilX, slipY + fineY + recoilY);
}

qreal smoothStep(qreal x)
{
    x = qBound<qreal>(0.0, x, 1.0);
    return x * x * (3.0 - 2.0 * x);
}

qreal pressureAt(qreal elapsedMs,
                 const PressureSeed &seed,
                 const TapStyle &style,
                 qreal onsetMs,
                 qreal riseMs,
                 qreal holdMs,
                 qreal fallMs,
                 qreal peak,
                 qreal jitterAmp,
                 qreal jitterHz)
{
    constexpr qreal kTwoPi = 6.28318530717958647692;

    const qreal finalOnsetMs = qMax<qreal>(0.0, onsetMs + seed.onsetOffsetMs);
    const qreal finalRiseMs = qMax<qreal>(1.0, riseMs * seed.riseScale);
    const qreal finalHoldMs = qMax<qreal>(1.0, holdMs * seed.holdScale);
    const qreal finalFallMs = qMax<qreal>(1.0, fallMs * seed.fallScale);
    const qreal finalPeak = qBound<qreal>(0.0, peak * seed.peakScale, 1.0);
    const qreal finalJitterAmp = qMax<qreal>(0.0, jitterAmp * seed.jitterAmpScale * style.holdTremorGain);
    const qreal finalJitterHz = qMax<qreal>(0.1, jitterHz * seed.jitterHzScale);

    const qreal riseStart = finalOnsetMs;
    const qreal riseEnd = riseStart + finalRiseMs;
    const qreal holdEnd = riseEnd + finalHoldMs;
    const qreal fallEnd = holdEnd + finalFallMs;

    if (elapsedMs < riseStart) {
        return 0.0;
    }

    if (elapsedMs < riseEnd) {
        const qreal x = (elapsedMs - riseStart) / finalRiseMs;
        const qreal ramp = smoothStep(x);
        const qreal overshoot = finalPeak * (0.08 * style.impactBoost) * gaussianPulse(x, 0.78, 0.18);
        return qBound<qreal>(0.0, finalPeak * ramp + overshoot, 1.0);
    }

    if (elapsedMs < holdEnd) {
        const qreal holdProgress = finalHoldMs > 0.0 ? (elapsedMs - riseEnd) / finalHoldMs : 1.0;
        const qreal tSec = (elapsedMs - riseEnd) / 1000.0;
        const qreal sag = 1.0 - 0.065 * style.holdSagGain * smoothStep(holdProgress);
        const qreal tremor =
            1.0
            + finalJitterAmp * 0.70 * qSin(kTwoPi * finalJitterHz * tSec)
            + finalJitterAmp * 0.30 * qSin(kTwoPi * finalJitterHz * 0.46 * tSec + seed.riseScale);
        return qBound<qreal>(0.0, finalPeak * sag * tremor, 1.0);
    }

    if (elapsedMs < fallEnd) {
        const qreal x = (elapsedMs - holdEnd) / finalFallMs;
        const qreal shoulder = 1.0 - 0.18 * style.releaseSoftness * smoothStep(qMin<qreal>(1.0, x / 0.30));
        const qreal tail = 1.0 - smoothStep(qBound<qreal>(0.0, x / qMax<qreal>(0.75, style.releaseSoftness), 1.0));
        const qreal linger = 1.0 - (0.12 / qMax<qreal>(0.65, style.releaseSoftness)) * x;
        return qBound<qreal>(0.0, finalPeak * shoulder * tail * linger, 1.0);
    }

    return 0.0;
}

PressureSeed makePressureSeed(const TapStyle &style)
{
    PressureSeed seed;
    const qreal timingVariance = qMax<qreal>(0.20, style.timingVariance);
    seed.onsetOffsetMs = randRange(-3.0 * timingVariance, 3.0 * timingVariance);
    seed.riseScale = randRange(1.0 - 0.10 * timingVariance, 1.0 + 0.12 * timingVariance);
    seed.holdScale = randRange(1.0 - 0.12 * timingVariance, 1.0 + 0.18 * timingVariance);
    seed.fallScale = randRange(1.0 - 0.10 * timingVariance, 1.0 + 0.15 * timingVariance);
    seed.peakScale = randRange(1.0 - 0.04 * style.impactBoost, 1.0 + 0.04 * style.impactBoost);
    seed.jitterAmpScale = randRange(1.0 - 0.20 * style.holdTremorGain, 1.0 + 0.25 * style.holdTremorGain);
    seed.jitterHzScale = randRange(1.0 - 0.10 * timingVariance, 1.0 + 0.12 * timingVariance);
    return seed;
}

}
