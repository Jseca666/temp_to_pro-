#include "keymapeditordialog.h"

#include <algorithm>
#include <functional>

#include <QApplication>
#include <QAction>
#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFile>
#include <QFrame>
#include <QGraphicsItem>
#include <QGraphicsEllipseItem>
#include <QGraphicsLineItem>
#include <QGraphicsObject>
#include <QGraphicsPixmapItem>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsScene>
#include <QGraphicsSimpleTextItem>
#include <QGraphicsView>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMetaEnum>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPainterPathStroker>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStyle>
#include <QToolBar>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QTimer>
#include <QVBoxLayout>

constexpr int kSelectionRole = Qt::UserRole + 1;
constexpr int kNodeIdRole = Qt::UserRole + 2;
constexpr int kNodeTypeRole = Qt::UserRole + 3;

enum class TreeSelectionTag {
    None = 0,
    SwitchKey,
    MouseMove,
    Node,
};

enum class AnchorVisual {
    Circle,
    DoubleCircle,
    Square,
    Diamond,
};

class EditorView : public QGraphicsView
{
public:
    explicit EditorView(QWidget *parent = nullptr)
        : QGraphicsView(parent)
    {
        setFocusPolicy(Qt::StrongFocus);
    }

    void setContextMenuCallback(std::function<void(const QPointF &, const QPoint &)> callback)
    {
        m_contextMenuCallback = std::move(callback);
    }

    void setDeleteCallback(std::function<void()> callback)
    {
        m_deleteCallback = std::move(callback);
    }

    void setRebindCallback(std::function<void()> callback)
    {
        m_rebindCallback = std::move(callback);
    }

    void setResizeCallback(std::function<void()> callback)
    {
        m_resizeCallback = std::move(callback);
    }

protected:
    void contextMenuEvent(QContextMenuEvent *event) override
    {
        if (m_contextMenuCallback) {
            m_contextMenuCallback(mapToScene(event->pos()), event->globalPos());
            event->accept();
            return;
        }
        QGraphicsView::contextMenuEvent(event);
    }

    void resizeEvent(QResizeEvent *event) override
    {
        QGraphicsView::resizeEvent(event);
        if (m_resizeCallback) {
            m_resizeCallback();
        }
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->key() == Qt::Key_Delete && m_deleteCallback) {
            m_deleteCallback();
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_R && m_rebindCallback) {
            m_rebindCallback();
            event->accept();
            return;
        }
        QGraphicsView::keyPressEvent(event);
    }

private:
    std::function<void(const QPointF &, const QPoint &)> m_contextMenuCallback;
    std::function<void()> m_deleteCallback;
    std::function<void()> m_rebindCallback;
    std::function<void()> m_resizeCallback;
};

class AnchorItem : public QGraphicsObject
{
public:
    AnchorItem(KeymapEditorDialog::AnchorRole role,
               int nodeId,
               int subIndex,
               AnchorVisual visual,
               QColor color,
               QString label,
               QGraphicsItem *parent = nullptr)
        : QGraphicsObject(parent)
        , m_role(role)
        , m_nodeId(nodeId)
        , m_subIndex(subIndex)
        , m_visual(visual)
        , m_color(std::move(color))
        , m_label(std::move(label))
    {
        setFlags(ItemIsMovable | ItemIsSelectable | ItemSendsGeometryChanges);
        setZValue(20);
    }

    QRectF boundingRect() const override
    {
        return QRectF(-50.0, -36.0, 100.0, 88.0);
    }

    void paint(QPainter *painter, const QStyleOptionGraphicsItem *, QWidget *) override
    {
        painter->setRenderHint(QPainter::Antialiasing, true);

        QColor stroke = isSelected() ? QColor(255, 220, 90) : m_color;
        QPen pen(stroke, isSelected() ? 3.0 : 2.0);
        painter->setPen(pen);
        painter->setBrush(QColor(m_color.red(), m_color.green(), m_color.blue(), 42));

        QRectF shapeRect(-12.0, -12.0, 24.0, 24.0);
        switch (m_visual) {
        case AnchorVisual::Circle:
            painter->drawEllipse(shapeRect);
            break;
        case AnchorVisual::DoubleCircle:
            painter->drawEllipse(shapeRect);
            painter->drawEllipse(QRectF(-8.0, -8.0, 16.0, 16.0));
            break;
        case AnchorVisual::Square:
            painter->drawRect(shapeRect);
            break;
        case AnchorVisual::Diamond: {
            shapeRect = QRectF(-15.0, -15.0, 30.0, 30.0);
            QPolygonF polygon;
            polygon << QPointF(0.0, -16.0) << QPointF(16.0, 0.0) << QPointF(0.0, 16.0) << QPointF(-16.0, 0.0);
            painter->drawPolygon(polygon);
            break;
        }
        }

        painter->setPen(Qt::white);
        painter->drawText(QRectF(-50.0, 18.0, 100.0, 32.0), Qt::AlignCenter | Qt::TextWordWrap, m_label);
    }

    void setLabel(const QString &label)
    {
        m_label = label;
        update();
    }

    KeymapEditorDialog::AnchorRole role() const
    {
        return m_role;
    }

    int nodeId() const
    {
        return m_nodeId;
    }

    int subIndex() const
    {
        return m_subIndex;
    }

    void setMoveCallback(std::function<void(const QPointF &)> callback)
    {
        m_onMoved = std::move(callback);
    }

    void setSelectionCallback(std::function<void()> callback)
    {
        m_onSelected = std::move(callback);
    }

protected:
    QVariant itemChange(GraphicsItemChange change, const QVariant &value) override
    {
        if (change == ItemPositionChange && scene()) {
            QPointF pos = value.toPointF();
            QRectF rect = scene()->sceneRect();
            pos.setX(qBound(rect.left(), pos.x(), rect.right()));
            pos.setY(qBound(rect.top(), pos.y(), rect.bottom()));
            return pos;
        }

        if (change == ItemPositionHasChanged && m_onMoved) {
            m_onMoved(pos());
        }

        if (change == ItemSelectedHasChanged && value.toBool() && m_onSelected) {
            m_onSelected();
        }

        return QGraphicsObject::itemChange(change, value);
    }

private:
    KeymapEditorDialog::AnchorRole m_role;
    int m_nodeId = -1;
    int m_subIndex = -1;
    AnchorVisual m_visual = AnchorVisual::Circle;
    QColor m_color;
    QString m_label;
    std::function<void(const QPointF &)> m_onMoved;
    std::function<void()> m_onSelected;
};

class MouseMoveRectItem : public QGraphicsObject
{
public:
    explicit MouseMoveRectItem(QGraphicsItem *parent = nullptr)
        : QGraphicsObject(parent)
    {
        setFlags(ItemIsMovable | ItemSendsGeometryChanges);
        setZValue(6.0);
    }

    QRectF boundingRect() const override
    {
        const qreal padding = qMax<qreal>(10.0, m_pen.widthF() * 2.5);
        return QRectF(-m_size.width() * 0.5 - padding,
                      -m_size.height() * 0.5 - padding,
                      m_size.width() + padding * 2.0,
                      m_size.height() + padding * 2.0);
    }

    QPainterPath shape() const override
    {
        QPainterPath path;
        const qreal hitPadding = 12.0;
        path.addRect(QRectF(-m_size.width() * 0.5 - hitPadding,
                            -m_size.height() * 0.5 - hitPadding,
                            m_size.width() + hitPadding * 2.0,
                            m_size.height() + hitPadding * 2.0));
        return path;
    }

    void paint(QPainter *painter, const QStyleOptionGraphicsItem *, QWidget *) override
    {
        painter->setRenderHint(QPainter::Antialiasing, true);

        QPen pen = m_pen;
        if (isSelected()) {
            pen.setColor(QColor(255, 220, 90));
            pen.setWidthF(qMax<qreal>(3.0, pen.widthF() + 1.0));
        }

        painter->setPen(pen);
        painter->setBrush(m_brush);
        painter->drawRect(QRectF(-m_size.width() * 0.5,
                                 -m_size.height() * 0.5,
                                 m_size.width(),
                                 m_size.height()));
    }

    void setRectSize(const QSizeF &size)
    {
        const QSizeF clamped(qMax<qreal>(1.0, size.width()), qMax<qreal>(1.0, size.height()));
        if (m_size == clamped) {
            return;
        }

        prepareGeometryChange();
        m_size = clamped;
        update();
    }

    void setAppearance(const QPen &pen, const QBrush &brush)
    {
        m_pen = pen;
        m_brush = brush;
        update();
    }

    void setMoveCallback(std::function<void(const QPointF &)> callback)
    {
        m_onMoved = std::move(callback);
    }

    void setSelectionCallback(std::function<void()> callback)
    {
        m_onSelected = std::move(callback);
    }

protected:
    void mousePressEvent(QGraphicsSceneMouseEvent *event) override
    {
        if (m_onSelected) {
            m_onSelected();
        }
        QGraphicsObject::mousePressEvent(event);
    }

    QVariant itemChange(GraphicsItemChange change, const QVariant &value) override
    {
        if (change == ItemPositionChange && scene()) {
            QPointF pos = value.toPointF();
            const QRectF sceneRect = scene()->sceneRect();
            const qreal halfWidth = m_size.width() * 0.5;
            const qreal halfHeight = m_size.height() * 0.5;

            const qreal minX = sceneRect.left() + halfWidth;
            const qreal maxX = sceneRect.right() - halfWidth;
            const qreal minY = sceneRect.top() + halfHeight;
            const qreal maxY = sceneRect.bottom() - halfHeight;

            pos.setX(minX <= maxX ? qBound(minX, pos.x(), maxX) : sceneRect.center().x());
            pos.setY(minY <= maxY ? qBound(minY, pos.y(), maxY) : sceneRect.center().y());
            return pos;
        }

        if (change == ItemPositionHasChanged && m_onMoved) {
            m_onMoved(pos());
        }

        if (change == ItemSelectedHasChanged && value.toBool() && m_onSelected) {
            m_onSelected();
        }

        return QGraphicsObject::itemChange(change, value);
    }

private:
    QSizeF m_size = QSizeF(1.0, 1.0);
    QPen m_pen;
    QBrush m_brush = Qt::NoBrush;
    std::function<void(const QPointF &)> m_onMoved;
    std::function<void()> m_onSelected;
};

class SteerRadiusRingItem : public QGraphicsObject
{
public:
    SteerRadiusRingItem(KeymapEditorDialog::AnchorRole role,
                        int nodeId,
                        QColor color,
                        Qt::PenStyle penStyle,
                        QGraphicsItem *parent = nullptr)
        : QGraphicsObject(parent)
        , m_role(role)
        , m_nodeId(nodeId)
        , m_color(std::move(color))
        , m_penStyle(penStyle)
    {
        setFlags(ItemIsSelectable | ItemSendsGeometryChanges);
        setAcceptedMouseButtons(Qt::LeftButton);
        setZValue(6.0);
    }

    QRectF boundingRect() const override
    {
        const qreal textPadding = 84.0;
        const qreal padding = qMax<qreal>(22.0, m_ringWidth * 1.5);
        const qreal extent = m_radius + padding;
        return QRectF(-extent,
                      -extent - 26.0,
                      extent * 2.0 + textPadding,
                      extent * 2.0 + 52.0);
    }

    QPainterPath shape() const override
    {
        QPainterPath path;
        path.addEllipse(QPointF(0.0, 0.0), m_radius, m_radius);

        QPainterPathStroker stroker;
        stroker.setWidth(qMax<qreal>(18.0, m_ringWidth * 3.2));
        return stroker.createStroke(path);
    }

    void paint(QPainter *painter, const QStyleOptionGraphicsItem *, QWidget *) override
    {
        painter->setRenderHint(QPainter::Antialiasing, true);

        QColor stroke = isSelected() ? QColor(255, 220, 90) : m_color;
        QPen pen(stroke, isSelected() ? m_ringWidth + 1.4 : m_ringWidth, m_penStyle);
        painter->setPen(pen);
        painter->setBrush(Qt::NoBrush);
        painter->drawEllipse(QPointF(0.0, 0.0), m_radius, m_radius);

        if (!m_label.isEmpty()) {
            painter->setPen(Qt::white);
            const qreal textY = m_role == KeymapEditorDialog::AnchorRole::SteerRadiusMin ? -22.0 : 8.0;
            painter->drawText(QRectF(m_radius + 10.0, textY, 72.0, 18.0), Qt::AlignLeft | Qt::AlignVCenter, m_label);
        }
    }

    KeymapEditorDialog::AnchorRole role() const
    {
        return m_role;
    }

    int nodeId() const
    {
        return m_nodeId;
    }

    void setRadius(qreal radius)
    {
        const qreal clamped = qMax<qreal>(12.0, radius);
        if (qFuzzyCompare(m_radius, clamped)) {
            return;
        }

        prepareGeometryChange();
        m_radius = clamped;
        update();
    }

    void setLabel(const QString &label)
    {
        if (m_label == label) {
            return;
        }

        prepareGeometryChange();
        m_label = label;
        update();
    }

    void setSelectionCallback(std::function<void()> callback)
    {
        m_onSelected = std::move(callback);
    }

    void setDragCallback(std::function<void(const QPointF &)> callback)
    {
        m_onDragged = std::move(callback);
    }

protected:
    void mousePressEvent(QGraphicsSceneMouseEvent *event) override
    {
        if (m_onSelected) {
            m_onSelected();
        }
        setSelected(true);
        event->accept();
    }

    void mouseMoveEvent(QGraphicsSceneMouseEvent *event) override
    {
        if (m_onDragged) {
            m_onDragged(event->scenePos());
        }
        event->accept();
    }

    QVariant itemChange(GraphicsItemChange change, const QVariant &value) override
    {
        if (change == ItemSelectedHasChanged && value.toBool() && m_onSelected) {
            m_onSelected();
        }
        return QGraphicsObject::itemChange(change, value);
    }

private:
    KeymapEditorDialog::AnchorRole m_role;
    int m_nodeId = -1;
    QColor m_color;
    Qt::PenStyle m_penStyle = Qt::SolidLine;
    qreal m_radius = 12.0;
    qreal m_ringWidth = 2.6;
    QString m_label;
    std::function<void()> m_onSelected;
    std::function<void(const QPointF &)> m_onDragged;
};

QJsonObject readObject(const QJsonObject &object, const QString &name)
{
    return object.value(name).isObject() ? object.value(name).toObject() : QJsonObject {};
}

QPointF readPoint(const QJsonObject &object, const QString &name, const QPointF &fallback)
{
    const QJsonObject point = readObject(object, name);
    if (point.isEmpty()) {
        return fallback;
    }

    const double x = point.value("x").toDouble(fallback.x());
    const double y = point.value("y").toDouble(fallback.y());
    return { x, y };
}

double readNumber(const QJsonObject &object, const QString &name, double fallback)
{
    if (!object.contains(name) || !object.value(name).isDouble()) {
        return fallback;
    }
    return object.value(name).toDouble(fallback);
}

bool readBool(const QJsonObject &object, const QString &name, bool fallback)
{
    if (!object.contains(name) || !object.value(name).isBool()) {
        return fallback;
    }
    return object.value(name).toBool(fallback);
}

QString readString(const QJsonObject &object, const QString &name, const QString &fallback = QString())
{
    if (!object.contains(name) || !object.value(name).isString()) {
        return fallback;
    }
    return object.value(name).toString();
}

bool hasPoint(const QJsonObject &object, const QString &name)
{
    if (!object.contains(name) || !object.value(name).isObject()) {
        return false;
    }

    const QJsonObject point = object.value(name).toObject();
    return point.contains("x") && point.value("x").isDouble() && point.contains("y") && point.value("y").isDouble();
}

bool isEditableMouseMoveObject(const QJsonObject &mouseObject)
{
    bool hasSensitivity = false;
    if (mouseObject.contains("sensitivity") && mouseObject.value("sensitivity").isObject()) {
        const QJsonObject sensitivity = mouseObject.value("sensitivity").toObject();
        hasSensitivity = sensitivity.contains("x") && sensitivity.value("x").isDouble()
            && sensitivity.contains("y") && sensitivity.value("y").isDouble();
    }

    const bool hasLegacySpeedRatio =
        mouseObject.contains("speedRatio") && mouseObject.value("speedRatio").isDouble();
    const bool hasLegacySpeedRatioXY =
        mouseObject.contains("speedRatioX") && mouseObject.value("speedRatioX").isDouble()
        && mouseObject.contains("speedRatioY") && mouseObject.value("speedRatioY").isDouble();
    if (!hasSensitivity && !hasLegacySpeedRatio && !hasLegacySpeedRatioXY) {
        return false;
    }

    if (!mouseObject.contains("freeLook") || !mouseObject.value("freeLook").isObject()) {
        return false;
    }
    const QJsonObject freeLook = mouseObject.value("freeLook").toObject();
    if (!hasPoint(freeLook, "centerPos")
        || !freeLook.contains("width") || !freeLook.value("width").isDouble()
        || !freeLook.contains("height") || !freeLook.value("height").isDouble()) {
        return false;
    }

    if (mouseObject.contains("anchoredLook")) {
        if (!mouseObject.value("anchoredLook").isObject()) {
            return false;
        }
        const QJsonObject anchoredLook = mouseObject.value("anchoredLook").toObject();
        if (!anchoredLook.contains("key") || !anchoredLook.value("key").isString()
            || !hasPoint(anchoredLook, "anchorPos")
            || !anchoredLook.contains("switchMap") || !anchoredLook.value("switchMap").isBool()) {
            return false;
        }
    }

    return true;
}

bool isEditableClickNode(const QJsonObject &object)
{
    return object.contains("key") && object.value("key").isString() && hasPoint(object, "pos")
           && object.contains("switchMap") && object.value("switchMap").isBool();
}

