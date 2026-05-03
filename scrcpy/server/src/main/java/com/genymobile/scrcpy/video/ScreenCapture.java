package com.genymobile.scrcpy.video;

import com.genymobile.scrcpy.AndroidVersions;
import com.genymobile.scrcpy.Options;
import com.genymobile.scrcpy.control.PositionMapper;
import com.genymobile.scrcpy.device.ConfigurationException;
import com.genymobile.scrcpy.device.Device;
import com.genymobile.scrcpy.device.DisplayInfo;
import com.genymobile.scrcpy.device.Orientation;
import com.genymobile.scrcpy.device.Size;
import com.genymobile.scrcpy.opengl.AffineOpenGLFilter;
import com.genymobile.scrcpy.opengl.OpenGLFilter;
import com.genymobile.scrcpy.opengl.OpenGLRunner;
import com.genymobile.scrcpy.util.AffineMatrix;
import com.genymobile.scrcpy.util.Ln;
import com.genymobile.scrcpy.util.LogUtils;
import com.genymobile.scrcpy.util.ServerVideoLog;
import com.genymobile.scrcpy.wrappers.ServiceManager;
import com.genymobile.scrcpy.wrappers.SurfaceControl;

import android.graphics.Rect;
import android.hardware.display.VirtualDisplay;
import android.os.Build;
import android.os.IBinder;
import android.view.Display;
import android.view.Surface;

import java.io.IOException;

public class ScreenCapture extends SurfaceCapture {

    private static final float HIGH_REFRESH_CAPTURE_MIN_FPS = 60f;
    private static final float HIGH_REFRESH_CAPTURE_PACER_FPS = 500f;

    private final VirtualDisplayListener vdListener;
    private final int displayId;
    private int maxSize;
    private final Rect crop;
    private Orientation.Lock captureOrientationLock;
    private Orientation captureOrientation;
    private final float angle;
    private final float maxFps;

    private DisplayInfo displayInfo;
    private Size videoSize;

    private final DisplaySizeMonitor displaySizeMonitor = new DisplaySizeMonitor();

    private IBinder display;
    private VirtualDisplay virtualDisplay;

    private AffineMatrix transform;
    private OpenGLRunner glRunner;

    public ScreenCapture(VirtualDisplayListener vdListener, Options options) {
        this.vdListener = vdListener;
        this.displayId = options.getDisplayId();
        assert displayId != Device.DISPLAY_ID_NONE;
        this.maxSize = options.getMaxSize();
        this.crop = options.getCrop();
        this.captureOrientationLock = options.getCaptureOrientationLock();
        this.captureOrientation = options.getCaptureOrientation();
        assert captureOrientationLock != null;
        assert captureOrientation != null;
        this.angle = options.getAngle();
        this.maxFps = options.getMaxFps();
    }

    @Override
    public void init() {
        displaySizeMonitor.start(displayId, this::invalidate);
    }

    @Override
    public void prepare() throws ConfigurationException {
        displayInfo = ServiceManager.getDisplayManager().getDisplayInfo(displayId);
        if (displayInfo == null) {
            Ln.e("Display " + displayId + " not found\n" + LogUtils.buildDisplayListMessage());
            throw new ConfigurationException("Unknown display id: " + displayId);
        }

        if ((displayInfo.getFlags() & DisplayInfo.FLAG_SUPPORTS_PROTECTED_BUFFERS) == 0) {
            Ln.w("Display doesn't have FLAG_SUPPORTS_PROTECTED_BUFFERS flag, mirroring can be restricted");
        }

        Size displaySize = displayInfo.getSize();
        displaySizeMonitor.setSessionDisplaySize(displaySize);

        if (captureOrientationLock == Orientation.Lock.LockedInitial) {
            // The user requested to lock the video orientation to the current orientation
            captureOrientationLock = Orientation.Lock.LockedValue;
            captureOrientation = Orientation.fromRotation(displayInfo.getRotation());
        }

        VideoFilter filter = new VideoFilter(displaySize);

        if (crop != null) {
            boolean transposed = (displayInfo.getRotation() % 2) != 0;
            filter.addCrop(crop, transposed);
        }

        boolean locked = captureOrientationLock != Orientation.Lock.Unlocked;
        filter.addOrientation(displayInfo.getRotation(), locked, captureOrientation);
        filter.addAngle(angle);

        transform = filter.getInverseTransform();
        videoSize = filter.getOutputSize().limit(maxSize).round8();
        ServerVideoLog.append("capture prepare display=" + displaySize
                + " video=" + videoSize
                + " max_size=" + maxSize
                + " crop=" + crop
                + " angle=" + angle);
    }

