package mu.alma.gtasa.port;

import android.app.AlertDialog;
import android.content.Context;
import android.content.DialogInterface;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.os.SystemClock;
import android.text.InputType;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.widget.EditText;

import org.libsdl.app.SDLActivity;

import java.util.ArrayList;
import java.util.List;

/**
 * Custom mobile touch controls for ShY-PC (GTA:SA PC Matching Android port).
 *
 * Verified against ControllerConfig.cpp's generic joypad branch (else branch)
 * and window_sdl2.cpp's controllerButtons[] table:
 *
 *   SDL PAD_B              (1) -> buttons[0] -> JOYBUTTON_ONE   : Fire / Punch
 *   SDL PAD_A              (0) -> buttons[1] -> JOYBUTTON_TWO   : Sprint / Gas
 *   SDL PAD_X              (2) -> buttons[2] -> JOYBUTTON_THREE : Jump / Brake & Reverse
 *   SDL PAD_Y              (3) -> buttons[3] -> JOYBUTTON_FOUR  : Enter / Exit Vehicle
 *   SDL PAD_LEFT_SHOULDER  (9) -> buttons[6] -> JOYBUTTON_SEVEN : Phone / Alt Fire
 *   SDL PAD_RIGHT_SHOULDER(10) -> buttons[7] -> JOYBUTTON_EIGHT : Lock Target (toggle) / Handbrake
 *   SDL PAD_BACK           (4) -> buttons[8] -> JOYBUTTON_NINE  : Change Camera
 *   SDL PAD_LEFT_STICK     (7) -> buttons[9] -> JOYBUTTON_TEN   : Crouch (double-tap stick) / Horn
 *   SDL PAD_RIGHT_STICK    (8) -> buttons[10]-> JOYBUTTON_ELEVEN: Look Behind (2s hold on right screen)
 *   AXIS_TRIGGER_RIGHT     (5) -> buttons[5] -> JOYBUTTON_SIX   : Cycle Weapon (tap fist/weapon icon)
 *   AXIS_LEFT_X / Y      (0,1) -> left stick / vehicle steer left & right
 */
public class TouchControlsView extends View implements Runnable {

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

    // Top-right tap zone covering GTA:SA PC's HUD weapon/fist icon (dma.h).
    private static final float WEAPON_TAP_LEFT = 0.745f;
    private static final float WEAPON_TAP_RIGHT = 0.905f;
    private static final float WEAPON_TAP_TOP = 0.015f;
    private static final float WEAPON_TAP_BOTTOM = 0.225f;

    // Bottom-left tap zone covering GTA:SA PC's HUD minimap/radar (Radar.h):
    // RADAR_LEFT=40, RADAR_TOP_FROM_BOTTOM=104, RADAR_WIDTH=94, RADAR_HEIGHT=76 on 640x448.
    // Tapping the minimap pauses the game (replaces the old PAUSE button).
    private static final float RADAR_TAP_LEFT = 0.020f;
    private static final float RADAR_TAP_RIGHT = 0.245f;
    private static final float RADAR_TAP_TOP = 0.715f;
    private static final float RADAR_TAP_BOTTOM = 0.985f;

    private static final long PULSE_MS = 90L;
    private static final long FLASH_MS = 220L;
    private static final long DOUBLE_TAP_MS = 340L;
    private static final long LOOK_BEHIND_HOLD_MS = 2000L;

    private static final class Control {
        final String label;
        final int padButton;
        final int triggerAxis;
        final float nx, ny, nr;
        final int glyph;
        final boolean pill;
        final Bitmap icon;

        int steerDir = STEER_NONE;
        boolean showInVehicle = false;
        boolean showOnFoot = false;
        boolean onlyConversation = false;
        boolean onlyCutscene = false;
        boolean toggleAim = false;
        boolean requiresScope = false;
        boolean requiresNearVehicle = false;
        boolean skipsCutscene = false;
        boolean opensCheats = false;
        float pillWidthScale = 1.65f;

        float x, y, r;
        int pointerId = -1;
        boolean pressed;

