#ifndef KEYMAP_H
#define KEYMAP_H
#include <QJsonObject>
#include <QMetaEnum>
#include <QMultiHash>
#include <QObject>
#include <QPair>
#include <QPointF>
#include <QRectF>
#include <QVector>

#include <limits>

#include "keycodes.h"

#define MAX_DELAY_CLICK_NODES 50

class KeyMap : public QObject
{
    Q_OBJECT
public:
    enum KeyMapType
    {
        KMT_INVALID = -1,
        KMT_CLICK = 0,
        KMT_CLICK_TWICE,
        KMT_CLICK_MULTI,
        KMT_WHEEL_CLICK_SEQUENCE,
        KMT_STEER_WHEEL,
        KMT_DRAG,
        KMT_MOUSE_MOVE,
        KMT_ANDROID_KEY
    };
    Q_ENUM(KeyMapType)

    enum ActionType
    {
        AT_INVALID = -1,
        AT_KEY = 0,
        AT_MOUSE = 1,
    };
    Q_ENUM(ActionType)

    struct TouchProfile
    {
        qreal sampleHz = 0.0;       // 0 keeps the downstream runtime/server default cadence
        qreal syncWindowMs = 0.0;   // 0 keeps the downstream runtime/server default sync window
        qreal releaseHoldMs = 0.0;  // 0 keeps the downstream runtime/server default release hold
        qreal smoothing = 0.0;      // 0 keeps the downstream runtime/server default smoothing
        qreal moveThreshold = 0.0;  // 0 keeps the downstream runtime/server default threshold
        qreal velocityGain = 1.0;   // neutral gain
        qreal pressureScale = 1.0;  // neutral gain
        int majorDefault = 0;       // 0 keeps the downstream runtime/server default contact size
        int minorDefault = 0;       // 0 keeps the downstream runtime/server default contact size
        int azimuthDefault = 0;     // 0 keeps the downstream runtime/server default azimuth/orientation
        QPointF positionJitter = QPointF(0, 0); // normalized screen-space jitter envelope
        qreal majorJitter = 0.0;
        qreal minorJitter = 0.0;
        qreal azimuthJitter = 0.0;
        char orientationMode[32] = { 0 };
        char motionProfile[32] = { 0 };
    };

    struct HumanTouchProfile
    {
        char preset[32] = { 0 };
        qreal downPressure = -1.0;
        qreal movePressure = -1.0;
        qreal peakPressure = -1.0;
        qreal upPressure = -1.0;
        qreal onsetMs = -1.0;
        qreal riseMs = -1.0;
        qreal holdMs = -1.0;
        qreal fallMs = -1.0;
        qreal tremorAmp = -1.0;
        qreal tremorHz = -1.0;
        int major = -1;
        int minor = -1;
        int azimuth = (std::numeric_limits<int>::min)();
        QPointF positionNoise = QPointF(-1.0, -1.0);
        qreal majorNoise = -1.0;
        qreal minorNoise = -1.0;
        qreal azimuthNoise = -1.0;
    };

    struct DelayClickNode
    {
        struct TouchTapParams
        {
            float downPressure = 0.12f;
            float upPressure = 0.0f;
            qreal onsetMs = 18.0;
            qreal riseMs = 22.0;
            qreal holdMs = 38.0;
            qreal fallMs = 26.0;
            qreal peak = 0.92;
            qreal jitterAmp = 0.018;
            qreal jitterHz = 28.0;
            TouchProfile profile;
            HumanTouchProfile human;
        };

        int delay = 0;
        QPointF pos = QPointF(0, 0);
        TouchTapParams touch;
    };

    struct TouchDragParams
    {
        float downPressure = 1.0f;
        float movePressure = 0.0f;
        float upPressure = 0.0f;
        TouchProfile profile;
        HumanTouchProfile human;
    };

    struct KeyNode
    {
        ActionType type = AT_INVALID;
        int key = Qt::Key_unknown;
        QPointF pos = QPointF(0, 0);                           // normal key
        QPointF extendPos = QPointF(0, 0);                     // for drag
        double extendOffset = 0.0;                             // for steerWheel
        DelayClickNode delayClickNodes[MAX_DELAY_CLICK_NODES]; // for multi clicks
        int delayClickNodesCount = 0;
        AndroidKeycode androidKey = AKEYCODE_UNKNOWN;          // for key press
        DelayClickNode::TouchTapParams touch;

        KeyNode(
            ActionType type = AT_INVALID,
            int key = Qt::Key_unknown,
            QPointF pos = QPointF(0, 0),
            QPointF extendPos = QPointF(0, 0),
            double extendOffset = 0.0,
            AndroidKeycode androidKey = AKEYCODE_UNKNOWN)
            : type(type), key(key), pos(pos), extendPos(extendPos), extendOffset(extendOffset), androidKey(androidKey)
        {
        }
    };

