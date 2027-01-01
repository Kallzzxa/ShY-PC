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
 * Custom mobile touch controls drawn over SDL's surface, replacing the old
 * PlayStation/PSP button overlay with custom circular grey/white icon buttons
 * and a matching tactical analog joystick.
 *
 * The port still feeds the virtual SDL game controller ("Phone Controls") so
 * GTA San Andreas PC runs in console/joypad mode:
 *
 *  - On foot: custom icon buttons for Shoot (PAD_A), Run (PAD_X), Scope/Aim
 *    (PAD_RIGHT_SHOULDER) and Enter Vehicle (PAD_B), plus Jump (PAD_Y) and
 *    Crouch (PAD_LEFT_STICK). Tapping the PC weapon/fist icon at the top-right
 *    cycles weapons (pulses AXIS_TRIGGER_RIGHT). The floating left analog stick
 *    uses a matching grey/white tactical ring design.
 *  - In vehicle: custom icon buttons for Gas/Forward (PAD_A), Brake/Reverse
 *    (PAD_X), Exit Vehicle (PAD_B), Horn (PAD_LEFT_STICK), Steer Left and
 *    Steer Right (AXIS_LEFT_X), plus Handbrake (PAD_Y).
 *  - In menus: clean directional arrows plus OK/BACK/PAUSE pills (no PSP
 *    symbols). During NPC conversations, YES/NO pills appear on demand.
 */
public class TouchControlsView extends View implements Runnable {

    // SDL_GameControllerAxis
    private static final int AXIS_LEFT_X = 0, AXIS_LEFT_Y = 1, AXIS_RIGHT_X = 2, AXIS_RIGHT_Y = 3;
    private static final int AXIS_TRIGGER_LEFT = 4, AXIS_TRIGGER_RIGHT = 5;

    // SDL_GameControllerButton (mapped to DirectInput PS2 layout by window_sdl2.cpp)
    private static final int PAD_A = 0, PAD_B = 1, PAD_X = 2, PAD_Y = 3;
    private static final int PAD_BACK = 4, PAD_START = 6, PAD_LEFT_STICK = 7, PAD_RIGHT_STICK = 8;
    private static final int PAD_LEFT_SHOULDER = 9, PAD_RIGHT_SHOULDER = 10;
    private static final int PAD_DPAD_UP = 11, PAD_DPAD_RIGHT = 12, PAD_DPAD_DOWN = 13, PAD_DPAD_LEFT = 14;

    // Released SDL trigger sits at -32768 (0 is treated as half-pressed by the game).
    private static final int TRIGGER_RELEASED = -32768;
    private static final int TRIGGER_PRESSED = 32767;

    // Non-PSP vector glyphs for menu arrows and jump icon
    private static final int GLYPH_NONE = 0, GLYPH_JUMP = 1,
            GLYPH_UP = 2, GLYPH_RIGHT = 3, GLYPH_DOWN = 4, GLYPH_LEFT = 5;

    // Custom vehicle steering pseudo-actions driving AXIS_LEFT_X
    private static final int STEER_NONE = 0, STEER_LEFT = -1, STEER_RIGHT = 1;

    private static final float STICK_DEAD = 0.30f;
    private static final float MENU_ON = 0.34f;
    private static final float MENU_OFF = 0.22f;

    // Top-right tap zone covering GTA:SA PC's HUD weapon/fist icon
    // (from dma.h: HUD_PLAYERINFO_RIGHT_MARGIN=32, HUD_WEAPON_ICON_SCREEN_PART=0.1734,
    //  width=47, top=20, height=58 on 640x448 -> x ~ 0.777..0.850, y ~ 0.045..0.174).
    private static final float WEAPON_TAP_LEFT = 0.745f;
    private static final float WEAPON_TAP_RIGHT = 0.905f;
    private static final float WEAPON_TAP_TOP = 0.015f;
    private static final float WEAPON_TAP_BOTTOM = 0.225f;
    private static final long WEAPON_PULSE_MS = 90L;
    private static final long WEAPON_FLASH_MS = 200L;

    private static final int FORWARD = 0, BACK = 1, LEFT = 2, RIGHT = 3;
    private static final int[][] MENU_KEYS = {
            {KeyEvent.KEYCODE_DPAD_UP},
            {KeyEvent.KEYCODE_DPAD_DOWN},
            {KeyEvent.KEYCODE_DPAD_LEFT},
            {KeyEvent.KEYCODE_DPAD_RIGHT},
    };

