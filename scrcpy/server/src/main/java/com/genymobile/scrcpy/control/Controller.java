package com.genymobile.scrcpy.control;

import com.genymobile.scrcpy.AndroidVersions;
import com.genymobile.scrcpy.AsyncProcessor;
import com.genymobile.scrcpy.CleanUp;
import com.genymobile.scrcpy.Options;
import com.genymobile.scrcpy.device.Device;
import com.genymobile.scrcpy.device.DeviceApp;
import com.genymobile.scrcpy.device.DisplayInfo;
import com.genymobile.scrcpy.device.Point;
import com.genymobile.scrcpy.device.Position;
import com.genymobile.scrcpy.device.Size;
import com.genymobile.scrcpy.util.Ln;
import com.genymobile.scrcpy.util.LogUtils;
import com.genymobile.scrcpy.util.ServerVideoLog;
import com.genymobile.scrcpy.video.SurfaceCapture;
import com.genymobile.scrcpy.video.VirtualDisplayListener;
import com.genymobile.scrcpy.wrappers.ClipboardManager;
import com.genymobile.scrcpy.wrappers.InputManager;
import com.genymobile.scrcpy.wrappers.ServiceManager;

import android.content.Intent;
import android.os.Build;
import android.os.SystemClock;
import android.util.Pair;
import android.view.InputDevice;
import android.view.KeyCharacterMap;
import android.view.KeyEvent;
import android.view.MotionEvent;

import java.io.IOException;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.ScheduledFuture;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicReference;

public class Controller implements AsyncProcessor, VirtualDisplayListener {

    /*
     * For event injection, there are two display ids:
     *  - the displayId passed to the constructor (which comes from --display-id passed by the client, 0 for the main display);
     *  - the virtualDisplayId used for mirroring, notified by the capture instance via the VirtualDisplayListener interface.
     *
     * (In case the ScreenCapture uses the "SurfaceControl API", then both ids are equals, but this is an implementation detail.)
     *
     * In order to make events work correctly in all cases:
     *  - virtualDisplayId must be used for events relative to the display (mouse and touch events with coordinates);
     *  - displayId must be used for other events (like key events).
     *
     * If a new separate virtual display is created (using --new-display), then displayId == Device.DISPLAY_ID_NONE. In that case, all events are
     * sent to the virtual display id.
     */

    private static final class DisplayData {
        private final int virtualDisplayId;
        private final PositionMapper positionMapper;

        private DisplayData(int virtualDisplayId, PositionMapper positionMapper) {
            this.virtualDisplayId = virtualDisplayId;
            this.positionMapper = positionMapper;
        }
    }

    private static final int DEFAULT_DEVICE_ID = 0;
    private static final float HUMAN_TOUCH_START_DISTANCE_PX = 2.0f;

    // control_msg.h values of the pointerId field in inject_touch_event message
    private static final int POINTER_ID_MOUSE = -1;

    private static final class HumanTouchContext {
        private final HumanTouchModel.State state = new HumanTouchModel.State();
        private HumanTouchModel.Profile profile;
        private TouchSimulation.Config config;
        private TouchSimulation.Runtime runtime;
        private Point lastPoint;
        private TouchSample lastSample;
        private Size displaySize;
        private int displayRotation;
        private boolean humanized;

        private void remember(Point point, TouchSample sample, Size size, int rotation) {
            lastPoint = point;
            lastSample = sample;
            displaySize = size;
            displayRotation = rotation;
        }

        private void reset() {
            state.reset();
            profile = null;
            config = null;
            runtime = null;
            lastPoint = null;
            lastSample = null;
            displaySize = null;
            displayRotation = 0;
            humanized = false;
        }
    }

    private static final class TouchTarget {
        private final Point point;
        private final PrecisePoint precisePoint;
        private final int targetDisplayId;

        private TouchTarget(Point point, PrecisePoint precisePoint, int targetDisplayId) {
            this.point = point;
            this.precisePoint = precisePoint;
            this.targetDisplayId = targetDisplayId;
        }
    }

    private static final ScheduledExecutorService EXECUTOR = Executors.newSingleThreadScheduledExecutor();
    private ExecutorService startAppExecutor;

    private Thread thread;

    private UhidManager uhidManager;

    private final int displayId;
    private final boolean supportsInputEvents;
    private final ControlChannel controlChannel;
    private final CleanUp cleanUp;
    private final DeviceMessageSender sender;
    private final boolean clipboardAutosync;
    private final boolean powerOn;

    private final KeyCharacterMap charMap = KeyCharacterMap.load(KeyCharacterMap.VIRTUAL_KEYBOARD);

    private final AtomicBoolean isSettingClipboard = new AtomicBoolean();

    private final AtomicReference<DisplayData> displayData = new AtomicReference<>();
    private final Object displayDataAvailable = new Object(); // condition variable

    private long lastTouchDown;
    private final PointersState pointersState = new PointersState();
    private final MotionEvent.PointerProperties[] pointerProperties = new MotionEvent.PointerProperties[PointersState.MAX_POINTERS];
    private final MotionEvent.PointerCoords[] pointerCoords = new MotionEvent.PointerCoords[PointersState.MAX_POINTERS];
    private final TouchscreenUhid touchscreenUhid = new TouchscreenUhid();
    private final HumanTouchModel humanTouchModel = new HumanTouchModel();
    private final Object touchscreenUhidLock = new Object();
    private final Map<Long, HumanTouchContext> humanTouchContexts = new HashMap<>();
    private ScheduledFuture<?> touchscreenWorkFuture;

    private boolean touchModeUhidAvailable;
    private long probeControlPhaseSeq;
    private long probeControlInjectSeq;

    private boolean keepDisplayPowerOff;

    // Used for resetting video encoding on RESET_VIDEO message
    private SurfaceCapture surfaceCapture;

    public Controller(ControlChannel controlChannel, CleanUp cleanUp, Options options) {
        this.displayId = options.getDisplayId();
        this.controlChannel = controlChannel;
        this.cleanUp = cleanUp;
        this.clipboardAutosync = options.getClipboardAutosync();
        this.powerOn = options.getPowerOn();
        this.touchModeUhidAvailable = options.getTouchModeUhid();
        initPointers();
        sender = new DeviceMessageSender(controlChannel);

        supportsInputEvents = Device.supportsInputEvents(displayId);
        if (!supportsInputEvents) {
            Ln.w("Input events are not supported for secondary displays before Android 10");
        }

        prewarmTouchscreenUhid();

        // Make sure the clipboard manager is always created from the main thread (even if clipboardAutosync is disabled)
        ClipboardManager clipboardManager = ServiceManager.getClipboardManager();
        if (clipboardAutosync) {
            // If control and autosync are enabled, synchronize Android clipboard to the computer automatically
            if (clipboardManager != null) {
                clipboardManager.addPrimaryClipChangedListener(() -> {
                    if (isSettingClipboard.get()) {
                        // This is a notification for the change we are currently applying, ignore it
                        return;
                    }
                    String text = Device.getClipboardText();
                    if (text != null) {
                        DeviceMessage msg = DeviceMessage.createClipboard(text);
                        sender.send(msg);
                    }
                });
            } else {
                Ln.w("No clipboard manager, copy-paste between device and computer will not work");
            }
        }
    }

    @Override
    public void onNewVirtualDisplay(int virtualDisplayId, PositionMapper positionMapper) {
        DisplayData data = new DisplayData(virtualDisplayId, positionMapper);
        DisplayData old = this.displayData.getAndSet(data);
        if (old == null) {
            // The very first time the Controller is notified of a new virtual display
            synchronized (displayDataAvailable) {
                displayDataAvailable.notify();
            }
        }
    }

    private void prewarmTouchscreenUhid() {
        if (!touchModeUhidAvailable) {
            return;
        }

        try {
            synchronized (touchscreenUhidLock) {
                UhidManager uhidManager = getUhidManager();
                if (uhidManager.ensureTouchscreenOpen()) {
                    touchscreenUhid.reset();
                    uhidManager.writeInput(TouchscreenUhid.HID_ID, touchscreenUhid.buildIdleReport());
                }
            }
        } catch (IOException e) {
            touchModeUhidAvailable = false;
            Ln.w("Falling back to SDK touch injection after touchscreen UHID prewarm failure", e);
        }
    }

    public void setSurfaceCapture(SurfaceCapture surfaceCapture) {
        this.surfaceCapture = surfaceCapture;
    }

