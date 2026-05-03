#include "aicontrolsettings.h"

#include <QRegularExpression>

namespace AiControlSettings {

QString defaultAiTargetPriority()
{
    return QStringLiteral("e_head,bachangtou,enemy,bachang,xiaobing,daodi,teammate");
}

QStringList defaultAiTargetPriorityLabels()
{
    return QStringList()
        << QStringLiteral("e_head")
        << QStringLiteral("bachangtou")
        << QStringLiteral("enemy")
        << QStringLiteral("bachang")
        << QStringLiteral("xiaobing")
        << QStringLiteral("daodi")
        << QStringLiteral("teammate");
}

QStringList normalizeAiTargetPriorityLabels(const QString &rawText)
{
    QString normalized = rawText.trimmed();
    normalized.replace(QChar(0xff0c), QLatin1Char(','));
    normalized.replace(QChar(0x3001), QLatin1Char(','));
    normalized.replace(QLatin1Char(';'), QLatin1Char(','));
    normalized.replace(QChar(0xff1b), QLatin1Char(','));
    normalized.replace(QLatin1Char('|'), QLatin1Char(','));

    const QStringList chunks = normalized.split(QRegularExpression(QStringLiteral("[,\\s]+")), Qt::SkipEmptyParts);
    const QStringList knownLabels = defaultAiTargetPriorityLabels();
    QStringList result;
    for (const QString &chunk : chunks) {
        const QString label = chunk.trimmed();
        if (label.isEmpty() || result.contains(label, Qt::CaseInsensitive)) {
            continue;
        }
        result.append(label);
    }

    for (const QString &label : knownLabels) {
        if (!result.contains(label, Qt::CaseInsensitive)) {
            result.append(label);
        }
    }

    return result.isEmpty() ? knownLabels : result;
}

QString normalizeAiTargetPriority(const QString &rawText)
{
    return normalizeAiTargetPriorityLabels(rawText).join(QStringLiteral(","));
}

QString aiPriorityDisplayText(const QString &label)
{
    if (label == QStringLiteral("enemy")) {
        return QStringLiteral("0  enemy");
    }
    if (label == QStringLiteral("e_head")) {
        return QStringLiteral("1  e_head");
    }
    if (label == QStringLiteral("teammate")) {
        return QStringLiteral("2  teammate");
    }
    if (label == QStringLiteral("xiaobing")) {
        return QStringLiteral("3  xiaobing");
    }
    if (label == QStringLiteral("daodi")) {
        return QStringLiteral("4  daodi");
    }
    if (label == QStringLiteral("bachang")) {
        return QStringLiteral("5  bachang");
    }
    if (label == QStringLiteral("bachangtou")) {
        return QStringLiteral("6  bachangtou");
    }
    return label;
}

QString normalizeAiAimTriggerKey(const QString &rawText)
{
    QString key = rawText.trimmed().toLower();
    key.replace(QChar('_'), QChar(':'));
    key.replace(QChar('-'), QChar(':'));
    key.replace(QChar(' '), QChar(':'));

    if (key == QStringLiteral("right") || key == QStringLiteral("rightbutton")
        || key == QStringLiteral("mouse:right") || key == QStringLiteral("mouse:rightbutton")) {
        return QStringLiteral("mouse:right");
    }
    if (key == QStringLiteral("left") || key == QStringLiteral("leftbutton")
        || key == QStringLiteral("mouse:left") || key == QStringLiteral("mouse:leftbutton")) {
        return QStringLiteral("mouse:left");
    }
    if (key == QStringLiteral("both") || key == QStringLiteral("leftright")
        || key == QStringLiteral("rightleft") || key == QStringLiteral("left+right")
        || key == QStringLiteral("right+left") || key == QStringLiteral("mouse:both")
        || key == QStringLiteral("mouse:left+right") || key == QStringLiteral("mouse:right+left")
        || key == QStringLiteral("mouse:left:right") || key == QStringLiteral("mouse:right:left")) {
        return QStringLiteral("mouse:left+right");
    }
    if (key == QStringLiteral("middle") || key == QStringLiteral("middlebutton")
        || key == QStringLiteral("mouse:middle") || key == QStringLiteral("mouse:middlebutton")) {
        return QStringLiteral("mouse:middle");
    }
    if (key == QStringLiteral("x1") || key == QStringLiteral("back")
        || key == QStringLiteral("mouse:x1") || key == QStringLiteral("mouse:back")) {
        return QStringLiteral("mouse:x1");
    }
    if (key == QStringLiteral("x2") || key == QStringLiteral("forward")
        || key == QStringLiteral("mouse:x2") || key == QStringLiteral("mouse:forward")) {
        return QStringLiteral("mouse:x2");
    }
    if (key == QStringLiteral("shift") || key == QStringLiteral("key:shift")) {
        return QStringLiteral("key:shift");
    }
    if (key == QStringLiteral("ctrl") || key == QStringLiteral("control")
        || key == QStringLiteral("key:ctrl") || key == QStringLiteral("key:control")) {
        return QStringLiteral("key:ctrl");
    }
    if (key == QStringLiteral("alt") || key == QStringLiteral("key:alt")) {
        return QStringLiteral("key:alt");
    }
    if (key == QStringLiteral("space") || key == QStringLiteral("key:space")) {
        return QStringLiteral("key:space");
    }
    if (key == QStringLiteral("f") || key == QStringLiteral("key:f")) {
        return QStringLiteral("key:f");
    }
    return QStringLiteral("mouse:right");
}

Qt::MouseButtons aiAimTriggerMouseButtons(const QString &triggerKey)
{
    const QString key = normalizeAiAimTriggerKey(triggerKey);
    if (key == QStringLiteral("mouse:left+right")) {
        return Qt::LeftButton | Qt::RightButton;
    }
    const Qt::MouseButton button = aiAimTriggerMouseButton(key);
    return button == Qt::NoButton ? Qt::MouseButtons(Qt::NoButton) : Qt::MouseButtons(button);
}

Qt::MouseButton aiAimTriggerMouseButton(const QString &triggerKey)
{
    const QString key = normalizeAiAimTriggerKey(triggerKey);
    if (key == QStringLiteral("mouse:left")) {
        return Qt::LeftButton;
    }
    if (key == QStringLiteral("mouse:right")) {
        return Qt::RightButton;
    }
    if (key == QStringLiteral("mouse:middle")) {
        return Qt::MiddleButton;
    }
    if (key == QStringLiteral("mouse:x1")) {
        return Qt::XButton1;
    }
    if (key == QStringLiteral("mouse:x2")) {
        return Qt::XButton2;
    }
    return Qt::NoButton;
}

int aiAimTriggerKeyboardKey(const QString &triggerKey)
{
    const QString key = normalizeAiAimTriggerKey(triggerKey);
    if (key == QStringLiteral("key:shift")) {
        return Qt::Key_Shift;
    }
    if (key == QStringLiteral("key:ctrl")) {
        return Qt::Key_Control;
    }
    if (key == QStringLiteral("key:alt")) {
        return Qt::Key_Alt;
    }
    if (key == QStringLiteral("key:space")) {
        return Qt::Key_Space;
    }
    if (key == QStringLiteral("key:f")) {
        return Qt::Key_F;
    }
    return 0;
}

int aiTouchTimerIntervalMs(int phase)
{
    // Keep the AI touch loop high-cadence, but avoid a mechanically fixed tick.
    static constexpr int kIntervalsMs[] = {3, 3, 2, 3, 4, 3, 3, 2, 3, 3, 4, 3};
    static constexpr int kIntervalCount = sizeof(kIntervalsMs) / sizeof(kIntervalsMs[0]);
    return kIntervalsMs[qAbs(phase) % kIntervalCount];
}

} // namespace AiControlSettings