    private static final class Control {
        final String label;
        String menuLabel;
        final int padButton;       // -1 for trigger/steer/special
        final int triggerAxis;     // -1 if not a trigger
        final int menuKey;         // 0 if unused in menus
        final float nx, ny, nr;    // normalized center & radius (radius relative to min(w,h))
        final int glyph;
        final boolean pill;
        final Bitmap icon;         // custom circular PNG icon, or null for vector/pill

        int steerDir = STEER_NONE;
        boolean showInVehicle = false;
        boolean showOnFoot = false;
        boolean showInMenu = false;
        boolean onlyConversation = false;
        boolean alwaysKey = false;
        boolean opensCheats = false;
        float pillWidthScale = 1.55f;

        float x, y, r;
        int pointerId = -1;
        boolean pressed;

        Control(String label, int padButton, int triggerAxis, int menuKey,
                float nx, float ny, float nr, int glyph, boolean pill, Bitmap icon) {
            this.label = label;
            this.padButton = padButton;
            this.triggerAxis = triggerAxis;
            this.menuKey = menuKey;
            this.nx = nx;
            this.ny = ny;
            this.nr = nr;
            this.glyph = glyph;
            this.pill = pill;
            this.icon = icon;
        }

        boolean visible(boolean inVehicle, boolean frontend, boolean conversation) {
            if (frontend)
                return showInMenu;
            if (onlyConversation)
                return conversation;
            return inVehicle ? showInVehicle : showOnFoot;
        }