    private UhidManager getUhidManager() {
        if (uhidManager == null) {
            int uhidDisplayId = displayId;
            if (Build.VERSION.SDK_INT >= AndroidVersions.API_35_ANDROID_15) {
                if (displayId == Device.DISPLAY_ID_NONE) {
                    // Mirroring a new virtual display id (using --new-display-id feature) on Android >= 15, where the UHID mouse pointer can be
                    // associated to the virtual display
                    try {
                        // Wait for at most 1 second until a virtual display id is known
                        DisplayData data = waitDisplayData(1000);
                        if (data != null) {
                            uhidDisplayId = data.virtualDisplayId;
                        }
                    } catch (InterruptedException e) {
                        // do nothing
                    }
                }
            }

            String displayUniqueId = null;
            if (uhidDisplayId != Device.DISPLAY_ID_NONE) {
                // Associate the UHID device with the actual target display when Android exposes per-port display routing.
                // This also matters for the main display on rotation-aware devices, otherwise the virtual touchscreen may
                // keep the natural orientation semantics instead of following the current display viewport.
                DisplayInfo displayInfo = ServiceManager.getDisplayManager().getDisplayInfo(uhidDisplayId);
                if (displayInfo != null) {
                    displayUniqueId = displayInfo.getUniqueId();
                }
            }
            uhidManager = new UhidManager(sender, displayUniqueId);
        }

        return uhidManager;
    }

    private void initPointers() {
        for (int i = 0; i < PointersState.MAX_POINTERS; ++i) {
            MotionEvent.PointerProperties props = new MotionEvent.PointerProperties();
            props.toolType = MotionEvent.TOOL_TYPE_FINGER;

            MotionEvent.PointerCoords coords = new MotionEvent.PointerCoords();
            coords.orientation = 0;
            coords.size = 0;

            pointerProperties[i] = props;
            pointerCoords[i] = coords;
        }
    }

    private void control() throws IOException {
        // on start, power on the device
        if (powerOn && displayId == 0 && !Device.isScreenOn(displayId)) {
            Device.pressReleaseKeycode(KeyEvent.KEYCODE_POWER, displayId, Device.INJECT_MODE_ASYNC);

            // dirty hack
            // After POWER is injected, the device is powered on asynchronously.
            // To turn the device screen off while mirroring, the client will send a message that
            // would be handled before the device is actually powered on, so its effect would
            // be "canceled" once the device is turned back on.
            // Adding this delay prevents to handle the message before the device is actually
            // powered on.
            SystemClock.sleep(500);
        }

        boolean alive = true;
        while (!Thread.currentThread().isInterrupted() && alive) {
            alive = handleEvent();
        }
    }

    @Override
    public void start(TerminationListener listener) {
        thread = new Thread(() -> {
            try {
                control();
            } catch (IOException e) {
                Ln.e("Controller error", e);
            } finally {
                Ln.d("Controller stopped");
                synchronized (touchscreenUhidLock) {
                    cancelTouchscreenWorkLocked();
                    clearAllHumanTouchContextsLocked();
                }
                if (uhidManager != null) {
                    uhidManager.closeAll();
                }
                listener.onTerminated(true);
            }
        }, "control-recv");
        thread.start();
        sender.start();
    }

    @Override
    public void stop() {
        if (thread != null) {
            thread.interrupt();
        }
        synchronized (touchscreenUhidLock) {
            cancelTouchscreenWorkLocked();
            clearAllHumanTouchContextsLocked();
        }
        sender.stop();
    }

    @Override
    public void join() throws InterruptedException {
        if (thread != null) {
            thread.join();
        }
        sender.join();
    }

    private boolean handleEvent() throws IOException {
        ControlMessage msg;
        try {
            msg = controlChannel.recv();
        } catch (IOException e) {
            // this is expected on close
            return false;
        }

        boolean probe = ServerVideoLog.transportProbeEnabled();
        long injectStartNs = probe ? SystemClock.elapsedRealtimeNanos() : 0;
        if (probe) {
            recordControlPhaseProbe("dispatch_begin", msg, "thread=" + Thread.currentThread().getName()
                    + " dispatchStartNs=" + injectStartNs);
        }
        try {
            switch (msg.getType()) {
                case ControlMessage.TYPE_INJECT_KEYCODE:
                    if (supportsInputEvents) {
                        injectKeycode(msg.getAction(), msg.getKeycode(), msg.getRepeat(), msg.getMetaState());
                    }
                    break;
                case ControlMessage.TYPE_INJECT_TEXT:
                    if (supportsInputEvents) {
                        injectText(msg.getText());
                    }
                    break;
                case ControlMessage.TYPE_INJECT_TOUCH_EVENT:
                case ControlMessage.TYPE_INJECT_TOUCH_EVENT_RICH:
                case ControlMessage.TYPE_INJECT_TOUCH_EVENT_RICH_PRECISE:
                    if (supportsInputEvents) {
                        injectTouch(msg.getAction(), msg.getPointerId(), msg.getPosition(), msg.getTouchSample(), msg.getActionButton(),
                                msg.getButtons());
                    }
                    break;
                case ControlMessage.TYPE_INJECT_SCROLL_EVENT:
                    if (supportsInputEvents) {
                        injectScroll(msg.getPosition(), msg.getHScroll(), msg.getVScroll(), msg.getButtons());
                    }
                    break;
                case ControlMessage.TYPE_BACK_OR_SCREEN_ON:
                    if (supportsInputEvents) {
                        pressBackOrTurnScreenOn(msg.getAction());
                    }
                    break;
                case ControlMessage.TYPE_EXPAND_NOTIFICATION_PANEL:
                    Device.expandNotificationPanel();
                    break;
                case ControlMessage.TYPE_EXPAND_SETTINGS_PANEL:
                    Device.expandSettingsPanel();
                    break;
                case ControlMessage.TYPE_COLLAPSE_PANELS:
                    Device.collapsePanels();
                    break;
                case ControlMessage.TYPE_GET_CLIPBOARD:
                    getClipboard(msg.getCopyKey());
                    break;
                case ControlMessage.TYPE_SET_CLIPBOARD:
                    setClipboard(msg.getText(), msg.getPaste(), msg.getSequence());
                    break;
                case ControlMessage.TYPE_SET_DISPLAY_POWER:
                    if (supportsInputEvents) {
                        setDisplayPower(msg.getOn());
                    }
                    break;
                case ControlMessage.TYPE_ROTATE_DEVICE:
                    Device.rotateDevice(getActionDisplayId());
                    break;
                case ControlMessage.TYPE_UHID_CREATE:
                    handleUhidCreate(msg);
                    break;
                case ControlMessage.TYPE_UHID_INPUT:
                    handleUhidInput(msg);
                    break;
                case ControlMessage.TYPE_UHID_DESTROY:
                    handleUhidDestroy(msg);
                    break;
                case ControlMessage.TYPE_OPEN_HARD_KEYBOARD_SETTINGS:
                    openHardKeyboardSettings();
                    break;
                case ControlMessage.TYPE_START_APP:
                    startAppAsync(msg.getText());
                    break;
                case ControlMessage.TYPE_RESET_VIDEO:
                    resetVideo();
                    break;
                default:
                    // do nothing
            }
        } finally {
            if (probe) {
                recordInjectProbe(msg, injectStartNs, SystemClock.elapsedRealtimeNanos(), null);
            }
        }

        return true;
    }

    private void recordControlPhaseProbe(String phase, ControlMessage msg, String extra) {
        StringBuilder line = new StringBuilder(180);
        line.append("CTRL_PROBE phase seq=").append(++probeControlPhaseSeq)
                .append(" phase=").append(phase)
                .append(" type=").append(msg.getType());
        if (msg.getType() == ControlMessage.TYPE_INJECT_TOUCH_EVENT
                || msg.getType() == ControlMessage.TYPE_INJECT_TOUCH_EVENT_RICH
                || msg.getType() == ControlMessage.TYPE_INJECT_TOUCH_EVENT_RICH_PRECISE) {
            line.append(" action=").append(msg.getAction())
                    .append(" pointerId=").append(msg.getPointerId())
                    .append(" position=").append(msg.getPosition());
        }
        if (extra != null && !extra.isEmpty()) {
            line.append(' ').append(extra);
        }
        ServerVideoLog.appendTransportProbe(line.toString());
    }

    private void recordInjectProbe(ControlMessage msg, long injectStartNs, long injectEndNs, Exception exception) {
        StringBuilder line = new StringBuilder(160);
        line.append("CTRL_PROBE inject seq=").append(++probeControlInjectSeq)
                .append(" type=").append(msg.getType())
                .append(" supportsInputEvents=").append(supportsInputEvents ? 1 : 0)
                .append(" injectUs=").append((injectEndNs - injectStartNs) / 1000);
        if (msg.getType() == ControlMessage.TYPE_INJECT_TOUCH_EVENT
                || msg.getType() == ControlMessage.TYPE_INJECT_TOUCH_EVENT_RICH
                || msg.getType() == ControlMessage.TYPE_INJECT_TOUCH_EVENT_RICH_PRECISE) {
            line.append(" action=").append(msg.getAction())
                    .append(" pointerId=").append(msg.getPointerId())
                    .append(" position=").append(msg.getPosition());
        }
        if (exception != null) {
            line.append(" exception=").append(exception.getClass().getSimpleName())
                    .append(':').append(exception.getMessage());
        }
        ServerVideoLog.appendTransportProbe(line.toString());
    }