        Control(String label, int padButton, int triggerAxis,
                float nx, float ny, float nr, int glyph, boolean pill, Bitmap icon) {
            this.label = label;
            this.padButton = padButton;
            this.triggerAxis = triggerAxis;
            this.nx = nx;
            this.ny = ny;
            this.nr = nr;
            this.glyph = glyph;
            this.pill = pill;
            this.icon = icon;
        }

        boolean visible(boolean inGame, boolean inVehicle, boolean frontend,
                        boolean inCutscene, boolean conversation,
                        boolean canScope, boolean nearVehicle) {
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
    }

    private final float scale;
    private final float opacity;
    private final float lookSensitivity;
    private final boolean invertLookX;
    private final boolean invertLookY;

    private final List<Control> controls = new ArrayList<Control>();
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint border = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint labelPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint glyphPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint iconPaint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
    private final Path glyphPath = new Path();
    private final RectF pillRect = new RectF();
    private final RectF iconRect = new RectF();

    // Floating left analog stick (on foot only; completely hidden & disabled in vehicles)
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

    // Camera drag + 2-second stationary hold on right side for Look Behind
    private float lookLastX, lookLastY, lookDownX, lookDownY, lookAccX, lookAccY;
    private float mouseRemX, mouseRemY;
    private int lookPointer = -1;
    private int rightAxisX, rightAxisY;
    private boolean lookTicking;
    private boolean lookBehindTimerArmed;
    private boolean lookBehindHeld;

    // Direct touch navigation for pause/main menus (move cursor on touch, ENTER on 2nd tap on same item,
    // LEFT/RIGHT on horizontal swipe for sliders/toggles).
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

    /** Drawn subtly at bottom-left during gameplay so screenshots confirm this build. */
    private static final String BUILD_TAG = "CUSTOM UI 1.2.2";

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

        Bitmap iconRun = loadIcon(R.drawable.btn_run);
        Bitmap iconScope = loadIcon(R.drawable.btn_scope);
        Bitmap iconShoot = loadIcon(R.drawable.btn_shoot);
        Bitmap iconEnterCar = loadIcon(R.drawable.btn_enter_car);
        Bitmap iconGas = loadIcon(R.drawable.btn_gas);
        Bitmap iconBrake = loadIcon(R.drawable.btn_brake);
        Bitmap iconExitCar = loadIcon(R.drawable.btn_exit_car);
        Bitmap iconHorn = loadIcon(R.drawable.btn_horn);
        Bitmap iconRight = loadIcon(R.drawable.btn_right);
        Bitmap iconLeft = loadIcon(R.drawable.btn_left);
        Bitmap iconHandbrake = loadIcon(R.drawable.btn_handbrake);
        Bitmap iconCam = loadIcon(R.drawable.btn_cam);

        // ---- ON-FOOT BUTTONS (generic joypad mapping verified from ControllerConfig.cpp) ----
        Control shoot = add("SHOOT", PAD_B, -1, 0.835f, 0.720f, 0.088f, GLYPH_NONE, false, iconShoot);
        shoot.showOnFoot = true;

        Control run = add("RUN", PAD_A, -1, 0.925f, 0.560f, 0.068f, GLYPH_NONE, false, iconRun);
        run.showOnFoot = true;

        Control scope = add("SCOPE", PAD_RIGHT_SHOULDER, -1, 0.730f, 0.620f, 0.065f, GLYPH_NONE, false, iconScope);
        scope.showOnFoot = true;
        scope.toggleAim = true;
        scope.requiresScope = true;

        Control enterCar = add("ENTER", PAD_Y, -1, 0.735f, 0.840f, 0.064f, GLYPH_NONE, false, iconEnterCar);
        enterCar.showOnFoot = true;
        enterCar.requiresNearVehicle = true;

        Control jump = add("JUMP", PAD_X, -1, 0.925f, 0.805f, 0.056f, GLYPH_JUMP, false, null);
        jump.showOnFoot = true;

        Control altWeapon = add("ALT", PAD_LEFT_SHOULDER, -1, 0.065f, 0.255f, 0.030f, GLYPH_NONE, true, null);
        altWeapon.showOnFoot = true;
        altWeapon.pillWidthScale = 1.45f;

        // ---- IN-VEHICLE BUTTONS ----
        Control gas = add("GAS", PAD_A, -1, 0.885f, 0.770f, 0.086f, GLYPH_NONE, false, iconGas);
        gas.showInVehicle = true;