bool isEditableClickTwiceNode(const QJsonObject &object)
{
    return object.contains("key") && object.value("key").isString() && hasPoint(object, "pos");
}

bool isEditableDragNode(const QJsonObject &object)
{
    return object.contains("key") && object.value("key").isString() && hasPoint(object, "startPos") && hasPoint(object, "endPos");
}

bool isEditableAndroidKeyNode(const QJsonObject &object)
{
    return object.contains("key") && object.value("key").isString() && object.contains("androidKey") && object.value("androidKey").isDouble();
}

bool isEditableClickMultiNode(const QJsonObject &object)
{
    if (!object.contains("key") || !object.value("key").isString() || !object.contains("clickNodes") || !object.value("clickNodes").isArray()) {
        return false;
    }

    const QJsonArray steps = object.value("clickNodes").toArray();
    if (steps.isEmpty() || steps.size() > 50) {
        return false;
    }

    for (const QJsonValue &stepValue : steps) {
        if (!stepValue.isObject()) {
            return false;
        }
        const QJsonObject step = stepValue.toObject();
        if (!hasPoint(step, "pos")) {
            return false;
        }
        if (step.contains("delay") && !step.value("delay").isDouble()) {
            return false;
        }
    }

    return true;
}

bool isEditableWheelClickSequenceNode(const QJsonObject &object)
{
    if (!object.contains("sequenceNodes") || !object.value("sequenceNodes").isArray()) {
        return false;
    }

    const QJsonArray steps = object.value("sequenceNodes").toArray();
    if (steps.isEmpty() || steps.size() > 50) {
        return false;
    }

    if (object.contains("startIndex") && !object.value("startIndex").isDouble()) {
        return false;
    }
    if (object.contains("wrap") && !object.value("wrap").isBool()) {
        return false;
    }
    if (object.contains("wheelUp") && !object.value("wheelUp").isString()) {
        return false;
    }
    if (object.contains("wheelDown") && !object.value("wheelDown").isString()) {
        return false;
    }

    for (const QJsonValue &stepValue : steps) {
        if (!stepValue.isObject()) {
            return false;
        }
        const QJsonObject step = stepValue.toObject();
        if (!hasPoint(step, "pos")) {
            return false;
        }
    }

    return true;
}

bool isEditableSteerWheelNode(const QJsonObject &object)
{
    return hasPoint(object, "centerPos") && object.contains("leftKey") && object.value("leftKey").isString()
           && object.contains("rightKey") && object.value("rightKey").isString() && object.contains("upKey")
           && object.value("upKey").isString() && object.contains("downKey") && object.value("downKey").isString();
}

bool isOrderedStepNodeType(KeymapEditorDialog::NodeType type)
{
    return type == KeymapEditorDialog::NodeType::ClickMulti
        || type == KeymapEditorDialog::NodeType::WheelClickSequence;
}

bool nodeTypeRequiresTriggerBinding(KeymapEditorDialog::NodeType type)
{
    return type == KeymapEditorDialog::NodeType::Click
        || type == KeymapEditorDialog::NodeType::ClickTwice
        || type == KeymapEditorDialog::NodeType::ClickMulti
        || type == KeymapEditorDialog::NodeType::Drag
        || type == KeymapEditorDialog::NodeType::AndroidKey;
}

QString orderedStepNodeJsonType(KeymapEditorDialog::NodeType type)
{
    return type == KeymapEditorDialog::NodeType::WheelClickSequence
        ? QStringLiteral("KMT_WHEEL_CLICK_SEQUENCE")
        : QStringLiteral("KMT_CLICK_MULTI");
}

QString orderedStepArrayField(KeymapEditorDialog::NodeType type)
{
    return type == KeymapEditorDialog::NodeType::WheelClickSequence
        ? QStringLiteral("sequenceNodes")
        : QStringLiteral("clickNodes");
}

QPointF clampNormalized(const QPointF &point)
{
    return { qBound(0.0, point.x(), 1.0), qBound(0.0, point.y(), 1.0) };
}

void applyTapTouchParams(const QJsonObject &source, KeymapEditorDialog::TapParams *params)
{
    params->downPressure = readNumber(source, "downPressure", params->downPressure);
    params->upPressure = readNumber(source, "upPressure", params->upPressure);
    params->onsetMs = readNumber(source, "onsetMs", readNumber(source, "onsetOffsetMs", params->onsetMs));
    params->riseMs = readNumber(source, "riseMs", params->riseMs);
    params->holdMs = readNumber(source, "holdMs", params->holdMs);
    params->fallMs = readNumber(source, "fallMs", params->fallMs);
    params->peak = readNumber(source, "peak", params->peak);
    params->jitterAmp = readNumber(source, "jitterAmp", params->jitterAmp);
    params->jitterHz = readNumber(source, "jitterHz", params->jitterHz);
}

void applyDragTouchParams(const QJsonObject &source, KeymapEditorDialog::DragTouchParams *params)
{
    params->downPressure = readNumber(source, "downPressure", params->downPressure);
    params->movePressure = readNumber(source, "movePressure", params->movePressure);
    params->upPressure = readNumber(source, "upPressure", params->upPressure);
}

void removeTapAliasKeys(QJsonObject *object)
{
    object->remove("downPressure");
    object->remove("upPressure");
    object->remove("onsetMs");
    object->remove("onsetOffsetMs");
    object->remove("riseMs");
    object->remove("holdMs");
    object->remove("fallMs");
    object->remove("peak");
    object->remove("jitterAmp");
    object->remove("jitterHz");
}

void removeDragAliasKeys(QJsonObject *object)
{
    object->remove("downPressure");
    object->remove("movePressure");
    object->remove("upPressure");
}

KeymapEditorDialog::KeymapEditorDialog(const QImage &background,
                                       const QString &keymapDir,
                                       const QString &fileName,
                                       const QString &json,
                                       QWidget *parent)
    : QDialog(parent)
    , m_background(background)
    , m_keymapDir(keymapDir)
    , m_fileName(fileName)
    , m_sourceJson(json)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(tr("Keymap Editor"));
    resize(1380, 860);

    if (m_fileName.trimmed().isEmpty()) {
        m_fileName = QStringLiteral("custom_map.json");
    }

    if (m_background.isNull() || m_background.width() <= 0 || m_background.height() <= 0) {
        m_background = createPlaceholderBackground();
        m_usingPlaceholderBackground = true;
    }
    m_background.setDevicePixelRatio(1.0);

    QString errorMessage;
    if (!m_sourceJson.trimmed().isEmpty() && !loadJson(m_sourceJson, &errorMessage)) {
        QMessageBox::warning(this,
                             tr("Load Script"),
                             tr("The selected script could not be fully parsed.\n\n%1\n\nThe editor opened with a clean document. Saving will overwrite the current file.")
                                 .arg(errorMessage));
        m_nodes.clear();
        m_extraRootFields = QJsonObject {};
        m_switchKey = "Key_QuoteLeft";
        m_mouseMove = MouseMoveConfig {};
    }

    buildUi();

    qApp->installEventFilter(this);

    rebuildTree();
    rebuildScene();
    refreshInspector();
    refreshStatusPanel();

    QTimer::singleShot(0, this, [this]() { fitCanvasToBackground(); });
}

void KeymapEditorDialog::closeEvent(QCloseEvent *event)
{
    if (!confirmDiscardChanges()) {
        event->ignore();
        return;
    }

    QDialog::closeEvent(event);
}

bool KeymapEditorDialog::eventFilter(QObject *watched, QEvent *event)
{
    Q_UNUSED(watched)

    if (m_captureTarget == CaptureTarget::None) {
        return QDialog::eventFilter(watched, event);
    }

    if (event->type() == QEvent::KeyPress) {
        auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (keyEvent->isAutoRepeat()) {
            return true;
        }

        if (keyEvent->key() == Qt::Key_Escape) {
            const bool nodeKeyCapture = m_captureTarget == CaptureTarget::NodeKey;
            const bool cancelNodeCapture = keyEvent->modifiers().testFlag(Qt::ShiftModifier);
            if (!nodeKeyCapture || cancelNodeCapture) {
                endCapture();
                return true;
            }
        }

        QString binding;
        if (keyEvent->key() == Qt::Key_Backspace || keyEvent->key() == Qt::Key_Delete) {
            binding.clear();
        } else {
            const QMetaEnum metaEnum = QMetaEnum::fromType<Qt::Key>();
            const char *name = metaEnum.valueToKey(keyEvent->key());
            if (name) {
                binding = QString::fromLatin1(name);
            }
        }

        applyCommonBindingChange(binding);
        return true;
    }

    if (event->type() == QEvent::MouseButtonPress) {
        auto *mouseEvent = static_cast<QMouseEvent *>(event);
        bool allowMouseCapture = m_captureTarget == CaptureTarget::SwitchKey;
        if (!allowMouseCapture && m_captureTarget == CaptureTarget::NodeKey) {
            const Node *node = findNode(m_captureNodeId);
            allowMouseCapture = node
                && (node->type == NodeType::Click
                    || node->type == NodeType::ClickTwice
                    || node->type == NodeType::ClickMulti);
        }

        const QString binding = allowMouseCapture ? mouseButtonName(mouseEvent->button()) : QString();
        if (!binding.isEmpty()) {
            if (mouseEvent->button() == Qt::RightButton) {
                m_suppressNextContextMenu = true;
            }
            applyCommonBindingChange(binding);
            return true;
        }
    }

    return QDialog::eventFilter(watched, event);
}

void KeymapEditorDialog::buildUi()
{
    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(10, 10, 10, 10);
    rootLayout->setSpacing(6);

    rootLayout->addWidget(buildToolbar());
    buildCanvas();
    rootLayout->addWidget(m_view, 1);

    buildStatusPanel();
    rootLayout->addWidget(m_captureLabel);
    rootLayout->addWidget(m_selectionHintLabel);
    rootLayout->addWidget(m_statusLabel);
}

QToolBar *KeymapEditorDialog::buildToolbar()
{
    auto *toolBar = new QToolBar(this);
    toolBar->setMovable(false);

    auto *fileLabel = new QLabel(tr("File"), toolBar);
    toolBar->addWidget(fileLabel);

    m_fileNameEdit = new QLineEdit(m_fileName, toolBar);
    m_fileNameEdit->setPlaceholderText(tr("custom_map.json"));
    m_fileNameEdit->setMinimumWidth(180);
    connect(m_fileNameEdit, &QLineEdit::textEdited, this, [this]() { refreshStatusPanel(); });
    toolBar->addWidget(m_fileNameEdit);

    toolBar->addSeparator();

    auto *switchLabel = new QLabel(tr("Switch"), toolBar);
    toolBar->addWidget(switchLabel);

    m_switchKeyEdit = new QLineEdit(m_switchKey, toolBar);
    m_switchKeyEdit->setMinimumWidth(120);
    connect(m_switchKeyEdit, &QLineEdit::editingFinished, this, [this]() {
        const QString binding = canonicalBindingName(m_switchKeyEdit->text());
        if (binding == m_switchKey) {
            return;
        }
        m_switchKey = binding;
        m_switchKeyEdit->setText(binding);
        setDirty();
        refreshInspector();
        refreshStatusPanel();
    });
    toolBar->addWidget(m_switchKeyEdit);

    m_switchKeyCaptureBtn = new QPushButton(tr("Capture"), toolBar);
    connect(m_switchKeyCaptureBtn, &QPushButton::clicked, this, [this]() { beginCapture(CaptureTarget::SwitchKey); });
    toolBar->addWidget(m_switchKeyCaptureBtn);

    toolBar->addSeparator();

    m_rebindAction = toolBar->addAction(tr("Rebind"), this, &KeymapEditorDialog::rebindSelectedNode);
    m_deleteAction = toolBar->addAction(tr("Delete"), this, &KeymapEditorDialog::deleteSelectedNode);
    m_addMultiStepAction = toolBar->addAction(tr("Add Step"), this, &KeymapEditorDialog::addToolbarMultiStep);
    m_addMultiStepAction->setEnabled(false);
    toolBar->addWidget(new QLabel(tr("Step Delay(ms)"), toolBar));
    m_multiStepDelaySpin = new QSpinBox(toolBar);
    m_multiStepDelaySpin->setRange(0, 60000);
    m_multiStepDelaySpin->setSingleStep(10);
    m_multiStepDelaySpin->setValue(0);
    m_multiStepDelaySpin->setEnabled(false);
    connect(m_multiStepDelaySpin, qOverload<int>(&QSpinBox::valueChanged), this, [this](int value) {
        if (m_updatingUi || m_selectionKind != SelectionKind::Node) {
            return;
        }

        Node *node = findNode(m_selectedNodeId);
        if (!node || node->type != NodeType::ClickMulti
            || m_selectedAnchorIndex < 0 || m_selectedAnchorIndex >= node->multiSteps.size()) {
            return;
        }

        MultiClickStep &step = node->multiSteps[m_selectedAnchorIndex];
        if (step.delay == value) {
            return;
        }

        const int focusedStepId = step.id;
        step.delay = value;
        normalizeMultiStepOrder(node, focusedStepId);
        setDirty();
        rebuildScene();
        selectNode(node->id);
    });
    toolBar->addWidget(m_multiStepDelaySpin);

    toolBar->addSeparator();
    toolBar->addWidget(new QLabel(tr("Look X"), toolBar));
    m_mouseSensitivityXSpin = new QDoubleSpinBox(toolBar);
    m_mouseSensitivityXSpin->setDecimals(4);
    m_mouseSensitivityXSpin->setRange(0.0001, 1000.0);
    m_mouseSensitivityXSpin->setSingleStep(0.05);
    m_mouseSensitivityXSpin->setKeyboardTracking(false);
    m_mouseSensitivityXSpin->setMaximumWidth(92);
    m_mouseSensitivityXSpin->setEnabled(false);
    toolBar->addWidget(m_mouseSensitivityXSpin);

    toolBar->addWidget(new QLabel(tr("Look Y"), toolBar));
    m_mouseSensitivityYSpin = new QDoubleSpinBox(toolBar);
    m_mouseSensitivityYSpin->setDecimals(4);
    m_mouseSensitivityYSpin->setRange(0.0001, 1000.0);
    m_mouseSensitivityYSpin->setSingleStep(0.05);
    m_mouseSensitivityYSpin->setKeyboardTracking(false);
    m_mouseSensitivityYSpin->setMaximumWidth(92);
    m_mouseSensitivityYSpin->setEnabled(false);
    toolBar->addWidget(m_mouseSensitivityYSpin);

    connect(m_mouseSensitivityXSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double value) {
        if (m_updatingUi || !m_mouseMove.enabled) {
            return;
        }
        if (qFuzzyCompare(m_mouseMove.sensitivityX, value)) {
            return;
        }
        m_mouseMove.sensitivityX = qMax(0.0001, value);
        setDirty();
        refreshStatusPanel();
    });
    connect(m_mouseSensitivityYSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double value) {
        if (m_updatingUi || !m_mouseMove.enabled) {
            return;
        }
        if (qFuzzyCompare(m_mouseMove.sensitivityY, value)) {
            return;
        }
        m_mouseMove.sensitivityY = qMax(0.0001, value);
        setDirty();
        refreshStatusPanel();
    });

    toolBar->addSeparator();
    m_fitAction = toolBar->addAction(tr("Fit"), this, &KeymapEditorDialog::fitCanvasToBackground);

    toolBar->addSeparator();
    m_saveAction = toolBar->addAction(tr("Save"), this, [this]() { saveAndMaybeApply(false); });
    m_saveApplyAction = toolBar->addAction(tr("Save + Apply"), this, [this]() { saveAndMaybeApply(true); });

    return toolBar;
}

void KeymapEditorDialog::buildCanvas()
{
    m_scene = new QGraphicsScene(this);
    auto *editorView = new EditorView(this);
    m_view = editorView;
    m_view->setScene(m_scene);
    m_view->setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    m_view->setDragMode(QGraphicsView::NoDrag);
    m_view->setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    m_view->setViewportUpdateMode(QGraphicsView::SmartViewportUpdate);
    m_view->setBackgroundBrush(QColor(24, 25, 31));
    m_view->setAlignment(Qt::AlignCenter);
    m_view->setFrameShape(QFrame::NoFrame);
    m_view->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_view->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    editorView->setContextMenuCallback([this](const QPointF &scenePos, const QPoint &globalPos) {
        showCanvasContextMenu(scenePos, globalPos);
    });
    editorView->setDeleteCallback([this]() { deleteSelectedNode(); });
    editorView->setRebindCallback([this]() { rebindSelectedNode(); });
    editorView->setResizeCallback([this]() { fitCanvasToBackground(); });
}

void KeymapEditorDialog::buildStatusPanel()
{
    m_captureLabel = new QLabel(tr("右键当前画面即可添加控制。按 R 重绑，按 Delete 删除。"), this);
    m_selectionHintLabel = new QLabel(this);
    m_selectionHintLabel->setWordWrap(true);
    m_statusLabel = new QLabel(this);
    m_statusLabel->setWordWrap(true);
    m_validationView = nullptr;
}