    private void handleUhidCreate(ControlMessage msg) throws IOException {
        UhidManager uhidManager = getUhidManager();
        if (TouchscreenUhid.isTouchscreen(msg.getId())) {
            if (!TouchscreenUhid.matchesCreate(msg.getVendorId(), msg.getProductId(), msg.getText(), msg.getData())) {
                Ln.w("Unexpected touchscreen UHID create parameters");
            }
            synchronized (touchscreenUhidLock) {
                cancelTouchscreenWorkLocked();
                clearAllHumanTouchContextsLocked();
                touchscreenUhid.reset();
                if (uhidManager.ensureTouchscreenOpen()) {
                    uhidManager.writeInput(TouchscreenUhid.HID_ID, touchscreenUhid.buildIdleReport());
                }
            }
            return;
        }

        uhidManager.open(msg.getId(), msg.getVendorId(), msg.getProductId(), msg.getText(), msg.getData());
    }

    private void handleUhidInput(ControlMessage msg) throws IOException {
        UhidManager uhidManager = getUhidManager();
        if (TouchscreenUhid.isTouchscreen(msg.getId())) {
            uhidManager.ensureTouchscreenOpen();
        }
        uhidManager.writeInput(msg.getId(), msg.getData());
    }

    private void handleUhidDestroy(ControlMessage msg) {
        UhidManager uhidManager = getUhidManager();
        if (TouchscreenUhid.isTouchscreen(msg.getId())) {
            synchronized (touchscreenUhidLock) {
                cancelTouchscreenWorkLocked();
                clearAllHumanTouchContextsLocked();
                touchscreenUhid.reset();
                uhidManager.closeTouchscreen();
            }
            return;
        }

        uhidManager.close(msg.getId());
    }

    private boolean injectKeycode(int action, int keycode, int repeat, int metaState) {
        if (keepDisplayPowerOff && action == KeyEvent.ACTION_UP && (keycode == KeyEvent.KEYCODE_POWER || keycode == KeyEvent.KEYCODE_WAKEUP)) {
            assert displayId != Device.DISPLAY_ID_NONE;
            scheduleDisplayPowerOff(displayId);
        }
        return injectKeyEvent(action, keycode, repeat, metaState, Device.INJECT_MODE_ASYNC);
    }

    private boolean injectChar(char c) {
        String decomposed = KeyComposition.decompose(c);
        char[] chars = decomposed != null ? decomposed.toCharArray() : new char[]{c};
        KeyEvent[] events = charMap.getEvents(chars);
        if (events == null) {
            return false;
        }

        int actionDisplayId = getActionDisplayId();
        for (KeyEvent event : events) {
            if (!Device.injectEvent(event, actionDisplayId, Device.INJECT_MODE_ASYNC)) {
                return false;
            }
        }
        return true;
    }

    private int injectText(String text) {
        int successCount = 0;
        for (char c : text.toCharArray()) {
            if (!injectChar(c)) {
                Ln.w("Could not inject char u+" + String.format("%04x", (int) c));
                continue;
            }
            successCount++;
        }
        return successCount;
    }

    private Pair<Point, Integer> getEventPointAndDisplayId(Position position) {
        // it hides the field on purpose, to read it with atomic access
        @SuppressWarnings("checkstyle:HiddenField")
        DisplayData displayData = this.displayData.get();
        // In scrcpy, displayData should never be null (a touch event can only be generated from the client when a video frame is present).
        // However, it is possible to send events without video playback when using scrcpy-server alone (except for virtual displays).
        assert displayData != null || displayId != Device.DISPLAY_ID_NONE : "Cannot receive a positional event without a display";

        Point point;
        int targetDisplayId;
        if (displayData != null) {
            point = displayData.positionMapper.map(position);
            if (point == null) {
                if (Ln.isEnabled(Ln.Level.VERBOSE)) {
                    Size eventSize = position.getScreenSize();
                    Size currentSize = displayData.positionMapper.getVideoSize();
                    Ln.v("Ignore positional event generated for size " + eventSize + " (current size is " + currentSize + ")");
                }
                return null;
            }
            targetDisplayId = displayData.virtualDisplayId;
        } else {
            // No display, use the raw coordinates
            point = position.getPoint();
            targetDisplayId = displayId;
        }

        return Pair.create(point, targetDisplayId);
    }

    private TouchTarget getTouchTarget(Position position, TouchSample touchSample) {
        @SuppressWarnings("checkstyle:HiddenField")
        DisplayData displayData = this.displayData.get();
        assert displayData != null || displayId != Device.DISPLAY_ID_NONE : "Cannot receive a positional event without a display";

        Point point;
        PrecisePoint precisePoint;
        int targetDisplayId;
        int fracX = touchSample != null ? touchSample.getPositionFracX() : 0;
        int fracY = touchSample != null ? touchSample.getPositionFracY() : 0;
        if (displayData != null) {
            point = displayData.positionMapper.map(position);
            precisePoint = displayData.positionMapper.mapPrecise(position, fracX, fracY);
            if (point == null || precisePoint == null) {
                if (Ln.isEnabled(Ln.Level.VERBOSE)) {
                    Size eventSize = position.getScreenSize();
                    Size currentSize = displayData.positionMapper.getVideoSize();
                    Ln.v("Ignore positional event generated for size " + eventSize + " (current size is " + currentSize + ")");
                }
                return null;
            }
            targetDisplayId = displayData.virtualDisplayId;
        } else {
            point = position.getPoint();
            precisePoint = buildPrecisePoint(point, touchSample);
            targetDisplayId = displayId;
        }

        return new TouchTarget(point, precisePoint, targetDisplayId);
    }