        Control brake = add("BRAKE", PAD_X, -1, 0.735f, 0.825f, 0.072f, GLYPH_NONE, false, iconBrake);
        brake.showInVehicle = true;

        Control exitCar = add("EXIT", PAD_Y, -1, 0.895f, 0.505f, 0.064f, GLYPH_NONE, false, iconExitCar);
        exitCar.showInVehicle = true;

        Control handbrake = add("HBRAKE", PAD_RIGHT_SHOULDER, -1, 0.600f, 0.825f, 0.064f, GLYPH_NONE, false, iconHandbrake);
        handbrake.showInVehicle = true;

        Control horn = add("HORN", PAD_LEFT_STICK, -1, 0.745f, 0.575f, 0.056f, GLYPH_NONE, false, iconHorn);
        horn.showInVehicle = true;

        Control steerLeft = add("LEFT", -1, -1, 0.095f, 0.590f, 0.076f, GLYPH_NONE, false, iconLeft);
        steerLeft.showInVehicle = true;
        steerLeft.steerDir = STEER_LEFT;

        Control steerRight = add("RIGHT", -1, -1, 0.245f, 0.590f, 0.076f, GLYPH_NONE, false, iconRight);
        steerRight.showInVehicle = true;
        steerRight.steerDir = STEER_RIGHT;

        // ---- SHARED GAMEPLAY CONTROLS (camera icon + cheats) ----
        Control cam = add("CAM", PAD_BACK, -1, 0.445f, 0.082f, 0.052f, GLYPH_NONE, false, iconCam);
        cam.showOnFoot = true;
        cam.showInVehicle = true;

        Control cheats = add("CHEATS", -1, -1, 0.565f, 0.082f, 0.030f, GLYPH_NONE, true, null);
        cheats.showOnFoot = true;
        cheats.showInVehicle = true;
        cheats.opensCheats = true;
        cheats.pillWidthScale = 1.75f;

        // ---- CONVERSATION PILLS (only while NPC prompt is active) ----
        Control convNo = add("NO", PAD_DPAD_LEFT, -1, 0.425f, 0.720f, 0.038f, GLYPH_NONE, true, null);
        convNo.onlyConversation = true;
        convNo.pillWidthScale = 1.65f;

        Control convYes = add("YES", PAD_DPAD_RIGHT, -1, 0.565f, 0.720f, 0.038f, GLYPH_NONE, true, null);
        convYes.onlyConversation = true;
        convYes.pillWidthScale = 1.65f;

        // ---- CUTSCENE SKIP PILL ----
        Control skip = add("SKIP", -1, -1, 0.895f, 0.865f, 0.042f, GLYPH_NONE, true, null);
        skip.onlyCutscene = true;
        skip.skipsCutscene = true;
        skip.pillWidthScale = 1.85f;

        labelPaint.setTextAlign(Paint.Align.CENTER);
        labelPaint.setTypeface(Typeface.create(Typeface.DEFAULT, Typeface.BOLD));
    }

    private Bitmap loadIcon(int resId) {
        try {
            return BitmapFactory.decodeResource(getResources(), resId);
        } catch (Throwable ignored) {
            return null;
        }
    }

