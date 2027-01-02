package mu.alma.gtasa.port;

/** Keys and defaults shared by the launcher and the game activity. */
final class LauncherSettings {
    static final String PREFS = "launcher";

    static final String KEY_DIR = "game_dir";
    static final String KEY_RESOLUTION = "resolution";
    static final String KEY_FULLSCREEN = "fullscreen";
    static final String KEY_RENDERER = "renderer";
    static final String KEY_CONTROLS = "show_controls";
    static final String KEY_FPS = "fps_counter";
    static final String KEY_AUDIO = "audio";
    static final String KEY_CONTROL_SCALE = "control_scale";
    static final String KEY_CONTROL_OPACITY = "control_opacity";
    static final String KEY_LOOK_SENSITIVITY = "look_sensitivity";
    static final String KEY_LOOK_INVERT_X = "look_invert_x";
    static final String KEY_LOOK_INVERT_Y = "look_invert_y";
    static final String KEY_SHADOWS = "shadows";
    static final String KEY_COOP_MODE = "coop_mode";
    static final String KEY_COOP_NAME = "coop_name";
    static final String KEY_COOP_ADDR = "coop_addr";
    static final String KEY_COOP_PORT = "coop_port";
    static final String KEY_COOP_ROOM = "coop_room";
    static final String KEY_SAMP_MODE = "samp_mode";
    static final String KEY_SAMP_HOST = "samp_host";
    static final String KEY_SAMP_PORT = "samp_port";
    static final String KEY_SAMP_NICK = "samp_nick";
    static final String KEY_SAMP_PASS = "samp_pass";
    static final String KEY_SAMP_FAVORITES = "samp_favorites";
    static final String KEY_SAMP_HISTORY = "samp_history";
    static final String KEY_SAMP_CHAT_PAGESIZE = "samp_chat_pagesize";
    static final String KEY_SAMP_CHAT_FONTSIZE = "samp_chat_fontsize";
    static final String KEY_SAMP_CHAT_TIMESTAMP = "samp_chat_timestamp";

    static final String DEFAULT_DIR = "/storage/emulated/0/Android/data/com.sampmobile.shy";
    static final String DEFAULT_SHADOWS = "low";
    static final String DEFAULT_COOP_MODE = "off";
    static final String DEFAULT_COOP_NAME = "Player";
    static final int DEFAULT_COOP_PORT = 7777;
    static final String DEFAULT_SAMP_NICK = "ShYPlayer";
    static final int DEFAULT_SAMP_PORT = 7777;
    static final String RENDERER = "gles2";

    private LauncherSettings() {
    }
}