bool KeymapEditorDialog::loadJson(const QString &json, QString *errorMessage)
{
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        if (errorMessage) {
            *errorMessage = parseError.errorString();
        }
        return false;
    }

    const QJsonObject root = doc.object();
    if (!root.contains("switchKey") || !root.value("switchKey").isString()) {
        if (errorMessage) {
            *errorMessage = tr("switchKey is missing or invalid.");
        }
        return false;
    }

    m_extraRootFields = root;
    m_extraRootFields.remove("switchKey");
    m_extraRootFields.remove("mouseMoveMap");
    m_extraRootFields.remove("keyMapNodes");
    m_preservedMouseMoveRaw = QJsonObject {};

    m_switchKey = readString(root, "switchKey", "Key_QuoteLeft");

    m_mouseMove = MouseMoveConfig {};
    if (root.value("mouseMoveMap").isObject()) {
        const QJsonObject mouseObject = root.value("mouseMoveMap").toObject();
        if (isEditableMouseMoveObject(mouseObject)) {
            m_mouseMove.enabled = true;
            m_mouseMove.rawObject = mouseObject;
            const QJsonObject sensitivity = readObject(mouseObject, "sensitivity");
            const QJsonObject freeLook = readObject(mouseObject, "freeLook");
            m_mouseMove.centerPos = readPoint(freeLook, "centerPos", m_mouseMove.centerPos);
            m_mouseMove.width = readNumber(freeLook, "width", m_mouseMove.width);
            m_mouseMove.height = readNumber(freeLook, "height", m_mouseMove.height);
            if (!sensitivity.isEmpty()) {
                m_mouseMove.sensitivityUsesSpeedRatio = false;
                m_mouseMove.sensitivityX = readNumber(sensitivity, "x", m_mouseMove.sensitivityX);
                m_mouseMove.sensitivityY = readNumber(sensitivity, "y", m_mouseMove.sensitivityY);
            } else {
                m_mouseMove.sensitivityUsesSpeedRatio = true;
                const double speedRatio = readNumber(mouseObject, "speedRatio", 0.0);
                m_mouseMove.sensitivityX = readNumber(mouseObject, "speedRatioX",
                                                      speedRatio > 0.0 ? speedRatio : m_mouseMove.sensitivityX);
                m_mouseMove.sensitivityY = readNumber(mouseObject, "speedRatioY",
                                                      speedRatio > 0.0 ? speedRatio / 2.25 : m_mouseMove.sensitivityY);
            }

            const QJsonObject smallEyes = readObject(mouseObject, "anchoredLook");
            if (!smallEyes.isEmpty()) {
                m_mouseMove.smallEyesEnabled = true;
                m_mouseMove.rawSmallEyesObject = smallEyes;
                m_mouseMove.smallEyesKey = readString(smallEyes, "key", m_mouseMove.smallEyesKey);
                m_mouseMove.smallEyesPos = readPoint(smallEyes, "anchorPos", m_mouseMove.smallEyesPos);
                m_mouseMove.smallEyesSwitchMap = readBool(smallEyes, "switchMap", false);
            }
        } else {
            m_preservedMouseMoveRaw = mouseObject;
        }
    }

    m_nodes.clear();
    const QJsonArray nodesArray = root.value("keyMapNodes").toArray();
    for (const QJsonValue &value : nodesArray) {
        if (!value.isObject()) {
            continue;
        }

        const QJsonObject object = value.toObject();
        Node node;
        node.id = nextNodeId();
        node.rawObject = object;
        node.rawType = readString(object, "type", "UNKNOWN");
        node.key = readString(object, "key");

        if (node.rawType == "KMT_CLICK" && isEditableClickNode(object)) {
            node.type = NodeType::Click;
            node.pos = readPoint(object, "pos", node.pos);
            node.switchMap = readBool(object, "switchMap", false);
            node.androidKey = static_cast<int>(readNumber(object, "androidKey", 0));

            const QJsonObject touchObject = readObject(object, "touch");
            applyTapTouchParams(object, &node.tapTouch);
            if (!touchObject.isEmpty()) {
                applyTapTouchParams(touchObject, &node.tapTouch);
            }
        } else if (node.rawType == "KMT_CLICK_TWICE" && isEditableClickTwiceNode(object)) {
            node.type = NodeType::ClickTwice;
            node.pos = readPoint(object, "pos", node.pos);
            node.androidKey = static_cast<int>(readNumber(object, "androidKey", 0));

            const QJsonObject touchObject = readObject(object, "touch");
            applyTapTouchParams(object, &node.tapTouch);
            if (!touchObject.isEmpty()) {
                applyTapTouchParams(touchObject, &node.tapTouch);
            }
        } else if (node.rawType == "KMT_DRAG" && isEditableDragNode(object)) {
            node.type = NodeType::Drag;
            node.pos = readPoint(object, "startPos", node.pos);
            node.endPos = readPoint(object, "endPos", node.endPos);
            node.startDelay = static_cast<int>(readNumber(object, "startDelay", 0));
            node.dragSpeed = readNumber(object, "dragSpeed", 1.0);

            const QJsonObject touchObject = readObject(object, "touch");
            applyDragTouchParams(object, &node.dragTouch);
            if (!touchObject.isEmpty()) {
                applyDragTouchParams(touchObject, &node.dragTouch);
            }
        } else if (node.rawType == "KMT_CLICK_MULTI" && isEditableClickMultiNode(object)) {
            node.type = NodeType::ClickMulti;
            const QJsonArray steps = object.value("clickNodes").toArray();
            for (const QJsonValue &stepValue : steps) {
                const QJsonObject stepObject = stepValue.toObject();
                MultiClickStep step;
                step.id = m_nextSubId++;
                step.rawObject = stepObject;
                step.delay = static_cast<int>(readNumber(stepObject, "delay", 0));
                step.pos = readPoint(stepObject, "pos", step.pos);
                applyTapTouchParams(stepObject, &step.touch);
                const QJsonObject touchObject = readObject(stepObject, "touch");
                if (!touchObject.isEmpty()) {
                    applyTapTouchParams(touchObject, &step.touch);
                }
                node.multiSteps.push_back(step);
            }
            if (!node.multiSteps.isEmpty()) {
                normalizeMultiStepOrder(&node);
            }
        } else if (node.rawType == "KMT_WHEEL_CLICK_SEQUENCE" && isEditableWheelClickSequenceNode(object)) {
            node.type = NodeType::WheelClickSequence;
            node.key.clear();
            const QJsonArray steps = object.value("sequenceNodes").toArray();
            for (const QJsonValue &stepValue : steps) {
                const QJsonObject stepObject = stepValue.toObject();
                MultiClickStep step;
                step.id = m_nextSubId++;
                step.rawObject = stepObject;
                step.delay = 0;
                step.pos = readPoint(stepObject, "pos", step.pos);
                applyTapTouchParams(stepObject, &step.touch);
                const QJsonObject touchObject = readObject(stepObject, "touch");
                if (!touchObject.isEmpty()) {
                    applyTapTouchParams(touchObject, &step.touch);
                }
                node.multiSteps.push_back(step);
            }
            if (!node.multiSteps.isEmpty()) {
                normalizeMultiStepOrder(&node);
            }
        } else if (node.rawType == "KMT_STEER_WHEEL" && isEditableSteerWheelNode(object)) {
            node.type = NodeType::SteerWheel;
            node.pos = readPoint(object, "centerPos", node.pos);
            node.steerWheel.leftKey = readString(object, "leftKey", node.steerWheel.leftKey);
            node.steerWheel.rightKey = readString(object, "rightKey", node.steerWheel.rightKey);
            node.steerWheel.upKey = readString(object, "upKey", node.steerWheel.upKey);
            node.steerWheel.downKey = readString(object, "downKey", node.steerWheel.downKey);
            node.steerWheel.leftOffset = readNumber(object, "leftOffset", node.steerWheel.leftOffset);
            node.steerWheel.rightOffset = readNumber(object, "rightOffset", node.steerWheel.rightOffset);
            node.steerWheel.upOffset = readNumber(object, "upOffset", node.steerWheel.upOffset);
            node.steerWheel.downOffset = readNumber(object, "downOffset", node.steerWheel.downOffset);
            node.steerWheel.radiusMin = readNumber(object, "radiusMin", node.steerWheel.radiusMin);
            node.steerWheel.radiusMax = readNumber(object, "radiusMax", node.steerWheel.radiusMax);
            if (node.steerWheel.radiusMin <= 0.0) {
                node.steerWheel.radiusMin = 0.153125;
            }
            if (node.steerWheel.radiusMax < node.steerWheel.radiusMin) {
                node.steerWheel.radiusMax = node.steerWheel.radiusMin;
            }
        } else if (node.rawType == "KMT_ANDROID_KEY" && isEditableAndroidKeyNode(object)) {
            node.type = NodeType::AndroidKey;
            node.androidKey = static_cast<int>(readNumber(object, "androidKey", 0));
        } else {
            node.type = NodeType::Unsupported;
        }

        m_nodes.push_back(node);
    }

    return true;
}

void KeymapEditorDialog::rebuildTree()
{
    m_switchTreeItem = nullptr;
    m_mouseMoveTreeItem = nullptr;
    m_nodesRootItem = nullptr;
    m_nodeTreeItems.clear();
}

void KeymapEditorDialog::rebuildScene()
{
    m_scene->clear();
    m_backgroundItem = nullptr;
    m_mouseMoveRangeItem = nullptr;
    m_omniWheelRangeItem = nullptr;
    m_mouseMoveGuideLine = nullptr;
    m_primaryAnchors.clear();
    m_secondaryAnchors.clear();
    m_multiAnchors.clear();
    m_multiLines.clear();
    m_steerRangeItems.clear();
    m_steerInnerRangeItems.clear();
    m_steerKeyLabels.clear();
    m_steerGuideLines.clear();
    m_steerCenterAnchors.clear();
    m_steerLeftAnchors.clear();
    m_steerRightAnchors.clear();
    m_steerUpAnchors.clear();
    m_steerDownAnchors.clear();
    m_steerRadiusMinAnchors.clear();
    m_steerRadiusMaxAnchors.clear();
    m_dragLines.clear();
    m_mouseStartAnchor = nullptr;
    m_mouseMoveLeftAnchor = nullptr;
    m_mouseMoveRightAnchor = nullptr;
    m_mouseMoveUpAnchor = nullptr;
    m_mouseMoveDownAnchor = nullptr;
    m_smallEyesAnchor = nullptr;

    QPixmap backgroundPixmap = QPixmap::fromImage(m_background);
    backgroundPixmap.setDevicePixelRatio(1.0);
    m_backgroundCanvasSize = QSizeF(m_background.size());

    m_backgroundItem = m_scene->addPixmap(backgroundPixmap);
    m_backgroundItem->setZValue(-1000);
    m_backgroundItem->setTransformationMode(Qt::SmoothTransformation);
    m_scene->setSceneRect(QRectF(QPointF(0.0, 0.0), m_backgroundCanvasSize));

    const auto createAnchor = [this](AnchorRole role,
                                     int nodeId,
                                     int subIndex,
                                     AnchorVisual visual,
                                     const QColor &color,
                                     const QString &label,
                                     const QPointF &normalized) {
        auto *item = new AnchorItem(role, nodeId, subIndex, visual, color, label);
        item->setPos(toScenePoint(normalized));
        item->setMoveCallback([this, nodeId, role, subIndex](const QPointF &scenePos) {
            const QPointF normalized = toNormalizedPoint(scenePos);
            if (role == AnchorRole::MouseMoveStart) {
                m_mouseMove.enabled = true;
                m_mouseMove.centerPos = normalized;
                updateMouseMoveGuides();
                if (!m_updatingUi) {
                    setDirty();
                    rebuildTree();
                    refreshInspector();
                    refreshStatusPanel();
                }
                return;
            }
            if (role == AnchorRole::MouseMoveLeft) {
                m_mouseMove.enabled = true;
                m_mouseMove.width = qBound(0.02, (m_mouseMove.centerPos.x() - normalized.x()) * 2.0, 1.0);
                updateMouseMoveGuides();
                if (!m_updatingUi) {
                    setDirty();
                    refreshInspector();
                    refreshStatusPanel();
                }
                return;
            }
            if (role == AnchorRole::MouseMoveRight) {
                m_mouseMove.enabled = true;
                m_mouseMove.width = qBound(0.02, (normalized.x() - m_mouseMove.centerPos.x()) * 2.0, 1.0);
                updateMouseMoveGuides();
                if (!m_updatingUi) {
                    setDirty();
                    refreshInspector();
                    refreshStatusPanel();
                }
                return;
            }
            if (role == AnchorRole::MouseMoveUp) {
                m_mouseMove.enabled = true;
                m_mouseMove.height = qBound(0.02, (m_mouseMove.centerPos.y() - normalized.y()) * 2.0, 1.0);
                updateMouseMoveGuides();
                if (!m_updatingUi) {
                    setDirty();
                    refreshInspector();
                    refreshStatusPanel();
                }
                return;
            }
            if (role == AnchorRole::MouseMoveDown) {
                m_mouseMove.enabled = true;
                m_mouseMove.height = qBound(0.02, (normalized.y() - m_mouseMove.centerPos.y()) * 2.0, 1.0);
                updateMouseMoveGuides();
                if (!m_updatingUi) {
                    setDirty();
                    refreshInspector();
                    refreshStatusPanel();
                }
                return;
            }
            if (role == AnchorRole::MouseMoveSmallEyes) {
                m_mouseMove.enabled = true;
                m_mouseMove.smallEyesEnabled = true;
                m_mouseMove.smallEyesPos = normalized;
                updateMouseMoveGuides();
                if (!m_updatingUi) {
                    setDirty();
                    refreshInspector();
                    refreshStatusPanel();
                }
                return;
            }

            Node *node = findNode(nodeId);
            if (!node) {
                return;
            }

            switch (role) {
            case AnchorRole::Primary:
                node->pos = normalized;
                if (isOrderedStepNodeType(node->type) && !node->multiSteps.isEmpty()) {
                    node->multiSteps[0].pos = normalized;
                }
                if (node->type == NodeType::Drag) {
                    updateDragLine(nodeId);
                }
                break;
            case AnchorRole::Secondary:
                node->endPos = normalized;
                updateDragLine(nodeId);
                break;
            case AnchorRole::MultiStep:
                if (subIndex >= 0 && subIndex < node->multiSteps.size()) {
                    node->multiSteps[subIndex].pos = normalized;
                    if (subIndex == 0) {
                        node->pos = normalized;
                    }
                    updateMultiLines(nodeId);
                }
                break;
            case AnchorRole::SteerCenter:
                node->pos = normalized;
                updateSteerWheelHandles(nodeId);
                break;
            case AnchorRole::SteerLeft:
                node->steerWheel.leftOffset = qBound(0.02, node->pos.x() - normalized.x(), 1.0);
                updateSteerWheelHandles(nodeId);
                break;
            case AnchorRole::SteerRight:
                node->steerWheel.rightOffset = qBound(0.02, normalized.x() - node->pos.x(), 1.0);
                updateSteerWheelHandles(nodeId);
                break;
            case AnchorRole::SteerUp:
                node->steerWheel.upOffset = qBound(0.02, node->pos.y() - normalized.y(), 1.0);
                updateSteerWheelHandles(nodeId);
                break;
            case AnchorRole::SteerDown:
                node->steerWheel.downOffset = qBound(0.02, normalized.y() - node->pos.y(), 1.0);
                updateSteerWheelHandles(nodeId);
                break;
            case AnchorRole::SteerRadiusMin:
            case AnchorRole::SteerRadiusMax: {
                const QPointF centerScene = toScenePoint(node->pos);
                const QSizeF basis = m_backgroundCanvasSize.isValid() ? m_backgroundCanvasSize : QSizeF(m_background.size());
                const qreal shortEdge = qMax<qreal>(1.0, qMin(basis.width(), basis.height()));
                const qreal radius = qBound<qreal>(0.01,
                                                   QLineF(centerScene, scenePos).length() / shortEdge,
                                                   1.0);
                if (role == AnchorRole::SteerRadiusMin) {
                    node->steerWheel.radiusMin = qMin(radius, node->steerWheel.radiusMax);
                } else {
                    node->steerWheel.radiusMax = qMax(radius, node->steerWheel.radiusMin);
                }
                updateSteerWheelHandles(nodeId);
                break;
            }
            case AnchorRole::MouseMoveStart:
            case AnchorRole::MouseMoveLeft:
            case AnchorRole::MouseMoveRight:
            case AnchorRole::MouseMoveUp:
            case AnchorRole::MouseMoveDown:
            case AnchorRole::MouseMoveSmallEyes:
                break;
            }

            if (!m_updatingUi) {
                setDirty();
                refreshInspector();
                refreshStatusPanel();
            }
        });
        item->setSelectionCallback([this, nodeId, role, subIndex]() {
            if (m_updatingUi) {
                return;
            }

            if (role == AnchorRole::MouseMoveStart
                || role == AnchorRole::MouseMoveLeft
                || role == AnchorRole::MouseMoveRight
                || role == AnchorRole::MouseMoveUp
                || role == AnchorRole::MouseMoveDown) {
                m_selectedAnchorRole = role;
                m_selectedAnchorIndex = -1;
                selectMouseMove();
                return;
            }
            if (role == AnchorRole::MouseMoveSmallEyes) {
                selectSmallEyes();
                return;
            }
            m_selectedAnchorRole = role;
            m_selectedAnchorIndex = subIndex;
            selectNode(nodeId);
        });
        m_scene->addItem(item);
        return item;
    };

    if (m_mouseMove.enabled) {
        const QPointF center = m_mouseMove.centerPos;
        const double halfWidth = qMax(0.01, m_mouseMove.width * 0.5);
        const double halfHeight = qMax(0.01, m_mouseMove.height * 0.5);
        m_mouseStartAnchor = createAnchor(AnchorRole::MouseMoveStart,
                                          -1,
                                          -1,
                                          AnchorVisual::Square,
                                          QColor(67, 167, 255),
                                          tr("视角控制"),
                                          center);
        m_mouseMoveLeftAnchor = createAnchor(AnchorRole::MouseMoveLeft,
                                             -1,
                                             -1,
                                             AnchorVisual::Circle,
                                             QColor(67, 167, 255),
                                             tr("左边界"),
                                             QPointF(center.x() - halfWidth, center.y()));
        m_mouseMoveRightAnchor = createAnchor(AnchorRole::MouseMoveRight,
                                              -1,
                                              -1,
                                              AnchorVisual::Circle,
                                              QColor(67, 167, 255),
                                              tr("右边界"),
                                              QPointF(center.x() + halfWidth, center.y()));
        m_mouseMoveUpAnchor = createAnchor(AnchorRole::MouseMoveUp,
                                           -1,
                                           -1,
                                           AnchorVisual::Circle,
                                           QColor(67, 167, 255),
                                           tr("上边界"),
                                           QPointF(center.x(), center.y() - halfHeight));
        m_mouseMoveDownAnchor = createAnchor(AnchorRole::MouseMoveDown,
                                             -1,
                                             -1,
                                             AnchorVisual::Circle,
                                             QColor(67, 167, 255),
                                             tr("下边界"),
                                             QPointF(center.x(), center.y() + halfHeight));
        if (m_mouseMove.smallEyesEnabled) {
            m_smallEyesAnchor = createAnchor(AnchorRole::MouseMoveSmallEyes,
                                             -1,
                                             -1,
                                             AnchorVisual::Circle,
                                             QColor(255, 174, 61),
                    tr("锚定拖动"),
                                             m_mouseMove.smallEyesPos);
        }
    }

    for (const Node &node : m_nodes) {
        if (node.type == NodeType::Unsupported || node.type == NodeType::AndroidKey) {
            continue;
        }

        if (isOrderedStepNodeType(node.type)) {
            QVector<AnchorItem *> anchors;
            QVector<QGraphicsLineItem *> lines;
            anchors.reserve(node.multiSteps.size());
            for (int stepIndex = 0; stepIndex < node.multiSteps.size(); ++stepIndex) {
                const MultiClickStep &step = node.multiSteps.at(stepIndex);
                auto *stepAnchor = createAnchor(AnchorRole::MultiStep,
                                                node.id,
                                                stepIndex,
                                                AnchorVisual::Diamond,
                                                QColor(255, 214, 74),
                                                QString::number(stepIndex + 1),
                                                step.pos);
                anchors.push_back(stepAnchor);
                if (stepIndex > 0) {
                    auto *line = m_scene->addLine(QLineF(anchors.at(stepIndex - 1)->pos(), stepAnchor->pos()),
                                                  QPen(QColor(255, 214, 74), 2.0));
                    line->setZValue(9);
                    lines.push_back(line);
                }
            }
            m_multiAnchors.insert(node.id, anchors);
            m_multiLines.insert(node.id, lines);
            continue;
        }

        AnchorVisual visual = AnchorVisual::Circle;
        QColor color = QColor(100, 218, 115);
        if (node.type == NodeType::ClickTwice) {
            visual = AnchorVisual::DoubleCircle;
            color = QColor(255, 154, 61);
        } else if (node.type == NodeType::Drag) {
            visual = AnchorVisual::Square;
            color = QColor(221, 92, 255);
        }

        auto *primary = createAnchor(AnchorRole::Primary,
                                     node.id,
                                     -1,
                                     visual,
                                     color,
                                     node.type == NodeType::Drag ? tr("Start") : node.key,
                                     node.pos);
        m_primaryAnchors.insert(node.id, primary);

        if (node.type == NodeType::Drag) {
            auto *secondary = createAnchor(AnchorRole::Secondary,
                                           node.id,
                                           -1,
                                           AnchorVisual::Square,
                                           QColor(84, 222, 255),
                                           tr("End"),
                                           node.endPos);
            m_secondaryAnchors.insert(node.id, secondary);

            auto *line = m_scene->addLine(QLineF(primary->pos(), secondary->pos()), QPen(QColor(84, 222, 255), 2.0));
            line->setZValue(10);
            m_dragLines.insert(node.id, line);
        } else if (node.type == NodeType::SteerWheel) {
            m_steerCenterAnchors.insert(node.id,
                                        createAnchor(AnchorRole::SteerCenter,
                                                     node.id,
                                                     -1,
                                                     AnchorVisual::Circle,
                                                     QColor(92, 180, 255),
                                                     tr("方向盘"),
                                                     node.pos));
            updateSteerWheelHandles(node.id);
        }
    }

    updateNodeItemLabels();
    updateMouseMoveGuides();
    syncSceneToSelection();
    fitCanvasToBackground();
}