    private boolean injectTouch(int action, long pointerId, Position position, TouchSample touchSample, int actionButton, int buttons) {
        long now = SystemClock.uptimeMillis();
        TouchSample sample = touchSample != null ? touchSample : new TouchSample(0f);

        TouchTarget touchTarget = getTouchTarget(position, sample);
        if (touchTarget == null) {
            return false;
        }

        Point point = touchTarget.point;
        PrecisePoint precisePoint = touchTarget.precisePoint;
        int targetDisplayId = touchTarget.targetDisplayId;

        int source;
        boolean activeSecondaryButtons = ((actionButton | buttons) & ~MotionEvent.BUTTON_PRIMARY) != 0;
        boolean isMouseEvent = pointerId == POINTER_ID_MOUSE && (action == MotionEvent.ACTION_HOVER_MOVE || activeSecondaryButtons);
        if (isMouseEvent) {
            source = InputDevice.SOURCE_MOUSE;
        } else {
            source = InputDevice.SOURCE_TOUCHSCREEN;
            if (touchModeUhidAvailable) {
                try {
                    if (injectTouchAsUhid(action, pointerId, position, sample, point, precisePoint, targetDisplayId)) {
                        return true;
                    }
                } catch (IOException e) {
                    touchModeUhidAvailable = false;
                    synchronized (touchscreenUhidLock) {
                        cancelTouchscreenWorkLocked();
                        clearAllHumanTouchContextsLocked();
                        UhidManager uhidManager = this.uhidManager;
                        if (uhidManager != null) {
                            uhidManager.closeTouchscreen();
                        }
                        touchscreenUhid.reset();
                    }
                    Ln.w("Falling back to SDK touch injection after touchscreen UHID failure", e);
                }
            }
        }

        int pointerIndex = pointersState.getPointerIndex(pointerId);
        if (pointerIndex == -1) {
            Ln.w("Too many pointers for touch event");
            return false;
        }
        Pointer pointer = pointersState.get(pointerIndex);
        pointer.setPoint(point);
        TouchSimulation.Config fallbackConfig = TouchSimulation.Config.fromSample(sample);
        float fallbackPressure = Math.max(0f, Math.min(1f, sample.getPressure() * fallbackConfig.pressureScale));
        pointer.setPressure(fallbackPressure);
        pointer.setTouchMajor(sample.getTouchMajor() != 0 ? sample.getTouchMajor() : fallbackConfig.touchMajorDefault);
        pointer.setTouchMinor(sample.getTouchMinor() != 0 ? sample.getTouchMinor() : fallbackConfig.touchMinorDefault);
        pointer.setOrientation(mapSdkOrientation(sample.getAzimuth() != 0 ? sample.getAzimuth() : 9000));

        if (isMouseEvent) {
            // real mouse event, or event incompatible with a finger
            pointerProperties[pointerIndex].toolType = MotionEvent.TOOL_TYPE_MOUSE;
            pointer.setUp(buttons == 0);
        } else {
            // POINTER_ID_GENERIC_FINGER, POINTER_ID_VIRTUAL_FINGER or real touch from device
            pointerProperties[pointerIndex].toolType = MotionEvent.TOOL_TYPE_FINGER;
            // Buttons must not be set for touch events
            buttons = 0;
            pointer.setUp(action == MotionEvent.ACTION_UP);
        }

        int pointerCount = pointersState.update(pointerProperties, pointerCoords);
        if (pointerCount == 1) {
            if (action == MotionEvent.ACTION_DOWN) {
                lastTouchDown = now;
            }
        } else {
            // secondary pointers must use ACTION_POINTER_* ORed with the pointerIndex
            if (action == MotionEvent.ACTION_UP) {
                action = MotionEvent.ACTION_POINTER_UP | (pointerIndex << MotionEvent.ACTION_POINTER_INDEX_SHIFT);
            } else if (action == MotionEvent.ACTION_DOWN) {
                action = MotionEvent.ACTION_POINTER_DOWN | (pointerIndex << MotionEvent.ACTION_POINTER_INDEX_SHIFT);
            }
        }

        /* If the input device is a mouse (on API >= 23):
         *   - the first button pressed must first generate ACTION_DOWN;
         *   - all button pressed (including the first one) must generate ACTION_BUTTON_PRESS;
         *   - all button released (including the last one) must generate ACTION_BUTTON_RELEASE;
         *   - the last button released must in addition generate ACTION_UP.
         *
         * Otherwise, Chrome does not work properly: <https://github.com/Genymobile/scrcpy/issues/3635>
         */
        if (Build.VERSION.SDK_INT >= AndroidVersions.API_23_ANDROID_6_0 && source == InputDevice.SOURCE_MOUSE) {
            if (action == MotionEvent.ACTION_DOWN) {
                if (actionButton == buttons) {
                    // First button pressed: ACTION_DOWN
                    MotionEvent downEvent = MotionEvent.obtain(lastTouchDown, now, MotionEvent.ACTION_DOWN, pointerCount, pointerProperties,
                            pointerCoords, 0, buttons, 1f, 1f, DEFAULT_DEVICE_ID, 0, source, 0);
                    if (!Device.injectEvent(downEvent, targetDisplayId, Device.INJECT_MODE_ASYNC)) {
                        return false;
                    }
                }

                // Any button pressed: ACTION_BUTTON_PRESS
                MotionEvent pressEvent = MotionEvent.obtain(lastTouchDown, now, MotionEvent.ACTION_BUTTON_PRESS, pointerCount, pointerProperties,
                        pointerCoords, 0, buttons, 1f, 1f, DEFAULT_DEVICE_ID, 0, source, 0);
                if (!InputManager.setActionButton(pressEvent, actionButton)) {
                    return false;
                }
                if (!Device.injectEvent(pressEvent, targetDisplayId, Device.INJECT_MODE_ASYNC)) {
                    return false;
                }

                return true;
            }

            if (action == MotionEvent.ACTION_UP) {
                // Any button released: ACTION_BUTTON_RELEASE
                MotionEvent releaseEvent = MotionEvent.obtain(lastTouchDown, now, MotionEvent.ACTION_BUTTON_RELEASE, pointerCount, pointerProperties,
                        pointerCoords, 0, buttons, 1f, 1f, DEFAULT_DEVICE_ID, 0, source, 0);
                if (!InputManager.setActionButton(releaseEvent, actionButton)) {
                    return false;
                }
                if (!Device.injectEvent(releaseEvent, targetDisplayId, Device.INJECT_MODE_ASYNC)) {
                    return false;
                }

                if (buttons == 0) {
                    // Last button released: ACTION_UP
                    MotionEvent upEvent = MotionEvent.obtain(lastTouchDown, now, MotionEvent.ACTION_UP, pointerCount, pointerProperties,
                            pointerCoords, 0, buttons, 1f, 1f, DEFAULT_DEVICE_ID, 0, source, 0);
                    if (!Device.injectEvent(upEvent, targetDisplayId, Device.INJECT_MODE_ASYNC)) {
                        return false;
                    }
                }

                return true;
            }
        }

        MotionEvent event = MotionEvent.obtain(lastTouchDown, now, action, pointerCount, pointerProperties, pointerCoords, 0, buttons, 1f, 1f,
                DEFAULT_DEVICE_ID, 0, source, 0);
        return Device.injectEvent(event, targetDisplayId, Device.INJECT_MODE_ASYNC);
    }

    private static float mapSdkOrientation(int azimuth) {
        int clamped = TouchSimulation.clampInt(azimuth, 0, 18000);
        double centered = (clamped - 9000) / 9000.0;
        double radians = centered * (Math.PI / 2.0);
        return (float) Math.max(-Math.PI / 2.0, Math.min(Math.PI / 2.0, radians));
    }

    private static float pointDistance(Point a, Point b) {
        if (a == null || b == null) {
            return 0f;
        }
        int dx = a.getX() - b.getX();
        int dy = a.getY() - b.getY();
        return (float) Math.sqrt((long) dx * dx + (long) dy * dy);
    }

    static HumanTouchModel.GestureKind resolveHumanTouchGestureKind(TouchSample sample) {
        if (sample == null) {
            return HumanTouchModel.GestureKind.DRAG;
        }

        if (sample.hasExplicitGestureKind()) {
            switch (sample.getGestureKind()) {
                case TouchSample.GESTURE_KIND_STEER_WHEEL:
                    return HumanTouchModel.GestureKind.STEER_WHEEL;
                case TouchSample.GESTURE_KIND_FREE_LOOK:
                    return HumanTouchModel.GestureKind.LOOK_DRAG;
                case TouchSample.GESTURE_KIND_ANCHORED_LOOK:
                    return HumanTouchModel.GestureKind.OMNI_WHEEL;
                default:
                    break;
            }
        }

        TouchSimulation.Config config = TouchSimulation.Config.fromSample(sample);
        int major = sample.getTouchMajor();
        int minor = sample.getTouchMinor();
        float contactAspect = minor > 0 ? (float) major / minor : 1.0f;

        boolean lookDrag = config.orientationMode == TouchSimulation.OrientationMode.FOLLOW_MOTION
                && config.sampleHz >= 180
                && config.velocityGain >= 1.22f
                && config.pressureScale <= 0.92f;
        if (lookDrag) {
            return HumanTouchModel.GestureKind.LOOK_DRAG;
        }

        boolean thumbJoystick = config.orientationMode == TouchSimulation.OrientationMode.HALF_RANGE
                && config.sampleHz >= 180
                && config.minMoveDistance <= 0.12f
                && config.velocityGain >= 1.18f
                && config.releaseHoldMs <= 10
                && config.pressureScale >= 0.95f
                && config.pressureScale <= 1.10f
                && contactAspect >= 1.08f;
        if (thumbJoystick) {
            return HumanTouchModel.GestureKind.STEER_WHEEL;
        }

        boolean anchoredWheel = config.motionProfile == TouchSimulation.MotionProfile.STABLE
                || config.orientationMode == TouchSimulation.OrientationMode.FIXED
                || (config.orientationMode == TouchSimulation.OrientationMode.HALF_RANGE
                        && config.releaseHoldMs >= 10
                        && config.pressureScale >= 0.98f);
        if (anchoredWheel) {
            boolean heavySteer = config.pressureScale >= 1.08f
                    || config.minMoveDistance <= 0.45f
                    || (contactAspect >= 1.12f && config.velocityGain <= 1.08f);
            return heavySteer ? HumanTouchModel.GestureKind.STEER_WHEEL : HumanTouchModel.GestureKind.OMNI_WHEEL;
        }

        boolean steerWheel = config.orientationMode == TouchSimulation.OrientationMode.HALF_RANGE
                && config.pressureScale >= 1.05f
                && config.minMoveDistance <= 0.55f
                && contactAspect >= 1.08f;
        if (steerWheel) {
            return HumanTouchModel.GestureKind.STEER_WHEEL;
        }

        boolean omniWheel = config.orientationMode == TouchSimulation.OrientationMode.HALF_RANGE
                && config.releaseHoldMs >= 8
                && contactAspect >= 1.02f
                && config.velocityGain <= 1.10f;
        if (omniWheel) {
            return HumanTouchModel.GestureKind.OMNI_WHEEL;
        }

        return HumanTouchModel.GestureKind.DRAG;
    }

    static HumanTouchModel.GestureKind resolveTapHumanTouchGestureKind(TouchSample sample) {
        if (sample == null) {
            return HumanTouchModel.GestureKind.TAP;
        }

        if (sample.hasExplicitGestureKind()) {
            switch (sample.getGestureKind()) {
                case TouchSample.GESTURE_KIND_SINGLE_POINT_TAP:
                    return HumanTouchModel.GestureKind.TAP;
                case TouchSample.GESTURE_KIND_MULTI_POINT_TAP:
                    return HumanTouchModel.GestureKind.MULTI_TAP;
                default:
                    break;
            }
        }

        TouchSimulation.Config config = TouchSimulation.Config.fromSample(sample);
        boolean multiTap = config.orientationMode == TouchSimulation.OrientationMode.FIXED
                && config.sampleHz >= 176
                && config.releaseHoldMs > 0
                && config.releaseHoldMs <= 14
                && config.pressureScale > 0f
                && config.pressureScale <= 0.97f;
        return multiTap ? HumanTouchModel.GestureKind.MULTI_TAP : HumanTouchModel.GestureKind.TAP;
    }