    @Override
    public void start(Surface surface) throws IOException {
        if (display != null) {
            SurfaceControl.destroyDisplay(display);
            display = null;
        }
        if (virtualDisplay != null) {
            virtualDisplay.release();
            virtualDisplay = null;
        }

        Size inputSize;
        if (transform != null) {
            // If there is a filter, it must receive the full display content
            inputSize = displayInfo.getSize();
            assert glRunner == null;
            OpenGLFilter glFilter = new AffineOpenGLFilter(transform);
            glRunner = new OpenGLRunner(glFilter);
            surface = glRunner.start(inputSize, videoSize, surface);
        } else {
            // If there is no filter, the display must be rendered at target video size directly
            inputSize = videoSize;
        }

        if (shouldPreferHighRefreshDisplayManager()) {
            float requestedRefreshRate = getRequestedCaptureRefreshRate();
            try {
                startWithDisplayManager(surface, inputSize, requestedRefreshRate);
            } catch (Exception displayManagerException) {
                Ln.w("Could not create high-refresh display using DisplayManager, falling back to SurfaceControl", displayManagerException);
                ServerVideoLog.append("capture path=DisplayManager high_refresh_failed requested_refresh="
                        + requestedRefreshRate + " "
                        + displayManagerException.getClass().getName()
                        + ": " + displayManagerException.getMessage());
                startWithSurfaceControlFallback(surface, inputSize);
            }
        } else {
            startWithSurfaceControlFallback(surface, inputSize);
        }

        if (vdListener != null) {
            int virtualDisplayId;
            PositionMapper positionMapper;
            if (virtualDisplay == null || displayId == 0) {
                // Surface control or main display: send all events to the original display, relative to the device size
                Size deviceSize = displayInfo.getSize();
                positionMapper = PositionMapper.create(videoSize, transform, deviceSize);
                virtualDisplayId = displayId;
            } else {
                // The positions are relative to the virtual display, not the original display (so use inputSize, not deviceSize!)
                positionMapper = PositionMapper.create(videoSize, transform, inputSize);
                virtualDisplayId = virtualDisplay.getDisplay().getDisplayId();
            }
            vdListener.onNewVirtualDisplay(virtualDisplayId, positionMapper);
        }
    }

    @Override
    public void stop() {
        if (glRunner != null) {
            glRunner.stopAndRelease();
            glRunner = null;
        }
    }

    @Override
    public void release() {
        displaySizeMonitor.stopAndRelease();

        if (display != null) {
            SurfaceControl.destroyDisplay(display);
            display = null;
        }
        if (virtualDisplay != null) {
            virtualDisplay.release();
            virtualDisplay = null;
        }
    }

    @Override
    public Size getSize() {
        return videoSize;
    }

    @Override
    public boolean setMaxSize(int newMaxSize) {
        maxSize = newMaxSize;
        return true;
    }

    private static IBinder createDisplay() throws Exception {
        // Since Android 12 (preview), secure displays could not be created with shell permissions anymore.
        // On Android 12 preview, SDK_INT is still R (not S), but CODENAME is "S".
        boolean secure = Build.VERSION.SDK_INT < AndroidVersions.API_30_ANDROID_11 || (Build.VERSION.SDK_INT == AndroidVersions.API_30_ANDROID_11
                && !"S".equals(Build.VERSION.CODENAME));
        return SurfaceControl.createDisplay("scrcpy", secure);
    }