void KeymapEditorDialog::refreshInspector()
{
    m_updatingUi = true;
    if (m_switchKeyEdit && m_switchKeyEdit->text() != m_switchKey) {
        m_switchKeyEdit->setText(m_switchKey);
    }
    bool enableMultiDelay = false;
    int multiDelayValue = 0;
    if (m_selectionKind == SelectionKind::Node) {
        const Node *node = findNode(m_selectedNodeId);
        if (node && node->type == NodeType::ClickMulti
            && m_selectedAnchorIndex >= 0 && m_selectedAnchorIndex < node->multiSteps.size()) {
            enableMultiDelay = true;
            multiDelayValue = node->multiSteps.at(m_selectedAnchorIndex).delay;
        }
        if (m_addMultiStepAction) {
            m_addMultiStepAction->setEnabled(node && isOrderedStepNodeType(node->type)
                                             && node->multiSteps.size() < 50);
        }
    } else if (m_addMultiStepAction) {
        m_addMultiStepAction->setEnabled(false);
    }
    if (m_multiStepDelaySpin) {
        m_multiStepDelaySpin->setEnabled(enableMultiDelay);
        m_multiStepDelaySpin->setValue(multiDelayValue);
    }
    if (m_mouseSensitivityXSpin) {
        m_mouseSensitivityXSpin->setEnabled(m_mouseMove.enabled);
        m_mouseSensitivityXSpin->setValue(qMax(0.0001, m_mouseMove.sensitivityX));
    }
    if (m_mouseSensitivityYSpin) {
        m_mouseSensitivityYSpin->setEnabled(m_mouseMove.enabled);
        m_mouseSensitivityYSpin->setValue(qMax(0.0001, m_mouseMove.sensitivityY));
    }
    m_updatingUi = false;
}

void KeymapEditorDialog::refreshStatusPanel()
{
    const QStringList blocking = validateBlockingIssues();
    const QStringList warnings = validateWarnings();

    QString selectedLabel = tr("Selection: none");
    switch (m_selectionKind) {
    case SelectionKind::SwitchKey:
        selectedLabel = tr("当前选择：切换键");
        break;
    case SelectionKind::MouseMove:
        selectedLabel = tr("当前选择：自由视角矩形");
        break;
    case SelectionKind::SmallEyes:
        selectedLabel = tr("当前选择：锚定拖动（%1）").arg(displayBindingName(m_mouseMove.smallEyesKey));
        break;
    case SelectionKind::Node:
        if (const Node *node = findNode(m_selectedNodeId)) {
            selectedLabel = tr("当前选择：%1").arg(nodeSummary(*node));
            if (isOrderedStepNodeType(node->type) && m_selectedAnchorIndex >= 0) {
                selectedLabel += tr(" / Step %1").arg(m_selectedAnchorIndex + 1);
                if (node->type == NodeType::ClickMulti && m_selectedAnchorIndex < node->multiSteps.size()) {
                    selectedLabel += tr(" / %1 ms").arg(node->multiSteps.at(m_selectedAnchorIndex).delay);
                }
            } else if (node->type == NodeType::SteerWheel) {
                selectedLabel += tr(" / %1").arg(steerRoleLabel(m_selectedAnchorRole));
            }
        }
        break;
    case SelectionKind::None:
    default:
        break;
    }

    const QString summary = tr("File: %1    Dirty: %2    Controls: %3    Blocking: %4    Warnings: %5")
                                .arg(m_fileNameEdit->text().trimmed().isEmpty() ? tr("(unsaved)") : m_fileNameEdit->text().trimmed())
                                .arg(m_dirty ? tr("yes") : tr("no"))
                                .arg(m_nodes.size() + (m_mouseMove.enabled ? 1 : 0) + (m_mouseMove.smallEyesEnabled ? 1 : 0))
                                .arg(blocking.size())
                                .arg(warnings.size());
    m_statusLabel->setText(summary + "\n" + selectedLabel);
    if (m_selectionHintLabel) {
        m_selectionHintLabel->setText(selectionHintText());
    }

    if (m_validationView) {
        QStringList lines;
        if (blocking.isEmpty()) {
            lines << tr("[OK] No blocking issues.");
        } else {
            lines << tr("[Blocking]");
            for (const QString &issue : blocking) {
                lines << " - " + issue;
            }
        }
        if (!warnings.isEmpty()) {
            lines << tr("[Warnings]");
            for (const QString &warning : warnings) {
                lines << " - " + warning;
            }
        }
        m_validationView->setPlainText(lines.join("\n"));
    }

    const bool canDelete = m_selectionKind == SelectionKind::Node || m_selectionKind == SelectionKind::MouseMove || m_selectionKind == SelectionKind::SmallEyes;
    bool canRebind = m_selectionKind == SelectionKind::SmallEyes;
    const Node *selectedNode = m_selectionKind == SelectionKind::Node ? findNode(m_selectedNodeId) : nullptr;
    if (selectedNode) {
        canRebind = selectedNode->type == NodeType::SteerWheel || nodeTypeRequiresTriggerBinding(selectedNode->type);
    }
    if (m_deleteAction) {
        m_deleteAction->setEnabled(canDelete);
    }
    if (m_rebindAction) {
        m_rebindAction->setEnabled(canRebind);
        if (m_selectionKind == SelectionKind::Node) {
            const bool isSteer = selectedNode && selectedNode->type == NodeType::SteerWheel;
            m_rebindAction->setText(isSteer ? tr("Rebind Keys") : tr("Rebind"));
        } else {
            m_rebindAction->setText(tr("Rebind"));
        }
    }
}

void KeymapEditorDialog::selectSwitchKey()
{
    m_selectionKind = SelectionKind::SwitchKey;
    m_selectedNodeId = -1;
    m_selectedAnchorIndex = -1;
    syncTreeToSelection();
    syncSceneToSelection();
    refreshInspector();
    refreshStatusPanel();
}

void KeymapEditorDialog::selectMouseMove()
{
    m_selectionKind = SelectionKind::MouseMove;
    m_selectedNodeId = -1;
    if (m_selectedAnchorRole != AnchorRole::MouseMoveStart
        && m_selectedAnchorRole != AnchorRole::MouseMoveLeft
        && m_selectedAnchorRole != AnchorRole::MouseMoveRight
        && m_selectedAnchorRole != AnchorRole::MouseMoveUp
        && m_selectedAnchorRole != AnchorRole::MouseMoveDown) {
        m_selectedAnchorRole = AnchorRole::MouseMoveStart;
    }
    m_selectedAnchorIndex = -1;
    syncTreeToSelection();
    syncSceneToSelection();
    refreshInspector();
    refreshStatusPanel();
}

void KeymapEditorDialog::selectSmallEyes()
{
    m_selectionKind = SelectionKind::SmallEyes;
    m_selectedNodeId = -1;
    m_selectedAnchorRole = AnchorRole::MouseMoveSmallEyes;
    m_selectedAnchorIndex = -1;
    syncTreeToSelection();
    syncSceneToSelection();
    refreshInspector();
    refreshStatusPanel();
}

void KeymapEditorDialog::selectNode(int nodeId)
{
    m_selectionKind = SelectionKind::Node;
    m_selectedNodeId = nodeId;
    if (const Node *node = findNode(nodeId)) {
        if (isOrderedStepNodeType(node->type)) {
            if (m_selectedAnchorRole != AnchorRole::MultiStep || m_selectedAnchorIndex < 0 || m_selectedAnchorIndex >= node->multiSteps.size()) {
                m_selectedAnchorRole = AnchorRole::MultiStep;
                m_selectedAnchorIndex = node->multiSteps.isEmpty() ? -1 : 0;
            }
        } else if (node->type == NodeType::SteerWheel) {
            if (m_selectedAnchorRole != AnchorRole::SteerCenter && m_selectedAnchorRole != AnchorRole::SteerLeft
                && m_selectedAnchorRole != AnchorRole::SteerRight && m_selectedAnchorRole != AnchorRole::SteerUp
                && m_selectedAnchorRole != AnchorRole::SteerDown
                && m_selectedAnchorRole != AnchorRole::SteerRadiusMin
                && m_selectedAnchorRole != AnchorRole::SteerRadiusMax) {
                m_selectedAnchorRole = AnchorRole::SteerCenter;
            }
            m_selectedAnchorIndex = -1;
        } else {
            if (m_selectedAnchorRole != AnchorRole::Primary && m_selectedAnchorRole != AnchorRole::Secondary) {
                m_selectedAnchorRole = AnchorRole::Primary;
            }
            m_selectedAnchorIndex = -1;
        }
    }
    syncTreeToSelection();
    syncSceneToSelection();
    refreshInspector();
    refreshStatusPanel();
}

void KeymapEditorDialog::selectNone()
{
    m_selectionKind = SelectionKind::None;
    m_selectedNodeId = -1;
    m_selectedAnchorRole = AnchorRole::Primary;
    m_selectedAnchorIndex = -1;
    syncTreeToSelection();
    syncSceneToSelection();
    refreshInspector();
    refreshStatusPanel();
}

void KeymapEditorDialog::syncTreeToSelection()
{
    if (!m_tree) {
        return;
    }

    QSignalBlocker blocker(m_tree);
    m_tree->clearSelection();

    switch (m_selectionKind) {
    case SelectionKind::SwitchKey:
        if (m_switchTreeItem) {
            m_switchTreeItem->setSelected(true);
        }
        break;
    case SelectionKind::MouseMove:
        if (m_mouseMoveTreeItem) {
            m_mouseMoveTreeItem->setSelected(true);
        }
        break;
    case SelectionKind::Node:
        if (m_nodeTreeItems.contains(m_selectedNodeId)) {
            m_nodeTreeItems.value(m_selectedNodeId)->setSelected(true);
        }
        break;
    case SelectionKind::None:
    default:
        break;
    }
}

void KeymapEditorDialog::syncSceneToSelection()
{
    const auto clearSelection = [this]() {
        for (AnchorItem *item : std::as_const(m_primaryAnchors)) {
            item->setSelected(false);
        }
        for (AnchorItem *item : std::as_const(m_secondaryAnchors)) {
            item->setSelected(false);
        }
        for (const auto &items : std::as_const(m_multiAnchors)) {
            for (AnchorItem *item : items) {
                item->setSelected(false);
            }
        }
        for (AnchorItem *item : std::as_const(m_steerCenterAnchors)) {
            item->setSelected(false);
        }
        for (AnchorItem *item : std::as_const(m_steerLeftAnchors)) {
            item->setSelected(false);
        }
        for (AnchorItem *item : std::as_const(m_steerRightAnchors)) {
            item->setSelected(false);
        }
        for (AnchorItem *item : std::as_const(m_steerUpAnchors)) {
            item->setSelected(false);
        }
        for (AnchorItem *item : std::as_const(m_steerDownAnchors)) {
            item->setSelected(false);
        }
        for (AnchorItem *item : std::as_const(m_steerRadiusMinAnchors)) {
            item->setSelected(false);
        }
        for (AnchorItem *item : std::as_const(m_steerRadiusMaxAnchors)) {
            item->setSelected(false);
        }
        for (SteerRadiusRingItem *item : std::as_const(m_steerRangeItems)) {
            item->setSelected(false);
        }
        for (SteerRadiusRingItem *item : std::as_const(m_steerInnerRangeItems)) {
            item->setSelected(false);
        }
        if (m_mouseMoveRangeItem) {
            m_mouseMoveRangeItem->setSelected(false);
        }
        if (m_mouseStartAnchor) {
            m_mouseStartAnchor->setSelected(false);
        }
        if (m_mouseMoveLeftAnchor) {
            m_mouseMoveLeftAnchor->setSelected(false);
        }
        if (m_mouseMoveRightAnchor) {
            m_mouseMoveRightAnchor->setSelected(false);
        }
        if (m_mouseMoveUpAnchor) {
            m_mouseMoveUpAnchor->setSelected(false);
        }
        if (m_mouseMoveDownAnchor) {
            m_mouseMoveDownAnchor->setSelected(false);
        }
        if (m_smallEyesAnchor) {
            m_smallEyesAnchor->setSelected(false);
        }
    };

    const auto selectItem = [this](QGraphicsItem *item) {
        if (!item) {
            return;
        }
        const bool wasUpdating = m_updatingUi;
        m_updatingUi = true;
        item->setSelected(true);
        m_updatingUi = wasUpdating;
        if (m_view) {
            m_view->centerOn(item);
        }
    };

    clearSelection();

    switch (m_selectionKind) {
    case SelectionKind::MouseMove:
        switch (m_selectedAnchorRole) {
        case AnchorRole::MouseMoveLeft:
            selectItem(m_mouseMoveLeftAnchor);
            break;
        case AnchorRole::MouseMoveRight:
            selectItem(m_mouseMoveRightAnchor);
            break;
        case AnchorRole::MouseMoveUp:
            selectItem(m_mouseMoveUpAnchor);
            break;
        case AnchorRole::MouseMoveDown:
            selectItem(m_mouseMoveDownAnchor);
            break;
        case AnchorRole::MouseMoveStart:
        default:
            selectItem(m_mouseStartAnchor);
            break;
        }
        break;
    case SelectionKind::SmallEyes:
        selectItem(m_smallEyesAnchor);
        break;
    case SelectionKind::Node:
        if (const Node *node = findNode(m_selectedNodeId)) {
            if (isOrderedStepNodeType(node->type)) {
                const QVector<AnchorItem *> anchors = m_multiAnchors.value(m_selectedNodeId);
                if (!anchors.isEmpty()) {
                    const int index = qBound(0, m_selectedAnchorIndex < 0 ? 0 : m_selectedAnchorIndex, anchors.size() - 1);
                    selectItem(anchors.at(index));
                }
            } else if (node->type == NodeType::SteerWheel) {
                switch (m_selectedAnchorRole) {
                case AnchorRole::SteerLeft:
                    selectItem(m_steerLeftAnchors.value(m_selectedNodeId));
                    break;
                case AnchorRole::SteerRight:
                    selectItem(m_steerRightAnchors.value(m_selectedNodeId));
                    break;
                case AnchorRole::SteerUp:
                    selectItem(m_steerUpAnchors.value(m_selectedNodeId));
                    break;
                case AnchorRole::SteerDown:
                    selectItem(m_steerDownAnchors.value(m_selectedNodeId));
                    break;
                case AnchorRole::SteerRadiusMin:
                    selectItem(m_steerInnerRangeItems.value(m_selectedNodeId));
                    break;
                case AnchorRole::SteerRadiusMax:
                    selectItem(m_steerRangeItems.value(m_selectedNodeId));
                    break;
                case AnchorRole::SteerCenter:
                default:
                    selectItem(m_steerCenterAnchors.value(m_selectedNodeId));
                    break;
                }
            } else if (m_selectedAnchorRole == AnchorRole::Secondary) {
                selectItem(m_secondaryAnchors.value(m_selectedNodeId));
            } else {
                selectItem(m_primaryAnchors.value(m_selectedNodeId));
            }
        }
        break;
    default:
        break;
    }
}