        String displayLabel(boolean frontend, boolean mapScreen) {
            if (frontend) {
                if (mapScreen && padButton == PAD_B)
                    return "MARK";
                if (menuLabel != null)
                    return menuLabel;
            }
            return label;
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

    // Floating left analog stick
    private float stickX, stickY, stickRadius, knobX, knobY;
    private float stickHomeX, stickHomeY;
    private float stickOriginX, stickOriginY;
    private int stickPointer = -1;
    private int leftAxisX, leftAxisY;
    private final boolean[] directionHeld = new boolean[4];

    // Vehicle left/right steering button states
    private boolean steerLeftHeld;
    private boolean steerRightHeld;

    // Camera drag (right half of screen)
    private float lookLastX, lookLastY, lookAccX, lookAccY;
    private float mouseRemX, mouseRemY;
    private int lookPointer = -1;
    private int rightAxisX, rightAxisY;
    private boolean lookTicking;

    private int leftTrigger = TRIGGER_RELEASED, rightTrigger = TRIGGER_RELEASED;

    // Weapon-icon tap pulse state
    private boolean weaponPulseActive;
    private long weaponFlashUntil;
    private float weaponFlashX, weaponFlashY;
    private final Runnable weaponPulseRelease = new Runnable() {
        @Override
        public void run() {
            weaponPulseActive = false;
            setAxis(AXIS_TRIGGER_RIGHT, TRIGGER_RELEASED);
            invalidate();
        }
    };
    private final Runnable weaponFlashClear = new Runnable() {
        @Override
        public void run() {
            invalidate();
        }
    };

    private boolean inVehicle;
    private boolean frontend;
    private boolean mapScreen;
    private boolean conversation;

    // Minimap waypoint tap detection
    private int tapPointer = -1;
    private float tapDownX, tapDownY;
    private long tapDownTime;

    /** Small build tag in the bottom-left corner so screenshots identify this UI build. */
    private static final String BUILD_TAG = "CUSTOM UI 1.1.0";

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

        // Load the 10 custom circular grey/white icon PNGs from res/drawable-nodpi/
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

        // ---- ON-FOOT CUSTOM BUTTONS ----
        Control shoot = add("SHOOT", PAD_A, -1, 0, 0.835f, 0.720f, 0.088f, GLYPH_NONE, false, iconShoot);
        shoot.showOnFoot = true;

        Control run = add("RUN", PAD_X, -1, 0, 0.925f, 0.560f, 0.068f, GLYPH_NONE, false, iconRun);
        run.showOnFoot = true;

        Control scope = add("SCOPE", PAD_RIGHT_SHOULDER, -1, 0, 0.730f, 0.620f, 0.065f, GLYPH_NONE, false, iconScope);
        scope.showOnFoot = true;

        Control enterCar = add("ENTER", PAD_B, -1, 0, 0.735f, 0.840f, 0.064f, GLYPH_NONE, false, iconEnterCar);
        enterCar.showOnFoot = true;

        // Clean matching Jump & Crouch buttons (non-PSP)
        Control jump = add("JUMP", PAD_Y, -1, 0, 0.925f, 0.805f, 0.056f, GLYPH_JUMP, false, null);
        jump.showOnFoot = true;

        Control crouch = add("CROUCH", PAD_LEFT_STICK, -1, 0, 0.620f, 0.880f, 0.036f, GLYPH_NONE, true, null);
        crouch.showOnFoot = true;
        crouch.pillWidthScale = 1.70f;

        Control altWeapon = add("ALT", PAD_LEFT_SHOULDER, -1, 0, 0.065f, 0.255f, 0.030f, GLYPH_NONE, true, null);
        altWeapon.showOnFoot = true;
        altWeapon.pillWidthScale = 1.45f;

        // ---- IN-VEHICLE CUSTOM BUTTONS ----
        Control gas = add("GAS", PAD_A, -1, 0, 0.885f, 0.765f, 0.086f, GLYPH_NONE, false, iconGas);
        gas.showInVehicle = true;

        Control brake = add("BRAKE", PAD_X, -1, 0, 0.740f, 0.820f, 0.072f, GLYPH_NONE, false, iconBrake);
        brake.showInVehicle = true;

        Control exitCar = add("EXIT", PAD_B, -1, 0, 0.885f, 0.495f, 0.064f, GLYPH_NONE, false, iconExitCar);
        exitCar.showInVehicle = true;

        Control horn = add("HORN", PAD_LEFT_STICK, -1, 0, 0.740f, 0.575f, 0.058f, GLYPH_NONE, false, iconHorn);
        horn.showInVehicle = true;

        Control steerLeft = add("LEFT", -1, -1, 0, 0.105f, 0.785f, 0.080f, GLYPH_NONE, false, iconLeft);
        steerLeft.showInVehicle = true;
        steerLeft.steerDir = STEER_LEFT;

        Control steerRight = add("RIGHT", -1, -1, 0, 0.265f, 0.785f, 0.080f, GLYPH_NONE, false, iconRight);
        steerRight.showInVehicle = true;
        steerRight.steerDir = STEER_RIGHT;

        Control handbrake = add("HBRAKE", PAD_Y, -1, 0, 0.600f, 0.885f, 0.036f, GLYPH_NONE, true, null);
        handbrake.showInVehicle = true;
        handbrake.pillWidthScale = 1.75f;

        // ---- SHARED GAMEPLAY UTILITY PILLS ----
        Control cam = add("CAM", PAD_BACK, -1, 0, 0.390f, 0.072f, 0.029f, GLYPH_NONE, true, null);
        cam.showOnFoot = true;
        cam.showInVehicle = true;
        cam.pillWidthScale = 1.50f;

        Control pause = add("PAUSE", PAD_START, -1, KeyEvent.KEYCODE_ESCAPE, 0.495f, 0.072f, 0.029f, GLYPH_NONE, true, null);
        pause.showOnFoot = true;
        pause.showInVehicle = true;
        pause.showInMenu = true;
        pause.alwaysKey = true;
        pause.menuLabel = "PAUSE";
        pause.pillWidthScale = 1.65f;

        Control cheats = add("CHEATS", -1, -1, 0, 0.605f, 0.072f, 0.029f, GLYPH_NONE, true, null);
        cheats.showOnFoot = true;
        cheats.showInVehicle = true;
        cheats.opensCheats = true;
        cheats.pillWidthScale = 1.75f;

        Control lookBehind = add("LOOK", PAD_RIGHT_STICK, -1, 0, 0.495f, 0.905f, 0.030f, GLYPH_NONE, true, null);
        lookBehind.showOnFoot = true;
        lookBehind.showInVehicle = true;
        lookBehind.pillWidthScale = 1.55f;

        // ---- NPC CONVERSATION PILLS (only shown when game requests yes/no) ----
        Control convNo = add("NO", PAD_DPAD_LEFT, -1, 0, 0.425f, 0.720f, 0.038f, GLYPH_NONE, true, null);
        convNo.onlyConversation = true;
        convNo.pillWidthScale = 1.65f;

        Control convYes = add("YES", PAD_DPAD_RIGHT, -1, 0, 0.565f, 0.720f, 0.038f, GLYPH_NONE, true, null);
        convYes.onlyConversation = true;
        convYes.pillWidthScale = 1.65f;

        // ---- MENU-ONLY CONTROLS (clean arrows + OK/BACK, no PSP symbols) ----
        Control menuOk = add("OK", PAD_A, -1, KeyEvent.KEYCODE_ENTER, 0.870f, 0.790f, 0.048f, GLYPH_NONE, true, null);
        menuOk.showInMenu = true;
        menuOk.menuLabel = "OK";
        menuOk.pillWidthScale = 1.65f;

        Control menuBack = add("BACK", PAD_B, -1, KeyEvent.KEYCODE_ESCAPE, 0.735f, 0.790f, 0.044f, GLYPH_NONE, true, null);
        menuBack.showInMenu = true;
        menuBack.menuLabel = "BACK";
        menuBack.pillWidthScale = 1.75f;

        Control menuUp = add("UP", PAD_DPAD_UP, -1, KeyEvent.KEYCODE_DPAD_UP, 0f, 0f, 0.048f, GLYPH_UP, false, null);
        Control menuRight = add("RIGHT", PAD_DPAD_RIGHT, -1, KeyEvent.KEYCODE_DPAD_RIGHT, 0f, 0f, 0.048f, GLYPH_RIGHT, false, null);
        Control menuDown = add("DOWN", PAD_DPAD_DOWN, -1, KeyEvent.KEYCODE_DPAD_DOWN, 0f, 0f, 0.048f, GLYPH_DOWN, false, null);
        Control menuLeft = add("LEFT", PAD_DPAD_LEFT, -1, KeyEvent.KEYCODE_DPAD_LEFT, 0f, 0f, 0.048f, GLYPH_LEFT, false, null);
        menuUp.showInMenu = menuRight.showInMenu = menuDown.showInMenu = menuLeft.showInMenu = true;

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

    private Control add(String label, int padButton, int triggerAxis, int menuKey,
                        float nx, float ny, float nr, int glyph, boolean pill, Bitmap icon) {
        Control c = new Control(label, padButton, triggerAxis, menuKey, nx, ny, nr, glyph, pill, icon);
        controls.add(c);
        return c;
    }

    // ---- cheats ----------------------------------------------------------

    private static final String[] CHEAT_GROUPS = {
            "Vehicles", "Weapons & health", "Money, stats & wanted",
            "Player", "World & weather", "People & cars",
    };

    private static final String[][] CHEATS = {
            // Vehicles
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
            // Weapons & health
            {"Weapons set 1", "THUGSARMOURY", "1"},
            {"Weapons set 2", "PROFESSIONALSKIT", "1"},
            {"Weapons set 3", "NUTTERSTOYS", "1"},
            {"Suicide", "GOODBYECRUELWORLD", "1"},
            {"Bulletproof CJ", "NOONECANHURTME", "1"},
            {"Super punch", "STINGLIKEABEE", "1"},
            {"Adrenaline", "TAKEACHILLPILL", "1"},
            {"Infinite ammo", "FULLCLIP", "1"},
            // Money, stats & wanted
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
            // Player
            {"Mega jump", "CJPHONEHOME", "3"},
            {"High jump", "KANGAROO", "3"},
            {"Infinite lung capacity", "MANFROMATLANTIS", "3"},
            {"Parachute", "LETSGOBASEJUMPING", "3"},
            {"Jetpack", "ROCKETMAN", "3"},
            {"Drive-by anywhere", "IWANNADRIVEBY", "3"},
            // World & weather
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
            // People & cars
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

        stickRadius = unit * 0.142f * scale;
        stickHomeX = w * 0.155f;
        stickHomeY = h * 0.720f;
        if (stickPointer == -1) {
            stickX = stickHomeX;
            stickY = stickHomeY;
            knobX = stickX;
            knobY = stickY;
        }

        // Menu navigation D-pad cluster on the left side
        float dpadCx = w * 0.175f;
        float dpadCy = h * 0.720f;
        float dpadOffset = unit * 0.115f * scale;

        for (Control c : controls) {
            if (isMenuArrow(c)) {
                c.x = dpadCx;
                c.y = dpadCy;
                if (c.glyph == GLYPH_UP)
                    c.y -= dpadOffset;
                else if (c.glyph == GLYPH_RIGHT)
                    c.x += dpadOffset;
                else if (c.glyph == GLYPH_DOWN)
                    c.y += dpadOffset;
                else if (c.glyph == GLYPH_LEFT)
                    c.x -= dpadOffset;
            } else {
                c.x = w * c.nx;
                c.y = h * c.ny;
            }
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
        int baseAlpha = (int) (Math.max(0f, Math.min(1f, opacity)) * 255f);

        // Tactical analog joystick: always shown on foot; in vehicle only shown while
        // actively dragging outside the left/right steering buttons.
        if (!frontend && (!inVehicle || stickPointer != -1)) {
            drawStick(canvas, stickX, stickY, stickRadius, knobX, knobY, stickPointer != -1, baseAlpha);
        }

        // Visible buttons
        for (Control c : controls) {
            if (!c.visible(inVehicle, frontend, conversation))
                continue;
            if (c.icon != null) {
                drawIconButton(canvas, c, baseAlpha);
            } else {
                drawStyledButton(canvas, c, baseAlpha);
            }
        }

        // Brief visual ring flash when the player taps the HUD weapon/fist icon
        long now = SystemClock.uptimeMillis();
        if (now < weaponFlashUntil && !frontend && !inVehicle) {
            float t = (weaponFlashUntil - now) / (float) WEAPON_FLASH_MS;
            float ringR = Math.min(getWidth(), getHeight()) * (0.068f + (1f - t) * 0.025f);
            border.setStyle(Paint.Style.STROKE);
            border.setStrokeWidth(Math.max(2f, ringR * 0.065f));
            border.setColor(Color.argb((int) (200f * t), 240, 244, 248));
            canvas.drawCircle(weaponFlashX, weaponFlashY, ringR, border);
            postInvalidateOnAnimation();
        }

        // Subtle build tag
        labelPaint.setTextAlign(Paint.Align.LEFT);
        labelPaint.setTextSize(Math.max(15f, getWidth() * 0.015f));
        labelPaint.setColor(Color.argb((int) (baseAlpha * 0.50f), 220, 226, 232));
        canvas.drawText(BUILD_TAG, getWidth() * 0.020f, getHeight() * 0.985f, labelPaint);
        labelPaint.setTextAlign(Paint.Align.CENTER);
    }

    /**
     * Draws one of the 10 custom circular grey/white icon PNGs with crisp press
     * scale bounce and a subtle white highlight rim when held.
     */
    private void drawIconButton(Canvas canvas, Control c, int baseAlpha) {
        float drawR = c.pressed ? c.r * 0.91f : c.r;
        int alpha = c.pressed
                ? Math.min(255, (int) (baseAlpha * 1.45f) + 60)
                : Math.min(255, (int) (baseAlpha * 1.18f));
        iconPaint.setAlpha(alpha);
        iconRect.set(c.x - drawR, c.y - drawR, c.x + drawR, c.y + drawR);
        canvas.drawBitmap(c.icon, null, iconRect, iconPaint);
        iconPaint.setAlpha(255);

        if (c.pressed) {
            border.setStyle(Paint.Style.STROKE);
            border.setStrokeWidth(Math.max(2.5f, drawR * 0.065f));
            border.setColor(Color.argb(230, 255, 255, 255));
            canvas.drawCircle(c.x, c.y, drawR * 1.03f, border);
        }
    }

    /**
     * Custom tactical grey/white circular analog joystick styled to match the
     * uploaded button icons (slate core, outer white rim, concentric inner ring,
     * 8 compass tick marks, and bevelled circular thumb knob).
     */
    private void drawStick(Canvas canvas, float cx, float cy, float radius,
                           float kx, float ky, boolean active, int baseAlpha) {
        int a = active
                ? Math.min(255, (int) (baseAlpha * 1.25f) + 25)
                : Math.min(255, Math.max(85, (int) (baseAlpha * 0.95f)));

        // Base slate-grey disc
        fill.setStyle(Paint.Style.FILL);
        fill.setColor(Color.argb((int) (a * 0.56f), 68, 74, 82));
        canvas.drawCircle(cx, cy, radius, fill);

        // Outer dark subtle bevel
        border.setStyle(Paint.Style.STROKE);
        border.setStrokeWidth(Math.max(2f, radius * 0.038f));
        border.setColor(Color.argb((int) (a * 0.88f), 225, 230, 236));
        canvas.drawCircle(cx, cy, radius, border);

        // Inner concentric tactical ring (matches uploaded button style)
        float innerR = radius * 0.86f;
        border.setStrokeWidth(Math.max(1.2f, radius * 0.014f));
        border.setColor(Color.argb((int) (a * 0.48f), 215, 221, 228));
        canvas.drawCircle(cx, cy, innerR, border);

        // 8 compass tick marks around the inner ring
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

        // Subtle center guide ring
        border.setStrokeWidth(Math.max(1f, radius * 0.012f));
        border.setColor(Color.argb((int) (a * 0.30f), 230, 235, 240));
        canvas.drawCircle(cx, cy, radius * 0.16f, border);

        // Thumb knob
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

    /**
     * Draws secondary pills and non-PSP vector circular buttons in the same
     * tactical grey/white theme as the uploaded custom icons.
     */
    private void drawStyledButton(Canvas canvas, Control c, int baseAlpha) {
        int a = c.pressed
                ? Math.min(255, (int) (baseAlpha * 1.35f) + 45)
                : Math.min(255, Math.max(85, (int) (baseAlpha * 1.02f)));

        boolean isYes = c.onlyConversation && c.padButton == PAD_DPAD_RIGHT;
        boolean isNo = c.onlyConversation && c.padButton == PAD_DPAD_LEFT;

        int fillR = isYes ? 54 : (isNo ? 110 : (c.pressed ? 118 : 74));
        int fillG = isYes ? 110 : (isNo ? 58 : (c.pressed ? 126 : 80));
        int fillB = isYes ? 62 : (isNo ? 58 : (c.pressed ? 136 : 88));

        fill.setStyle(Paint.Style.FILL);
        fill.setColor(Color.argb((int) (a * (c.pressed ? 0.85f : 0.62f)), fillR, fillG, fillB));
        drawShape(canvas, c, fill);

        border.setStyle(Paint.Style.STROKE);
        border.setStrokeWidth(Math.max(2f, c.r * (c.pill ? 0.085f : 0.065f)));
        border.setColor(Color.argb((int) (a * (c.pressed ? 1.0f : 0.82f)), 230, 235, 240));
        drawShape(canvas, c, border);

        if (!c.pill) {
            // Subtle matching inner ring for circular buttons like JUMP and menu arrows
            border.setStrokeWidth(Math.max(1f, c.r * 0.025f));
            border.setColor(Color.argb((int) (a * 0.42f), 220, 226, 232));
            canvas.drawCircle(c.x, c.y, c.r * 0.84f, border);
        }

        if (c.glyph != GLYPH_NONE) {
            drawGlyph(canvas, c, a);
        } else {
            drawLabel(canvas, c, c.displayLabel(frontend, mapScreen), a);
        }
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

    private static boolean isMenuArrow(Control c) {
        return c.showInMenu && (c.glyph == GLYPH_UP || c.glyph == GLYPH_RIGHT
                || c.glyph == GLYPH_DOWN || c.glyph == GLYPH_LEFT);
    }

    private void drawGlyph(Canvas canvas, Control c, int a) {
        glyphPaint.setStyle(Paint.Style.STROKE);
        glyphPaint.setStrokeCap(Paint.Cap.ROUND);
        glyphPaint.setStrokeJoin(Paint.Join.ROUND);
        glyphPaint.setColor(Color.argb(a, 248, 250, 252));

        float s = c.r * 0.48f;
        switch (c.glyph) {
            case GLYPH_JUMP:
                // Clean upward vault/jump arrow (no PSP Triangle)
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
                break;
            case GLYPH_UP:
                glyphPaint.setStrokeWidth(Math.max(2.5f, c.r * 0.15f));
                canvas.drawLine(c.x - s * 0.78f, c.y + s * 0.30f, c.x, c.y - s * 0.42f, glyphPaint);
                canvas.drawLine(c.x, c.y - s * 0.42f, c.x + s * 0.78f, c.y + s * 0.30f, glyphPaint);
                break;
            case GLYPH_RIGHT:
                glyphPaint.setStrokeWidth(Math.max(2.5f, c.r * 0.15f));
                canvas.drawLine(c.x - s * 0.30f, c.y - s * 0.78f, c.x + s * 0.42f, c.y, glyphPaint);
                canvas.drawLine(c.x + s * 0.42f, c.y, c.x - s * 0.30f, c.y + s * 0.78f, glyphPaint);
                break;
            case GLYPH_DOWN:
                glyphPaint.setStrokeWidth(Math.max(2.5f, c.r * 0.15f));
                canvas.drawLine(c.x - s * 0.78f, c.y - s * 0.30f, c.x, c.y + s * 0.42f, glyphPaint);
                canvas.drawLine(c.x, c.y + s * 0.42f, c.x + s * 0.78f, c.y - s * 0.30f, glyphPaint);
                break;
            case GLYPH_LEFT:
                glyphPaint.setStrokeWidth(Math.max(2.5f, c.r * 0.15f));
                canvas.drawLine(c.x + s * 0.30f, c.y - s * 0.78f, c.x - s * 0.42f, c.y, glyphPaint);
                canvas.drawLine(c.x - s * 0.42f, c.y, c.x + s * 0.30f, c.y + s * 0.78f, glyphPaint);
                break;
            default:
                break;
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

    public void setGameState(boolean vehicle, boolean menu, boolean map, boolean talk) {
        if (vehicle != inVehicle) {
            for (Control c : controls) {
                if (c.pressed && !c.visible(vehicle, frontend, conversation)) {
                    release(c);
                    c.pointerId = -1;
                }
            }
            if (steerLeftHeld || steerRightHeld) {
                steerLeftHeld = false;
                steerRightHeld = false;
                applySteerButtons();
            }
            inVehicle = vehicle;
            invalidate();
        }
        if (menu != frontend) {
            releaseAll();
            frontend = menu;
            invalidate();
        }
        if (map != mapScreen) {
            mapScreen = map;
            invalidate();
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
            invalidate();
        }
    }

    // ---- touch -----------------------------------------------------------

    @Override
    public boolean onTouchEvent(MotionEvent event) {
        switch (event.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                releaseAll();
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
                releaseAll();
                break;
            default:
                break;
        }
        invalidate();
        return true;
    }

    private boolean isWeaponIconTap(float x, float y) {
        int w = getWidth(), h = getHeight();
        if (w <= 0 || h <= 0 || frontend || inVehicle)
            return false;
        return x >= w * WEAPON_TAP_LEFT && x <= w * WEAPON_TAP_RIGHT
                && y >= h * WEAPON_TAP_TOP && y <= h * WEAPON_TAP_BOTTOM;
    }

    private void triggerWeaponCycle(float x, float y) {
        removeCallbacks(weaponPulseRelease);
        removeCallbacks(weaponFlashClear);
        weaponPulseActive = true;
        weaponFlashX = x;
        weaponFlashY = y;
        weaponFlashUntil = SystemClock.uptimeMillis() + WEAPON_FLASH_MS;
        setAxis(AXIS_TRIGGER_RIGHT, TRIGGER_PRESSED);
        postDelayed(weaponPulseRelease, WEAPON_PULSE_MS);
        postDelayed(weaponFlashClear, WEAPON_FLASH_MS + 16L);
    }

    private void pointerDown(MotionEvent event, int index) {
        int id = event.getPointerId(index);
        float x = event.getX(index);
        float y = event.getY(index);

        // 1) Visible buttons (nearest hit first)
        Control hit = null;
        float best = Float.MAX_VALUE;
        for (Control c : controls) {
            if (!c.visible(inVehicle, frontend, conversation))
                continue;
            float distance = hitDistance(c, x, y);
            if (distance <= 1.15f && distance < best) {
                hit = c;
                best = distance;
            }
        }
        if (hit != null) {
            if (hit.pointerId == -1 && press(hit))
                hit.pointerId = id;
            return;
        }

        // 2) Tapping the HUD fist/weapon icon (top-right) cycles weapons on foot
        if (isWeaponIconTap(x, y)) {
            triggerWeaponCycle(x, y);
            return;
        }

        // 3) Left side of screen: floating analog stick (also tracks minimap waypoint tap)
        if (x < getWidth() * 0.45f) {
            if (!frontend) {
                tapPointer = id;
                tapDownX = x;
                tapDownY = y;
                tapDownTime = event.getEventTime();
            }
            if (stickPointer == -1) {
                stickPointer = id;
                stickX = Math.max(stickRadius * 0.7f,
                        Math.min(x, getWidth() * 0.45f - stickRadius * 0.3f));
                stickY = Math.max(stickRadius * 0.7f,
                        Math.min(y, getHeight() - stickRadius * 0.7f));
                stickOriginX = stickX;
                stickOriginY = stickY;
                knobX = stickX;
                knobY = stickY;
                for (int d = 0; d < 4; d++)
                    setMenuDirection(d, false);
            }
            return;
        }

        // 4) Right side of screen: drag-to-look camera
        if (!frontend && lookPointer == -1) {
            lookPointer = id;
            beginLook(x, y);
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
                if (id == tapPointer && Math.hypot(x - tapDownX, y - tapDownY) > tapSlop())
                    tapPointer = -1;
            } else if (id == lookPointer) {
                updateLook(x, y);
            }
        }
    }

    private void pointerUp(MotionEvent event, int index) {
        int id = event.getPointerId(index);
        for (Control c : controls) {
            if (c.pointerId == id) {
                release(c);
                c.pointerId = -1;
            }
        }
        if (id == tapPointer) {
            tapPointer = -1;
            float x = event.getX(index);
            float y = event.getY(index);
            if (event.getEventTime() - tapDownTime < 350 &&
                    Math.hypot(x - tapDownX, y - tapDownY) <= tapSlop() &&
                    getWidth() > 0 && getHeight() > 0)
                nativeRadarTap(x / getWidth(), y / getHeight());
        }
        if (id == stickPointer)
            releaseStick();
        if (id == lookPointer)
            releaseLook();
    }

    private void releaseLostPointers(MotionEvent event) {
        for (Control c : controls) {
            if (c.pointerId != -1 && event.findPointerIndex(c.pointerId) == -1) {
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
        if (frontend) {
            for (int d = 0; d < 4; d++)
                setMenuDirection(d, false);
        } else {
            applySteerButtons();
            setAxis(AXIS_LEFT_Y, 0);
        }
    }

    private void releaseLook() {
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
        } else if (c.alwaysKey) {
            SDLActivity.onNativeKeyDown(c.menuKey);
        } else if (frontend) {
            if (mapScreen && c.padButton == PAD_B)
                nativePadButton(PAD_B, true);
            else if (c.menuKey != 0)
                SDLActivity.onNativeKeyDown(c.menuKey);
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
        if (c.opensCheats) {
            c.pressed = false;
            return;
        }
        if (c.steerDir != STEER_NONE) {
            if (c.steerDir == STEER_LEFT)
                steerLeftHeld = false;
            else
                steerRightHeld = false;
            applySteerButtons();
        } else if (c.alwaysKey) {
            SDLActivity.onNativeKeyUp(c.menuKey);
        } else if (frontend) {
            if (mapScreen && c.padButton == PAD_B)
                nativePadButton(PAD_B, false);
            else if (c.menuKey != 0)
                SDLActivity.onNativeKeyUp(c.menuKey);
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

        if (frontend) {
            updateMenuDirection(FORWARD, -dy);
            updateMenuDirection(BACK, dy);
            updateMenuDirection(LEFT, -dx);
            updateMenuDirection(RIGHT, dx);
            return;
        }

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
        sendLookMouse(lookAccX, lookAccY);
        lookAccX = lookAccY = 0f;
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

    private void updateMenuDirection(int direction, float amount) {
        float threshold = directionHeld[direction] ? MENU_OFF : MENU_ON;
        setMenuDirection(direction, amount > threshold);
    }

    private void setMenuDirection(int direction, boolean on) {
        if (directionHeld[direction] == on)
            return;
        directionHeld[direction] = on;
        for (int key : MENU_KEYS[direction]) {
            if (on)
                SDLActivity.onNativeKeyDown(key);
            else
                SDLActivity.onNativeKeyUp(key);
        }
    }

    /** Releases every button, steering flag, stick, look drag, and weapon pulse. */
    public void releaseAll() {
        for (Control c : controls) {
            if (c.pointerId != -1 || c.pressed) {
                release(c);
                c.pointerId = -1;
            }
        }
        steerLeftHeld = false;
        steerRightHeld = false;
        if (weaponPulseActive) {
            removeCallbacks(weaponPulseRelease);
            weaponPulseActive = false;
        }
        releaseStick();
        releaseLook();
        tapPointer = -1;
        for (int d = 0; d < 4; d++)
            setMenuDirection(d, false);
        setAxis(AXIS_LEFT_X, 0);
        setAxis(AXIS_LEFT_Y, 0);
        setAxis(AXIS_TRIGGER_LEFT, TRIGGER_RELEASED);
        setAxis(AXIS_TRIGGER_RIGHT, TRIGGER_RELEASED);
        invalidate();
    }
}