    private boolean shouldPreferHighRefreshDisplayManager() {
        return Build.VERSION.SDK_INT >= AndroidVersions.API_34_ANDROID_14
                && displayId == 0
                && maxFps >= HIGH_REFRESH_CAPTURE_MIN_FPS;
    }

    private float getRequestedCaptureRefreshRate() {
        return Math.max(maxFps, HIGH_REFRESH_CAPTURE_PACER_FPS);
    }

    private void startWithSurfaceControlFallback(Surface surface, Size inputSize) {
        try {
            startWithSurfaceControl(surface, inputSize);
        } catch (Exception surfaceControlException) {
            Ln.w("Could not create display using SurfaceControl, falling back to DisplayManager", surfaceControlException);
            ServerVideoLog.append("capture path=SurfaceControl failed "
                    + surfaceControlException.getClass().getName()
                    + ": " + surfaceControlException.getMessage());
            try {
                startWithDisplayManager(surface, inputSize, maxFps);
            } catch (Exception displayManagerException) {
                Ln.e("Could not create display using SurfaceControl", surfaceControlException);
                Ln.e("Could not create display using DisplayManager", displayManagerException);
                throw new AssertionError("Could not create display");
            }
        }
    }

    private void startWithSurfaceControl(Surface surface, Size inputSize) throws Exception {
        display = createDisplay();

        Size deviceSize = displayInfo.getSize();
        int layerStack = displayInfo.getLayerStack();
        setDisplaySurface(display, surface, deviceSize.toRect(), inputSize.toRect(), layerStack);
        Ln.d("Display: using SurfaceControl API");
        ServerVideoLog.append("capture path=SurfaceControl input=" + inputSize + " device=" + deviceSize);
    }

    private void startWithDisplayManager(Surface surface, Size inputSize, float requestedRefreshRate) throws Exception {
        virtualDisplay = ServiceManager.getDisplayManager()
                .createVirtualDisplay("scrcpy", inputSize.getWidth(), inputSize.getHeight(), displayInfo.getDpi(), displayId, surface,
                        requestedRefreshRate);
        Ln.d("Display: using DisplayManager API");
        Display virtualDisplayHandle = virtualDisplay.getDisplay();
        int virtualDisplayId = virtualDisplayHandle != null ? virtualDisplayHandle.getDisplayId() : Device.DISPLAY_ID_NONE;
        float virtualRefreshRate = virtualDisplayHandle != null ? virtualDisplayHandle.getRefreshRate() : 0f;
        DisplayInfo virtualInfo = virtualDisplayId != Device.DISPLAY_ID_NONE
                ? ServiceManager.getDisplayManager().getDisplayInfo(virtualDisplayId)
                : null;
        ServerVideoLog.append("capture path=DisplayManager input=" + inputSize
                + " dpi=" + displayInfo.getDpi()
                + " requested_refresh=" + requestedRefreshRate
                + " encoder_max_fps=" + maxFps
                + " virtual_id=" + virtualDisplayId
                + " virtual_refresh=" + virtualRefreshRate
                + (virtualInfo != null ? " virtual_size=" + virtualInfo.getSize() + " virtual_dpi=" + virtualInfo.getDpi() : ""));
    }

    private static void setDisplaySurface(IBinder display, Surface surface, Rect deviceRect, Rect displayRect, int layerStack) {
        SurfaceControl.openTransaction();
        try {
            SurfaceControl.setDisplaySurface(display, surface);
            SurfaceControl.setDisplayProjection(display, 0, deviceRect, displayRect);
            SurfaceControl.setDisplayLayerStack(display, layerStack);
        } finally {
            SurfaceControl.closeTransaction();
        }
    }

    @Override
    public void requestInvalidate() {
        invalidate();
    }
}