void KeymapEditorDialog::updateNodeItemLabels()
{
    if (m_mouseStartAnchor) {
        m_mouseStartAnchor->setLabel(tr("自由视角"));
    }
    if (m_smallEyesAnchor) {
        m_smallEyesAnchor->setLabel(tr("锚定拖动\n%1").arg(displayBindingName(m_mouseMove.smallEyesKey)));
    }

    for (const Node &node : m_nodes) {
        if (m_primaryAnchors.contains(node.id) && node.type != NodeType::Drag && node.type != NodeType::SteerWheel) {
            m_primaryAnchors.value(node.id)->setLabel(displayBindingName(node.key));
        }
        if (m_secondaryAnchors.contains(node.id)) {
            m_secondaryAnchors.value(node.id)->setLabel(tr("End"));
        }
        if (m_multiAnchors.contains(node.id)) {
            const QVector<AnchorItem *> anchors = m_multiAnchors.value(node.id);
            for (int stepIndex = 0; stepIndex < anchors.size(); ++stepIndex) {
                const QString stepLabel = node.type == NodeType::WheelClickSequence
                    ? tr("Step %1").arg(stepIndex + 1)
                    : tr("%1\n%2")
                          .arg(QString::number(stepIndex + 1))
                          .arg(displayBindingName(node.key));
                anchors.at(stepIndex)->setLabel(stepLabel);
            }
        }
        if (m_steerCenterAnchors.contains(node.id)) {
            m_steerCenterAnchors.value(node.id)->setLabel(tr("方向盘"));
        }
        if (m_steerLeftAnchors.contains(node.id)) {
            m_steerLeftAnchors.value(node.id)->setLabel(tr("左\n%1").arg(displayBindingName(node.steerWheel.leftKey)));
        }
        if (m_steerRightAnchors.contains(node.id)) {
            m_steerRightAnchors.value(node.id)->setLabel(tr("右\n%1").arg(displayBindingName(node.steerWheel.rightKey)));
        }
        if (m_steerUpAnchors.contains(node.id)) {
            m_steerUpAnchors.value(node.id)->setLabel(tr("上\n%1").arg(displayBindingName(node.steerWheel.upKey)));
        }
        if (m_steerDownAnchors.contains(node.id)) {
            m_steerDownAnchors.value(node.id)->setLabel(tr("下\n%1").arg(displayBindingName(node.steerWheel.downKey)));
        }
        if (m_steerRadiusMinAnchors.contains(node.id)) {
            m_steerRadiusMinAnchors.value(node.id)->setLabel(tr("r-\n%1").arg(QString::number(node.steerWheel.radiusMin, 'f', 3)));
        }
        if (m_steerRadiusMaxAnchors.contains(node.id)) {
            m_steerRadiusMaxAnchors.value(node.id)->setLabel(tr("r+\n%1").arg(QString::number(node.steerWheel.radiusMax, 'f', 3)));
        }
        if (m_steerInnerRangeItems.contains(node.id) && m_steerInnerRangeItems.value(node.id)) {
            m_steerInnerRangeItems.value(node.id)->setLabel(tr("r- %1").arg(QString::number(node.steerWheel.radiusMin, 'f', 3)));
        }
        if (m_steerRangeItems.contains(node.id) && m_steerRangeItems.value(node.id)) {
            m_steerRangeItems.value(node.id)->setLabel(tr("r+ %1").arg(QString::number(node.steerWheel.radiusMax, 'f', 3)));
        }
        if (m_steerKeyLabels.contains(node.id)) {
            const QVector<QGraphicsSimpleTextItem *> labels = m_steerKeyLabels.value(node.id);
            if (labels.size() >= 4) {
                labels.at(0)->setText(displayBindingName(node.steerWheel.upKey));
                labels.at(1)->setText(displayBindingName(node.steerWheel.leftKey));
                labels.at(2)->setText(displayBindingName(node.steerWheel.downKey));
                labels.at(3)->setText(displayBindingName(node.steerWheel.rightKey));
            }
        }
    }
}

void KeymapEditorDialog::updateDragLine(int nodeId)
{
    if (!m_dragLines.contains(nodeId) || !m_primaryAnchors.contains(nodeId) || !m_secondaryAnchors.contains(nodeId)) {
        return;
    }

    m_dragLines.value(nodeId)->setLine(QLineF(m_primaryAnchors.value(nodeId)->pos(),
                                              m_secondaryAnchors.value(nodeId)->pos()));
}

void KeymapEditorDialog::updateMultiLines(int nodeId)
{
    if (!m_multiLines.contains(nodeId) || !m_multiAnchors.contains(nodeId)) {
        return;
    }

    const QVector<AnchorItem *> anchors = m_multiAnchors.value(nodeId);
    const QVector<QGraphicsLineItem *> lines = m_multiLines.value(nodeId);
    const int count = qMin(lines.size(), qMax(0, anchors.size() - 1));
    for (int index = 0; index < count; ++index) {
        lines.at(index)->setLine(QLineF(anchors.at(index)->pos(), anchors.at(index + 1)->pos()));
    }
}

void KeymapEditorDialog::updateMouseMoveGuides()
{
    if (!m_scene) {
        return;
    }

    auto ensureRect = [this](MouseMoveRectItem *&item) {
        if (!item) {
            item = new MouseMoveRectItem();
            item->setMoveCallback([this](const QPointF &scenePos) {
                m_mouseMove.enabled = true;
                m_mouseMove.centerPos = toNormalizedPoint(scenePos);
                updateMouseMoveGuides();
                if (!m_updatingUi) {
                    setDirty();
                    rebuildTree();
                    refreshInspector();
                    refreshStatusPanel();
                }
            });
            item->setSelectionCallback([this]() {
                if (m_updatingUi) {
                    return;
                }
                selectMouseMove();
            });
            m_scene->addItem(item);
        }
    };

    auto ensureRing = [this](QGraphicsEllipseItem *&item, const QRectF &rect, const QPen &pen, const QBrush &brush, qreal zValue) {
        if (!item) {
            item = m_scene->addEllipse(rect, pen, brush);
            item->setZValue(zValue);
        } else {
            item->setRect(rect);
            item->setPen(pen);
            item->setBrush(brush);
        }
    };

    auto hideRect = [this](MouseMoveRectItem *&item) {
        if (item) {
            m_scene->removeItem(item);
            delete item;
            item = nullptr;
        }
    };

    auto hideRing = [this](QGraphicsEllipseItem *&item) {
        if (item) {
            m_scene->removeItem(item);
            delete item;
            item = nullptr;
        }
    };

    auto hideLine = [this](QGraphicsLineItem *&item) {
        if (item) {
            m_scene->removeItem(item);
            delete item;
            item = nullptr;
        }
    };

    if (m_mouseMove.enabled) {
        const qreal halfWidthNorm = qBound(0.01, m_mouseMove.width * 0.5, 0.5);
        const qreal halfHeightNorm = qBound(0.01, m_mouseMove.height * 0.5, 0.5);
        const QPointF centerNorm(qBound(halfWidthNorm, m_mouseMove.centerPos.x(), 1.0 - halfWidthNorm),
                                 qBound(halfHeightNorm, m_mouseMove.centerPos.y(), 1.0 - halfHeightNorm));
        const QPointF leftNorm(centerNorm.x() - halfWidthNorm, centerNorm.y());
        const QPointF rightNorm(centerNorm.x() + halfWidthNorm, centerNorm.y());
        const QPointF upNorm(centerNorm.x(), centerNorm.y() - halfHeightNorm);
        const QPointF downNorm(centerNorm.x(), centerNorm.y() + halfHeightNorm);
        const QPointF center = toScenePoint(centerNorm);
        const QSizeF basis = m_backgroundCanvasSize.isValid() ? m_backgroundCanvasSize : QSizeF(m_background.size());
        const qreal width = qMax<qreal>(18.0, basis.width() * (halfWidthNorm * 2.0));
        const qreal height = qMax<qreal>(18.0, basis.height() * (halfHeightNorm * 2.0));
        QPen pen(QColor(67, 167, 255, 210));
        pen.setStyle(Qt::DashLine);
        pen.setWidthF(2.0);
        const QBrush brush(QColor(67, 167, 255, 28));

        m_mouseMove.centerPos = centerNorm;
        m_mouseMove.width = halfWidthNorm * 2.0;
        m_mouseMove.height = halfHeightNorm * 2.0;

        const bool wasUpdating = m_updatingUi;
        m_updatingUi = true;
        if (m_mouseStartAnchor) {
            m_mouseStartAnchor->setPos(center);
        }
        if (m_mouseMoveLeftAnchor) {
            m_mouseMoveLeftAnchor->setPos(toScenePoint(leftNorm));
        }
        if (m_mouseMoveRightAnchor) {
            m_mouseMoveRightAnchor->setPos(toScenePoint(rightNorm));
        }
        if (m_mouseMoveUpAnchor) {
            m_mouseMoveUpAnchor->setPos(toScenePoint(upNorm));
        }
        if (m_mouseMoveDownAnchor) {
            m_mouseMoveDownAnchor->setPos(toScenePoint(downNorm));
        }
        ensureRect(m_mouseMoveRangeItem);
        m_mouseMoveRangeItem->setRectSize(QSizeF(width, height));
        m_mouseMoveRangeItem->setAppearance(pen, brush);
        m_mouseMoveRangeItem->setPos(center);
        m_updatingUi = wasUpdating;
    } else {
        hideRect(m_mouseMoveRangeItem);
    }

    if (m_mouseMove.enabled && m_mouseMove.smallEyesEnabled) {
        const QPointF center = toScenePoint(m_mouseMove.smallEyesPos);
        const QSizeF basis = m_backgroundCanvasSize.isValid() ? m_backgroundCanvasSize : QSizeF(m_background.size());
        const qreal rx = qMax<qreal>(28.0, basis.width() * 0.04);
        const qreal ry = qMax<qreal>(28.0, basis.height() * 0.055);
        QPen pen(QColor(255, 174, 61, 220));
        pen.setStyle(Qt::DashDotLine);
        pen.setWidthF(2.0);
        ensureRing(m_omniWheelRangeItem, QRectF(center.x() - rx, center.y() - ry, rx * 2.0, ry * 2.0), pen, Qt::NoBrush, 6.0);

        const QPointF lookCenter = toScenePoint(m_mouseMove.centerPos);
        const bool wasUpdating = m_updatingUi;
        m_updatingUi = true;
        if (m_smallEyesAnchor) {
            m_smallEyesAnchor->setPos(center);
        }
        m_updatingUi = wasUpdating;
        if (!m_mouseMoveGuideLine) {
            m_mouseMoveGuideLine = m_scene->addLine(QLineF(lookCenter, center), QPen(QColor(255, 215, 92, 180), 1.5, Qt::DashDotDotLine));
            m_mouseMoveGuideLine->setZValue(5.0);
        } else {
            m_mouseMoveGuideLine->setLine(QLineF(lookCenter, center));
        }
    } else {
        hideRing(m_omniWheelRangeItem);
        hideLine(m_mouseMoveGuideLine);
    }
}

void KeymapEditorDialog::updateSteerWheelHandles(int nodeId)
{
    Node *node = findNode(nodeId);
    if (!node) {
        return;
    }

    const QPointF center = clampNormalized(node->pos);
    const QPointF left = clampNormalized({ center.x() - node->steerWheel.leftOffset, center.y() });
    const QPointF right = clampNormalized({ center.x() + node->steerWheel.rightOffset, center.y() });
    const QPointF up = clampNormalized({ center.x(), center.y() - node->steerWheel.upOffset });
    const QPointF down = clampNormalized({ center.x(), center.y() + node->steerWheel.downOffset });
    const qreal radiusMin = qMax<qreal>(0.01, node->steerWheel.radiusMin);
    const qreal radiusMax = qMax<qreal>(radiusMin, node->steerWheel.radiusMax);

    const bool wasUpdating = m_updatingUi;
    m_updatingUi = true;
    if (m_steerCenterAnchors.contains(nodeId)) {
        m_steerCenterAnchors.value(nodeId)->setPos(toScenePoint(center));
    }
    if (m_steerLeftAnchors.contains(nodeId)) {
        m_steerLeftAnchors.value(nodeId)->setPos(toScenePoint(left));
    }
    if (m_steerRightAnchors.contains(nodeId)) {
        m_steerRightAnchors.value(nodeId)->setPos(toScenePoint(right));
    }
    if (m_steerUpAnchors.contains(nodeId)) {
        m_steerUpAnchors.value(nodeId)->setPos(toScenePoint(up));
    }
    if (m_steerDownAnchors.contains(nodeId)) {
        m_steerDownAnchors.value(nodeId)->setPos(toScenePoint(down));
    }
    m_updatingUi = wasUpdating;

    QVector<QGraphicsLineItem *> guideLines = m_steerGuideLines.value(nodeId);
    if (guideLines.size() != 4) {
        guideLines.clear();
        guideLines << m_scene->addLine(QLineF(), QPen(QColor(92, 180, 255, 180), 1.5, Qt::DashLine))
                   << m_scene->addLine(QLineF(), QPen(QColor(92, 180, 255, 180), 1.5, Qt::DashLine))
                   << m_scene->addLine(QLineF(), QPen(QColor(92, 180, 255, 180), 1.5, Qt::DashLine))
                   << m_scene->addLine(QLineF(), QPen(QColor(92, 180, 255, 180), 1.5, Qt::DashLine));
        for (QGraphicsLineItem *line : guideLines) {
            line->setZValue(7.0);
        }
        m_steerGuideLines.insert(nodeId, guideLines);
    }

    const QPointF centerScene = toScenePoint(center);
    const QPointF leftScene = toScenePoint(left);
    const QPointF rightScene = toScenePoint(right);
    const QPointF upScene = toScenePoint(up);
    const QPointF downScene = toScenePoint(down);
    const QSizeF basis = m_backgroundCanvasSize.isValid() ? m_backgroundCanvasSize : QSizeF(m_background.size());
    const qreal shortEdge = qMax<qreal>(1.0, qMin(basis.width(), basis.height()));
    const qreal radiusMinPx = qMax<qreal>(12.0, shortEdge * radiusMin);
    const qreal radiusMaxPx = qMax(radiusMinPx, shortEdge * radiusMax);
    guideLines[0]->setLine(QLineF(centerScene, leftScene));
    guideLines[1]->setLine(QLineF(centerScene, rightScene));
    guideLines[2]->setLine(QLineF(centerScene, upScene));
    guideLines[3]->setLine(QLineF(centerScene, downScene));

    QVector<QGraphicsSimpleTextItem *> keyLabels = m_steerKeyLabels.value(nodeId);
    if (keyLabels.size() != 4) {
        keyLabels.clear();
        for (int i = 0; i < 4; ++i) {
            auto *label = m_scene->addSimpleText(QString());
            QFont font = label->font();
            font.setBold(true);
            font.setPointSizeF(qMax<qreal>(10.0, font.pointSizeF()));
            label->setFont(font);
            label->setBrush(QColor(255, 255, 255, 235));
            label->setZValue(9.0);
            keyLabels.push_back(label);
        }
        m_steerKeyLabels.insert(nodeId, keyLabels);
    }
    if (keyLabels.size() >= 4) {
        keyLabels.at(0)->setText(displayBindingName(node->steerWheel.upKey));
        keyLabels.at(1)->setText(displayBindingName(node->steerWheel.leftKey));
        keyLabels.at(2)->setText(displayBindingName(node->steerWheel.downKey));
        keyLabels.at(3)->setText(displayBindingName(node->steerWheel.rightKey));
    }

    const auto placeKeyLabel = [](QGraphicsSimpleTextItem *label,
                                  const QPointF &anchorPos,
                                  const QPointF &offset) {
        if (!label) {
            return;
        }
        const QRectF bounds = label->boundingRect();
        label->setPos(anchorPos + offset - QPointF(bounds.width() * 0.5, bounds.height() * 0.5));
    };
    placeKeyLabel(keyLabels.value(0), upScene, QPointF(0.0, -18.0));
    placeKeyLabel(keyLabels.value(1), leftScene, QPointF(-18.0, 0.0));
    placeKeyLabel(keyLabels.value(2), downScene, QPointF(0.0, 18.0));
    placeKeyLabel(keyLabels.value(3), rightScene, QPointF(18.0, 0.0));

    const auto ensureSteerRing = [this, nodeId](QHash<int, SteerRadiusRingItem *> &rings,
                                                AnchorRole role,
                                                const QColor &color,
                                                Qt::PenStyle penStyle) {
        if (rings.contains(nodeId) && rings.value(nodeId)) {
            return rings.value(nodeId);
        }

        auto *ring = new SteerRadiusRingItem(role, nodeId, color, penStyle);
        ring->setSelectionCallback([this, nodeId, role]() {
            if (m_updatingUi) {
                return;
            }
            m_selectedAnchorRole = role;
            m_selectedAnchorIndex = -1;
            selectNode(nodeId);
        });
        ring->setDragCallback([this, nodeId, role](const QPointF &scenePos) {
            if (m_updatingUi) {
                return;
            }

            Node *dragNode = findNode(nodeId);
            if (!dragNode) {
                return;
            }

            const QPointF centerScenePos = toScenePoint(dragNode->pos);
            const QSizeF basisSize = m_backgroundCanvasSize.isValid() ? m_backgroundCanvasSize : QSizeF(m_background.size());
            const qreal shortEdgeBasis = qMax<qreal>(1.0, qMin(basisSize.width(), basisSize.height()));
            const qreal radius = qBound<qreal>(0.01,
                                               QLineF(centerScenePos, scenePos).length() / shortEdgeBasis,
                                               1.0);
            if (role == AnchorRole::SteerRadiusMin) {
                dragNode->steerWheel.radiusMin = qMin(radius, dragNode->steerWheel.radiusMax);
            } else {
                dragNode->steerWheel.radiusMax = qMax(radius, dragNode->steerWheel.radiusMin);
            }

            updateSteerWheelHandles(nodeId);
            setDirty();
            refreshInspector();
            refreshStatusPanel();
        });
        m_scene->addItem(ring);
        rings.insert(nodeId, ring);
        return ring;
    };

    auto *outerRing = ensureSteerRing(m_steerRangeItems,
                                      AnchorRole::SteerRadiusMax,
                                      QColor(92, 180, 255, 220),
                                      Qt::DashDotLine);
    auto *innerRing = ensureSteerRing(m_steerInnerRangeItems,
                                      AnchorRole::SteerRadiusMin,
                                      QColor(114, 220, 188, 220),
                                      Qt::DashLine);
    outerRing->setPos(centerScene);
    outerRing->setRadius(radiusMaxPx);
    innerRing->setPos(centerScene);
    innerRing->setRadius(radiusMinPx);

    updateNodeItemLabels();
}

