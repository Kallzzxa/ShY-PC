package mu.alma.gtasa.port;

import android.app.AlertDialog;
import android.content.Context;
import android.content.DialogInterface;
import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.DashPathEffect;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.os.SystemClock;
import android.text.InputType;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.ScaleGestureDetector;
import android.view.View;
import android.widget.EditText;

import org.libsdl.app.SDLActivity;

import java.util.ArrayList;
import java.util.List;

/**
 * Custom mobile touch controls for ShY-PC (GTA:SA PC Matching Android port).
 *
 * Features:
 *  - Custom circular grey/white icon buttons + matching tactical analog stick
 *  - Verified generic joypad mapping (ControllerConfig.cpp else branch)
 *  - Toggle scope/aim (only visible when holding an aimable/scoped weapon)
 *  - Contextual enter-vehicle button (only visible near a usable vehicle)
 *  - Tight elliptical minimap tap-to-pause hitbox matching Radar.h
 *  - Weapon/fist icon: tap to cycle weapon, hold to view player stats
 *  - 1.5s hold on right screen to look behind
 *  - Double-tap analog stick to toggle crouch (analog hidden in vehicles)
 *  - Interactive map screen: 1-finger pan, 2-finger pinch zoom, tap to place
 *    waypoint, double-tap on marker to remove, BACK button to exit
 *  - Built-in Edit Button overlay (Options -> Controller Setup -> Edit Button)
 *    with drag-to-move and [-]/[+] resize persisted in SharedPreferences
 */
public class TouchControlsView extends View implements Runnable {

    private static final String LAYOUT_PREFS = "shy_custom_layout";

    // SDL_GameControllerAxis
    private static final int AXIS_LEFT_X = 0, AXIS_LEFT_Y = 1, AXIS_RIGHT_X = 2, AXIS_RIGHT_Y = 3;
    private static final int AXIS_TRIGGER_LEFT = 4, AXIS_TRIGGER_RIGHT = 5;

    // SDL_GameControllerButton (raw SDL numbers; window_sdl2.cpp remaps to DirectInput)
    private static final int PAD_A = 0, PAD_B = 1, PAD_X = 2, PAD_Y = 3;
    private static final int PAD_BACK = 4, PAD_LEFT_STICK = 7, PAD_RIGHT_STICK = 8;
    private static final int PAD_LEFT_SHOULDER = 9, PAD_RIGHT_SHOULDER = 10;
    private static final int PAD_DPAD_RIGHT = 12, PAD_DPAD_LEFT = 14;

    private static final int TRIGGER_RELEASED = -32768;
    private static final int TRIGGER_PRESSED = 32767;

    private static final int GLYPH_NONE = 0, GLYPH_JUMP = 1;
    private static final int STEER_NONE = 0, STEER_LEFT = -1, STEER_RIGHT = 1;

    private static final float STICK_DEAD = 0.30f;
    private static final float DEFAULT_STICK_NX = 0.155f;
    private static final float DEFAULT_STICK_NY = 0.560f;
    private static final float MIN_SIZE_MULT = 0.55f;
    private static final float MAX_SIZE_MULT = 1.75f;
    private static final float SIZE_STEP = 0.10f;

    // Top-right tap zone covering GTA:SA PC's HUD weapon/fist icon (dma.h).
    private static final float WEAPON_TAP_LEFT = 0.745f;
    private static final float WEAPON_TAP_RIGHT = 0.905f;
    private static final float WEAPON_TAP_TOP = 0.015f;
    private static final float WEAPON_TAP_BOTTOM = 0.225f;

    // Exact elliptical minimap hitbox matching Radar.h:
    // RADAR_LEFT=40, RADAR_TOP_FROM_BOTTOM=104, RADAR_WIDTH=94, RADAR_HEIGHT=76 on 640x448.
    private static final float RADAR_CX = 87.0f / 640.0f;    // 0.1359375f
    private static final float RADAR_CY = 382.0f / 448.0f;   // 0.8526786f
    private static final float RADAR_RX = 47.0f / 640.0f;    // 0.0734375f
    private static final float RADAR_RY = 38.0f / 448.0f;    // 0.0848214f

    private static final long PULSE_MS = 90L;
    private static final long FLASH_MS = 220L;
    private static final long DOUBLE_TAP_MS = 340L;
    private static final long STATS_HOLD_MS = 300L;
    private static final long LOOK_BEHIND_HOLD_MS = 1500L;

    // Editor toolbar actions
    private static final int ED_NONE = 0, ED_FOOT = 1, ED_CAR = 2, ED_MINUS = 3,
            ED_PLUS = 4, ED_RESET = 5, ED_SAVE = 6;

    private static final class Control {
        final String key;
        final String label;
        final int padButton;
        final int triggerAxis;
        final float defNx, defNy, nr;
        float nx, ny;
        float sizeMult = 1.0f;
        final int glyph;
        final boolean pill;
        final Bitmap icon;

        int steerDir = STEER_NONE;
        boolean showInVehicle = false;
        boolean showOnFoot = false;
        boolean onlyConversation = false;
        boolean onlyCutscene = false;
        boolean onlyMap = false;
        boolean toggleAim = false;
        boolean requiresScope = false;
        boolean requiresNearVehicle = false;
        boolean skipsCutscene = false;
        boolean pausesGame = false;
        boolean opensCheats = false;
        boolean editable = true;
        float pillWidthScale = 1.65f;

        float x, y, r;
        int pointerId = -1;
        boolean pressed;

        Control(String key, String label, int padButton, int triggerAxis,
                float nx, float ny, float nr, int glyph, boolean pill, Bitmap icon) {
            this.key = key;
            this.label = label;
            this.padButton = padButton;
            this.triggerAxis = triggerAxis;
            this.defNx = nx;
            this.defNy = ny;
            this.nx = nx;
            this.ny = ny;
            this.nr = nr;
            this.glyph = glyph;
            this.pill = pill;
            this.icon = icon;
        }

        boolean visible(boolean inGame, boolean inVehicle, boolean frontend,
                        boolean mapScreen, boolean inCutscene, boolean conversation,
                        boolean canScope, boolean nearVehicle) {
            if (onlyMap)
                return mapScreen;
            if (frontend || !inGame)
                return false;
            if (inCutscene)
                return onlyCutscene;
            if (onlyCutscene)
                return false;
            if (onlyConversation)
                return conversation;
            if (requiresScope && !canScope)
                return false;
            if (requiresNearVehicle && !nearVehicle)
                return false;
            return inVehicle ? showInVehicle : showOnFoot;
        }

        boolean editableInTab(boolean vehicleTab) {
            if (!editable)
                return false;
            return vehicleTab ? showInVehicle : showOnFoot;
        }
    }

    private final float scale;
    private final float opacity;
    private final float lookSensitivity;
    private final boolean invertLookX;
    private final boolean invertLookY;

    private final List<Control> controls = new ArrayList<Control>();
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint border = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint selectPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint labelPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint glyphPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint iconPaint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
    private final Path glyphPath = new Path();
    private final RectF pillRect = new RectF();
    private final RectF iconRect = new RectF();

    // Floating left analog stick (on foot only; completely hidden in vehicles)
    private float stickNx = DEFAULT_STICK_NX;
    private float stickNy = DEFAULT_STICK_NY;
    private float stickSizeMult = 1.0f;
    private float stickX, stickY, stickRadius, knobX, knobY;
    private float stickHomeX, stickHomeY;
    private float stickOriginX, stickOriginY;
    private int stickPointer = -1;
    private float stickDownX, stickDownY;
    private long stickDownTime;
    private long lastStickTapTime;
    private boolean crouchPulseActive;
    private long crouchFlashUntil;
    private int leftAxisX, leftAxisY;

    // Toggle aim/scope (on foot): tap once = ON, tap again = OFF
    private boolean aimToggled;

    // Vehicle left/right steering buttons
    private boolean steerLeftHeld;
    private boolean steerRightHeld;

    // Camera drag + 1.5s stationary hold on right side for Look Behind
    private float lookLastX, lookLastY, lookDownX, lookDownY, lookAccX, lookAccY;
    private float mouseRemX, mouseRemY;
    private int lookPointer = -1;
    private int rightAxisX, rightAxisY;
    private boolean lookTicking;
    private boolean lookBehindTimerArmed;
    private boolean lookBehindHeld;

    // Weapon/fist icon interaction: quick tap = cycle weapon, hold >= 300ms = view player stats
    private int fistPointer = -1;
    private float fistDownX, fistDownY;
    private boolean fistStatsTimerArmed;
    private boolean fistStatsHeld;

    // Direct touch navigation for pause/main menus (non-map)
    private int menuPointer = -1;
    private float menuDownX, menuDownY, menuLastX, menuLastY;
    private long menuDownTime;
    private boolean menuDragged;
    private boolean menuHasLastTap;
    private float menuLastTapY;
    private boolean menuEnterPulseActive;
    private boolean menuSidePulseActive;
    private int menuSideKey;
    private float menuSwipeAccX;

    // Interactive Map Screen state (1-finger pan, 2-finger pinch zoom, tap/double-tap waypoint)
    private final ScaleGestureDetector mapScaleDetector;
    private int mapPointer = -1;
    private float mapDownX, mapDownY, mapLastX, mapLastY;
    private long mapDownTime;
    private boolean mapDragged;
    private boolean mapPinching;
    private long mapLastTapTime;
    private float mapLastTapX, mapLastTapY;
    private final Runnable mapSingleTapFire = new Runnable() {
        @Override
        public void run() {
            int w = getWidth(), h = getHeight();
            if (w > 0 && h > 0 && mapScreen)
                nativeMapTap(mapLastTapX / w, mapLastTapY / h, false);
            mapLastTapTime = 0L;
        }
    };

    // Button Layout Editor state (Options -> Controller Setup -> Edit Button)
    private boolean editingButtons;
    private boolean editorVehicleTab;
    private Control editorSelectedControl;
    private boolean editorSelectedStick;
    private boolean editorDragging;
    private int editorPointer = -1;
    private float editorDragOffsetX, editorDragOffsetY;
    private final RectF[] editorBarRects = new RectF[7];

    private int leftTrigger = TRIGGER_RELEASED, rightTrigger = TRIGGER_RELEASED;

    // Pulse states & visual flashes
    private boolean weaponPulseActive;
    private boolean skipPulseActive;
    private boolean pausePulseActive;
    private long weaponFlashUntil;
    private float weaponFlashX, weaponFlashY;