    private Control add(String label, int padButton, int triggerAxis,
                        float nx, float ny, float nr, int glyph, boolean pill, Bitmap icon) {
        Control c = new Control(label, padButton, triggerAxis, nx, ny, nr, glyph, pill, icon);
        controls.add(c);
        return c;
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

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        super.onSizeChanged(w, h, oldw, oldh);
        float unit = Math.min(w, h);

        // Place analog stick cleanly above the bottom-left minimap so tapping the map pauses cleanly
        stickRadius = unit * 0.138f * scale;
        stickHomeX = w * 0.155f;
        stickHomeY = h * 0.560f;
        if (stickPointer == -1) {
            stickX = stickHomeX;
            stickY = stickHomeY;
            knobX = stickX;
            knobY = stickY;
        }

        for (Control c : controls) {
            c.x = w * c.nx;
            c.y = h * c.ny;
            c.r = unit * c.nr * scale;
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

        // Hide everything on title screen, loading screens, and pause/main menus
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
            if (!c.visible(inGame, inVehicle, frontend, inCutscene, conversation, canScope, nearVehicle))
                continue;
            if (c.icon != null)
                drawIconButton(canvas, c, baseAlpha);
            else
                drawStyledButton(canvas, c, baseAlpha);
        }

        // Subtle visual feedback ring on weapon/fist icon tap
        if (now < weaponFlashUntil && !inVehicle && !inCutscene) {
            float t = (weaponFlashUntil - now) / (float) FLASH_MS;
            float ringR = Math.min(getWidth(), getHeight()) * (0.068f + (1f - t) * 0.025f);
            border.setStyle(Paint.Style.STROKE);
            border.setStrokeWidth(Math.max(2f, ringR * 0.065f));
            border.setColor(Color.argb((int) (210f * t), 240, 244, 248));
            canvas.drawCircle(weaponFlashX, weaponFlashY, ringR, border);
            postInvalidateOnAnimation();
        }

        // Subtle indicator when holding right side (2s) to look behind
        if (lookBehindHeld && !inCutscene) {
            float w = getWidth();
            float h = getHeight();
            labelPaint.setTextAlign(Paint.Align.CENTER);
            labelPaint.setTextSize(Math.max(20f, h * 0.026f));
            labelPaint.setColor(Color.argb(210, 240, 244, 248));
            canvas.drawText("LOOKING BEHIND", w * 0.50f, h * 0.165f, labelPaint);
        }

        if (now < crouchFlashUntil)
            postInvalidateOnAnimation();

        // Subtle build tag
        labelPaint.setTextAlign(Paint.Align.LEFT);
        labelPaint.setTextSize(Math.max(14f, getWidth() * 0.014f));
        labelPaint.setColor(Color.argb((int) (baseAlpha * 0.45f), 220, 226, 232));
        canvas.drawText(BUILD_TAG, getWidth() * 0.018f, getHeight() * 0.985f, labelPaint);
        labelPaint.setTextAlign(Paint.Align.CENTER);
    }