    static boolean preservesDirectSpatialPath(HumanTouchModel.GestureKind kind) {
        return kind == HumanTouchModel.GestureKind.STEER_WHEEL;
    }

    private static boolean keepsContinuousHumanTicks(HumanTouchModel.GestureKind kind) {
        return kind != HumanTouchModel.GestureKind.STEER_WHEEL;
    }

    private HumanTouchContext getOrCreateHumanTouchContextLocked(long pointerId) {
        HumanTouchContext context = humanTouchContexts.get(pointerId);
        if (context == null) {
            context = new HumanTouchContext();
            humanTouchContexts.put(pointerId, context);
        }
        return context;
    }

    private void clearHumanTouchContextLocked(long pointerId) {
        HumanTouchContext context = humanTouchContexts.remove(pointerId);
        if (context != null) {
            context.reset();
        }
    }

    private void clearAllHumanTouchContextsLocked() {
        for (HumanTouchContext context : humanTouchContexts.values()) {
            context.reset();
        }
        humanTouchContexts.clear();
    }

    private static TouchSample synthesizeHumanTouchSample(HumanTouchModel.Frame frame, TouchSample baseSample) {
        TouchSample source = baseSample != null ? baseSample : new TouchSample(frame.pressure);
        return new TouchSample(frame.pressure, frame.major, frame.minor, frame.azimuth,
                source.getSampleHz(), source.getSyncWindowMs(), source.getReleaseHoldMs(),
                source.getPositionSmoothing(), source.getMinMoveDistance(), source.getVelocityGain(), source.getPressureScale(),
                source.getOrientationMode(), source.getMotionProfile(),
                source.getGestureKind(), source.getRichTouchFlags());
    }

    static PrecisePoint buildPrecisePoint(Point point, TouchSample touchSample) {
        if (point == null) {
            return null;
        }
        double x = point.getX() + (touchSample != null ? touchSample.getPositionFracX() / 256.0 : 0.0);
        double y = point.getY() + (touchSample != null ? touchSample.getPositionFracY() / 256.0 : 0.0);
        return new PrecisePoint(x, y);
    }

    static PrecisePoint mapPreciseLogicalPointToTouchscreenPoint(PrecisePoint point, Size logicalSize, int rotation) {
        if (point == null || logicalSize == null) {
            return point;
        }

        int width = logicalSize.getWidth();
        int height = logicalSize.getHeight();
        if (width <= 0 || height <= 0) {
            return point;
        }

        double nx = point.getX() / width;
        double ny = point.getY() / height;
        nx = Math.max(0.0, Math.min(1.0, nx));
        ny = Math.max(0.0, Math.min(1.0, ny));

        double mappedX;
        double mappedY;
        switch (rotation & 3) {
            case 1:
                mappedX = 1.0 - ny;
                mappedY = nx;
                break;
            case 2:
                mappedX = 1.0 - nx;
                mappedY = 1.0 - ny;
                break;
            case 3:
                mappedX = ny;
                mappedY = 1.0 - nx;
                break;
            case 0:
            default:
                mappedX = nx;
                mappedY = ny;
                break;
        }

        double x = Math.max(0.0, Math.min(width, mappedX * width));
        double y = Math.max(0.0, Math.min(height, mappedY * height));
        return new PrecisePoint(x, y);
    }

    static Point mapLogicalPointToTouchscreenPoint(Point point, Size logicalSize, int rotation) {
        if (point == null || logicalSize == null) {
            return point;
        }

        int width = logicalSize.getWidth();
        int height = logicalSize.getHeight();
        if (width <= 0 || height <= 0) {
            return point;
        }

        PrecisePoint mapped = mapPreciseLogicalPointToTouchscreenPoint(new PrecisePoint(point.getX(), point.getY()), logicalSize, rotation);
        int x = (int) Math.round(mapped.getX());
        int y = (int) Math.round(mapped.getY());
        x = Math.max(0, Math.min(width, x));
        y = Math.max(0, Math.min(height, y));
        return new Point(x, y);
    }

    static PrecisePoint remapPrecisePointBetweenDisplays(PrecisePoint point, Size fromSize, Size toSize) {
        if (point == null || fromSize == null || toSize == null) {
            return point;
        }

        int fromWidth = fromSize.getWidth();
        int fromHeight = fromSize.getHeight();
        int toWidth = toSize.getWidth();
        int toHeight = toSize.getHeight();
        if (fromWidth <= 0 || fromHeight <= 0 || toWidth <= 0 || toHeight <= 0) {
            return point;
        }

        double nx = point.getX() / fromWidth;
        double ny = point.getY() / fromHeight;
        nx = Math.max(0.0, Math.min(1.0, nx));
        ny = Math.max(0.0, Math.min(1.0, ny));

        double x = Math.max(0.0, Math.min(toWidth, nx * toWidth));
        double y = Math.max(0.0, Math.min(toHeight, ny * toHeight));
        return new PrecisePoint(x, y);
    }

    static Point remapPointBetweenDisplays(Point point, Size fromSize, Size toSize) {
        if (point == null || fromSize == null || toSize == null) {
            return point;
        }

        int fromWidth = fromSize.getWidth();
        int fromHeight = fromSize.getHeight();
        int toWidth = toSize.getWidth();
        int toHeight = toSize.getHeight();
        if (fromWidth <= 0 || fromHeight <= 0 || toWidth <= 0 || toHeight <= 0) {
            return point;
        }

        PrecisePoint mapped = remapPrecisePointBetweenDisplays(new PrecisePoint(point.getX(), point.getY()), fromSize, toSize);
        int x = (int) Math.round(mapped.getX());
        int y = (int) Math.round(mapped.getY());
        x = Math.max(0, Math.min(toWidth, x));
        y = Math.max(0, Math.min(toHeight, y));
        return new Point(x, y);
    }

    private void initializeTapHumanTouchContextLocked(HumanTouchContext context, TouchSample touchSample, Point point, Size touchscreenSize,
            int displayRotation, long currentUs) {
        TouchSample sample = touchSample != null ? touchSample : new TouchSample(0f);
        context.reset();
        context.profile = HumanTouchModel.Profile.fromSample(sample, resolveTapHumanTouchGestureKind(sample));
        context.config = TouchSimulation.Config.fromSample(sample);
        context.runtime = new TouchSimulation.Runtime(context.config);
        humanTouchModel.onDown(context.state, context.profile, sample, point.getX(), point.getY(), currentUs);
        context.remember(point, sample, touchscreenSize, displayRotation);
    }

    private List<byte[]> injectHumanizedTouchMoveLocked(long pointerId, Point point, TouchSample touchSample, Size touchscreenSize,
            int displayRotation, long currentUs) {
        HumanTouchContext context = getOrCreateHumanTouchContextLocked(pointerId);
        Point anchorPoint = context.lastPoint != null ? context.lastPoint : point;
        TouchSample anchorSample = context.lastSample != null ? context.lastSample : touchSample;

        if (!context.humanized) {
            HumanTouchModel.GestureKind kind = resolveHumanTouchGestureKind(touchSample);
            context.profile = HumanTouchModel.Profile.fromSample(anchorSample, kind);
            context.config = TouchSimulation.Config.fromSample(anchorSample);
            context.runtime = new TouchSimulation.Runtime(context.config);
            humanTouchModel.onDown(context.state, context.profile, anchorSample, anchorPoint.getX(), anchorPoint.getY(), currentUs);
            context.humanized = true;
        } else if (touchSample != null && touchSample.hasRuntimeConfig()) {
            context.profile = HumanTouchModel.Profile.fromSample(touchSample, context.profile.kind);
            context.config = TouchSimulation.Config.fromSample(touchSample);
            context.runtime = new TouchSimulation.Runtime(context.config);
        }

        if (context.profile.kind == HumanTouchModel.GestureKind.STEER_WHEEL) {
            context.remember(point, touchSample, touchscreenSize, displayRotation);
            Point uhidPoint = mapLogicalPointToTouchscreenPoint(point, touchscreenSize, displayRotation);
            return touchscreenUhid.update(MotionEvent.ACTION_MOVE, pointerId, uhidPoint, touchSample, touchscreenSize);
        }

        humanTouchModel.onMoveIntent(context.state, context.profile, touchSample, point.getX(), point.getY(), currentUs);
        HumanTouchModel.Frame frame = humanTouchModel.synthesize(context.state, context.profile, context.config, currentUs);
        context.remember(point, touchSample, touchscreenSize, displayRotation);
        Point outputPoint = preservesDirectSpatialPath(context.profile.kind) ? point : new Point(frame.x, frame.y);
        Point uhidPoint = mapLogicalPointToTouchscreenPoint(outputPoint, touchscreenSize, displayRotation);
        return touchscreenUhid.update(MotionEvent.ACTION_MOVE, pointerId,
                uhidPoint, synthesizeHumanTouchSample(frame, touchSample), touchscreenSize);
    }