void KeymapEditorDialog::applyCommonBindingChange(const QString &binding)
{
    const QString canonical = canonicalBindingName(binding);
    bool keepCaptureOpen = false;

    switch (m_captureTarget) {
    case CaptureTarget::SwitchKey:
        m_switchKey = canonical;
        if (m_switchKeyEdit) {
            m_switchKeyEdit->setText(canonical);
        }
        setDirty();
        rebuildTree();
        break;
    case CaptureTarget::MouseMoveSmallEyesKey:
        m_mouseMove.enabled = true;
        m_mouseMove.smallEyesEnabled = true;
        m_mouseMove.smallEyesKey = canonical;
        setDirty();
        rebuildScene();
        break;
    case CaptureTarget::NodeKey: {
        Node *node = findNode(m_captureNodeId);
        if (node) {
            node->key = canonical;
            setDirty();
            rebuildTree();
            rebuildScene();
            refreshInspector();
        }
        break;
    }
    case CaptureTarget::SteerUpKey:
    case CaptureTarget::SteerLeftKey:
    case CaptureTarget::SteerDownKey:
    case CaptureTarget::SteerRightKey: {
        Node *node = findNode(m_captureNodeId);
        if (node) {
            switch (m_captureTarget) {
            case CaptureTarget::SteerUpKey:
                node->steerWheel.upKey = canonical;
                break;
            case CaptureTarget::SteerLeftKey:
                node->steerWheel.leftKey = canonical;
                break;
            case CaptureTarget::SteerDownKey:
                node->steerWheel.downKey = canonical;
                break;
            case CaptureTarget::SteerRightKey:
                node->steerWheel.rightKey = canonical;
                break;
            case CaptureTarget::None:
            case CaptureTarget::SwitchKey:
            case CaptureTarget::MouseMoveSmallEyesKey:
            case CaptureTarget::NodeKey:
                break;
            }
            setDirty();
            rebuildScene();
            refreshInspector();
            keepCaptureOpen = advanceSteerCaptureSequence();
        }
        break;
    }
    case CaptureTarget::None:
    default:
        break;
    }

    if (!keepCaptureOpen) {
        endCapture();
    }
    refreshStatusPanel();
}

void KeymapEditorDialog::setDirty(bool dirty)
{
    m_dirty = dirty;
}

void KeymapEditorDialog::fitCanvasToBackground()
{
    if (!m_view || !m_backgroundItem) {
        return;
    }

    const QRectF rect = m_backgroundItem->sceneBoundingRect();
    if (!rect.isValid() || rect.isEmpty()) {
        return;
    }

    m_view->resetTransform();
    m_view->fitInView(rect, Qt::KeepAspectRatio);
}

void KeymapEditorDialog::addNode(NodeType type)
{
    addNodeAt(type, QPointF(0.5, 0.5));
}

void KeymapEditorDialog::addNodeAt(NodeType type, const QPointF &normalizedPos)
{
    Node node;
    node.id = nextNodeId();
    node.type = type;
    node.pos = clampNormalized(normalizedPos);
    node.key = type == NodeType::AndroidKey ? "Key_Home" : "Key_Space";

    switch (type) {
    case NodeType::ClickTwice:
        node.key = "Key_Q";
        break;
    case NodeType::ClickMulti: {
        node.key = "Key_C";
        MultiClickStep step;
        step.id = m_nextSubId++;
        step.pos = node.pos;
        node.multiSteps.push_back(step);
        normalizeMultiStepOrder(&node, step.id);
        break;
    }
    case NodeType::WheelClickSequence: {
        node.key.clear();
        MultiClickStep step;
        step.id = m_nextSubId++;
        step.pos = node.pos;
        node.multiSteps.push_back(step);
        normalizeMultiStepOrder(&node, step.id);
        break;
    }
    case NodeType::SteerWheel:
        node.steerWheel = SteerWheelConfig {};
        break;
    case NodeType::Drag:
        node.key = "Key_Up";
        node.endPos = clampNormalized({ node.pos.x() + 0.12, node.pos.y() });
        break;
    case NodeType::AndroidKey:
    case NodeType::Click:
    case NodeType::Unsupported:
        break;
    }

    m_nodes.push_back(node);
    setDirty();
    rebuildTree();
    rebuildScene();

    if (isOrderedStepNodeType(type)) {
        m_selectedAnchorRole = AnchorRole::MultiStep;
        m_selectedAnchorIndex = 0;
    } else if (type == NodeType::SteerWheel) {
        m_selectedAnchorRole = AnchorRole::SteerCenter;
        m_selectedAnchorIndex = -1;
    } else {
        m_selectedAnchorRole = AnchorRole::Primary;
        m_selectedAnchorIndex = -1;
    }

    selectNode(node.id);

    if (type == NodeType::SteerWheel) {
        beginSteerCaptureSequence(node.id);
    } else if (nodeTypeRequiresTriggerBinding(type)) {
        beginCapture(CaptureTarget::NodeKey, node.id);
    }
}

void KeymapEditorDialog::addSmallEyesAt(const QPointF &normalizedPos)
{
    m_preservedMouseMoveRaw = QJsonObject {};
    m_mouseMove.rawObject = QJsonObject {};
    m_mouseMove.rawSmallEyesObject = QJsonObject {};
    m_mouseMove.enabled = true;
    m_mouseMove.smallEyesEnabled = true;
    m_mouseMove.smallEyesPos = clampNormalized(normalizedPos);
    setDirty();
    rebuildTree();
    rebuildScene();
    selectSmallEyes();
    beginCapture(CaptureTarget::MouseMoveSmallEyesKey);
}

void KeymapEditorDialog::setMouseMoveStartAt(const QPointF &normalizedPos)
{
    m_preservedMouseMoveRaw = QJsonObject {};
    m_mouseMove.rawObject = QJsonObject {};
    m_mouseMove.enabled = true;
    m_mouseMove.centerPos = clampNormalized(normalizedPos);
    setDirty();
    rebuildTree();
    rebuildScene();
    selectMouseMove();
}

void KeymapEditorDialog::addMultiStepToSelected(const QPointF &normalizedPos)
{
    Node *node = findNode(m_selectedNodeId);
    if (!node || !isOrderedStepNodeType(node->type) || node->multiSteps.size() >= 50) {
        return;
    }

    MultiClickStep step;
    step.id = m_nextSubId++;
    if (node->type == NodeType::ClickMulti) {
        if (m_selectedAnchorIndex >= 0 && m_selectedAnchorIndex < node->multiSteps.size()) {
            step.delay = node->multiSteps.at(m_selectedAnchorIndex).delay + 60;
        } else {
            step.delay = node->multiSteps.isEmpty() ? 0 : node->multiSteps.last().delay + 60;
        }
    } else {
        step.delay = 0;
    }
    step.pos = clampNormalized(normalizedPos);
    if (node->type == NodeType::WheelClickSequence) {
        int insertIndex = node->multiSteps.size();
        if (m_selectedAnchorIndex >= 0 && m_selectedAnchorIndex < node->multiSteps.size()) {
            insertIndex = m_selectedAnchorIndex + 1;
        }
        node->multiSteps.insert(insertIndex, step);
    } else {
        node->multiSteps.push_back(step);
    }
    normalizeMultiStepOrder(node, step.id);
    setDirty();
    rebuildScene();
    selectNode(node->id);
}

void KeymapEditorDialog::addToolbarMultiStep()
{
    Node *node = findNode(m_selectedNodeId);
    if (!node || !isOrderedStepNodeType(node->type) || node->multiSteps.size() >= 50) {
        return;
    }

    QPointF basePos = node->multiSteps.isEmpty() ? node->pos : node->multiSteps.last().pos;
    if (m_selectedAnchorIndex >= 0 && m_selectedAnchorIndex < node->multiSteps.size()) {
        basePos = node->multiSteps.at(m_selectedAnchorIndex).pos;
    }

    addMultiStepToSelected(clampNormalized(basePos + QPointF(0.035, 0.035)));
}

void KeymapEditorDialog::duplicateSelectedNode()
{
    Node *node = findNode(m_selectedNodeId);
    if (!node) {
        return;
    }

    Node copy = *node;
    copy.id = nextNodeId();
    if (copy.type == NodeType::Drag) {
        copy.pos += QPointF(0.02, 0.02);
        copy.endPos += QPointF(0.02, 0.02);
    } else if (isOrderedStepNodeType(copy.type)) {
        for (MultiClickStep &step : copy.multiSteps) {
            step.id = m_nextSubId++;
            step.pos = clampNormalized(step.pos + QPointF(0.02, 0.02));
        }
        if (!copy.multiSteps.isEmpty()) {
            copy.pos = copy.multiSteps.first().pos;
        }
    } else if (copy.type == NodeType::SteerWheel) {
        copy.pos = clampNormalized(copy.pos + QPointF(0.02, 0.02));
    } else {
        copy.pos = clampNormalized(copy.pos + QPointF(0.02, 0.02));
    }

    m_nodes.push_back(copy);
    setDirty();
    rebuildTree();
    rebuildScene();
    selectNode(copy.id);
}

void KeymapEditorDialog::deleteSelectedNode()
{
    if (m_selectionKind == SelectionKind::SmallEyes) {
        m_mouseMove.smallEyesEnabled = false;
        m_mouseMove.rawSmallEyesObject = QJsonObject {};
        setDirty();
        rebuildTree();
        rebuildScene();
        selectNone();
        return;
    }

    if (m_selectionKind == SelectionKind::MouseMove) {
        m_mouseMove.enabled = false;
        m_mouseMove.smallEyesEnabled = false;
        m_mouseMove.rawObject = QJsonObject {};
        m_mouseMove.rawSmallEyesObject = QJsonObject {};
        m_preservedMouseMoveRaw = QJsonObject {};
        setDirty();
        rebuildTree();
        rebuildScene();
        selectNone();
        return;
    }

    if (m_selectionKind != SelectionKind::Node) {
        return;
    }

    const int index = std::distance(m_nodes.begin(), std::find_if(m_nodes.begin(), m_nodes.end(), [this](const Node &node) {
                                         return node.id == m_selectedNodeId;
                                     }));
    if (index < 0 || index >= m_nodes.size()) {
        return;
    }

    m_nodes.removeAt(index);
    setDirty();
    rebuildTree();
    rebuildScene();
    selectNone();
}

void KeymapEditorDialog::rebindSelectedNode()
{
    if (m_selectionKind == SelectionKind::SmallEyes) {
        beginCapture(CaptureTarget::MouseMoveSmallEyesKey);
        return;
    }

    if (m_selectionKind == SelectionKind::SwitchKey) {
        beginCapture(CaptureTarget::SwitchKey);
        return;
    }

    if (m_selectionKind != SelectionKind::Node) {
        return;
    }

    const Node *node = findNode(m_selectedNodeId);
    if (!node) {
        return;
    }

    if (!nodeTypeRequiresTriggerBinding(node->type) && node->type != NodeType::SteerWheel) {
        return;
    }

    if (node->type == NodeType::SteerWheel) {
        switch (m_selectedAnchorRole) {
        case AnchorRole::SteerUp:
            beginCapture(CaptureTarget::SteerUpKey, node->id);
            break;
        case AnchorRole::SteerLeft:
            beginCapture(CaptureTarget::SteerLeftKey, node->id);
            break;
        case AnchorRole::SteerDown:
            beginCapture(CaptureTarget::SteerDownKey, node->id);
            break;
        case AnchorRole::SteerRight:
            beginCapture(CaptureTarget::SteerRightKey, node->id);
            break;
        case AnchorRole::SteerCenter:
        default:
            beginSteerCaptureSequence(node->id);
            break;
        }
        return;
    }

    beginCapture(CaptureTarget::NodeKey, node->id);
}

void KeymapEditorDialog::showCanvasContextMenu(const QPointF &scenePos, const QPoint &globalPos)
{
    if (m_suppressNextContextMenu) {
        m_suppressNextContextMenu = false;
        return;
    }

    if (m_captureTarget != CaptureTarget::None || !isInsideFrame(scenePos)) {
        return;
    }

    AnchorItem *hitAnchor = nullptr;
    SteerRadiusRingItem *hitSteerRing = nullptr;
    const QList<QGraphicsItem *> items = m_scene->items(scenePos, Qt::IntersectsItemShape, Qt::DescendingOrder, QTransform());
    for (QGraphicsItem *item : items) {
        if (auto *anchor = dynamic_cast<AnchorItem *>(item)) {
            hitAnchor = anchor;
            break;
        }
        if (!hitSteerRing) {
            hitSteerRing = dynamic_cast<SteerRadiusRingItem *>(item);
        }
    }

    if (hitAnchor) {
        switch (hitAnchor->role()) {
        case AnchorRole::MouseMoveStart:
            selectMouseMove();
            break;
        case AnchorRole::MouseMoveSmallEyes:
            selectSmallEyes();
            break;
        default:
            m_selectedAnchorRole = hitAnchor->role();
            m_selectedAnchorIndex = hitAnchor->subIndex();
            selectNode(hitAnchor->nodeId());
            break;
        }
    }
    if (!hitAnchor && hitSteerRing) {
        m_selectedAnchorRole = hitSteerRing->role();
        m_selectedAnchorIndex = -1;
        selectNode(hitSteerRing->nodeId());
    }

    QMenu menu(this);
    QAction *rebindAction = nullptr;
    QAction *deleteAction = nullptr;
    QAction *addStepAction = nullptr;
    const Node *selectedNode = m_selectionKind == SelectionKind::Node ? findNode(m_selectedNodeId) : nullptr;
    const bool selectedNodeCanRebind = selectedNode
        && (selectedNode->type == NodeType::SteerWheel || nodeTypeRequiresTriggerBinding(selectedNode->type));

    if (m_selectionKind == SelectionKind::Node || m_selectionKind == SelectionKind::SmallEyes) {
        if (m_selectionKind == SelectionKind::SmallEyes || selectedNodeCanRebind) {
            rebindAction = menu.addAction(tr("Rebind"));
        }
        deleteAction = menu.addAction(tr("Delete"));
        if (selectedNode) {
            if (isOrderedStepNodeType(selectedNode->type)) {
                addStepAction = menu.addAction(selectedNode->type == NodeType::WheelClickSequence
                                                   ? tr("Add Sequence Step Here")
                                                   : tr("Add Multi Step Here"));
            }
        }
        menu.addSeparator();
    }

    QAction *addSingleAction = menu.addAction(tr("Add Single Click"));
    QAction *addMultiAction = menu.addAction(tr("Add Multi Click"));
    QAction *addWheelSequenceAction = menu.addAction(tr("Add Wheel Sequence"));
    QAction *addSteerAction = menu.addAction(tr("Add Steering Wheel"));
    QAction *addFreeLookAction = menu.addAction(tr("Add Free Look"));
    QAction *addSmallEyesAction = menu.addAction(tr("Add Anchored Look"));

    QMenu *moreMenu = menu.addMenu(tr("More"));
    QAction *addDoubleAction = moreMenu->addAction(tr("Add Double Click"));
    QAction *addDragAction = moreMenu->addAction(tr("Add Drag"));
    QAction *setLookStartAction = moreMenu->addAction(tr("Set Free-Look Center Here"));

    QAction *chosen = menu.exec(globalPos);
    if (!chosen) {
        return;
    }

    const QPointF normalizedPos = toNormalizedPoint(scenePos);
    if (chosen == rebindAction) {
        rebindSelectedNode();
    } else if (chosen == deleteAction) {
        deleteSelectedNode();
    } else if (chosen == addStepAction) {
        addMultiStepToSelected(normalizedPos);
    } else if (chosen == addSingleAction) {
        addNodeAt(NodeType::Click, normalizedPos);
    } else if (chosen == addMultiAction) {
        addNodeAt(NodeType::ClickMulti, normalizedPos);
    } else if (chosen == addWheelSequenceAction) {
        addNodeAt(NodeType::WheelClickSequence, normalizedPos);
    } else if (chosen == addSteerAction) {
        addNodeAt(NodeType::SteerWheel, normalizedPos);
    } else if (chosen == addFreeLookAction) {
        setMouseMoveStartAt(normalizedPos);
    } else if (chosen == addSmallEyesAction) {
        addSmallEyesAt(normalizedPos);
    } else if (chosen == addDoubleAction) {
        addNodeAt(NodeType::ClickTwice, normalizedPos);
    } else if (chosen == addDragAction) {
        addNodeAt(NodeType::Drag, normalizedPos);
    } else if (chosen == setLookStartAction) {
        setMouseMoveStartAt(normalizedPos);
    }
}

