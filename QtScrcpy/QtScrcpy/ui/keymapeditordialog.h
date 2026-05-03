#pragma once

#include <QDialog>
#include <QHash>
#include <QImage>
#include <QJsonObject>
#include <QPointF>
#include <QVector>

class AnchorItem;
class MouseMoveRectItem;
class SteerRadiusRingItem;
class QAction;
class QCheckBox;
class QDoubleSpinBox;
class QGraphicsEllipseItem;
class QGraphicsLineItem;
class QGraphicsPixmapItem;
class QGraphicsRectItem;
class QGraphicsScene;
class QGraphicsView;
class QGroupBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QGraphicsSimpleTextItem;
class QSpinBox;
class QStackedWidget;
class QToolBar;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

class KeymapEditorDialog : public QDialog
{
    Q_OBJECT

public:
    enum class NodeType
    {
        Click,
        ClickTwice,
        ClickMulti,
        WheelClickSequence,
        SteerWheel,
        Drag,
        AndroidKey,
        Unsupported,
    };

    struct TapParams
    {
        double downPressure = 0.12;
        double upPressure = 0.0;
        double onsetMs = 18.0;
        double riseMs = 22.0;
        double holdMs = 38.0;
        double fallMs = 26.0;
        double peak = 0.92;
        double jitterAmp = 0.018;
        double jitterHz = 28.0;
    };

    struct DragTouchParams
    {
        double downPressure = 1.0;
        double movePressure = 0.0;
        double upPressure = 0.0;
    };

    struct MultiClickStep
    {
        int id = -1;
        int delay = 0;
        QPointF pos = { 0.5, 0.5 };
        TapParams touch;
        QJsonObject rawObject;
    };

    struct SteerWheelConfig
    {
        QString leftKey = "Key_A";
        QString rightKey = "Key_D";
        QString upKey = "Key_W";
        QString downKey = "Key_S";
        double leftOffset = 0.15;
        double rightOffset = 0.15;
        double upOffset = 0.15;
        double downOffset = 0.15;
        double radiusMin = 0.153125;
        double radiusMax = 0.214375;
    };

    struct MouseMoveConfig
    {
        bool enabled = false;
        QPointF centerPos = { 0.5, 0.5 };
        double width = 0.20;
        double height = 0.20;
        double sensitivityX = 1.0;
        double sensitivityY = 1.0;
        bool sensitivityUsesSpeedRatio = false;
        bool smallEyesEnabled = false;
        QString smallEyesKey = "Key_Alt";
        QPointF smallEyesPos = { 0.75, 0.3 };
        bool smallEyesSwitchMap = false;
        QJsonObject rawObject;
        QJsonObject rawSmallEyesObject;
    };

    struct Node
    {
        int id = -1;
        NodeType type = NodeType::Click;
        QString key = "Key_Space";
        QPointF pos = { 0.5, 0.5 };
        QPointF endPos = { 0.62, 0.5 };
        bool switchMap = false;
        int androidKey = 0;
        int startDelay = 0;
        double dragSpeed = 1.0;
        TapParams tapTouch;
        DragTouchParams dragTouch;
        QVector<MultiClickStep> multiSteps;
        SteerWheelConfig steerWheel;
        QJsonObject rawObject;
        QString rawType;
    };

    KeymapEditorDialog(const QImage &background,
                       const QString &keymapDir,
                       const QString &fileName,
                       const QString &json,
                       QWidget *parent = nullptr);