    private List<byte[]> synthesizeTapReleaseLocked(long pointerId, HumanTouchContext context, Point point, TouchSample touchSample, Size touchscreenSize,
            int displayRotation, long currentUs, int action) {
        if (context.profile == null || context.config == null || context.runtime == null) {
            initializeTapHumanTouchContextLocked(context, touchSample != null ? touchSample : context.lastSample,
                    context.lastPoint != null ? context.lastPoint : point, touchscreenSize, displayRotation, currentUs);
        }

        TouchSample sample = touchSample != null ? touchSample : context.lastSample;
        humanTouchModel.onUp(context.state, context.profile, sample, point.getX(), point.getY(), currentUs);
        long releaseSampleUs = currentUs + Math.max(1_000L, Math.round(context.profile.releaseMs * 1000.0 * 0.75));
        HumanTouchModel.Frame frame = humanTouchModel.synthesize(context.state, context.profile, context.config, releaseSampleUs);
        context.remember(point, sample, touchscreenSize, displayRotation);
        Point uhidPoint = mapLogicalPointToTouchscreenPoint(new Point(frame.x, frame.y), touchscreenSize, displayRotation);
        return touchscreenUhid.update(action, pointerId, uhidPoint, synthesizeHumanTouchSample(frame, sample), touchscreenSize);
    }

    private List<byte[]> emitHumanTouchTicksLocked(long currentUs) {
        List<byte[]> reports = new ArrayList<>();
        for (Map.Entry<Long, HumanTouchContext> entry : humanTouchContexts.entrySet()) {
            HumanTouchContext context = entry.getValue();
            if (!context.humanized || context.profile == null || context.config == null || context.runtime == null || context.displaySize == null) {
                continue;
            }
            if (!keepsContinuousHumanTicks(context.profile.kind)) {
                continue;
            }

            long delayUs = humanTouchModel.nextTickDelayUs(context.state, context.profile, context.runtime, currentUs);
            if (delayUs > 0L) {
                continue;
            }

            HumanTouchModel.Frame frame = humanTouchModel.synthesize(context.state, context.profile, context.config, currentUs);
            Point logicalPoint = preservesDirectSpatialPath(context.profile.kind) && context.lastPoint != null
                    ? context.lastPoint
                    : new Point(frame.x, frame.y);
            Point syntheticPoint = mapLogicalPointToTouchscreenPoint(logicalPoint, context.displaySize, context.displayRotation);
            TouchSample syntheticSample = synthesizeHumanTouchSample(frame, context.lastSample);
            reports.addAll(touchscreenUhid.update(MotionEvent.ACTION_MOVE, entry.getKey(), syntheticPoint, syntheticSample, context.displaySize));
        }
        return reports;
    }

    private long nextHumanTouchDelayLocked(long currentUs) {
        long nextDelayUs = Long.MAX_VALUE;
        for (HumanTouchContext context : humanTouchContexts.values()) {
            if (!context.humanized || context.profile == null || context.runtime == null) {
                continue;
            }
            if (!keepsContinuousHumanTicks(context.profile.kind)) {
                continue;
            }

            long delayUs = humanTouchModel.nextTickDelayUs(context.state, context.profile, context.runtime, currentUs);
            if (delayUs < nextDelayUs) {
                nextDelayUs = delayUs;
            }
        }
        return nextDelayUs == Long.MAX_VALUE ? -1L : Math.max(0L, nextDelayUs);
    }

    private long nextTouchscreenWorkDelayLocked(long currentUs) {
        long finalizeDelayUs = touchscreenUhid.nextPendingReleaseDelayUs(currentUs);
        long humanDelayUs = nextHumanTouchDelayLocked(currentUs);
        if (finalizeDelayUs < 0L) {
            return humanDelayUs;
        }
        if (humanDelayUs < 0L) {
            return finalizeDelayUs;
        }
        return Math.min(finalizeDelayUs, humanDelayUs);
    }