void KeymapEditorDialog::saveAndMaybeApply(bool applyRequested)
{
    saveDocument(applyRequested);
}

bool KeymapEditorDialog::saveDocument(bool applyRequested)
{
    const QStringList blocking = validateBlockingIssues();
    if (!blocking.isEmpty()) {
        QMessageBox::warning(this,
                             tr("Validation"),
                             tr("The current keymap still has blocking issues.\n\n%1").arg(blocking.join("\n")));
        refreshStatusPanel();
        return false;
    }

    QString fileName;
    QString fullPath;
    if (!ensureWritableTarget(&fileName, &fullPath)) {
        return false;
    }

    const QString json = serializeCurrentDocument();
    QFile file(fullPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::critical(this, tr("Save Script"), tr("Cannot write file:\n%1").arg(fullPath));
        return false;
    }

    file.write(json.toUtf8());
    file.close();

    m_fileName = fileName;
    m_sourceJson = json;
    setDirty(false);
    refreshStatusPanel();
    emit scriptSaved(fileName, fullPath, applyRequested);
    return true;
}

bool KeymapEditorDialog::ensureWritableTarget(QString *fileName, QString *fullPath)
{
    QString baseName = sanitizeBaseFileName(m_fileNameEdit->text().trimmed());
    if (baseName.isEmpty()) {
        QMessageBox::warning(this, tr("Save Script"), tr("Please provide a file name before saving."));
        return false;
    }

    QDir dir(m_keymapDir);
    if (!dir.exists() && !dir.mkpath(".")) {
        QMessageBox::critical(this, tr("Save Script"), tr("Cannot create keymap directory:\n%1").arg(m_keymapDir));
        return false;
    }

    *fileName = baseName.endsWith(".json", Qt::CaseInsensitive) ? baseName : baseName + ".json";
    *fullPath = dir.filePath(*fileName);
    m_fileNameEdit->setText(*fileName);
    return true;
}

QStringList KeymapEditorDialog::validateBlockingIssues() const
{
    QStringList issues;

    int value = 0;
    bool isMouse = false;
    if (!tryResolveBinding(m_switchKey, true, &value, &isMouse)) {
        issues << tr("switchKey is missing or invalid.");
    }

    QHash<QString, QString> triggerOwners;
    const auto registerTrigger = [&issues, &triggerOwners](const QString &binding, const QString &owner) {
        if (binding.isEmpty()) {
            return;
        }
        if (triggerOwners.contains(binding)) {
            issues << QObject::tr("Binding conflict: %1 is used by both %2 and %3.")
                          .arg(binding, triggerOwners.value(binding), owner);
        } else {
            triggerOwners.insert(binding, owner);
        }
    };

    registerTrigger(m_switchKey, tr("switchKey"));

    int wheelClickSequenceCount = 0;
    for (const Node &node : m_nodes) {
        if (node.type == NodeType::WheelClickSequence) {
            ++wheelClickSequenceCount;
        }
    }
    if (wheelClickSequenceCount > 1) {
        issues << tr("KMT_WHEEL_CLICK_SEQUENCE can appear at most once.");
    }

    if (m_mouseMove.enabled) {
        const double halfWidth = m_mouseMove.width * 0.5;
        const double halfHeight = m_mouseMove.height * 0.5;
        if (m_mouseMove.centerPos.x() - halfWidth < 0.0 || m_mouseMove.centerPos.x() + halfWidth > 1.0
            || m_mouseMove.centerPos.y() - halfHeight < 0.0 || m_mouseMove.centerPos.y() + halfHeight > 1.0) {
            issues << tr("mouseMoveMap.freeLook rectangle must stay inside 0..1.");
        }
        if (m_mouseMove.width < 0.02 || m_mouseMove.height < 0.02 || m_mouseMove.width > 1.0 || m_mouseMove.height > 1.0) {
            issues << tr("mouseMoveMap.freeLook.width/height must stay inside [0.02, 1.0].");
        }
        if (m_mouseMove.sensitivityX < 0.0001 || m_mouseMove.sensitivityY < 0.0001) {
            issues << tr("mouseMoveMap sensitivity must be >= 0.0001.");
        }
        if (m_mouseMove.smallEyesEnabled) {
            if (!tryResolveBinding(m_mouseMove.smallEyesKey, false, &value, &isMouse)) {
                issues << tr("mouseMoveMap.anchoredLook.key must be a keyboard binding.");
            } else {
                registerTrigger(m_mouseMove.smallEyesKey, tr("mouseMoveMap.anchoredLook"));
            }
            if (m_mouseMove.smallEyesPos.x() < 0.0 || m_mouseMove.smallEyesPos.x() > 1.0 || m_mouseMove.smallEyesPos.y() < 0.0
                || m_mouseMove.smallEyesPos.y() > 1.0) {
                issues << tr("mouseMoveMap.anchoredLook.anchorPos must stay inside 0..1.");
            }
        }
    }

    for (const Node &node : m_nodes) {
        if (node.type == NodeType::Unsupported) {
            continue;
        }

        if (node.type == NodeType::SteerWheel) {
            const QStringList steerBindings {
                node.steerWheel.upKey,
                node.steerWheel.leftKey,
                node.steerWheel.downKey,
                node.steerWheel.rightKey,
            };
            for (const QString &binding : steerBindings) {
                if (!tryResolveBinding(binding, false, &value, &isMouse)) {
                    issues << tr("%1 has an invalid steering binding: %2").arg(nodeSummary(node), binding);
                } else {
                    registerTrigger(binding, nodeSummary(node));
                }
            }

            if (node.pos.x() < 0.0 || node.pos.x() > 1.0 || node.pos.y() < 0.0 || node.pos.y() > 1.0) {
                issues << tr("%1 center must stay inside 0..1.").arg(nodeSummary(node));
            }

            if (node.steerWheel.leftOffset <= 0.0 || node.steerWheel.rightOffset <= 0.0 || node.steerWheel.upOffset <= 0.0
                || node.steerWheel.downOffset <= 0.0) {
                issues << tr("%1 offsets must be > 0.").arg(nodeSummary(node));
            }
            if (node.steerWheel.radiusMin <= 0.0 || node.steerWheel.radiusMax < node.steerWheel.radiusMin) {
                issues << tr("%1 radiusMin/radiusMax must satisfy 0 < radiusMin <= radiusMax.").arg(nodeSummary(node));
            }
            continue;
        }

        if (nodeTypeRequiresTriggerBinding(node.type)) {
            const bool allowMouse = node.type == NodeType::Click
                                    || node.type == NodeType::ClickTwice
                                    || node.type == NodeType::ClickMulti;
            if (!tryResolveBinding(node.key, allowMouse, &value, &isMouse)) {
                issues << tr("%1 has an invalid binding: %2").arg(nodeSummary(node), node.key);
            } else {
                registerTrigger(node.key, nodeSummary(node));
            }
        }

        if (node.type == NodeType::Click || node.type == NodeType::ClickTwice) {
            if (node.pos.x() < 0.0 || node.pos.x() > 1.0 || node.pos.y() < 0.0 || node.pos.y() > 1.0) {
                issues << tr("%1 position must stay inside 0..1.").arg(nodeSummary(node));
            }
        }

        if (isOrderedStepNodeType(node.type)) {
            if (node.multiSteps.isEmpty()) {
                issues << tr("%1 must contain at least one step.").arg(nodeSummary(node));
            }
            if (node.multiSteps.size() > 50) {
                issues << tr("%1 cannot contain more than 50 steps.").arg(nodeSummary(node));
            }
            for (int stepIndex = 0; stepIndex < node.multiSteps.size(); ++stepIndex) {
                const MultiClickStep &step = node.multiSteps.at(stepIndex);
                if (step.pos.x() < 0.0 || step.pos.x() > 1.0 || step.pos.y() < 0.0 || step.pos.y() > 1.0) {
                    issues << tr("%1 step %2 must stay inside 0..1.").arg(nodeSummary(node)).arg(stepIndex + 1);
                }
            }
        }

        if (node.type == NodeType::Drag) {
            if (node.pos.x() < 0.0 || node.pos.x() > 1.0 || node.pos.y() < 0.0 || node.pos.y() > 1.0 || node.endPos.x() < 0.0
                || node.endPos.x() > 1.0 || node.endPos.y() < 0.0 || node.endPos.y() > 1.0) {
                issues << tr("%1 drag coordinates must stay inside 0..1.").arg(nodeSummary(node));
            }
            if (node.dragSpeed < 0.0 || node.dragSpeed > 1.0) {
                issues << tr("%1 dragSpeed must be inside 0..1.").arg(nodeSummary(node));
            }
        }
    }

    return issues;
}

QStringList KeymapEditorDialog::validateWarnings() const
{
    QStringList warnings;

    if (!m_extraRootFields.isEmpty()) {
        warnings << tr("This file contains legacy or unknown root fields. They are preserved on save but not editable in the MVP UI.");
    }

    if (!m_preservedMouseMoveRaw.isEmpty()) {
        warnings << tr("mouseMoveMap could not be edited safely in the MVP UI, so it is preserved as raw JSON on save.");
    }

    if (m_usingPlaceholderBackground) {
        warnings << tr("The editor is using a placeholder canvas because neither a live frame nor an adb screenshot was available. Connect a device for pixel-accurate placement.");
    }

    for (const Node &node : m_nodes) {
        if (node.type == NodeType::Unsupported) {
            warnings << tr("Unsupported node type %1 is preserved as raw JSON.").arg(node.rawType);
        }
    }

    return warnings;
}

QString KeymapEditorDialog::serializeCurrentDocument() const
{
    QJsonObject root = m_extraRootFields;
    root["switchKey"] = m_switchKey;

    if (m_mouseMove.enabled) {
        root["mouseMoveMap"] = serializeMouseMove();
    } else if (!m_preservedMouseMoveRaw.isEmpty()) {
        root["mouseMoveMap"] = m_preservedMouseMoveRaw;
    } else {
        root.remove("mouseMoveMap");
    }

    QJsonArray nodesArray;
    for (const Node &node : m_nodes) {
        if (node.type == NodeType::Unsupported) {
            nodesArray.append(node.rawObject);
        } else {
            nodesArray.append(serializeNode(node));
        }
    }

    if (nodesArray.isEmpty()) {
        root.remove("keyMapNodes");
    } else {
        root["keyMapNodes"] = nodesArray;
    }

    return QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Indented));
}

QJsonObject KeymapEditorDialog::serializeNode(const Node &node) const
{
    QJsonObject object = node.rawObject;

    switch (node.type) {
    case NodeType::Click:
        removeTapAliasKeys(&object);
        object["type"] = "KMT_CLICK";
        object["key"] = node.key;
        object["switchMap"] = node.switchMap;
        object["androidKey"] = node.androidKey;
        object["pos"] = QJsonObject { { "x", node.pos.x() }, { "y", node.pos.y() } };
        object["touch"] = QJsonObject {
            { "downPressure", node.tapTouch.downPressure },
            { "upPressure", node.tapTouch.upPressure },
            { "onsetMs", node.tapTouch.onsetMs },
            { "riseMs", node.tapTouch.riseMs },
            { "holdMs", node.tapTouch.holdMs },
            { "fallMs", node.tapTouch.fallMs },
            { "peak", node.tapTouch.peak },
            { "jitterAmp", node.tapTouch.jitterAmp },
            { "jitterHz", node.tapTouch.jitterHz },
        };
        break;
    case NodeType::ClickTwice:
        removeTapAliasKeys(&object);
        object["type"] = "KMT_CLICK_TWICE";
        object["key"] = node.key;
        object["androidKey"] = node.androidKey;
        object["pos"] = QJsonObject { { "x", node.pos.x() }, { "y", node.pos.y() } };
        object["touch"] = QJsonObject {
            { "downPressure", node.tapTouch.downPressure },
            { "upPressure", node.tapTouch.upPressure },
            { "onsetMs", node.tapTouch.onsetMs },
            { "riseMs", node.tapTouch.riseMs },
            { "holdMs", node.tapTouch.holdMs },
            { "fallMs", node.tapTouch.fallMs },
            { "peak", node.tapTouch.peak },
            { "jitterAmp", node.tapTouch.jitterAmp },
            { "jitterHz", node.tapTouch.jitterHz },
        };
        break;
    case NodeType::ClickMulti: {
        object["type"] = "KMT_CLICK_MULTI";
        object["key"] = node.key;
        QJsonArray clickNodes;
        for (const MultiClickStep &step : node.multiSteps) {
            QJsonObject stepObject = step.rawObject;
            removeTapAliasKeys(&stepObject);
            stepObject["delay"] = step.delay;
            stepObject["pos"] = QJsonObject { { "x", step.pos.x() }, { "y", step.pos.y() } };
            stepObject["touch"] = QJsonObject {
                { "downPressure", step.touch.downPressure },
                { "upPressure", step.touch.upPressure },
                { "onsetMs", step.touch.onsetMs },
                { "riseMs", step.touch.riseMs },
                { "holdMs", step.touch.holdMs },
                { "fallMs", step.touch.fallMs },
                { "peak", step.touch.peak },
                { "jitterAmp", step.touch.jitterAmp },
                { "jitterHz", step.touch.jitterHz },
            };
            clickNodes.append(stepObject);
        }
        object["clickNodes"] = clickNodes;
        break;
    }
    case NodeType::WheelClickSequence: {
        object["type"] = orderedStepNodeJsonType(node.type);
        object.remove("key");
        object.remove("clickNodes");
        if (!object.contains("startIndex") || !object.value("startIndex").isDouble()) {
            object["startIndex"] = 0;
        }
        if (!object.contains("wrap") || !object.value("wrap").isBool()) {
            object["wrap"] = true;
        }
        if (!object.contains("wheelUp") || !object.value("wheelUp").isString()) {
            object["wheelUp"] = "prev";
        }
        if (!object.contains("wheelDown") || !object.value("wheelDown").isString()) {
            object["wheelDown"] = "next";
        }

        QJsonArray sequenceNodes;
        for (const MultiClickStep &step : node.multiSteps) {
            QJsonObject stepObject = step.rawObject;
            removeTapAliasKeys(&stepObject);
            stepObject.remove("delay");
            stepObject["pos"] = QJsonObject { { "x", step.pos.x() }, { "y", step.pos.y() } };
            stepObject["touch"] = QJsonObject {
                { "downPressure", step.touch.downPressure },
                { "upPressure", step.touch.upPressure },
                { "onsetMs", step.touch.onsetMs },
                { "riseMs", step.touch.riseMs },
                { "holdMs", step.touch.holdMs },
                { "fallMs", step.touch.fallMs },
                { "peak", step.touch.peak },
                { "jitterAmp", step.touch.jitterAmp },
                { "jitterHz", step.touch.jitterHz },
            };
            sequenceNodes.append(stepObject);
        }
        object[orderedStepArrayField(node.type)] = sequenceNodes;
        break;
    }
    case NodeType::SteerWheel:
        object["type"] = "KMT_STEER_WHEEL";
        object["centerPos"] = QJsonObject { { "x", node.pos.x() }, { "y", node.pos.y() } };
        object["leftKey"] = node.steerWheel.leftKey;
        object["rightKey"] = node.steerWheel.rightKey;
        object["upKey"] = node.steerWheel.upKey;
        object["downKey"] = node.steerWheel.downKey;
        object["leftOffset"] = node.steerWheel.leftOffset;
        object["rightOffset"] = node.steerWheel.rightOffset;
        object["upOffset"] = node.steerWheel.upOffset;
        object["downOffset"] = node.steerWheel.downOffset;
        object["radiusMin"] = node.steerWheel.radiusMin;
        object["radiusMax"] = node.steerWheel.radiusMax;
        break;
    case NodeType::Drag:
        removeDragAliasKeys(&object);
        object["type"] = "KMT_DRAG";
        object["key"] = node.key;
        object["startPos"] = QJsonObject { { "x", node.pos.x() }, { "y", node.pos.y() } };
        object["endPos"] = QJsonObject { { "x", node.endPos.x() }, { "y", node.endPos.y() } };
        object["startDelay"] = node.startDelay;
        object["dragSpeed"] = node.dragSpeed;
        object["touch"] = QJsonObject {
            { "downPressure", node.dragTouch.downPressure },
            { "movePressure", node.dragTouch.movePressure },
            { "upPressure", node.dragTouch.upPressure },
        };
        break;
    case NodeType::AndroidKey:
        object["type"] = "KMT_ANDROID_KEY";
        object["key"] = node.key;
        object["androidKey"] = node.androidKey;
        break;
    case NodeType::Unsupported:
        object = node.rawObject;
        break;
    }

    return object;
}