    enum class AnchorRole
    {
        Primary,
        Secondary,
        MultiStep,
        MouseMoveStart,
        MouseMoveLeft,
        MouseMoveRight,
        MouseMoveUp,
        MouseMoveDown,
        MouseMoveSmallEyes,
        SteerCenter,
        SteerLeft,
        SteerRight,
        SteerUp,
        SteerDown,
        SteerRadiusMin,
        SteerRadiusMax,
    };

signals:
    void scriptSaved(const QString &fileName, const QString &fullPath, bool applyRequested);

protected:
    void closeEvent(QCloseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    enum class SelectionKind
    {
        None,
        SwitchKey,
        MouseMove,
        SmallEyes,
        Node,
    };

    enum class CaptureTarget
    {
        None,
        SwitchKey,
        MouseMoveSmallEyesKey,
        NodeKey,
        SteerUpKey,
        SteerLeftKey,
        SteerDownKey,
        SteerRightKey,
    };

    void buildUi();
    QToolBar *buildToolbar();
    void buildCanvas();
    void buildStatusPanel();

    bool loadJson(const QString &json, QString *errorMessage);
    void rebuildTree();
    void rebuildScene();
    void refreshInspector();
    void refreshStatusPanel();
    void fitCanvasToBackground();

    void selectSwitchKey();
    void selectMouseMove();
    void selectSmallEyes();
    void selectNode(int nodeId);
    void selectNone();

    void syncTreeToSelection();
    void syncSceneToSelection();

    void updateNodeItemLabels();
    void updateDragLine(int nodeId);
    void updateMultiLines(int nodeId);
    void updateMouseMoveGuides();
    void updateSteerWheelHandles(int nodeId);

    void applyCommonBindingChange(const QString &binding);
    void setDirty(bool dirty = true);

    void addNode(NodeType type);
    void addNodeAt(NodeType type, const QPointF &normalizedPos);
    void addSmallEyesAt(const QPointF &normalizedPos);
    void setMouseMoveStartAt(const QPointF &normalizedPos);
    void addMultiStepToSelected(const QPointF &normalizedPos);
    void addToolbarMultiStep();
    void duplicateSelectedNode();
    void deleteSelectedNode();
    void rebindSelectedNode();
    void showCanvasContextMenu(const QPointF &scenePos, const QPoint &globalPos);
    void saveAndMaybeApply(bool applyRequested);
    bool saveDocument(bool applyRequested);
    bool ensureWritableTarget(QString *fileName, QString *fullPath);

    QStringList validateBlockingIssues() const;
    QStringList validateWarnings() const;

    QString serializeCurrentDocument() const;
    QJsonObject serializeNode(const Node &node) const;
    QJsonObject serializeMouseMove() const;

    int nextNodeId();
    Node *findNode(int nodeId);
    const Node *findNode(int nodeId) const;
    void normalizeMultiStepOrder(Node *node, int focusedStepId = -1);

    QPointF toScenePoint(const QPointF &normalized) const;
    QPointF toNormalizedPoint(const QPointF &scenePoint) const;
    bool isInsideFrame(const QPointF &scenePoint) const;

    static QString sanitizeBaseFileName(const QString &baseName);
    static QString canonicalBindingName(const QString &binding);
    static bool tryResolveBinding(const QString &binding, bool allowMouse, int *value, bool *isMouse);
    static QString mouseButtonName(Qt::MouseButton button);
    static QString displayBindingName(const QString &binding);
    static QString nodeTypeLabel(NodeType type);
    static QString nodeSummary(const Node &node);
    static QImage createPlaceholderBackground();
    static QString steerRoleLabel(AnchorRole role);
    QString selectionHintText() const;

    void beginCapture(CaptureTarget target, int nodeId = -1);
    void endCapture();
    bool confirmDiscardChanges();
    void beginSteerCaptureSequence(int nodeId);
    bool advanceSteerCaptureSequence();
    void clearSteerCaptureSequence();

private:
    QImage m_background;
    QSizeF m_backgroundCanvasSize;
    QString m_keymapDir;
    QString m_fileName;
    QString m_sourceJson;

    QJsonObject m_extraRootFields;
    QJsonObject m_preservedMouseMoveRaw;
    QString m_switchKey = "Key_QuoteLeft";
    MouseMoveConfig m_mouseMove;
    QVector<Node> m_nodes;

    SelectionKind m_selectionKind = SelectionKind::None;
    int m_selectedNodeId = -1;
    AnchorRole m_selectedAnchorRole = AnchorRole::Primary;
    int m_selectedAnchorIndex = -1;
    int m_nextNodeId = 1;
    int m_nextSubId = 1;

    CaptureTarget m_captureTarget = CaptureTarget::None;
    int m_captureNodeId = -1;
    int m_steerCaptureNodeId = -1;
    int m_steerCaptureStage = -1;

    bool m_updatingUi = false;
    bool m_dirty = false;
    bool m_usingPlaceholderBackground = false;
    bool m_suppressNextContextMenu = false;

    QAction *m_deleteAction = nullptr;
    QAction *m_rebindAction = nullptr;
    QAction *m_addMultiStepAction = nullptr;
    QAction *m_saveAction = nullptr;
    QAction *m_saveApplyAction = nullptr;
    QAction *m_fitAction = nullptr;

    QLineEdit *m_fileNameEdit = nullptr;
    QTreeWidget *m_tree = nullptr;
    QGraphicsView *m_view = nullptr;
    QGraphicsScene *m_scene = nullptr;
    QStackedWidget *m_inspectorStack = nullptr;
    QPlainTextEdit *m_validationView = nullptr;
    QLabel *m_statusLabel = nullptr;
    QLabel *m_captureLabel = nullptr;
    QLabel *m_selectionHintLabel = nullptr;
    QSpinBox *m_multiStepDelaySpin = nullptr;
    QDoubleSpinBox *m_mouseSensitivityXSpin = nullptr;
    QDoubleSpinBox *m_mouseSensitivityYSpin = nullptr;
    QLineEdit *m_switchKeyEdit = nullptr;
    QPushButton *m_switchKeyCaptureBtn = nullptr;

    QTreeWidgetItem *m_switchTreeItem = nullptr;
    QTreeWidgetItem *m_mouseMoveTreeItem = nullptr;
    QTreeWidgetItem *m_nodesRootItem = nullptr;
    QHash<int, QTreeWidgetItem *> m_nodeTreeItems;

    QGraphicsPixmapItem *m_backgroundItem = nullptr;
    MouseMoveRectItem *m_mouseMoveRangeItem = nullptr;
    QGraphicsEllipseItem *m_omniWheelRangeItem = nullptr;
    QGraphicsLineItem *m_mouseMoveGuideLine = nullptr;
    AnchorItem *m_mouseStartAnchor = nullptr;
    AnchorItem *m_mouseMoveLeftAnchor = nullptr;
    AnchorItem *m_mouseMoveRightAnchor = nullptr;
    AnchorItem *m_mouseMoveUpAnchor = nullptr;
    AnchorItem *m_mouseMoveDownAnchor = nullptr;
    AnchorItem *m_smallEyesAnchor = nullptr;
    QHash<int, AnchorItem *> m_primaryAnchors;
    QHash<int, AnchorItem *> m_secondaryAnchors;
    QHash<int, QVector<AnchorItem *>> m_multiAnchors;
    QHash<int, QVector<QGraphicsLineItem *>> m_multiLines;
    QHash<int, SteerRadiusRingItem *> m_steerRangeItems;
    QHash<int, SteerRadiusRingItem *> m_steerInnerRangeItems;
    QHash<int, QVector<QGraphicsSimpleTextItem *>> m_steerKeyLabels;
    QHash<int, QVector<QGraphicsLineItem *>> m_steerGuideLines;
    QHash<int, AnchorItem *> m_steerCenterAnchors;
    QHash<int, AnchorItem *> m_steerLeftAnchors;
    QHash<int, AnchorItem *> m_steerRightAnchors;
    QHash<int, AnchorItem *> m_steerUpAnchors;
    QHash<int, AnchorItem *> m_steerDownAnchors;
    QHash<int, AnchorItem *> m_steerRadiusMinAnchors;
    QHash<int, AnchorItem *> m_steerRadiusMaxAnchors;
    QHash<int, QGraphicsLineItem *> m_dragLines;
};