    // Game state flags reported from osw_linux.cpp (COMMAND_USER + 1)
    private boolean inVehicle;
    private boolean frontend;
    private boolean mapScreen;
    private boolean conversation;
    private boolean inGame;
    private boolean inCutscene;
    private boolean canScope;
    private boolean nearVehicle;

    private final Runnable weaponPulseRelease = new Runnable() {
        @Override
        public void run() {
            weaponPulseActive = false;
            setAxis(AXIS_TRIGGER_RIGHT, TRIGGER_RELEASED);
            invalidate();
        }
    };

    private final Runnable fistStatsTrigger = new Runnable() {
        @Override
        public void run() {
            fistStatsTimerArmed = false;
            if (fistPointer != -1 && inGame && !frontend && !inCutscene) {
                fistStatsHeld = true;
                nativePadButton(PAD_LEFT_SHOULDER, true);
                invalidate();
            }
        }
    };

    private final Runnable crouchPulseRelease = new Runnable() {
        @Override
        public void run() {
            crouchPulseActive = false;
            nativePadButton(PAD_LEFT_STICK, false);
            invalidate();
        }
    };

    private final Runnable skipPulseRelease = new Runnable() {
        @Override
        public void run() {
            skipPulseActive = false;
            SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_SPACE);
            invalidate();
        }
    };

    private final Runnable pausePulseRelease = new Runnable() {
        @Override
        public void run() {
            pausePulseActive = false;
            SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_ESCAPE);
        }
    };

    private final Runnable lookBehindTrigger = new Runnable() {
        @Override
        public void run() {
            lookBehindTimerArmed = false;
            if (lookPointer != -1 && inGame && !frontend && !inCutscene) {
                lookBehindHeld = true;
                nativePadButton(PAD_RIGHT_STICK, true);
                invalidate();
            }
        }
    };

    private final Runnable menuEnterPulseRelease = new Runnable() {
        @Override
        public void run() {
            menuEnterPulseActive = false;
            SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_ENTER);
        }
    };

    private final Runnable menuSidePulseRelease = new Runnable() {
        @Override
        public void run() {
            menuSidePulseActive = false;
            if (menuSideKey != 0)
                SDLActivity.onNativeKeyUp(menuSideKey);
            menuSideKey = 0;
        }
    };

    private final Runnable flashClear = new Runnable() {
        @Override
        public void run() {
            invalidate();
        }
    };

    public TouchControlsView(Context context, float scale, float opacity, float lookSensitivity,
                             boolean invertLookX, boolean invertLookY) {
        super(context);
        this.scale = scale;
        this.opacity = opacity;
        this.lookSensitivity = lookSensitivity;
        this.invertLookX = invertLookX;
        this.invertLookY = invertLookY;

        setClickable(true);
        setFocusable(false);

        for (int i = 0; i < editorBarRects.length; i++)
            editorBarRects[i] = new RectF();

        selectPaint.setStyle(Paint.Style.STROKE);
        selectPaint.setColor(0xFFFFD54F);
        selectPaint.setPathEffect(new DashPathEffect(new float[]{12f, 8f}, 0f));

        mapScaleDetector = new ScaleGestureDetector(context,
                new ScaleGestureDetector.SimpleOnScaleGestureListener() {
                    @Override
                    public boolean onScaleBegin(ScaleGestureDetector detector) {
                        mapPinching = true;
                        removeCallbacks(mapSingleTapFire);
                        return true;
                    }

                    @Override
                    public boolean onScale(ScaleGestureDetector detector) {
                        int w = getWidth(), h = getHeight();
                        if (w > 0 && h > 0 && mapScreen) {
                            float factor = detector.getScaleFactor();
                            if (factor > 0.5f && factor < 2.0f) {
                                nativeMapZoom(factor,
                                        detector.getFocusX() / w,
                                        detector.getFocusY() / h);
                            }
                        }
                        return true;
                    }

                    @Override
                    public void onScaleEnd(ScaleGestureDetector detector) {
                        mapPinching = false;
                    }
                });

        Bitmap iconRun = loadIcon(R.drawable.btn_run);
        Bitmap iconScope = loadIcon(R.drawable.btn_scope);
        Bitmap iconShoot = loadIcon(R.drawable.btn_shoot);
        Bitmap iconEnterCar = loadIcon(R.drawable.btn_enter_car);
        Bitmap iconJump = loadIcon(R.drawable.btn_jump);
        Bitmap iconGas = loadIcon(R.drawable.btn_gas);
        Bitmap iconBrake = loadIcon(R.drawable.btn_brake);
        Bitmap iconExitCar = loadIcon(R.drawable.btn_exit_car);
        Bitmap iconHorn = loadIcon(R.drawable.btn_horn);
        Bitmap iconRight = loadIcon(R.drawable.btn_right);
        Bitmap iconLeft = loadIcon(R.drawable.btn_left);
        Bitmap iconHandbrake = loadIcon(R.drawable.btn_handbrake);
        Bitmap iconCam = loadIcon(R.drawable.btn_cam);

        // ---- ON-FOOT BUTTONS (generic joypad mapping verified from ControllerConfig.cpp) ----
        Control shoot = add("foot_shoot", "SHOOT", PAD_B, -1, 0.835f, 0.720f, 0.088f, GLYPH_NONE, false, iconShoot);
        shoot.showOnFoot = true;

        Control run = add("foot_run", "RUN", PAD_A, -1, 0.925f, 0.560f, 0.068f, GLYPH_NONE, false, iconRun);
        run.showOnFoot = true;

        Control scope = add("foot_scope", "SCOPE", PAD_RIGHT_SHOULDER, -1, 0.730f, 0.620f, 0.065f, GLYPH_NONE, false, iconScope);
        scope.showOnFoot = true;
        scope.toggleAim = true;
        scope.requiresScope = true;

        Control enterCar = add("foot_enter", "ENTER", PAD_Y, -1, 0.735f, 0.840f, 0.064f, GLYPH_NONE, false, iconEnterCar);
        enterCar.showOnFoot = true;
        enterCar.requiresNearVehicle = true;

        Control jump = add("foot_jump", "JUMP", PAD_X, -1, 0.925f, 0.805f, 0.058f, GLYPH_NONE, false, iconJump);
        jump.showOnFoot = true;

        // ---- IN-VEHICLE BUTTONS ----
        Control gas = add("car_gas", "GAS", PAD_A, -1, 0.885f, 0.770f, 0.086f, GLYPH_NONE, false, iconGas);
        gas.showInVehicle = true;

        Control brake = add("car_brake", "BRAKE", PAD_X, -1, 0.735f, 0.825f, 0.072f, GLYPH_NONE, false, iconBrake);
        brake.showInVehicle = true;

        Control exitCar = add("car_exit", "EXIT", PAD_Y, -1, 0.895f, 0.505f, 0.064f, GLYPH_NONE, false, iconExitCar);
        exitCar.showInVehicle = true;

        Control handbrake = add("car_handbrake", "HBRAKE", PAD_RIGHT_SHOULDER, -1, 0.600f, 0.825f, 0.064f, GLYPH_NONE, false, iconHandbrake);
        handbrake.showInVehicle = true;

        Control horn = add("car_horn", "HORN", PAD_LEFT_STICK, -1, 0.745f, 0.575f, 0.056f, GLYPH_NONE, false, iconHorn);
        horn.showInVehicle = true;

        Control steerLeft = add("car_left", "LEFT", -1, -1, 0.095f, 0.590f, 0.076f, GLYPH_NONE, false, iconLeft);
        steerLeft.showInVehicle = true;
        steerLeft.steerDir = STEER_LEFT;

        Control steerRight = add("car_right", "RIGHT", -1, -1, 0.245f, 0.590f, 0.076f, GLYPH_NONE, false, iconRight);
        steerRight.showInVehicle = true;
        steerRight.steerDir = STEER_RIGHT;

        boolean isSampMode = getContext().getSharedPreferences(LauncherSettings.PREFS, android.content.Context.MODE_PRIVATE)
                .getBoolean(LauncherSettings.KEY_SAMP_MODE, false);
        // ---- SHARED GAMEPLAY CONTROLS (camera icon + cheats) ----
        Control cam = add("shared_cam", "CAM", PAD_BACK, -1, isSampMode ? 0.625f : 0.445f, 0.082f, 0.052f, GLYPH_NONE, false, iconCam);
        cam.showOnFoot = true;
        cam.showInVehicle = true;

        Control cheats = add("shared_cheats", "CHEATS", -1, -1, 0.565f, 0.082f, 0.030f, GLYPH_NONE, true, null);
        cheats.showOnFoot = !isSampMode;
        cheats.showInVehicle = !isSampMode;
        cheats.opensCheats = true;
        cheats.pillWidthScale = 1.75f;

        // ---- CONVERSATION PILLS ----
        Control convNo = add("conv_no", "NO", PAD_DPAD_LEFT, -1, 0.425f, 0.720f, 0.038f, GLYPH_NONE, true, null);
        convNo.onlyConversation = true;
        convNo.editable = false;
        convNo.pillWidthScale = 1.65f;

        Control convYes = add("conv_yes", "YES", PAD_DPAD_RIGHT, -1, 0.565f, 0.720f, 0.038f, GLYPH_NONE, true, null);
        convYes.onlyConversation = true;
        convYes.editable = false;
        convYes.pillWidthScale = 1.65f;

        // ---- CUTSCENE SKIP PILL ----
        Control skip = add("cutscene_skip", "SKIP", -1, -1, 0.895f, 0.865f, 0.042f, GLYPH_NONE, true, null);
        skip.onlyCutscene = true;
        skip.skipsCutscene = true;
        skip.editable = false;
        skip.pillWidthScale = 1.85f;

        // ---- MAP SCREEN BACK PILL ----
        Control mapBack = add("map_back", "BACK", -1, -1, 0.095f, 0.900f, 0.036f, GLYPH_NONE, true, null);
        mapBack.onlyMap = true;
        mapBack.pausesGame = true;
        mapBack.editable = false;
        mapBack.pillWidthScale = 1.75f;

        labelPaint.setTextAlign(Paint.Align.CENTER);
        labelPaint.setTypeface(Typeface.create(Typeface.DEFAULT, Typeface.BOLD));

        loadCustomLayout();
    }

    private Bitmap loadIcon(int resId) {
        try {
            return BitmapFactory.decodeResource(getResources(), resId);
        } catch (Throwable ignored) {
            return null;
        }
    }

    private Control add(String key, String label, int padButton, int triggerAxis,
                        float nx, float ny, float nr, int glyph, boolean pill, Bitmap icon) {
        Control c = new Control(key, label, padButton, triggerAxis, nx, ny, nr, glyph, pill, icon);
        controls.add(c);
        return c;
    }

    // ---- layout persistence & editor -------------------------------------

    private void loadCustomLayout() {
        SharedPreferences sp = getContext().getSharedPreferences(LAYOUT_PREFS, Context.MODE_PRIVATE);
        stickNx = sp.getFloat("stick_nx", DEFAULT_STICK_NX);
        stickNy = sp.getFloat("stick_ny", DEFAULT_STICK_NY);
        stickSizeMult = clamp(sp.getFloat("stick_sz", 1.0f), MIN_SIZE_MULT, MAX_SIZE_MULT);
        for (Control c : controls) {
            if (!c.editable)
                continue;
            c.nx = sp.getFloat(c.key + "_nx", c.defNx);
            c.ny = sp.getFloat(c.key + "_ny", c.defNy);
            c.sizeMult = clamp(sp.getFloat(c.key + "_sz", 1.0f), MIN_SIZE_MULT, MAX_SIZE_MULT);
        }
        boolean samp = getContext().getSharedPreferences(LauncherSettings.PREFS, Context.MODE_PRIVATE)
                .getBoolean(LauncherSettings.KEY_SAMP_MODE, false);
        if (samp) {
            for (Control c : controls) {
                if ("shared_cam".equals(c.key) && c.ny < 0.16f && c.nx > 0.36f && c.nx < 0.59f) {
                    c.nx = 0.625f;
                    c.ny = 0.082f;
                }
            }
        }
    }

    private void saveCustomLayout() {
        SharedPreferences.Editor ed = getContext()
                .getSharedPreferences(LAYOUT_PREFS, Context.MODE_PRIVATE).edit();
        ed.putFloat("stick_nx", stickNx);
        ed.putFloat("stick_ny", stickNy);
        ed.putFloat("stick_sz", stickSizeMult);
        for (Control c : controls) {
            if (!c.editable)
                continue;
            ed.putFloat(c.key + "_nx", c.nx);
            ed.putFloat(c.key + "_ny", c.ny);
            ed.putFloat(c.key + "_sz", c.sizeMult);
        }
        ed.apply();
    }

    private void resetCustomLayout() {
        stickNx = DEFAULT_STICK_NX;
        stickNy = DEFAULT_STICK_NY;
        stickSizeMult = 1.0f;
        for (Control c : controls) {
            if (!c.editable)
                continue;
            c.nx = c.defNx;
            c.ny = c.defNy;
            c.sizeMult = 1.0f;
        }
        layoutAll(getWidth(), getHeight());
        invalidate();
    }

    public void openButtonEditor() {
        releaseAll();
        editingButtons = true;
        editorVehicleTab = inVehicle;
        editorSelectedControl = null;
        editorSelectedStick = !editorVehicleTab;
        layoutEditorBar(getWidth(), getHeight());
        layoutAll(getWidth(), getHeight());
        invalidate();
    }

    private void closeButtonEditor(boolean save) {
        if (save)
            saveCustomLayout();
        else
            loadCustomLayout();
        editingButtons = false;
        editorDragging = false;
        editorPointer = -1;
        editorSelectedControl = null;
        editorSelectedStick = false;
        layoutAll(getWidth(), getHeight());
        invalidate();
    }

    private void layoutEditorBar(int w, int h) {
        if (w <= 0 || h <= 0)
            return;
        float barTop = h * 0.03f;
        float barH = Math.max(44f, h * 0.085f);
        float gap = w * 0.012f;
        float[] widths = {0.145f, 0.155f, 0.075f, 0.075f, 0.115f, 0.115f};
        float totalW = 0f;
        for (float f : widths)
            totalW += w * f;
        totalW += gap * (widths.length - 1);
        float x = (w - totalW) * 0.5f;
        int[] actions = {ED_FOOT, ED_CAR, ED_MINUS, ED_PLUS, ED_RESET, ED_SAVE};
        for (int i = 0; i < actions.length; i++) {
            float bw = w * widths[i];
            editorBarRects[actions[i]].set(x, barTop, x + bw, barTop + barH);
            x += bw + gap;
        }
    }

    private void adjustSelectedSize(float delta) {
        if (editorSelectedStick) {
            stickSizeMult = clamp(stickSizeMult + delta, MIN_SIZE_MULT, MAX_SIZE_MULT);
        } else if (editorSelectedControl != null) {
            editorSelectedControl.sizeMult = clamp(
                    editorSelectedControl.sizeMult + delta, MIN_SIZE_MULT, MAX_SIZE_MULT);
        }
        layoutAll(getWidth(), getHeight());
        invalidate();
    }

    private static float clamp(float v, float lo, float hi) {
        return Math.max(lo, Math.min(hi, v));
    }

    // ---- cheats ----------------------------------------------------------

    private static final String[] CHEAT_GROUPS = {
            "Vehicles", "Weapons & health", "Money, stats & wanted",
            "Player", "World & weather", "People & cars",
    };

    private static final String[][] CHEATS = {
            {"Rhino tank", "TIMETOKICKASS", "0"},
            {"Hotring Racer", "OLDSPEEDDEMON", "0"},
            {"Bloodring Banger", "NOTFORPUBLICROADS", "0"},
            {"Rancher", "JUSTTRYANDSTOPME", "0"},
            {"Hearse", "WHERESTHEFUNERAL", "0"},
            {"Lovefist limo", "CELEBRITYSTATUS", "0"},
            {"Trashmaster", "TRUEGRIME", "0"},
            {"Golf cart", "18HOLES", "0"},
            {"Hydra", "JUMPJET", "0"},
            {"Vortex", "IWANTTOHOVER", "0"},
            {"Hunter", "OHDUDE", "0"},
            {"Quad", "FOURWHEELFUN", "0"},
            {"Tanker", "HITTHEROADJACK", "0"},
            {"Dozer", "ITSALLBULL", "0"},
            {"Stunt plane", "FLYINGTOSTUNT", "0"},
            {"Monster truck", "MONSTERMASH", "0"},
            {"Weapons set 1", "THUGSARMOURY", "1"},
            {"Weapons set 2", "PROFESSIONALSKIT", "1"},
            {"Weapons set 3", "NUTTERSTOYS", "1"},
            {"Suicide", "GOODBYECRUELWORLD", "1"},
            {"Bulletproof CJ", "NOONECANHURTME", "1"},
            {"Super punch", "STINGLIKEABEE", "1"},
            {"Adrenaline", "TAKEACHILLPILL", "1"},
            {"Infinite ammo", "FULLCLIP", "1"},
            {"Money, health & armour", "INEEDSOMEHELP", "2"},
            {"Raise wanted level", "TURNUPTHEHEAT", "2"},
            {"Lower wanted level", "TURNDOWNTHEHEAT", "2"},
            {"Make CJ fat", "WHOATEALLTHEPIES", "2"},
            {"Max muscle", "BUFFMEUP", "2"},
            {"Min muscle & fat", "LEANANDMEAN", "2"},
            {"No wanted level", "IDOASIPLEASE", "2"},
            {"Six-star wanted level", "BRINGITON", "2"},
            {"No hunger", "IAMNEVERHUNGRY", "2"},
            {"Max respect", "WORSHIPME", "2"},
            {"Max sex appeal", "HELLOLADIES", "2"},
            {"Max stamina", "ICANGOALLNIGHT", "2"},
            {"Max weapon skills", "PROFESSIONALKILLER", "2"},
            {"Max vehicle skills", "NATURALTALENT", "2"},
            {"Mega jump", "CJPHONEHOME", "3"},
            {"High jump", "KANGAROO", "3"},
            {"Infinite lung capacity", "MANFROMATLANTIS", "3"},
            {"Parachute", "LETSGOBASEJUMPING", "3"},
            {"Jetpack", "ROCKETMAN", "3"},
            {"Drive-by anywhere", "IWANNADRIVEBY", "3"},
            {"Sunny weather", "PLEASANTLYWARM", "4"},
            {"Extra sunny weather", "TOODAMNHOT", "4"},
            {"Cloudy weather", "DULLDULLDAY", "4"},
            {"Rainy weather", "STAYINANDWATCHTV", "4"},
            {"Foggy weather", "CANTSEEWHEREIMGOING", "4"},
            {"Fast weather cycle", "TIMEJUSTFLIESBY", "4"},
            {"Fast time", "SPEEDITUP", "4"},
            {"Slow time", "SLOWITDOWN", "4"},
            {"Chaos mode", "ROUGHNEIGHBOURHOOD", "4"},
            {"Everyone attacks you", "STOPPICKINGONME", "4"},
            {"Everyone armed", "SURROUNDEDBYNUTTERS", "4"},
            {"Green lights everywhere", "DONTTRYANDSTOPME", "4"},
            {"Always midnight", "NIGHTPROWLER", "4"},
            {"Dusk", "DONTBRINGONTHENIGHT", "4"},
            {"Storm", "SCOTTISHSUMMER", "4"},
            {"Sandstorm", "SANDINMYEARS", "4"},
            {"Riot", "STATEOFEMERGENCY", "4"},
            {"Funhouse peds", "CRAZYTOWN", "4"},
            {"Empty streets", "GHOSTTOWN", "4"},
            {"Cars explode", "ALLCARSGOBOOM", "5"},
            {"Invisible cars", "WHEELSONLYPLEASE", "5"},
            {"Perfect handling", "STICKLIKEGLUE", "5"},
            {"Aggressive drivers", "ALLDRIVERSARECRIMINALS", "5"},
            {"Pink cars", "PINKISTHENEWCOOL", "5"},
            {"Black cars", "SOLONGASITSBLACK", "5"},
            {"Flying boats", "FLYINGFISH", "5"},
            {"Elvis everywhere", "BLUESUEDESHOES", "5"},
            {"Clown peds", "ATTACKOFTHEVILLAGEPEOPLE", "5"},
            {"Beach party", "LIFESABEACH", "5"},
            {"Gang members everywhere", "ONLYHOMIESALLOWED", "5"},
            {"Rival gangs everywhere", "BETTERSTAYINDOORS", "5"},
            {"Ninja peds", "NINJATOWN", "5"},
            {"Love conquers all", "LOVECONQUERSALL", "5"},
            {"Cheap cars", "EVERYONEISPOOR", "5"},
            {"Fast cars", "EVERYONEISRICH", "5"},
            {"Flying cars", "CHITTYCHITTYBANGBANG", "5"},
            {"Cars die on touch", "TOUCHMYCARYOUDIE", "5"},
            {"Nitro", "SPEEDFREAK", "5"},
            {"Bouncy cars", "BUBBLECARS", "5"},
            {"Countryside invasion", "HICKSVILLE", "5"},
            {"Recruit anyone (pistol)", "WANNABEINMYGANG", "5"},
            {"Recruit anyone (AK47)", "NOONECANSTOPUS", "5"},
            {"Recruit anyone (rockets)", "ROCKETMAYHEM", "5"},
    };

    private static int cheatCount(int group) {
        int count = 0;
        for (String[] cheat : CHEATS) {
            if (Integer.parseInt(cheat[2]) == group)
                count++;
        }
        return count;
    }

    private void showCheats() {
        String[] labels = new String[CHEAT_GROUPS.length];
        for (int i = 0; i < CHEAT_GROUPS.length; i++)
            labels[i] = CHEAT_GROUPS[i] + " (" + cheatCount(i) + ")";
        new AlertDialog.Builder(getContext())
                .setTitle("Cheats")
                .setItems(labels, new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface dialog, int which) {
                        showCheatGroup(which);
                    }
                })
                .setNeutralButton("Type a code", new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface dialog, int which) {
                        showCheatCodeEntry();
                    }
                })
                .setNegativeButton("Close", null)
                .show();
    }

    private void showCheatGroup(final int group) {
        final List<String[]> items = new ArrayList<String[]>();
        final List<String> labels = new ArrayList<String>();
        for (String[] cheat : CHEATS) {
            if (Integer.parseInt(cheat[2]) == group) {
                items.add(cheat);
                labels.add(cheat[0] + "  \u2014  " + cheat[1]);
            }
        }
        new AlertDialog.Builder(getContext())
                .setTitle(CHEAT_GROUPS[group])
                .setItems(labels.toArray(new String[labels.size()]),
                        new DialogInterface.OnClickListener() {
                            @Override
                            public void onClick(DialogInterface dialog, int which) {
                                nativeCheat(items.get(which)[1]);
                            }
                        })
                .setNeutralButton("Back", new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface dialog, int which) {
                        showCheats();
                    }
                })
                .setNegativeButton("Close", null)
                .show();
    }

    private void showCheatCodeEntry() {
        final EditText input = new EditText(getContext());
        input.setSingleLine(true);
        input.setHint("INEEDSOMEHELP");
        input.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_CHARACTERS);
        new AlertDialog.Builder(getContext())
                .setTitle("Cheat code")
                .setMessage("Type a PC San Andreas cheat code, for example INEEDSOMEHELP. "
                        + "The game types it for you and shows its usual message.")
                .setView(input)
                .setPositiveButton("Enter", new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface dialog, int which) {
                        nativeCheat(input.getText().toString());
                    }
                })
                .setNegativeButton("Cancel", null)
                .show();
    }

    private static native void nativePadAxis(int axis, int value);

    private static native void nativePadButton(int button, boolean down);

    private static native void nativeCheat(String code);

    private static native void nativeRadarTap(float x, float y);

    private static native void nativeMapPan(float dx, float dy);

    private static native void nativeMapZoom(float factor, float cx, float cy);

    private static native void nativeMapTap(float nx, float ny, boolean isDoubleTap);

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        super.onSizeChanged(w, h, oldw, oldh);
        layoutAll(w, h);
        layoutEditorBar(w, h);
    }

    private void layoutAll(int w, int h) {
        if (w <= 0 || h <= 0)
            return;
        float unit = Math.min(w, h);

        stickRadius = unit * 0.138f * scale * stickSizeMult;
        stickHomeX = w * stickNx;
        stickHomeY = h * stickNy;
        if (stickPointer == -1) {
            stickX = stickHomeX;
            stickY = stickHomeY;
            knobX = stickX;
            knobY = stickY;
        }

        for (Control c : controls) {
            c.x = w * c.nx;
            c.y = h * c.ny;
            c.r = unit * c.nr * scale * c.sizeMult;
        }
    }

    @Override
    protected void onDetachedFromWindow() {
        releaseAll();
        super.onDetachedFromWindow();
    }

    @Override
    protected void onWindowVisibilityChanged(int visibility) {
        if (visibility != VISIBLE)
            releaseAll();
        super.onWindowVisibilityChanged(visibility);
    }

    // ---- drawing ---------------------------------------------------------

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);

        if (editingButtons) {
            drawEditor(canvas);
            return;
        }

        // On the map screen draw only the clean BACK button
        if (mapScreen) {
            int baseAlpha = (int) (Math.max(0.55f, Math.min(1f, opacity)) * 255f);
            for (Control c : controls) {
                if (c.onlyMap)
                    drawStyledButton(canvas, c, baseAlpha);
            }
            return;
        }

        // Hide everything on title screen, loading screens, and non-map menus
        if (!inGame || frontend)
            return;

        int baseAlpha = (int) (Math.max(0f, Math.min(1f, opacity)) * 255f);
        long now = SystemClock.uptimeMillis();

        // Analog joystick: visible on foot only (completely invisible in vehicles & cutscenes)
        if (!inVehicle && !inCutscene) {
            drawStick(canvas, stickX, stickY, stickRadius, knobX, knobY,
                    stickPointer != -1, now < crouchFlashUntil, baseAlpha);
        }

        // Visible buttons
        for (Control c : controls) {
            if (!c.visible(inGame, inVehicle, frontend, mapScreen, inCutscene,
                    conversation, canScope, nearVehicle))
                continue;
            if (c.icon != null)
                drawIconButton(canvas, c, baseAlpha);
            else
                drawStyledButton(canvas, c, baseAlpha);
        }

        // Subtle visual feedback ring on weapon/fist icon tap or stats hold
        if ((now < weaponFlashUntil || fistStatsHeld) && !inVehicle && !inCutscene) {
            float t = fistStatsHeld ? 1.0f : (weaponFlashUntil - now) / (float) FLASH_MS;
            float ringR = Math.min(getWidth(), getHeight()) * (0.068f + (1f - t) * 0.025f);
            border.setStyle(Paint.Style.STROKE);
            border.setStrokeWidth(Math.max(2f, ringR * 0.065f));
            border.setColor(Color.argb((int) (210f * t), 240, 244, 248));
            canvas.drawCircle(weaponFlashX, weaponFlashY, ringR, border);
            if (!fistStatsHeld)
                postInvalidateOnAnimation();
        }

        if (lookBehindHeld && !inCutscene) {
            float w = getWidth(), h = getHeight();
            labelPaint.setTextAlign(Paint.Align.CENTER);
            labelPaint.setTextSize(Math.max(20f, h * 0.026f));
            labelPaint.setColor(Color.argb(210, 240, 244, 248));
            canvas.drawText("LOOKING BEHIND", w * 0.50f, h * 0.165f, labelPaint);
        }

        if (now < crouchFlashUntil)
            postInvalidateOnAnimation();
    }

    private void drawEditor(Canvas canvas) {
        int w = getWidth(), h = getHeight();
        canvas.drawColor(Color.argb(135, 10, 12, 16));

        // Draw editable buttons for active tab
        if (!editorVehicleTab) {
            drawStick(canvas, stickHomeX, stickHomeY, stickRadius, stickHomeX, stickHomeY,
                    editorSelectedStick, false, 235);
            if (editorSelectedStick) {
                selectPaint.setStrokeWidth(Math.max(3f, stickRadius * 0.04f));
                canvas.drawCircle(stickHomeX, stickHomeY, stickRadius * 1.08f, selectPaint);
            }
        }

        for (Control c : controls) {
            if (!c.editableInTab(editorVehicleTab))
                continue;
            if (c.icon != null)
                drawIconButton(canvas, c, 235);
            else
                drawStyledButton(canvas, c, 235);

            if (c == editorSelectedControl) {
                selectPaint.setStrokeWidth(Math.max(3f, c.r * 0.055f));
                if (c.pill) {
                    float hw = c.r * c.pillWidthScale + 6f;
                    pillRect.set(c.x - hw, c.y - c.r - 6f, c.x + hw, c.y + c.r + 6f);
                    canvas.drawRoundRect(pillRect, c.r + 6f, c.r + 6f, selectPaint);
                } else {
                    canvas.drawCircle(c.x, c.y, c.r * 1.09f, selectPaint);
                }
            }
        }

        // Top toolbar
        String[] labels = {"", "ON FOOT", "IN VEHICLE", "-", "+", "RESET", "SAVE"};
        for (int i = 1; i < labels.length; i++) {
            RectF r = editorBarRects[i];
            boolean selected = (i == ED_FOOT && !editorVehicleTab) || (i == ED_CAR && editorVehicleTab);
            fill.setStyle(Paint.Style.FILL);
            if (i == ED_SAVE)
                fill.setColor(Color.argb(225, 62, 138, 78));
            else if (i == ED_RESET)
                fill.setColor(Color.argb(215, 138, 68, 68));
            else if (selected)
                fill.setColor(Color.argb(235, 118, 128, 140));
            else
                fill.setColor(Color.argb(200, 46, 52, 60));
            float rad = r.height() * 0.5f;
            canvas.drawRoundRect(r, rad, rad, fill);

            border.setStyle(Paint.Style.STROKE);
            border.setStrokeWidth(2.5f);
            border.setColor(selected ? 0xFFFFD54F : Color.argb(200, 225, 232, 238));
            canvas.drawRoundRect(r, rad, rad, border);

            labelPaint.setTextAlign(Paint.Align.CENTER);
            labelPaint.setTextSize(Math.max(18f, r.height() * 0.36f));
            labelPaint.setColor(0xFFF8FAFC);
            Paint.FontMetrics fm = labelPaint.getFontMetrics();
            canvas.drawText(labels[i], r.centerX(), r.centerY() - (fm.ascent + fm.descent) * 0.5f, labelPaint);
        }

        // Hint / live size readout below toolbar
        String info;
        if (editorSelectedStick) {
            info = "ANALOG  " + Math.round(stickSizeMult * 100f) + "%  —  Drag to move, tap - / + to resize";
        } else if (editorSelectedControl != null) {
            info = editorSelectedControl.label + "  " + Math.round(editorSelectedControl.sizeMult * 100f)
                    + "%  —  Drag to move, tap - / + to resize";
        } else {
            info = "Tap & drag any button to move, then tap - / + to resize";
        }
        labelPaint.setTextAlign(Paint.Align.CENTER);
        labelPaint.setTextSize(Math.max(16f, h * 0.025f));
        labelPaint.setColor(0xFFEFF3F6);
        canvas.drawText(info, w * 0.5f, editorBarRects[ED_FOOT].bottom + h * 0.042f, labelPaint);
    }

    private void drawIconButton(Canvas canvas, Control c, int baseAlpha) {
        boolean active = !editingButtons && (c.pressed || (c.toggleAim && aimToggled));
        float drawR = (!editingButtons && c.pressed) ? c.r * 0.91f : c.r;
        int alpha = active
                ? Math.min(255, (int) (baseAlpha * 1.45f) + 60)
                : Math.min(255, (int) (baseAlpha * 1.18f));
        iconPaint.setAlpha(alpha);
        iconRect.set(c.x - drawR, c.y - drawR, c.x + drawR, c.y + drawR);
        canvas.drawBitmap(c.icon, null, iconRect, iconPaint);
        iconPaint.setAlpha(255);

        if (active) {
            border.setStyle(Paint.Style.STROKE);
            border.setStrokeWidth(Math.max(3f, drawR * (c.toggleAim && aimToggled ? 0.085f : 0.065f)));
            border.setColor(Color.argb(c.toggleAim && aimToggled ? 255 : 230, 255, 255, 255));
            canvas.drawCircle(c.x, c.y, drawR * 1.04f, border);
        }
    }

    private void drawStick(Canvas canvas, float cx, float cy, float radius,
                           float kx, float ky, boolean active, boolean crouchFlash, int baseAlpha) {
        int a = active
                ? Math.min(255, (int) (baseAlpha * 1.25f) + 25)
                : Math.min(255, Math.max(105, (int) (baseAlpha * 1.05f)));

        // Outer slate-grey tactical disc
        fill.setStyle(Paint.Style.FILL);
        fill.setColor(Color.argb((int) (a * 0.72f), 82, 88, 96));
        canvas.drawCircle(cx, cy, radius, fill);

        // Outer crisp white bevel rim
        border.setStyle(Paint.Style.STROKE);
        border.setStrokeWidth(Math.max(crouchFlash ? 4f : 2.2f, radius * (crouchFlash ? 0.060f : 0.028f)));
        border.setColor(Color.argb(crouchFlash ? 255 : (int) (a * 0.95f), 240, 244, 248));
        canvas.drawCircle(cx, cy, radius, border);

        // Inner concentric technical ring
        float innerR = radius * 0.90f;
        border.setStrokeWidth(Math.max(1.2f, radius * 0.012f));
        border.setColor(Color.argb((int) (a * 0.65f), 215, 222, 228));
        canvas.drawCircle(cx, cy, innerR, border);

        // Segmented outer arc brackets (N/E/S/W technical styling like pict 2)
        border.setStrokeWidth(Math.max(2f, radius * 0.026f));
        border.setColor(Color.argb((int) (a * 0.45f), 195, 202, 210));
        pillRect.set(cx - innerR * 0.98f, cy - innerR * 0.98f, cx + innerR * 0.98f, cy + innerR * 0.98f);
        canvas.drawArc(pillRect, -18f, 36f, false, border);
        canvas.drawArc(pillRect, 72f, 36f, false, border);
        canvas.drawArc(pillRect, 162f, 36f, false, border);
        canvas.drawArc(pillRect, 252f, 36f, false, border);

        // Fine radial dial sub-ticks + 8 major compass ticks
        for (int i = 0; i < 48; i++) {
            double ang = i * (Math.PI * 2.0 / 48.0);
            float cos = (float) Math.cos(ang);
            float sin = (float) Math.sin(ang);
            boolean major = (i % 12 == 0);
            boolean mid = (i % 6 == 0);
            float tIn = major ? radius * 0.80f : (mid ? radius * 0.84f : radius * 0.865f);
            float tOut = radius * 0.91f;
            border.setStrokeWidth(major ? Math.max(1.8f, radius * 0.018f)
                    : (mid ? Math.max(1.2f, radius * 0.012f) : Math.max(0.8f, radius * 0.008f)));
            border.setColor(Color.argb((int) (a * (major ? 0.78f : (mid ? 0.55f : 0.30f))), 230, 236, 242));
            canvas.drawLine(cx + cos * tIn, cy + sin * tIn, cx + cos * tOut, cy + sin * tOut, border);
        }

        // 4 crisp white directional triangle arrows (N, E, S, W)
        float arrowDist = radius * 0.70f;
        float arrowH = radius * 0.085f;
        float arrowW = radius * 0.095f;
        fill.setStyle(Paint.Style.FILL);
        fill.setColor(Color.argb((int) (a * 0.96f), 255, 255, 255));
        glyphPaint.setStyle(Paint.Style.STROKE);
        glyphPaint.setStrokeJoin(Paint.Join.ROUND);
        glyphPaint.setStrokeCap(Paint.Cap.ROUND);
        glyphPaint.setStrokeWidth(Math.max(1.5f, radius * 0.022f));
        glyphPaint.setColor(Color.argb((int) (a * 0.96f), 255, 255, 255));

        // Up
        glyphPath.reset();
        glyphPath.moveTo(cx, cy - arrowDist - arrowH * 0.5f);
        glyphPath.lineTo(cx - arrowW, cy - arrowDist + arrowH * 0.55f);
        glyphPath.lineTo(cx + arrowW, cy - arrowDist + arrowH * 0.55f);
        glyphPath.close();
        canvas.drawPath(glyphPath, fill);
        canvas.drawPath(glyphPath, glyphPaint);
        // Down
        glyphPath.reset();
        glyphPath.moveTo(cx, cy + arrowDist + arrowH * 0.5f);
        glyphPath.lineTo(cx - arrowW, cy + arrowDist - arrowH * 0.55f);
        glyphPath.lineTo(cx + arrowW, cy + arrowDist - arrowH * 0.55f);
        glyphPath.close();
        canvas.drawPath(glyphPath, fill);
        canvas.drawPath(glyphPath, glyphPaint);
        // Left
        glyphPath.reset();
        glyphPath.moveTo(cx - arrowDist - arrowH * 0.5f, cy);
        glyphPath.lineTo(cx - arrowDist + arrowH * 0.55f, cy - arrowW);
        glyphPath.lineTo(cx - arrowDist + arrowH * 0.55f, cy + arrowW);
        glyphPath.close();
        canvas.drawPath(glyphPath, fill);
        canvas.drawPath(glyphPath, glyphPaint);
        // Right
        glyphPath.reset();
        glyphPath.moveTo(cx + arrowDist + arrowH * 0.5f, cy);
        glyphPath.lineTo(cx + arrowDist - arrowH * 0.55f, cy - arrowW);
        glyphPath.lineTo(cx + arrowDist - arrowH * 0.55f, cy + arrowW);
        glyphPath.close();
        canvas.drawPath(glyphPath, fill);
        canvas.drawPath(glyphPath, glyphPaint);

        // Moving thumb knob: bold white outer ring + concentric grey rings + dark center dot
        float knobR = radius * (active ? 0.44f : 0.42f);
        fill.setColor(Color.argb(Math.min(255, (int) (a * (active ? 1.0f : 0.96f))), 255, 255, 255));
        canvas.drawCircle(kx, ky, knobR, fill);

        // Inner dark divider ring
        border.setStrokeWidth(Math.max(1.5f, knobR * 0.045f));
        border.setColor(Color.argb((int) (a * 0.85f), 96, 104, 112));
        canvas.drawCircle(kx, ky, knobR * 0.72f, border);

        // Two subtle grey concentric rings inside the white thumb cap
        border.setStrokeWidth(Math.max(1.1f, knobR * 0.025f));
        border.setColor(Color.argb((int) (a * 0.52f), 130, 138, 146));
        canvas.drawCircle(kx, ky, knobR * 0.58f, border);
        border.setColor(Color.argb((int) (a * 0.36f), 150, 158, 166));
        canvas.drawCircle(kx, ky, knobR * 0.43f, border);

        // Crisp dark slate center dot
        fill.setColor(Color.argb(Math.min(255, (int) (a * 0.95f)), 88, 94, 102));
        canvas.drawCircle(kx, ky, knobR * 0.16f, fill);
    }

    private void drawStyledButton(Canvas canvas, Control c, int baseAlpha) {
        int a = c.pressed
                ? Math.min(255, (int) (baseAlpha * 1.35f) + 55)
                : Math.min(255, Math.max(95, (int) (baseAlpha * 1.08f)));

        boolean isYes = c.onlyConversation && c.padButton == PAD_DPAD_RIGHT;
        boolean isNo = c.onlyConversation && c.padButton == PAD_DPAD_LEFT;

        int fillR = isYes ? 54 : (isNo ? 110 : (c.pressed ? 118 : 74));
        int fillG = isYes ? 110 : (isNo ? 58 : (c.pressed ? 126 : 80));
        int fillB = isYes ? 62 : (isNo ? 58 : (c.pressed ? 136 : 88));

        fill.setStyle(Paint.Style.FILL);
        fill.setColor(Color.argb((int) (a * (c.pressed ? 0.86f : 0.64f)), fillR, fillG, fillB));
        drawShape(canvas, c, fill);

        border.setStyle(Paint.Style.STROKE);
        border.setStrokeWidth(Math.max(2f, c.r * (c.pill ? 0.085f : 0.065f)));
        border.setColor(Color.argb((int) (a * (c.pressed ? 1.0f : 0.84f)), 230, 235, 240));
        drawShape(canvas, c, border);

        if (!c.pill) {
            border.setStrokeWidth(Math.max(1f, c.r * 0.025f));
            border.setColor(Color.argb((int) (a * 0.42f), 220, 226, 232));
            canvas.drawCircle(c.x, c.y, c.r * 0.84f, border);
        }

        if (c.glyph != GLYPH_NONE)
            drawGlyph(canvas, c, a);
        else
            drawLabel(canvas, c, c.label, a);
    }

    private void drawShape(Canvas canvas, Control c, Paint paint) {
        if (c.pill) {
            float halfW = c.r * c.pillWidthScale;
            pillRect.set(c.x - halfW, c.y - c.r, c.x + halfW, c.y + c.r);
            canvas.drawRoundRect(pillRect, c.r, c.r, paint);
        } else {
            canvas.drawCircle(c.x, c.y, c.r, paint);
        }
    }

    private void drawGlyph(Canvas canvas, Control c, int a) {
        glyphPaint.setStyle(Paint.Style.STROKE);
        glyphPaint.setStrokeCap(Paint.Cap.ROUND);
        glyphPaint.setStrokeJoin(Paint.Join.ROUND);
        glyphPaint.setColor(Color.argb(a, 248, 250, 252));

        float s = c.r * 0.48f;
        if (c.glyph == GLYPH_JUMP) {
            glyphPaint.setStrokeWidth(Math.max(3f, c.r * 0.13f));
            glyphPath.reset();
            glyphPath.moveTo(c.x - s * 0.85f, c.y + s * 0.25f);
            glyphPath.lineTo(c.x, c.y - s * 0.65f);
            glyphPath.lineTo(c.x + s * 0.85f, c.y + s * 0.25f);
            canvas.drawPath(glyphPath, glyphPaint);
            glyphPath.reset();
            glyphPath.moveTo(c.x - s * 0.55f, c.y + s * 0.72f);
            glyphPath.lineTo(c.x + s * 0.55f, c.y + s * 0.72f);
            canvas.drawPath(glyphPath, glyphPaint);
        }
    }

    private void drawLabel(Canvas canvas, Control c, String label, int a) {
        float maxWidth = c.pill ? c.r * c.pillWidthScale * 1.75f : c.r * 1.50f;
        float textSize = Math.min(c.r * 0.92f, maxWidth / (0.60f * Math.max(1, label.length())));
        textSize = Math.max(c.r * 0.40f, textSize);
        labelPaint.setTextSize(textSize);
        labelPaint.setColor(Color.argb(a, 248, 250, 252));
        Paint.FontMetrics f = labelPaint.getFontMetrics();
        canvas.drawText(label, c.x, c.y - (f.ascent + f.descent) * 0.5f, labelPaint);
    }

    // ---- game state ------------------------------------------------------

    public void setGameState(boolean vehicle, boolean menu, boolean map, boolean talk,
                             boolean playing, boolean cutscene, boolean weaponCanScope,
                             boolean isNearVehicle) {
        boolean changed = false;
        if (playing != inGame) {
            if (!playing)
                releaseAll();
            inGame = playing;
            changed = true;
        }
        if (cutscene != inCutscene) {
            releaseAll();
            inCutscene = cutscene;
            changed = true;
        }
        if (vehicle != inVehicle) {
            resetAimToggle();
            releaseHeldInputs();
            inVehicle = vehicle;
            changed = true;
        }
        if (menu != frontend) {
            if (menu)
                resetAimToggle();
            releaseHeldInputs();
            releaseMenuTouch();
            menuHasLastTap = false;
            frontend = menu;
            changed = true;
        }
        if (map != mapScreen) {
            removeCallbacks(mapSingleTapFire);
            mapPointer = -1;
            mapPinching = false;
            mapLastTapTime = 0L;
            mapScreen = map;
            changed = true;
        }
        if (weaponCanScope != canScope) {
            if (!weaponCanScope)
                resetAimToggle();
            canScope = weaponCanScope;
            changed = true;
        }
        if (isNearVehicle != nearVehicle) {
            if (!isNearVehicle) {
                for (Control c : controls) {
                    if (c.requiresNearVehicle && (c.pressed || c.pointerId != -1)) {
                        release(c);
                        c.pointerId = -1;
                    }
                }
            }
            nearVehicle = isNearVehicle;
            changed = true;
        }
        if (talk != conversation) {
            if (!talk) {
                for (Control c : controls) {
                    if (c.onlyConversation && (c.pressed || c.pointerId != -1)) {
                        release(c);
                        c.pointerId = -1;
                    }
                }
            }
            conversation = talk;
            changed = true;
        }
        if (changed)
            invalidate();
    }

    // ---- touch -----------------------------------------------------------

    @Override
    public boolean onTouchEvent(MotionEvent event) {
        if (editingButtons) {
            handleEditorTouch(event);
            return true;
        }

        if (mapScreen) {
            handleMapTouch(event);
            return true;
        }

        if (frontend) {
            handleMenuTouch(event);
            return true;
        }

        if (!inGame)
            return true;

        switch (event.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                releaseHeldInputs();
                pointerDown(event, event.getActionIndex());
                break;
            case MotionEvent.ACTION_POINTER_DOWN:
                pointerDown(event, event.getActionIndex());
                break;
            case MotionEvent.ACTION_MOVE:
                pointerMove(event);
                releaseLostPointers(event);
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
                pointerUp(event, event.getActionIndex());
                break;
            case MotionEvent.ACTION_CANCEL:
            case MotionEvent.ACTION_OUTSIDE:
                releaseHeldInputs();
                break;
            default:
                break;
        }
        invalidate();
        return true;
    }

    private void handleEditorTouch(MotionEvent event) {
        int w = Math.max(1, getWidth());
        int h = Math.max(1, getHeight());
        int action = event.getActionMasked();
        int idx = event.getActionIndex();

        switch (action) {
            case MotionEvent.ACTION_DOWN: {
                float x = event.getX(idx);
                float y = event.getY(idx);

                // 1) Check top toolbar buttons
                for (int i = 1; i < editorBarRects.length; i++) {
                    if (editorBarRects[i].contains(x, y)) {
                        if (i == ED_FOOT) {
                            editorVehicleTab = false;
                            editorSelectedControl = null;
                            editorSelectedStick = true;
                        } else if (i == ED_CAR) {
                            editorVehicleTab = true;
                            editorSelectedStick = false;
                            editorSelectedControl = null;
                        } else if (i == ED_MINUS) {
                            adjustSelectedSize(-SIZE_STEP);
                        } else if (i == ED_PLUS) {
                            adjustSelectedSize(SIZE_STEP);
                        } else if (i == ED_RESET) {
                            resetCustomLayout();
                        } else if (i == ED_SAVE) {
                            closeButtonEditor(true);
                        }
                        invalidate();
                        return;
                    }
                }

                // 2) Hit-test editable buttons (nearest first)
                Control hit = null;
                float best = Float.MAX_VALUE;
                for (Control c : controls) {
                    if (!c.editableInTab(editorVehicleTab))
                        continue;
                    float dist = hitDistance(c, x, y);
                    if (dist <= 1.20f && dist < best) {
                        hit = c;
                        best = dist;
                    }
                }
                if (hit != null) {
                    editorSelectedControl = hit;
                    editorSelectedStick = false;
                    editorDragging = true;
                    editorPointer = event.getPointerId(idx);
                    editorDragOffsetX = hit.x - x;
                    editorDragOffsetY = hit.y - y;
                    invalidate();
                    return;
                }

                // 3) Hit-test analog stick on ON FOOT tab
                if (!editorVehicleTab && Math.hypot(x - stickHomeX, y - stickHomeY) <= stickRadius * 1.15f) {
                    editorSelectedStick = true;
                    editorSelectedControl = null;
                    editorDragging = true;
                    editorPointer = event.getPointerId(idx);
                    editorDragOffsetX = stickHomeX - x;
                    editorDragOffsetY = stickHomeY - y;
                    invalidate();
                }
                break;
            }
            case MotionEvent.ACTION_MOVE: {
                if (editorDragging && editorPointer != -1) {
                    int pIdx = event.findPointerIndex(editorPointer);
                    if (pIdx != -1) {
                        float minY = editorBarRects[ED_FOOT].bottom + h * 0.04f;
                        float nx = clamp((event.getX(pIdx) + editorDragOffsetX) / w, 0.05f, 0.95f);
                        float ny = clamp((event.getY(pIdx) + editorDragOffsetY) / h, minY / h, 0.95f);
                        if (editorSelectedStick) {
                            stickNx = nx;
                            stickNy = ny;
                        } else if (editorSelectedControl != null) {
                            editorSelectedControl.nx = nx;
                            editorSelectedControl.ny = ny;
                        }
                        layoutAll(w, h);
                        invalidate();
                    }
                }
                break;
            }
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL:
                editorDragging = false;
                editorPointer = -1;
                break;
            default:
                break;
        }
    }

    private void handleMapTouch(MotionEvent event) {
        int w = Math.max(1, getWidth());
        int h = Math.max(1, getHeight());
        int action = event.getActionMasked();
        int idx = event.getActionIndex();

        // Check BACK button first on ACTION_DOWN
        if (action == MotionEvent.ACTION_DOWN) {
            float x = event.getX(idx);
            float y = event.getY(idx);
            for (Control c : controls) {
                if (c.onlyMap && hitDistance(c, x, y) <= 1.25f) {
                    c.pressed = true;
                    c.pointerId = event.getPointerId(idx);
                    invalidate();
                    triggerPause();
                    return;
                }
            }
        }
        if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP
                || action == MotionEvent.ACTION_CANCEL) {
            int id = event.getPointerId(idx);
            for (Control c : controls) {
                if (c.onlyMap && c.pointerId == id) {
                    c.pressed = false;
                    c.pointerId = -1;
                    invalidate();
                    return;
                }
            }
        }

        // Feed pinch-zoom detector
        mapScaleDetector.onTouchEvent(event);

        switch (action) {
            case MotionEvent.ACTION_DOWN:
                mapPointer = event.getPointerId(idx);
                mapDownX = mapLastX = event.getX(idx);
                mapDownY = mapLastY = event.getY(idx);
                mapDownTime = event.getEventTime();
                mapDragged = false;
                break;
            case MotionEvent.ACTION_POINTER_DOWN:
                // Second finger touched -> zooming mode, cancel any pending tap
                mapDragged = true;
                removeCallbacks(mapSingleTapFire);
                break;
            case MotionEvent.ACTION_MOVE:
                if (!mapPinching && event.getPointerCount() == 1 && mapPointer != -1) {
                    int pIdx = event.findPointerIndex(mapPointer);
                    if (pIdx != -1) {
                        float x = event.getX(pIdx);
                        float y = event.getY(pIdx);
                        float dx = x - mapLastX;
                        float dy = y - mapLastY;
                        mapLastX = x;
                        mapLastY = y;
                        if (!mapDragged && Math.hypot(x - mapDownX, y - mapDownY) > tapSlop())
                            mapDragged = true;
                        if (mapDragged)
                            nativeMapPan(dx / w, dy / h);
                    }
                }
                break;
            case MotionEvent.ACTION_UP:
                if (event.getPointerId(idx) == mapPointer) {
                    float upX = event.getX(idx);
                    float upY = event.getY(idx);
                    long dur = event.getEventTime() - mapDownTime;
                    if (!mapDragged && !mapPinching && dur < 380L) {
                        long now = event.getEventTime();
                        if (mapLastTapTime != 0L && now - mapLastTapTime <= DOUBLE_TAP_MS
                                && Math.hypot(upX - mapLastTapX, upY - mapLastTapY) <= Math.min(w, h) * 0.085f) {
                            // Double-tap near marker removes it
                            removeCallbacks(mapSingleTapFire);
                            mapLastTapTime = 0L;
                            nativeMapTap(upX / w, upY / h, true);
                        } else {
                            // Wait briefly for possible double-tap; otherwise place waypoint
                            mapLastTapTime = now;
                            mapLastTapX = upX;
                            mapLastTapY = upY;
                            removeCallbacks(mapSingleTapFire);
                            postDelayed(mapSingleTapFire, 230L);
                        }
                    }
                    mapPointer = -1;
                    mapDragged = false;
                }
                break;
            case MotionEvent.ACTION_CANCEL:
                removeCallbacks(mapSingleTapFire);
                mapPointer = -1;
                mapDragged = false;
                mapPinching = false;
                break;
            default:
                break;
        }
    }

    private void triggerMenuEnter() {
        removeCallbacks(menuEnterPulseRelease);
        menuEnterPulseActive = true;
        SDLActivity.onNativeKeyDown(KeyEvent.KEYCODE_ENTER);
        postDelayed(menuEnterPulseRelease, PULSE_MS);
    }

    private void triggerMenuSideKey(int keycode) {
        if (menuSidePulseActive) {
            removeCallbacks(menuSidePulseRelease);
            if (menuSideKey != 0)
                SDLActivity.onNativeKeyUp(menuSideKey);
        }
        menuSideKey = keycode;
        menuSidePulseActive = true;
        SDLActivity.onNativeKeyDown(keycode);
        postDelayed(menuSidePulseRelease, 70L);
    }

    private void handleMenuTouch(MotionEvent event) {
        int action = event.getActionMasked();
        int idx = event.getActionIndex();
        int w = Math.max(1, getWidth());
        int h = Math.max(1, getHeight());
        switch (action) {
            case MotionEvent.ACTION_DOWN:
                menuPointer = event.getPointerId(idx);
                menuDownX = menuLastX = event.getX(idx);
                menuDownY = menuLastY = event.getY(idx);
                menuDownTime = event.getEventTime();
                menuDragged = false;
                menuSwipeAccX = 0f;
                SDLActivity.onNativeMouse(0, MotionEvent.ACTION_MOVE, menuLastX, menuLastY, false);
                break;
            case MotionEvent.ACTION_MOVE: {
                int pIdx = event.findPointerIndex(menuPointer);
                if (pIdx != -1) {
                    float x = event.getX(pIdx);
                    float y = event.getY(pIdx);
                    float dx = x - menuLastX;
                    menuLastX = x;
                    menuLastY = y;
                    float totalDx = x - menuDownX;
                    float totalDy = y - menuDownY;
                    if (!menuDragged && Math.hypot(totalDx, totalDy) > tapSlop())
                        menuDragged = true;

                    if (menuDragged && Math.abs(totalDx) > Math.abs(totalDy) * 1.6f) {
                        menuSwipeAccX += dx;
                        float step = w * 0.065f;
                        if (menuSwipeAccX >= step) {
                            menuSwipeAccX -= step;
                            triggerMenuSideKey(KeyEvent.KEYCODE_DPAD_RIGHT);
                        } else if (menuSwipeAccX <= -step) {
                            menuSwipeAccX += step;
                            triggerMenuSideKey(KeyEvent.KEYCODE_DPAD_LEFT);
                        }
                    } else {
                        SDLActivity.onNativeMouse(0, MotionEvent.ACTION_MOVE, x, y, false);
                    }
                }
                break;
            }
            case MotionEvent.ACTION_UP:
                if (event.getPointerId(idx) == menuPointer) {
                    float upX = event.getX(idx);
                    float upY = event.getY(idx);
                    long dur = event.getEventTime() - menuDownTime;
                    if (!menuDragged && dur < 500L) {
                        SDLActivity.onNativeMouse(0, MotionEvent.ACTION_MOVE, upX, upY, false);
                        float rowTolerance = h * 0.055f;
                        if (menuHasLastTap && Math.abs(upY - menuLastTapY) <= rowTolerance) {
                            menuHasLastTap = false;
                            triggerMenuEnter();
                        } else {
                            menuHasLastTap = true;
                            menuLastTapY = upY;
                        }
                    }
                    menuPointer = -1;
                    menuDragged = false;
                    menuSwipeAccX = 0f;
                }
                break;
            case MotionEvent.ACTION_CANCEL:
            case MotionEvent.ACTION_OUTSIDE:
                releaseMenuTouch();
                break;
            default:
                break;
        }
    }

    private void releaseMenuTouch() {
        menuPointer = -1;
        menuDragged = false;
        menuSwipeAccX = 0f;
        if (menuEnterPulseActive) {
            removeCallbacks(menuEnterPulseRelease);
            menuEnterPulseActive = false;
            SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_ENTER);
        }
        if (menuSidePulseActive) {
            removeCallbacks(menuSidePulseRelease);
            menuSidePulseActive = false;
            if (menuSideKey != 0)
                SDLActivity.onNativeKeyUp(menuSideKey);
            menuSideKey = 0;
        }
    }

    private boolean isWeaponIconTap(float x, float y) {
        int w = getWidth(), h = getHeight();
        if (w <= 0 || h <= 0 || inVehicle || inCutscene)
            return false;
        return x >= w * WEAPON_TAP_LEFT && x <= w * WEAPON_TAP_RIGHT
                && y >= h * WEAPON_TAP_TOP && y <= h * WEAPON_TAP_BOTTOM;
    }

    private boolean isRadarTap(float x, float y) {
        int w = getWidth(), h = getHeight();
        if (w <= 0 || h <= 0 || inCutscene)
            return false;
        float nx = (x / w - RADAR_CX) / RADAR_RX;
        float ny = (y / h - RADAR_CY) / RADAR_RY;
        return (nx * nx + ny * ny) <= 1.0f;
    }

    private void triggerWeaponCycle(float x, float y) {
        removeCallbacks(weaponPulseRelease);
        weaponPulseActive = true;
        weaponFlashX = x;
        weaponFlashY = y;
        weaponFlashUntil = SystemClock.uptimeMillis() + FLASH_MS;
        setAxis(AXIS_TRIGGER_RIGHT, TRIGGER_PRESSED);
        postDelayed(weaponPulseRelease, PULSE_MS);
        postDelayed(flashClear, FLASH_MS + 20L);
    }

    private void triggerCrouchToggle() {
        removeCallbacks(crouchPulseRelease);
        crouchPulseActive = true;
        crouchFlashUntil = SystemClock.uptimeMillis() + FLASH_MS;
        nativePadButton(PAD_LEFT_STICK, true);
        postDelayed(crouchPulseRelease, PULSE_MS);
        postDelayed(flashClear, FLASH_MS + 20L);
    }

    private void triggerSkipCutscene() {
        removeCallbacks(skipPulseRelease);
        skipPulseActive = true;
        SDLActivity.onNativeKeyDown(KeyEvent.KEYCODE_SPACE);
        postDelayed(skipPulseRelease, PULSE_MS);
    }

    private void triggerPause() {
        removeCallbacks(pausePulseRelease);
        pausePulseActive = true;
        SDLActivity.onNativeKeyDown(KeyEvent.KEYCODE_ESCAPE);
        postDelayed(pausePulseRelease, 100L);
    }

    private void releaseFist() {
        if (fistStatsTimerArmed) {
            fistStatsTimerArmed = false;
            removeCallbacks(fistStatsTrigger);
            triggerWeaponCycle(fistDownX, fistDownY);
        } else if (fistStatsHeld) {
            fistStatsHeld = false;
            nativePadButton(PAD_LEFT_SHOULDER, false);
        }
        fistPointer = -1;
    }

    private void pointerDown(MotionEvent event, int index) {
        int id = event.getPointerId(index);
        float x = event.getX(index);
        float y = event.getY(index);

        // 1) Visible buttons (nearest hit first)
        Control hit = null;
        float best = Float.MAX_VALUE;
        for (Control c : controls) {
            if (!c.visible(inGame, inVehicle, frontend, mapScreen, inCutscene,
                    conversation, canScope, nearVehicle))
                continue;
            float distance = hitDistance(c, x, y);
            if (distance <= 1.15f && distance < best) {
                hit = c;
                best = distance;
            }
        }
        if (hit != null) {
            if (hit.toggleAim) {
                aimToggled = !aimToggled;
                nativePadButton(PAD_RIGHT_SHOULDER, aimToggled);
                hit.pressed = true;
                hit.pointerId = id;
                return;
            }
            if (hit.skipsCutscene) {
                hit.pressed = true;
                hit.pointerId = id;
                triggerSkipCutscene();
                return;
            }
            if (hit.pausesGame) {
                hit.pressed = true;
                hit.pointerId = id;
                triggerPause();
                return;
            }
            if (hit.pointerId == -1 && press(hit))
                hit.pointerId = id;
            return;
        }

        if (inCutscene)
            return;

        // 2) Exact elliptical minimap tap opens Pause menu
        if (isRadarTap(x, y)) {
            triggerPause();
            return;
        }

        // 3) Weapon/fist icon: quick tap cycles weapon, hold (>= 300ms) shows stats
        if (isWeaponIconTap(x, y) && fistPointer == -1) {
            fistPointer = id;
            fistDownX = x;
            fistDownY = y;
            weaponFlashX = x;
            weaponFlashY = y;
            fistStatsTimerArmed = true;
            removeCallbacks(fistStatsTrigger);
            postDelayed(fistStatsTrigger, STATS_HOLD_MS);
            return;
        }

        // 4) Left side: analog stick ONLY when on foot
        if (!inVehicle && x < getWidth() * 0.45f) {
            if (stickPointer == -1) {
                stickPointer = id;
                stickDownX = x;
                stickDownY = y;
                stickDownTime = event.getEventTime();
                stickX = Math.max(stickRadius * 0.7f,
                        Math.min(x, getWidth() * 0.45f - stickRadius * 0.3f));
                stickY = Math.max(stickRadius * 0.7f,
                        Math.min(y, getHeight() * (RADAR_CY - RADAR_RY) - stickRadius * 0.35f));
                stickOriginX = stickX;
                stickOriginY = stickY;
                knobX = stickX;
                knobY = stickY;
            }
            return;
        }

        // 5) Right side: drag-to-look camera, OR hold still for 1.5s to look behind
        if (x >= getWidth() * 0.45f && lookPointer == -1) {
            lookPointer = id;
            lookDownX = x;
            lookDownY = y;
            beginLook(x, y);
            lookBehindTimerArmed = true;
            removeCallbacks(lookBehindTrigger);
            postDelayed(lookBehindTrigger, LOOK_BEHIND_HOLD_MS);
        }
    }

    private float tapSlop() {
        return Math.min(getWidth(), getHeight()) * 0.035f;
    }

    private static float hitDistance(Control c, float x, float y) {
        float dx = x - c.x;
        float dy = y - c.y;
        if (c.pill) {
            float halfW = c.r * c.pillWidthScale;
            return Math.max(Math.abs(dx) / halfW, Math.abs(dy) / c.r);
        }
        return (float) Math.hypot(dx, dy) / c.r;
    }

    private void pointerMove(MotionEvent event) {
        for (int i = 0; i < event.getPointerCount(); i++) {
            int id = event.getPointerId(i);
            float x = event.getX(i);
            float y = event.getY(i);
            if (id == stickPointer) {
                updateStick(x, y);
            } else if (id == lookPointer) {
                if (lookBehindTimerArmed && Math.hypot(x - lookDownX, y - lookDownY) > tapSlop()) {
                    lookBehindTimerArmed = false;
                    removeCallbacks(lookBehindTrigger);
                }
                if (!lookBehindHeld)
                    updateLook(x, y);
            }
        }
    }

    private void pointerUp(MotionEvent event, int index) {
        int id = event.getPointerId(index);
        for (Control c : controls) {
            if (c.pointerId == id) {
                if (c.toggleAim || c.skipsCutscene || c.pausesGame)
                    c.pressed = false;
                else
                    release(c);
                c.pointerId = -1;
            }
        }
        if (id == fistPointer)
            releaseFist();
        if (id == stickPointer) {
            float upX = event.getX(index);
            float upY = event.getY(index);
            long dur = event.getEventTime() - stickDownTime;
            boolean wasQuickTap = dur < 240L
                    && Math.hypot(upX - stickDownX, upY - stickDownY) <= tapSlop() * 1.3f;
            releaseStick();
            if (!inVehicle && !inCutscene && wasQuickTap) {
                long now = event.getEventTime();
                if (now - lastStickTapTime <= DOUBLE_TAP_MS) {
                    lastStickTapTime = 0L;
                    triggerCrouchToggle();
                } else {
                    lastStickTapTime = now;
                }
            }
        }
        if (id == lookPointer)
            releaseLook();
    }

    private void releaseLostPointers(MotionEvent event) {
        for (Control c : controls) {
            if (c.pointerId != -1 && event.findPointerIndex(c.pointerId) == -1) {
                if (c.toggleAim || c.skipsCutscene || c.pausesGame)
                    c.pressed = false;
                else
                    release(c);
                c.pointerId = -1;
            }
        }
        if (fistPointer != -1 && event.findPointerIndex(fistPointer) == -1) {
            fistStatsTimerArmed = false;
            removeCallbacks(fistStatsTrigger);
            if (fistStatsHeld) {
                fistStatsHeld = false;
                nativePadButton(PAD_LEFT_SHOULDER, false);
            }
            fistPointer = -1;
        }
        if (stickPointer != -1 && event.findPointerIndex(stickPointer) == -1)
            releaseStick();
        if (lookPointer != -1 && event.findPointerIndex(lookPointer) == -1)
            releaseLook();
    }

    private void applySteerButtons() {
        if (stickPointer != -1)
            return;
        if (steerLeftHeld && !steerRightHeld)
            setAxis(AXIS_LEFT_X, -32767);
        else if (steerRightHeld && !steerLeftHeld)
            setAxis(AXIS_LEFT_X, 32767);
        else
            setAxis(AXIS_LEFT_X, 0);
    }

    private void releaseStick() {
        stickPointer = -1;
        stickX = stickHomeX;
        stickY = stickHomeY;
        knobX = stickX;
        knobY = stickY;
        applySteerButtons();
        setAxis(AXIS_LEFT_Y, 0);
    }

    private void releaseLook() {
        if (lookBehindTimerArmed) {
            lookBehindTimerArmed = false;
            removeCallbacks(lookBehindTrigger);
        }
        if (lookBehindHeld) {
            lookBehindHeld = false;
            nativePadButton(PAD_RIGHT_STICK, false);
        }
        if (lookPointer == -1 && lookAccX == 0f && lookAccY == 0f)
            return;
        lookPointer = -1;
        lookTicking = false;
        removeCallbacks(this);
        if (lookAccX != 0f || lookAccY != 0f)
            sendLookMouse(lookAccX, lookAccY);
        lookAccX = lookAccY = 0f;
        setAxis(AXIS_RIGHT_X, 0);
        setAxis(AXIS_RIGHT_Y, 0);
    }

    private boolean press(Control c) {
        c.pressed = true;
        if (c.opensCheats) {
            showCheats();
        } else if (c.steerDir != STEER_NONE) {
            if (c.steerDir == STEER_LEFT)
                steerLeftHeld = true;
            else
                steerRightHeld = true;
            applySteerButtons();
        } else if (c.triggerAxis != -1) {
            setAxis(c.triggerAxis, TRIGGER_PRESSED);
        } else if (c.padButton != -1) {
            nativePadButton(c.padButton, true);
        }
        return true;
    }

    private void release(Control c) {
        if (!c.pressed)
            return;
        if (c.opensCheats || c.toggleAim || c.skipsCutscene || c.pausesGame) {
            c.pressed = false;
            return;
        }
        if (c.steerDir != STEER_NONE) {
            if (c.steerDir == STEER_LEFT)
                steerLeftHeld = false;
            else
                steerRightHeld = false;
            applySteerButtons();
        } else if (c.triggerAxis != -1) {
            setAxis(c.triggerAxis, TRIGGER_RELEASED);
        } else if (c.padButton != -1) {
            nativePadButton(c.padButton, false);
        }
        c.pressed = false;
    }

    private void updateStick(float x, float y) {
        float dx = (x - stickOriginX) / stickRadius;
        float dy = (y - stickOriginY) / stickRadius;
        float length = (float) Math.hypot(dx, dy);

        float shownX = dx, shownY = dy;
        if (length > 1f) {
            shownX /= length;
            shownY /= length;
            length = 1f;
        }
        knobX = stickX + shownX * stickRadius * 0.58f;
        knobY = stickY + shownY * stickRadius * 0.58f;

        if (length < STICK_DEAD) {
            applySteerButtons();
            setAxis(AXIS_LEFT_Y, 0);
            return;
        }
        setAxis(AXIS_LEFT_X, (int) (shownX * 32767f));
        setAxis(AXIS_LEFT_Y, (int) (shownY * 32767f));
    }

    private void updateLook(float x, float y) {
        float dx = x - lookLastX;
        float dy = y - lookLastY;
        lookLastX = x;
        lookLastY = y;
        if (invertLookX)
            dx = -dx;
        if (invertLookY)
            dy = -dy;
        lookAccX += dx;
        lookAccY += dy;
    }

    private void beginLook(float x, float y) {
        lookLastX = x;
        lookLastY = y;
        lookAccX = lookAccY = 0f;
        mouseRemX = mouseRemY = 0f;
        if (!lookTicking) {
            lookTicking = true;
            postOnAnimation(this);
        }
    }

    @Override
    public void run() {
        if (lookPointer == -1) {
            lookTicking = false;
            return;
        }
        if (!lookBehindHeld) {
            sendLookMouse(lookAccX, lookAccY);
            lookAccX = lookAccY = 0f;
        }
        postOnAnimation(this);
    }

    private void sendLookMouse(float dx, float dy) {
        dy = -dy;
        dx *= lookSensitivity;
        dy *= lookSensitivity;
        dx += mouseRemX;
        dy += mouseRemY;
        int ix = (int) dx;
        int iy = (int) dy;
        mouseRemX = dx - ix;
        mouseRemY = dy - iy;
        if (ix != 0 || iy != 0)
            SDLActivity.onNativeMouse(0, 2 /* ACTION_MOVE */, ix, iy, true);
    }

    private void setAxis(int axis, int value) {
        if (axis == AXIS_LEFT_X) {
            if (leftAxisX == value)
                return;
            leftAxisX = value;
        } else if (axis == AXIS_LEFT_Y) {
            if (leftAxisY == value)
                return;
            leftAxisY = value;
        } else if (axis == AXIS_RIGHT_X) {
            if (rightAxisX == value)
                return;
            rightAxisX = value;
        } else if (axis == AXIS_RIGHT_Y) {
            if (rightAxisY == value)
                return;
            rightAxisY = value;
        } else if (axis == AXIS_TRIGGER_LEFT) {
            if (leftTrigger == value)
                return;
            leftTrigger = value;
        } else if (axis == AXIS_TRIGGER_RIGHT) {
            if (rightTrigger == value)
                return;
            rightTrigger = value;
        }
        nativePadAxis(axis, value);
    }

    private void resetAimToggle() {
        if (aimToggled) {
            aimToggled = false;
            nativePadButton(PAD_RIGHT_SHOULDER, false);
        }
    }

    private void releaseHeldInputs() {
        for (Control c : controls) {
            if (c.pointerId != -1 || (c.pressed && !c.toggleAim)) {
                release(c);
                c.pointerId = -1;
            }
        }
        if (fistStatsTimerArmed) {
            fistStatsTimerArmed = false;
            removeCallbacks(fistStatsTrigger);
        }
        if (fistStatsHeld) {
            fistStatsHeld = false;
            nativePadButton(PAD_LEFT_SHOULDER, false);
        }
        fistPointer = -1;
        steerLeftHeld = false;
        steerRightHeld = false;
        releaseStick();
        releaseLook();
        setAxis(AXIS_LEFT_X, 0);
        setAxis(AXIS_LEFT_Y, 0);
        setAxis(AXIS_TRIGGER_LEFT, TRIGGER_RELEASED);
        if (!weaponPulseActive)
            setAxis(AXIS_TRIGGER_RIGHT, TRIGGER_RELEASED);
    }

    public void releaseAll() {
        resetAimToggle();
        releaseHeldInputs();
        releaseMenuTouch();
        removeCallbacks(mapSingleTapFire);
        mapPointer = -1;
        mapPinching = false;
        if (weaponPulseActive) {
            removeCallbacks(weaponPulseRelease);
            weaponPulseActive = false;
            setAxis(AXIS_TRIGGER_RIGHT, TRIGGER_RELEASED);
        }
        if (crouchPulseActive) {
            removeCallbacks(crouchPulseRelease);
            crouchPulseActive = false;
            nativePadButton(PAD_LEFT_STICK, false);
        }
        if (skipPulseActive) {
            removeCallbacks(skipPulseRelease);
            skipPulseActive = false;
            SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_SPACE);
        }
        if (pausePulseActive) {
            removeCallbacks(pausePulseRelease);
            pausePulseActive = false;
            SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_ESCAPE);
        }
        invalidate();
    }
}