    private void drawIconButton(Canvas canvas, Control c, int baseAlpha) {
        boolean active = c.pressed || (c.toggleAim && aimToggled);
        float drawR = c.pressed ? c.r * 0.91f : c.r;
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
                : Math.min(255, Math.max(85, (int) (baseAlpha * 0.95f)));

        fill.setStyle(Paint.Style.FILL);
        fill.setColor(Color.argb((int) (a * 0.56f), 68, 74, 82));
        canvas.drawCircle(cx, cy, radius, fill);

        border.setStyle(Paint.Style.STROKE);
        border.setStrokeWidth(Math.max(crouchFlash ? 4f : 2f, radius * (crouchFlash ? 0.065f : 0.038f)));
        border.setColor(Color.argb(crouchFlash ? 255 : (int) (a * 0.88f), 235, 240, 246));
        canvas.drawCircle(cx, cy, radius, border);

        float innerR = radius * 0.86f;
        border.setStrokeWidth(Math.max(1.2f, radius * 0.014f));
        border.setColor(Color.argb((int) (a * 0.48f), 215, 221, 228));
        canvas.drawCircle(cx, cy, innerR, border);

        float tickIn = radius * 0.79f;
        float tickOut = radius * 0.93f;
        border.setStrokeWidth(Math.max(1.5f, radius * 0.018f));
        border.setColor(Color.argb((int) (a * 0.62f), 235, 240, 245));
        for (int i = 0; i < 8; i++) {
            double ang = i * (Math.PI / 4.0);
            float cos = (float) Math.cos(ang);
            float sin = (float) Math.sin(ang);
            float lenIn = (i % 2 == 0) ? tickIn : radius * 0.825f;
            canvas.drawLine(cx + cos * lenIn, cy + sin * lenIn,
                    cx + cos * tickOut, cy + sin * tickOut, border);
        }

        border.setStrokeWidth(Math.max(1f, radius * 0.012f));
        border.setColor(Color.argb((int) (a * 0.30f), 230, 235, 240));
        canvas.drawCircle(cx, cy, radius * 0.16f, border);

        float knobR = radius * (active ? 0.41f : 0.38f);
        fill.setColor(Color.argb((int) (a * (active ? 0.90f : 0.74f)), 118, 126, 136));
        canvas.drawCircle(kx, ky, knobR, fill);

        border.setStrokeWidth(Math.max(2f, knobR * 0.09f));
        border.setColor(Color.argb((int) (a * (active ? 1.0f : 0.85f)), 245, 248, 250));
        canvas.drawCircle(kx, ky, knobR, border);

        border.setStrokeWidth(Math.max(1f, knobR * 0.045f));
        border.setColor(Color.argb((int) (a * 0.50f), 255, 255, 255));
        canvas.drawCircle(kx, ky, knobR * 0.66f, border);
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
        // In menus (main menu, pause menu, map, options), forward touch directly as mouse
        // move + left click so users tap/drag items directly just like GTA:SA Android.
        if (frontend) {
            handleMenuTouch(event);
            return true;
        }

        // Before gameplay starts (splash/title/loading), let touches pass through cleanly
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
                // Immediately move PC menu cursor under finger (highlights the hovered option)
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
                        // Horizontal swipe adjusts sliders / toggle options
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
                        // Vertical move highlights menu items smoothly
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
                            // Second tap on the same menu item -> confirm with ENTER
                            menuHasLastTap = false;
                            triggerMenuEnter();
                        } else {
                            // First tap moves selection onto that item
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
        return x >= w * RADAR_TAP_LEFT && x <= w * RADAR_TAP_RIGHT
                && y >= h * RADAR_TAP_TOP && y <= h * RADAR_TAP_BOTTOM;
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

    private void pointerDown(MotionEvent event, int index) {
        int id = event.getPointerId(index);
        float x = event.getX(index);
        float y = event.getY(index);

        // 1) Visible buttons (nearest hit first)
        Control hit = null;
        float best = Float.MAX_VALUE;
        for (Control c : controls) {
            if (!c.visible(inGame, inVehicle, frontend, inCutscene, conversation, canScope, nearVehicle))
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
            if (hit.pointerId == -1 && press(hit))
                hit.pointerId = id;
            return;
        }

        if (inCutscene)
            return;

        // 2) Tapping the minimap (bottom-left) opens Pause menu
        if (isRadarTap(x, y)) {
            triggerPause();
            return;
        }

        // 3) Tapping the HUD weapon/fist icon (top-right) cycles weapons on foot
        if (isWeaponIconTap(x, y)) {
            triggerWeaponCycle(x, y);
            return;
        }

        // 4) Left side: analog stick ONLY when on foot (completely disabled in vehicles!)
        if (!inVehicle && x < getWidth() * 0.45f) {
            if (stickPointer == -1) {
                stickPointer = id;
                stickDownX = x;
                stickDownY = y;
                stickDownTime = event.getEventTime();
                stickX = Math.max(stickRadius * 0.7f,
                        Math.min(x, getWidth() * 0.45f - stickRadius * 0.3f));
                stickY = Math.max(stickRadius * 0.7f,
                        Math.min(y, getHeight() * RADAR_TAP_TOP - stickRadius * 0.35f));
                stickOriginX = stickX;
                stickOriginY = stickY;
                knobX = stickX;
                knobY = stickY;
            }
            return;
        }

        // 5) Right side: drag-to-look camera, OR hold still for 2 seconds to look behind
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
                if (c.toggleAim || c.skipsCutscene) {
                    c.pressed = false;
                } else {
                    release(c);
                }
                c.pointerId = -1;
            }
        }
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
                if (c.toggleAim || c.skipsCutscene)
                    c.pressed = false;
                else
                    release(c);
                c.pointerId = -1;
            }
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
        if (c.opensCheats || c.toggleAim || c.skipsCutscene) {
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

    /** Releases active touch holds while keeping aim toggle state intact across taps. */
    private void releaseHeldInputs() {
        for (Control c : controls) {
            if (c.pointerId != -1 || (c.pressed && !c.toggleAim)) {
                release(c);
                c.pointerId = -1;
            }
        }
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

    /** Releases everything including toggled aim and pending pulses (pause / background). */
    public void releaseAll() {
        resetAimToggle();
        releaseHeldInputs();
        releaseMenuTouch();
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