    private boolean injectTouchAsUhid(int action, long pointerId, Position position, TouchSample touchSample, Point point, PrecisePoint precisePoint,
            int targetDisplayId)
            throws IOException {
        DisplayInfo renderDisplayInfo = ServiceManager.getDisplayManager().getDisplayInfo(targetDisplayId);
        Size renderDisplaySize = renderDisplayInfo != null ? renderDisplayInfo.getSize() : position.getScreenSize();

        int touchscreenDisplayId = displayId != Device.DISPLAY_ID_NONE ? displayId : targetDisplayId;
        DisplayInfo touchscreenDisplayInfo = ServiceManager.getDisplayManager().getDisplayInfo(touchscreenDisplayId);
        Size touchscreenSize = touchscreenDisplayInfo != null ? touchscreenDisplayInfo.getSize() : getTouchscreenSize(position, touchscreenDisplayId);
        int displayRotation = touchscreenDisplayInfo != null ? touchscreenDisplayInfo.getRotation() : 0;
        Point logicalTouchPoint = remapPointBetweenDisplays(point, renderDisplaySize, touchscreenSize);
        PrecisePoint preciseLogicalTouchPoint = touchSample != null && touchSample.isTransportOnlyDirectSpatial()
                ? remapPrecisePointBetweenDisplays(precisePoint, renderDisplaySize, touchscreenSize)
                : null;
        boolean directTransportOnly = touchSample != null && touchSample.isTransportOnlyDirectSpatial();
        boolean probe = ServerVideoLog.transportProbeEnabled();
        long touchPhaseSeq = probe ? ++probeControlPhaseSeq : 0;
        if (probe) {
            ServerVideoLog.appendTransportProbe("CTRL_PROBE touch_begin seq=" + touchPhaseSeq
                    + " action=" + action
                    + " pointerId=" + pointerId
                    + " targetDisplayId=" + targetDisplayId
                    + " touchscreenDisplayId=" + touchscreenDisplayId
                    + " directTransportOnly=" + (directTransportOnly ? 1 : 0)
                    + " point=" + point
                    + " logicalTouchPoint=" + logicalTouchPoint
                    + " renderSize=" + renderDisplaySize
                    + " touchscreenSize=" + touchscreenSize);
        }
        if (Ln.isEnabled(Ln.Level.DEBUG)) {
            Ln.d("UHID touch targetDisplayId=" + targetDisplayId
                    + " touchscreenDisplayId=" + touchscreenDisplayId
                    + " rotation=" + displayRotation
                    + " renderSize=" + renderDisplaySize
                    + " size=" + touchscreenSize
                    + " point=" + point
                    + " logicalTouchPoint=" + logicalTouchPoint);
        }
        if (probe) {
            ServerVideoLog.appendTransportProbe("CTRL_PROBE touch_lock_wait seq=" + touchPhaseSeq);
        }
        synchronized (touchscreenUhidLock) {
            if (probe) {
                ServerVideoLog.appendTransportProbe("CTRL_PROBE touch_lock_acquired seq=" + touchPhaseSeq);
            }
            UhidManager uhidManager = getUhidManager();
            if (uhidManager.ensureTouchscreenOpen()) {
                touchscreenUhid.reset();
                uhidManager.writeInput(TouchscreenUhid.HID_ID, touchscreenUhid.buildIdleReport());
            }
            int maskedAction = action & MotionEvent.ACTION_MASK;
            long currentUs = TouchSimulation.nowUs();
            List<byte[]> reports;
            switch (maskedAction) {
                case MotionEvent.ACTION_DOWN:
                case MotionEvent.ACTION_POINTER_DOWN: {
                    if (!directTransportOnly) {
                        Point uhidPoint = mapLogicalPointToTouchscreenPoint(logicalTouchPoint, touchscreenSize, displayRotation);
                        HumanTouchContext context = getOrCreateHumanTouchContextLocked(pointerId);
                        initializeTapHumanTouchContextLocked(context, touchSample, logicalTouchPoint, touchscreenSize, displayRotation, currentUs);
                        reports = touchscreenUhid.update(action, pointerId, uhidPoint, touchSample, touchscreenSize);
                    } else {
                        clearHumanTouchContextLocked(pointerId);
                        PrecisePoint preciseUhidPoint = mapPreciseLogicalPointToTouchscreenPoint(preciseLogicalTouchPoint, touchscreenSize,
                                displayRotation);
                        reports = touchscreenUhid.update(action, pointerId, preciseUhidPoint, touchSample, touchscreenSize);
                    }
                    break;
                }
                case MotionEvent.ACTION_MOVE: {
                    if (directTransportOnly) {
                        clearHumanTouchContextLocked(pointerId);
                        PrecisePoint preciseUhidPoint = mapPreciseLogicalPointToTouchscreenPoint(preciseLogicalTouchPoint, touchscreenSize,
                                displayRotation);
                        reports = touchscreenUhid.update(action, pointerId, preciseUhidPoint, touchSample, touchscreenSize);
                    } else {
                        HumanTouchContext context = getOrCreateHumanTouchContextLocked(pointerId);
                        boolean shouldHumanize = context.humanized
                                || pointDistance(context.lastPoint, logicalTouchPoint) >= HUMAN_TOUCH_START_DISTANCE_PX;
                        if (shouldHumanize) {
                            reports = injectHumanizedTouchMoveLocked(pointerId, logicalTouchPoint, touchSample, touchscreenSize, displayRotation, currentUs);
                        } else {
                            if (context.profile == null || context.config == null || context.runtime == null) {
                                initializeTapHumanTouchContextLocked(context, touchSample, logicalTouchPoint, touchscreenSize, displayRotation, currentUs);
                            } else {
                                humanTouchModel.onMoveIntent(context.state, context.profile, touchSample, logicalTouchPoint.getX(), logicalTouchPoint.getY(),
                                        currentUs);
                                context.remember(logicalTouchPoint, touchSample, touchscreenSize, displayRotation);
                            }
                            Point uhidPoint = mapLogicalPointToTouchscreenPoint(logicalTouchPoint, touchscreenSize, displayRotation);
                            reports = touchscreenUhid.update(action, pointerId, uhidPoint, touchSample, touchscreenSize);
                        }
                    }
                    break;
                }
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_POINTER_UP: {
                    if (directTransportOnly) {
                        PrecisePoint preciseUhidPoint = mapPreciseLogicalPointToTouchscreenPoint(preciseLogicalTouchPoint, touchscreenSize,
                                displayRotation);
                        reports = touchscreenUhid.update(action, pointerId, preciseUhidPoint, touchSample, touchscreenSize);
                    } else {
                        HumanTouchContext context = humanTouchContexts.get(pointerId);
                        if (context != null && !context.humanized) {
                            reports = synthesizeTapReleaseLocked(pointerId, context, logicalTouchPoint, touchSample, touchscreenSize, displayRotation,
                                    currentUs, action);
                        } else {
                            Point uhidPoint = mapLogicalPointToTouchscreenPoint(logicalTouchPoint, touchscreenSize, displayRotation);
                            reports = touchscreenUhid.update(action, pointerId, uhidPoint, touchSample, touchscreenSize);
                        }
                    }
                    clearHumanTouchContextLocked(pointerId);
                    break;
                }
                case MotionEvent.ACTION_CANCEL:
                    if (directTransportOnly) {
                        reports = touchscreenUhid.update(action, pointerId,
                                mapPreciseLogicalPointToTouchscreenPoint(preciseLogicalTouchPoint, touchscreenSize, displayRotation), touchSample,
                                touchscreenSize);
                    } else {
                        reports = touchscreenUhid.update(action, pointerId,
                                mapLogicalPointToTouchscreenPoint(logicalTouchPoint, touchscreenSize, displayRotation), touchSample, touchscreenSize);
                    }
                    clearAllHumanTouchContextsLocked();
                    break;
                default:
                    if (directTransportOnly) {
                        reports = touchscreenUhid.update(action, pointerId,
                                mapPreciseLogicalPointToTouchscreenPoint(preciseLogicalTouchPoint, touchscreenSize, displayRotation), touchSample,
                                touchscreenSize);
                    } else {
                        reports = touchscreenUhid.update(action, pointerId,
                                mapLogicalPointToTouchscreenPoint(logicalTouchPoint, touchscreenSize, displayRotation), touchSample, touchscreenSize);
                    }
                    break;
            }
            if (!reports.isEmpty()) {
                if (probe) {
                    ServerVideoLog.appendTransportProbe("CTRL_PROBE touch_reports seq=" + touchPhaseSeq
                            + " reports=" + reports.size());
                }
                for (byte[] report : reports) {
                    uhidManager.writeInput(TouchscreenUhid.HID_ID, report);
                }
                if (probe) {
                    ServerVideoLog.appendTransportProbe("CTRL_PROBE touch_reports_done seq=" + touchPhaseSeq
                            + " reports=" + reports.size());
                }
            }
            scheduleTouchscreenWorkLocked(nextTouchscreenWorkDelayLocked(TouchSimulation.nowUs()));
            if (probe) {
                ServerVideoLog.appendTransportProbe("CTRL_PROBE touch_done seq=" + touchPhaseSeq);
            }
        }
        return true;
    }

    private void flushTouchscreenDeferredWork() {
        boolean probe = ServerVideoLog.transportProbeEnabled();
        long flushPhaseSeq = probe ? ++probeControlPhaseSeq : 0;
        if (probe) {
            ServerVideoLog.appendTransportProbe("CTRL_PROBE touch_flush_begin seq=" + flushPhaseSeq
                    + " thread=" + Thread.currentThread().getName());
            ServerVideoLog.appendTransportProbe("CTRL_PROBE touch_flush_lock_wait seq=" + flushPhaseSeq);
        }
        synchronized (touchscreenUhidLock) {
            if (probe) {
                ServerVideoLog.appendTransportProbe("CTRL_PROBE touch_flush_lock_acquired seq=" + flushPhaseSeq);
            }
            if (!touchModeUhidAvailable) {
                cancelTouchscreenWorkLocked();
                if (probe) {
                    ServerVideoLog.appendTransportProbe("CTRL_PROBE touch_flush_done seq=" + flushPhaseSeq
                            + " reason=uhid_disabled");
                }
                return;
            }

            try {
                long currentUs = TouchSimulation.nowUs();
                List<byte[]> reports = new ArrayList<>();
                reports.addAll(emitHumanTouchTicksLocked(currentUs));
                reports.addAll(touchscreenUhid.flushPendingReleases(currentUs));
                if (!reports.isEmpty()) {
                    if (probe) {
                        ServerVideoLog.appendTransportProbe("CTRL_PROBE touch_flush_reports seq=" + flushPhaseSeq
                                + " reports=" + reports.size());
                    }
                    UhidManager uhidManager = getUhidManager();
                    uhidManager.ensureTouchscreenOpen();
                    for (byte[] report : reports) {
                        uhidManager.writeInput(TouchscreenUhid.HID_ID, report);
                    }
                    if (probe) {
                        ServerVideoLog.appendTransportProbe("CTRL_PROBE touch_flush_reports_done seq=" + flushPhaseSeq
                                + " reports=" + reports.size());
                    }
                }
                scheduleTouchscreenWorkLocked(nextTouchscreenWorkDelayLocked(TouchSimulation.nowUs()));
                if (probe) {
                    ServerVideoLog.appendTransportProbe("CTRL_PROBE touch_flush_done seq=" + flushPhaseSeq);
                }
            } catch (IOException e) {
                touchModeUhidAvailable = false;
                cancelTouchscreenWorkLocked();
                clearAllHumanTouchContextsLocked();
                UhidManager uhidManager = this.uhidManager;
                if (uhidManager != null) {
                    uhidManager.closeTouchscreen();
                }
                touchscreenUhid.reset();
                Ln.w("Falling back to SDK touch injection after touchscreen UHID finalize failure", e);
                if (probe) {
                    ServerVideoLog.appendTransportProbe("CTRL_PROBE touch_flush_done seq=" + flushPhaseSeq
                            + " exception=" + e.getClass().getSimpleName() + ':' + e.getMessage());
                }
            }
        }
    }

    private void scheduleTouchscreenWorkLocked(long delayUs) {
        cancelTouchscreenWorkLocked();
        if (delayUs < 0L) {
            return;
        }
        touchscreenWorkFuture = EXECUTOR.schedule(this::flushTouchscreenDeferredWork, Math.max(0L, delayUs), TimeUnit.MICROSECONDS);
    }

    private void cancelTouchscreenWorkLocked() {
        if (touchscreenWorkFuture != null) {
            touchscreenWorkFuture.cancel(false);
            touchscreenWorkFuture = null;
        }
    }

    private static Size getTouchscreenSize(Position position, int targetDisplayId) {
        Size eventSize = position.getScreenSize();
        DisplayInfo displayInfo = ServiceManager.getDisplayManager().getDisplayInfo(targetDisplayId);
        if (displayInfo != null) {
            Size displaySize = displayInfo.getSize();
            if (displaySize != null && displaySize.getWidth() > 0 && displaySize.getHeight() > 0) {
                return displaySize;
            }
        }

        if (eventSize != null && eventSize.getWidth() > 0 && eventSize.getHeight() > 0) {
            return eventSize;
        }
        return eventSize;
    }