QJsonObject KeymapEditorDialog::serializeMouseMove() const
{
    QJsonObject object = m_mouseMove.rawObject;
    const QJsonObject autoSensitivity = readObject(m_mouseMove.rawObject, "autoSensitivity");
    if (!autoSensitivity.isEmpty()) {
        object["autoSensitivity"] = autoSensitivity;
    }
    object.remove("sensitivity");
    object.remove("speedRatio");
    object.remove("speedRatioX");
    object.remove("speedRatioY");
    if (m_mouseMove.sensitivityUsesSpeedRatio) {
        object["speedRatioX"] = m_mouseMove.sensitivityX;
        object["speedRatioY"] = m_mouseMove.sensitivityY;
    } else {
        object["sensitivity"] = QJsonObject {
            { "x", m_mouseMove.sensitivityX },
            { "y", m_mouseMove.sensitivityY },
        };
    }

    QJsonObject freeLook = readObject(m_mouseMove.rawObject, "freeLook");
    freeLook["centerPos"] = QJsonObject { { "x", m_mouseMove.centerPos.x() }, { "y", m_mouseMove.centerPos.y() } };
    freeLook["width"] = m_mouseMove.width;
    freeLook["height"] = m_mouseMove.height;
    object["freeLook"] = freeLook;

    if (m_mouseMove.smallEyesEnabled) {
        QJsonObject smallEyes = m_mouseMove.rawSmallEyesObject;
        smallEyes["key"] = m_mouseMove.smallEyesKey;
        smallEyes["anchorPos"] = QJsonObject { { "x", m_mouseMove.smallEyesPos.x() }, { "y", m_mouseMove.smallEyesPos.y() } };
        smallEyes["switchMap"] = m_mouseMove.smallEyesSwitchMap;
        object["anchoredLook"] = smallEyes;
    } else {
        object.remove("anchoredLook");
    }

    return object;
}

int KeymapEditorDialog::nextNodeId()
{
    return m_nextNodeId++;
}

KeymapEditorDialog::Node *KeymapEditorDialog::findNode(int nodeId)
{
    auto it = std::find_if(m_nodes.begin(), m_nodes.end(), [nodeId](const Node &node) { return node.id == nodeId; });
    return it == m_nodes.end() ? nullptr : &(*it);
}

const KeymapEditorDialog::Node *KeymapEditorDialog::findNode(int nodeId) const
{
    auto it = std::find_if(m_nodes.begin(), m_nodes.end(), [nodeId](const Node &node) { return node.id == nodeId; });
    return it == m_nodes.end() ? nullptr : &(*it);
}

void KeymapEditorDialog::normalizeMultiStepOrder(Node *node, int focusedStepId)
{
    if (!node || !isOrderedStepNodeType(node->type)) {
        return;
    }

    if (node->type == NodeType::ClickMulti) {
        std::stable_sort(node->multiSteps.begin(), node->multiSteps.end(), [](const MultiClickStep &left, const MultiClickStep &right) {
            if (left.delay != right.delay) {
                return left.delay < right.delay;
            }
            return left.id < right.id;
        });
    }

    if (!node->multiSteps.isEmpty()) {
        node->pos = node->multiSteps.first().pos;
    }

    if (focusedStepId >= 0) {
        for (int index = 0; index < node->multiSteps.size(); ++index) {
            if (node->multiSteps.at(index).id == focusedStepId) {
                m_selectedAnchorRole = AnchorRole::MultiStep;
                m_selectedAnchorIndex = index;
                break;
            }
        }
    }
}

QPointF KeymapEditorDialog::toScenePoint(const QPointF &normalized) const
{
    const QSizeF basis = m_backgroundCanvasSize.isValid() ? m_backgroundCanvasSize : QSizeF(m_background.size());
    return { normalized.x() * basis.width(), normalized.y() * basis.height() };
}

QPointF KeymapEditorDialog::toNormalizedPoint(const QPointF &scenePoint) const
{
    const QSizeF basis = m_backgroundCanvasSize.isValid() ? m_backgroundCanvasSize : QSizeF(m_background.size());
    const double x = basis.width() <= 0.0 ? 0.0 : scenePoint.x() / basis.width();
    const double y = basis.height() <= 0.0 ? 0.0 : scenePoint.y() / basis.height();
    return { qBound(0.0, x, 1.0), qBound(0.0, y, 1.0) };
}

QString KeymapEditorDialog::sanitizeBaseFileName(const QString &baseName)
{
    QString sanitized = baseName.trimmed();
    sanitized.replace(' ', '_');
    sanitized.remove(QRegularExpression(R"([^A-Za-z0-9_\-\.])"));
    return sanitized;
}

QString KeymapEditorDialog::canonicalBindingName(const QString &binding)
{
    return binding.trimmed();
}

bool KeymapEditorDialog::tryResolveBinding(const QString &binding, bool allowMouse, int *value, bool *isMouse)
{
    const QString trimmed = binding.trimmed();
    if (trimmed.isEmpty()) {
        return false;
    }

    const QMetaEnum keyEnum = QMetaEnum::fromType<Qt::Key>();
    bool ok = false;
    int parsedValue = keyEnum.keyToValue(trimmed.toLatin1().constData(), &ok);
    if (ok) {
        if (value) {
            *value = parsedValue;
        }
        if (isMouse) {
            *isMouse = false;
        }
        return true;
    }

    if (!allowMouse) {
        return false;
    }

    const QMetaEnum mouseEnum = QMetaEnum::fromType<Qt::MouseButtons>();
    parsedValue = mouseEnum.keyToValue(trimmed.toLatin1().constData(), &ok);
    if (!ok) {
        return false;
    }

    if (value) {
        *value = parsedValue;
    }
    if (isMouse) {
        *isMouse = true;
    }
    return true;
}

QString KeymapEditorDialog::mouseButtonName(Qt::MouseButton button)
{
    switch (button) {
    case Qt::LeftButton:
        return "LeftButton";
    case Qt::RightButton:
        return "RightButton";
    case Qt::MiddleButton:
        return "MiddleButton";
    case Qt::BackButton:
        return "BackButton";
    case Qt::ForwardButton:
        return "ForwardButton";
    default:
        return QString();
    }
}

QString KeymapEditorDialog::displayBindingName(const QString &binding)
{
    QString text = canonicalBindingName(binding);
    if (text.startsWith("Key_")) {
        text.remove(0, 4);
    }
    if (text == "LeftButton") {
        return QObject::tr("鼠标左键");
    }
    if (text == "RightButton") {
        return QObject::tr("鼠标右键");
    }
    if (text == "MiddleButton") {
        return QObject::tr("鼠标中键");
    }
    return text;
}

QString KeymapEditorDialog::nodeTypeLabel(NodeType type)
{
    switch (type) {
    case NodeType::Click:
        return QObject::tr("Click");
    case NodeType::ClickTwice:
        return QObject::tr("Double Click");
    case NodeType::ClickMulti:
        return QObject::tr("Multi Click");
    case NodeType::WheelClickSequence:
        return QObject::tr("Wheel Sequence");
    case NodeType::SteerWheel:
        return QObject::tr("Steering Wheel");
    case NodeType::Drag:
        return QObject::tr("Drag");
    case NodeType::AndroidKey:
        return QObject::tr("Android Key");
    case NodeType::Unsupported:
        return QObject::tr("Unsupported");
    }

    return QObject::tr("Unknown");
}

QString KeymapEditorDialog::nodeSummary(const Node &node)
{
    switch (node.type) {
    case NodeType::Click:
    case NodeType::ClickTwice:
        return QObject::tr("%1: %2 @ (%3, %4)")
            .arg(nodeTypeLabel(node.type),
                 displayBindingName(node.key),
                 QString::number(node.pos.x(), 'f', 3),
                 QString::number(node.pos.y(), 'f', 3));
    case NodeType::ClickMulti:
        return QObject::tr("Multi Click: %1 (%2 steps)")
            .arg(displayBindingName(node.key))
            .arg(node.multiSteps.size());
    case NodeType::WheelClickSequence:
        return QObject::tr("Wheel Sequence (%1 steps)").arg(node.multiSteps.size());
    case NodeType::SteerWheel:
        return QObject::tr("Steering Wheel: %1/%2/%3/%4 @ (%5, %6)")
            .arg(displayBindingName(node.steerWheel.upKey),
                 displayBindingName(node.steerWheel.leftKey),
                 displayBindingName(node.steerWheel.downKey),
                 displayBindingName(node.steerWheel.rightKey),
                 QString::number(node.pos.x(), 'f', 3),
                 QString::number(node.pos.y(), 'f', 3));
    case NodeType::Drag:
        return QObject::tr("Drag: %1 (%2, %3) -> (%4, %5)")
            .arg(displayBindingName(node.key),
                 QString::number(node.pos.x(), 'f', 3),
                 QString::number(node.pos.y(), 'f', 3),
                 QString::number(node.endPos.x(), 'f', 3),
                 QString::number(node.endPos.y(), 'f', 3));
    case NodeType::AndroidKey:
        return QObject::tr("Android Key: %1 -> %2").arg(displayBindingName(node.key)).arg(node.androidKey);
    case NodeType::Unsupported:
        return QObject::tr("Unsupported: %1").arg(node.rawType);
    }

    return QObject::tr("Node");
}

QImage KeymapEditorDialog::createPlaceholderBackground()
{
    QImage image(1920, 1080, QImage::Format_ARGB32_Premultiplied);
    image.fill(QColor(23, 25, 31));

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);

    painter.fillRect(QRect(0, 0, image.width(), image.height()), QColor(23, 25, 31));

    QPen gridPen(QColor(58, 63, 73));
    gridPen.setWidth(1);
    painter.setPen(gridPen);
    for (int x = 0; x <= image.width(); x += 120) {
        painter.drawLine(x, 0, x, image.height());
    }
    for (int y = 0; y <= image.height(); y += 120) {
        painter.drawLine(0, y, image.width(), y);
    }

    QPen centerPen(QColor(92, 180, 255));
    centerPen.setWidth(2);
    painter.setPen(centerPen);
    painter.drawLine(image.width() / 2, 0, image.width() / 2, image.height());
    painter.drawLine(0, image.height() / 2, image.width(), image.height() / 2);

    painter.setPen(Qt::white);
    QRectF titleRect(80.0, 80.0, image.width() - 160.0, 160.0);
    painter.drawText(titleRect,
                     Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap,
                     QObject::tr("Placeholder Canvas\nNo live frame or adb screenshot was available.\nYou can still load, save, and validate keymaps from this view."));

    painter.setPen(QColor(170, 176, 186));
    painter.drawText(QRectF(80.0, image.height() - 120.0, image.width() - 160.0, 40.0),
                     Qt::AlignLeft | Qt::AlignVCenter,
                     QObject::tr("Canvas size: %1 x %2").arg(image.width()).arg(image.height()));
    return image;
}

void KeymapEditorDialog::beginCapture(CaptureTarget target, int nodeId)
{
    m_captureTarget = target;
    m_captureNodeId = nodeId;
    QString prompt = tr("按下要绑定的按键。Esc 取消，Backspace 清空。");
    switch (target) {
    case CaptureTarget::SwitchKey:
        prompt = tr("请按下切换键。Esc 取消，Backspace 清空。");
        break;
    case CaptureTarget::MouseMoveSmallEyesKey:
        prompt = tr("请按下锚定拖动的触发键。Esc 取消，Backspace 清空。");
        break;
    case CaptureTarget::NodeKey:
        prompt = tr("按下要绑定的按键。Esc 可绑定，Shift+Esc 取消，Backspace 清空。");
        if (const Node *node = findNode(nodeId)) {
            prompt = tr("请按下 %1 的触发键。Esc 可绑定，Shift+Esc 取消，Backspace 清空。").arg(nodeTypeLabel(node->type));
        }
        break;
    case CaptureTarget::SteerUpKey:
        prompt = tr("请按下方向盘的上方向键。");
        break;
    case CaptureTarget::SteerLeftKey:
        prompt = tr("请按下方向盘的左方向键。");
        break;
    case CaptureTarget::SteerDownKey:
        prompt = tr("请按下方向盘的下方向键。");
        break;
    case CaptureTarget::SteerRightKey:
        prompt = tr("请按下方向盘的右方向键。");
        break;
    case CaptureTarget::None:
        break;
    }
    m_captureLabel->setText(prompt);
}

void KeymapEditorDialog::endCapture()
{
    m_captureTarget = CaptureTarget::None;
    m_captureNodeId = -1;
    clearSteerCaptureSequence();
    m_captureLabel->setText(tr("右键当前画面即可添加控制。拖动锚点可以改位置，R 重绑，Delete 删除。"));
}

bool KeymapEditorDialog::isInsideFrame(const QPointF &scenePoint) const
{
    if (!m_backgroundItem) {
        return false;
    }
    return m_backgroundItem->sceneBoundingRect().contains(scenePoint);
}

QString KeymapEditorDialog::steerRoleLabel(AnchorRole role)
{
    switch (role) {
    case AnchorRole::SteerUp:
        return QObject::tr("上方向");
    case AnchorRole::SteerLeft:
        return QObject::tr("左方向");
    case AnchorRole::SteerDown:
        return QObject::tr("下方向");
    case AnchorRole::SteerRight:
        return QObject::tr("右方向");
    case AnchorRole::SteerRadiusMin:
        return QObject::tr("最小半径");
    case AnchorRole::SteerRadiusMax:
        return QObject::tr("最大半径");
    case AnchorRole::SteerCenter:
        return QObject::tr("中心");
    default:
        return QObject::tr("控制点");
    }
}

QString KeymapEditorDialog::selectionHintText() const
{
    switch (m_selectionKind) {
    case SelectionKind::SwitchKey:
        return tr("切换键用于 normal/custom 模式切换。点击工具栏 Capture 或直接编辑输入框都可以修改。");
    case SelectionKind::MouseMove:
        return tr("自由视角：方块中心是进入自由视角时的起始触点，四个边界点控制矩形宽高，灵敏度由 mouseMoveMap.sensitivity.x / y 决定。");
    case SelectionKind::SmallEyes:
        return tr("锚定拖动：按住它的触发键后，会从这里按下并跟随鼠标拖动。它替代旧的 omniWheel / smallEyes 结构，但仍保持锚点式控制。");
    case SelectionKind::Node:
        if (const Node *node = findNode(m_selectedNodeId)) {
            if (node->type == NodeType::Click) {
                return tr("Single Click: bind it to a keyboard key or mouse button, drag the point to move the touch target, and press R to rebind. Runtime behavior is Down / Hold / Release, so holding the trigger keeps one live finger until release.");
            }
            if (node->type == NodeType::ClickTwice) {
                return tr("Double Click: drag the point to move the touch target and press R to rebind. This remains a legacy compatibility node; prefer Multi Click for new scripts.");
            }
            switch (node->type) {
            case NodeType::SteerWheel:
                return tr("方向盘：拖动中心可整体平移，拖动四个方向点可单独调节上下左右半径；点 Rebind Keys 可顺序重绑四个方向键。");
            case NodeType::ClickMulti:
                return tr("延迟多点：每个菱形点是一段特别单点步骤，delay 表示相对触发键按下后的开始时间（ms）。右键已选中的多点节点可继续 Add Step Here，工具栏里的 Step Delay(ms) 可直接修改当前步骤的时间。");
            case NodeType::WheelClickSequence:
                return tr("Wheel Sequence: each diamond is one ordered single-point tap target. Mouse wheel owns the trigger by default, so there is no bind key and no per-step delay. Add or reorder points by selecting the current step and using Add Step.");
            case NodeType::Drag:
                return tr("拖拽：方块 Start / End 分别是起点和终点，拖动它们即可改变滑动轨迹。");
            case NodeType::Click:
            case NodeType::ClickTwice:
                return tr("单点 / 双击：拖动圆点移动位置，R 可重新绑定触发键。");
            case NodeType::AndroidKey:
                return tr("Android Key：这里只负责触发键位，实际 Android keycode 仍跟随脚本保存。");
            case NodeType::Unsupported:
                return tr("当前节点类型只保留原始 JSON，不会在画布里做完整编辑。");
            }
        }
        break;
    case SelectionKind::None:
    default:
        break;
    }

        return tr("右键当前画面直接添加控制。方向盘、自由视角和锚定拖动都已经有专属画布表现。");
}

void KeymapEditorDialog::beginSteerCaptureSequence(int nodeId)
{
    m_steerCaptureNodeId = nodeId;
    m_steerCaptureStage = 0;
    beginCapture(CaptureTarget::SteerUpKey, nodeId);
}

bool KeymapEditorDialog::advanceSteerCaptureSequence()
{
    if (m_steerCaptureNodeId < 0) {
        return false;
    }

    ++m_steerCaptureStage;
    switch (m_steerCaptureStage) {
    case 1:
        beginCapture(CaptureTarget::SteerLeftKey, m_steerCaptureNodeId);
        return true;
    case 2:
        beginCapture(CaptureTarget::SteerDownKey, m_steerCaptureNodeId);
        return true;
    case 3:
        beginCapture(CaptureTarget::SteerRightKey, m_steerCaptureNodeId);
        return true;
    default:
        clearSteerCaptureSequence();
        return false;
    }
}

void KeymapEditorDialog::clearSteerCaptureSequence()
{
    m_steerCaptureNodeId = -1;
    m_steerCaptureStage = -1;
}

bool KeymapEditorDialog::confirmDiscardChanges()
{
    if (!m_dirty) {
        return true;
    }

    QMessageBox::StandardButton answer = QMessageBox::question(
        this,
        tr("Unsaved Changes"),
        tr("The current keymap has unsaved changes.\n\nDo you want to save before closing?"),
        QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel,
        QMessageBox::Yes);

    if (answer == QMessageBox::Cancel) {
        return false;
    }

    if (answer == QMessageBox::Yes) {
        return saveDocument(false);
    }

    return true;
}