    struct KeyMapNode
    {
        KeyMapType type = KMT_INVALID;
        union DATA
        {
            struct
            {
                KeyNode keyNode;
                bool switchMap = false;
            } click;
            struct
            {
                KeyNode keyNode;
            } clickTwice;
            struct
            {
                KeyNode keyNode;
            } clickMulti;
            struct
            {
                DelayClickNode sequenceNodes[MAX_DELAY_CLICK_NODES];
                int sequenceNodesCount = 0;
                int startIndex = 0;
                bool wrap = true;
                int wheelUpAction = -1;
                int wheelDownAction = 1;
                DelayClickNode::TouchTapParams touch;
            } wheelClickSequence;
            struct
            {
                QPointF centerPos = { 0.0, 0.0 };
                KeyNode left, right, up, down;
                qreal radiusMin = 0.153125;
                qreal radiusMax = 0.214375;
                TouchDragParams touch;
            } steerWheel;
            struct
            {
                KeyNode keyNode;
                quint32 startDelay = 0;      // delay before starting drag movement
                float dragSpeed = 1.0;       // speed of the drag (0-1, 1=fastest)
                TouchDragParams touch;
            } drag;
            struct
            {
                QPointF sensitivity = { 1.0, 1.0 };
                struct
                {
                    bool enabled = false;
                    qreal mouseDpi = 0.0;
                    qreal desktopDpiX = 0.0;
                    qreal desktopDpiY = 0.0;
                } autoSensitivity;
                struct
                {
                    QPointF centerPos = { 0.5, 0.5 };
                    qreal width = 0.20;
                    qreal height = 0.20;
                    TouchDragParams touch;
                } freeLook;
                struct
                {
                    ActionType type = AT_INVALID;
                    int key = Qt::Key_unknown;
                    QPointF anchorPos = { 0.0, 0.0 };
                    bool switchMap = false;
                    TouchDragParams touch;
                } anchoredLook;
            } mouseMove;
            struct
            {
                KeyNode keyNode;
            } androidKey;
            DATA() {}
            ~DATA() {}
        } data;

        KeyMapNode() {}
        ~KeyMapNode() {}
    };

    KeyMap(QObject *parent = Q_NULLPTR);
    virtual ~KeyMap();

    void loadKeyMap(const QString &json);
    const KeyMap::KeyMapNode &getKeyMapNode(int key) const;
    const KeyMap::KeyMapNode &getKeyMapNodeKey(int key) const;
    const KeyMap::KeyMapNode &getKeyMapNodeMouse(int key) const;
    bool isSwitchOnKeyboard() const;
    int getSwitchKey() const;

    bool isValidMouseMoveMap() const;
    bool isValidSteerWheelMap() const;
    bool isValidWheelClickSequenceMap() const;
    const KeyMap::KeyMapNode &getSteerWheelMap() const;
    const KeyMap::KeyMapNode &getMouseMoveMap() const;
    const KeyMap::KeyMapNode &getWheelClickSequenceMap() const;

private:
    // set up the reverse map from key/event event to keyMapNode
    void makeReverseMap();

    // safe check for base
    bool checkItemString(const QJsonObject &node, const QString &name);
    bool checkItemDouble(const QJsonObject &node, const QString &name);
    bool checkItemBool(const QJsonObject &node, const QString &name);
    bool checkItemObject(const QJsonObject &node, const QString &name);
    bool checkItemPos(const QJsonObject &node, const QString &name);

    // safe check for KeyMapNode
    bool checkForClick(const QJsonObject &node);
    bool checkForClickMulti(const QJsonObject &node);
    bool checkForDelayClickNode(const QJsonObject &node);
    bool checkForWheelClickSequence(const QJsonObject &node);
    bool checkForClickTwice(const QJsonObject &node);
    bool checkForSteerWhell(const QJsonObject &node);
    bool checkForDrag(const QJsonObject &node);
    bool checkForAndroidKey(const QJsonObject &node);

    // get keymap from json object
    QString getItemString(const QJsonObject &node, const QString &name);
    double getItemDouble(const QJsonObject &node, const QString &name);
    bool getItemBool(const QJsonObject &node, const QString &name);
    QJsonObject getItemObject(const QJsonObject &node, const QString &name);
    QPointF getItemPos(const QJsonObject &node, const QString &name);
    DelayClickNode::TouchTapParams getItemTouchTapParams(const QJsonObject &node, const QString &name, const DelayClickNode::TouchTapParams &defaults);
    TouchDragParams getItemTouchDragParams(const QJsonObject &node, const QString &name, const TouchDragParams &defaults);
    QPair<ActionType, int> getItemKey(const QJsonObject &node, const QString &name);
    KeyMapType getItemKeyMapType(const QJsonObject &node, const QString &name);

private:
    static QString s_keyMapPath;

    QVector<KeyMapNode> m_keyMapNodes;
    KeyNode m_switchKey = { AT_KEY, Qt::Key_QuoteLeft };

    // just for return
    KeyMapNode m_invalidNode;

    // steer wheel index
    int m_idxSteerWheel = -1;

    // mouse move index
    int m_idxMouseMove = -1;

    // wheel click sequence index
    int m_idxWheelClickSequence = -1;

    // mapping of key/mouse event name to index
    QMetaEnum m_metaEnumKey = QMetaEnum::fromType<Qt::Key>();
    QMetaEnum m_metaEnumMouseButtons = QMetaEnum::fromType<Qt::MouseButtons>();
    QMetaEnum m_metaEnumKeyMapType = QMetaEnum::fromType<KeyMap::KeyMapType>();
    // reverse map of key/mouse event
    QMultiHash<int, KeyMapNode *> m_rmapKey;
    QMultiHash<int, KeyMapNode *> m_rmapMouse;
};

#endif // KEYMAP_H