    private boolean injectScroll(Position position, float hScroll, float vScroll, int buttons) {
        long now = SystemClock.uptimeMillis();

        Pair<Point, Integer> pair = getEventPointAndDisplayId(position);
        if (pair == null) {
            return false;
        }

        Point point = pair.first;
        int targetDisplayId = pair.second;

        MotionEvent.PointerProperties props = pointerProperties[0];
        props.id = 0;

        MotionEvent.PointerCoords coords = pointerCoords[0];
        coords.x = point.getX();
        coords.y = point.getY();
        coords.setAxisValue(MotionEvent.AXIS_HSCROLL, hScroll);
        coords.setAxisValue(MotionEvent.AXIS_VSCROLL, vScroll);

        MotionEvent event = MotionEvent.obtain(lastTouchDown, now, MotionEvent.ACTION_SCROLL, 1, pointerProperties, pointerCoords, 0, buttons, 1f, 1f,
                DEFAULT_DEVICE_ID, 0, InputDevice.SOURCE_MOUSE, 0);
        return Device.injectEvent(event, targetDisplayId, Device.INJECT_MODE_ASYNC);
    }

    /**
     * Schedule a call to set display power to off after a small delay.
     */
    private static void scheduleDisplayPowerOff(int displayId) {
        EXECUTOR.schedule(() -> {
            Ln.i("Forcing display off");
            Device.setDisplayPower(displayId, false);
        }, 200, TimeUnit.MILLISECONDS);
    }

    private boolean pressBackOrTurnScreenOn(int action) {
        if (displayId == Device.DISPLAY_ID_NONE || Device.isScreenOn(displayId)) {
            return injectKeyEvent(action, KeyEvent.KEYCODE_BACK, 0, 0, Device.INJECT_MODE_ASYNC);
        }

        // Screen is off
        // Only press POWER on ACTION_DOWN
        if (action != KeyEvent.ACTION_DOWN) {
            // do nothing,
            return true;
        }

        if (keepDisplayPowerOff) {
            assert displayId != Device.DISPLAY_ID_NONE;
            scheduleDisplayPowerOff(displayId);
        }
        return pressReleaseKeycode(KeyEvent.KEYCODE_POWER, Device.INJECT_MODE_ASYNC);
    }

    private void getClipboard(int copyKey) {
        // On Android >= 7, press the COPY or CUT key if requested
        if (copyKey != ControlMessage.COPY_KEY_NONE && Build.VERSION.SDK_INT >= AndroidVersions.API_24_ANDROID_7_0 && supportsInputEvents) {
            int key = copyKey == ControlMessage.COPY_KEY_COPY ? KeyEvent.KEYCODE_COPY : KeyEvent.KEYCODE_CUT;
            // Wait until the event is finished, to ensure that the clipboard text we read just after is the correct one
            pressReleaseKeycode(key, Device.INJECT_MODE_WAIT_FOR_FINISH);
        }

        // If clipboard autosync is enabled, then the device clipboard is synchronized to the computer clipboard whenever it changes, in
        // particular when COPY or CUT are injected, so it should not be synchronized twice. On Android < 7, do not synchronize at all rather than
        // copying an old clipboard content.
        if (!clipboardAutosync) {
            String clipboardText = Device.getClipboardText();
            if (clipboardText != null) {
                DeviceMessage msg = DeviceMessage.createClipboard(clipboardText);
                sender.send(msg);
            }
        }
    }

    private boolean setClipboard(String text, boolean paste, long sequence) {
        isSettingClipboard.set(true);
        boolean ok = Device.setClipboardText(text);
        isSettingClipboard.set(false);
        if (ok) {
            Ln.i("Device clipboard set");
        }

        // On Android >= 7, also press the PASTE key if requested
        if (paste && Build.VERSION.SDK_INT >= AndroidVersions.API_24_ANDROID_7_0 && supportsInputEvents) {
            pressReleaseKeycode(KeyEvent.KEYCODE_PASTE, Device.INJECT_MODE_ASYNC);
        }

        if (sequence != ControlMessage.SEQUENCE_INVALID) {
            // Acknowledgement requested
            DeviceMessage msg = DeviceMessage.createAckClipboard(sequence);
            sender.send(msg);
        }

        return ok;
    }

    private void openHardKeyboardSettings() {
        Intent intent = new Intent("android.settings.HARD_KEYBOARD_SETTINGS");
        ServiceManager.getActivityManager().startActivity(intent);
    }

    private boolean injectKeyEvent(int action, int keyCode, int repeat, int metaState, int injectMode) {
        return Device.injectKeyEvent(action, keyCode, repeat, metaState, getActionDisplayId(), injectMode);
    }

    private boolean pressReleaseKeycode(int keyCode, int injectMode) {
        return Device.pressReleaseKeycode(keyCode, getActionDisplayId(), injectMode);
    }

    private int getActionDisplayId() {
        if (displayId != Device.DISPLAY_ID_NONE) {
            // Real screen mirrored, use the source display id
            return displayId;
        }

        // Virtual display created by --new-display, use the virtualDisplayId
        DisplayData data = displayData.get();
        if (data == null) {
            // If no virtual display id is initialized yet, use the main display id
            return 0;
        }

        return data.virtualDisplayId;
    }

    private void startAppAsync(String name) {
        if (startAppExecutor == null) {
            startAppExecutor = Executors.newSingleThreadExecutor();
        }

        // Listing and selecting the app may take a lot of time
        startAppExecutor.submit(() -> startApp(name));
    }

    private void startApp(String name) {
        boolean forceStopBeforeStart = name.startsWith("+");
        if (forceStopBeforeStart) {
            name = name.substring(1);
        }

        DeviceApp app;
        boolean searchByName = name.startsWith("?");
        if (searchByName) {
            name = name.substring(1);

            Ln.i("Processing Android apps... (this may take some time)");
            List<DeviceApp> apps = Device.findByName(name);
            if (apps.isEmpty()) {
                Ln.w("No app found for name \"" + name + "\"");
                return;
            }

            if (apps.size() > 1) {
                String title = "No unique app found for name \"" + name + "\":";
                Ln.w(LogUtils.buildAppListMessage(title, apps));
                return;
            }

            app = apps.get(0);
        } else {
            app = Device.findByPackageName(name);
            if (app == null) {
                Ln.w("No app found for package \"" + name + "\"");
                return;
            }
        }

        int startAppDisplayId = getStartAppDisplayId();
        if (startAppDisplayId == Device.DISPLAY_ID_NONE) {
            Ln.e("No known display id to start app \"" + name + "\"");
            return;
        }

        Ln.i("Starting app \"" + app.getName() + "\" [" + app.getPackageName() + "] on display " + startAppDisplayId + "...");
        Device.startApp(app.getPackageName(), startAppDisplayId, forceStopBeforeStart);
    }

    private int getStartAppDisplayId() {
        if (displayId != Device.DISPLAY_ID_NONE) {
            return displayId;
        }

        // Mirroring a new virtual display id (using --new-display-id feature)
        try {
            // Wait for at most 1 second until a virtual display id is known
            DisplayData data = waitDisplayData(1000);
            if (data != null) {
                return data.virtualDisplayId;
            }
        } catch (InterruptedException e) {
            // do nothing
        }

        // No display id available
        return Device.DISPLAY_ID_NONE;
    }

    private DisplayData waitDisplayData(long timeoutMillis) throws InterruptedException {
        long deadline = System.currentTimeMillis() + timeoutMillis;

        synchronized (displayDataAvailable) {
            DisplayData data = displayData.get();
            while (data == null) {
                long timeout = deadline - System.currentTimeMillis();
                if (timeout < 0) {
                    return null;
                }
                if (timeout > 0) {
                    displayDataAvailable.wait(timeout);
                }
                data = displayData.get();
            }

            return data;
        }
    }

    private void setDisplayPower(boolean on) {
        // Change the power of the main display when mirroring a virtual display
        int targetDisplayId = displayId != Device.DISPLAY_ID_NONE ? displayId : 0;
        boolean setDisplayPowerOk = Device.setDisplayPower(targetDisplayId, on);
        if (setDisplayPowerOk) {
            // Do not keep display power off for virtual displays: MOD+p must wake up the physical device
            keepDisplayPowerOff = displayId != Device.DISPLAY_ID_NONE && !on;
            Ln.i("Device display turned " + (on ? "on" : "off"));
            if (cleanUp != null) {
                boolean mustRestoreOnExit = !on;
                cleanUp.setRestoreDisplayPower(mustRestoreOnExit);
            }
        }
    }

    private void resetVideo() {
        if (surfaceCapture != null) {
            Ln.i("Video capture reset");
            surfaceCapture.requestInvalidate();
        }
    }
}
