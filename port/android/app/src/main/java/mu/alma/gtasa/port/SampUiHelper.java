package mu.alma.gtasa.port;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.Dialog;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.LightingColorFilter;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.text.Spannable;
import android.text.SpannableStringBuilder;
import android.text.style.ForegroundColorSpan;
import android.text.TextUtils;
import android.util.Log;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.RelativeLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.media.MediaPlayer;
import android.view.KeyEvent;
import java.util.ArrayList;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;

/**
 * PC-style SA-MP 0.3.DL-R1 overlays: transparent color-coded chatbox,
 * dialogs (styles 0..5 with {RRGGBB} colors), scoreboard (TAB), GameText,
 * and compact top action buttons (CHAT / TAB / SPAWN).
 */
final class SampUiHelper {

    interface Host {
        void onTypingChanged(boolean typing);
        void onSendChat(String text);
        void onSendDialogResponse(int dialogId, int button, int listItem, String input);
        void onSpawn();
        void onDownloadDone(int seq, boolean success);
        void onClickTextDraw(int textDrawId);
        void onClickPlayer(int playerId);
        void onClass(int dir);
    }

    private final Activity activity;
    private final Host host;
    private final Handler handler = new Handler(Looper.getMainLooper());

    private TextView statusView;
    private TextView chatView;
    private TextView gameTextView;
    private TextView statsView;
    private View actionBar;
    private Button restoreBtn;
    private Typeface auxFont;

    // PC interface toggles: F7 cycles chat display (normal -> no chat ->
    // no chat/killfeed/textdraws), F9 killfeed, F10 hide interface,
    // F5 network stats, F11 nametags (touch: HUD tap = F7, long-press =
    // nametags). The action bar stays in F7 mode 2 so touch users can
    // always get back; F10 leaves only a small restore pill.
    private int chatMode = 0;
    private boolean killfeedOn = true;
    private boolean hudHidden = false;
    private boolean statsOn = false;

    // PC client chat settings (/pagesize, /fontsize, /timestamp).
    private int chatPageSize = 10;
    private float chatFontSize = 11.5f;
    private boolean timestampOn = false;
    private final ArrayList<String> prevChatLines = new ArrayList<>();
    private final ArrayList<String> prevChatStamps = new ArrayList<>();

    // Live Java-side HTTP model download progress (URL transfer path).
    private volatile boolean httpDlActive = false;
    private volatile String httpDlName = "";
    private volatile long httpDlDone = 0;
    private volatile long httpDlTotal = -1;
    private volatile long httpDlSpeed = 0;
    private SampOverlayView overlayView;
    private Dialog sampDialog;
    private Dialog scoreDialog;
    private AlertDialog chatInputDialog;

    private int lastDialogSeq = -1;
    private int lastGameTextSeq = -1;
    private int activeDownloadSeq = -1;
    private int selectedListItem = 0;
    private String lastHostName = "SA-MP 0.3.DL-R1";
    private int lastAudioSeq = -1;
    private MediaPlayer audioPlayer;
    private final ArrayList<String> chatHistory = new ArrayList<>();
    private int chatHistoryIdx = -1;
    private long lastRowClickMs = 0;
    private int lastRowClicked = -1;

    // Cropped sprites from user's sampgui.png (512x512, exact DXUT rects from ReSAMP DXUTGui.cpp:755-858)
    private boolean sampGuiLoaded = false;
    private Bitmap sgCaption;
    private Bitmap sgButton;
    private Bitmap sgEditBg;
    private Bitmap sgListBg;
    private Bitmap sgScrollTrack;
    private Bitmap sgScrollUp;
    private Bitmap sgScrollDown;
    private Bitmap sgScrollThumb;

    private final Runnable hideGameText = new Runnable() {
        @Override
        public void run() {
            if (gameTextView != null)
                gameTextView.setVisibility(View.GONE);
        }
    };

    SampUiHelper(Activity activity, Host host) {
        this.activity = activity;
        this.host = host;
    }

    void attach(ViewGroup root) {
        float d = activity.getResources().getDisplayMetrics().density;
        auxFont = SampOverlayView.loadAuxFont(activity);
        android.content.SharedPreferences prefs = activity.getSharedPreferences(
                LauncherSettings.PREFS, Activity.MODE_PRIVATE);
        chatPageSize = Math.max(10, Math.min(20,
                prefs.getInt(LauncherSettings.KEY_SAMP_CHAT_PAGESIZE, 10)));
        chatFontSize = 11.5f + Math.max(-3, Math.min(5,
                prefs.getInt(LauncherSettings.KEY_SAMP_CHAT_FONTSIZE, 0)));
        timestampOn = prefs.getBoolean(LauncherSettings.KEY_SAMP_CHAT_TIMESTAMP, false);

        // Hardware-accelerated 60 FPS overlay (nametags, 3D labels, killfeed, textdraws, 0.3.DL download banner)
        overlayView = new SampOverlayView(activity);
        root.addView(overlayView, new RelativeLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        // Compact status line (top-left, under FPS counter)
        statusView = new TextView(activity);
        statusView.setTextColor(0xFFD8E4F2);
        statusView.setTextSize(10.5f);
        statusView.setTypeface(clientTypeface(true));
        statusView.setShadowLayer(2.5f, 1f, 1f, Color.BLACK);
        RelativeLayout.LayoutParams stParams = new RelativeLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        stParams.addRule(RelativeLayout.ALIGN_PARENT_TOP);
        stParams.addRule(RelativeLayout.ALIGN_PARENT_LEFT);
        stParams.leftMargin = (int) (8 * d);
        stParams.topMargin = (int) (28 * d);
        root.addView(statusView, stParams);

        // PC-style transparent chatbox (no heavy box, crisp black shadow)
        chatView = new TextView(activity);
        chatView.setTextSize(chatFontSize);
        chatView.setTypeface(clientTypeface(true));
        chatView.setShadowLayer(3f, 1f, 1f, Color.BLACK);
        chatView.setLineSpacing(0f, 1.08f);
        chatView.setMaxWidth((int) (activity.getResources().getDisplayMetrics().widthPixels * 0.56f));
        RelativeLayout.LayoutParams chParams = new RelativeLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        chParams.addRule(RelativeLayout.ALIGN_PARENT_TOP);
        chParams.addRule(RelativeLayout.ALIGN_PARENT_LEFT);
        chParams.leftMargin = (int) (8 * d);
        chParams.topMargin = (int) (46 * d);
        root.addView(chatView, chParams);

        // Top action bar: CHAT | TAB | SPAWN
        LinearLayout bar = new LinearLayout(activity);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.addView(makeBarButton("CHAT", d, v -> showChatInput()));
        View sp1 = new View(activity);
        bar.addView(sp1, new LinearLayout.LayoutParams((int) (6 * d), 1));
        bar.addView(makeBarButton("TAB", d, v -> showScoreboard()));
        View sp2 = new View(activity);
        bar.addView(sp2, new LinearLayout.LayoutParams((int) (6 * d), 1));
        bar.addView(makeBarButton("<<", d, v -> host.onClass(-1)));
        View sp3 = new View(activity);
        bar.addView(sp3, new LinearLayout.LayoutParams((int) (6 * d), 1));
        bar.addView(makeBarButton("SPAWN", d, v -> host.onSpawn()));
        View sp4 = new View(activity);
        bar.addView(sp4, new LinearLayout.LayoutParams((int) (6 * d), 1));
        bar.addView(makeBarButton(">>", d, v -> host.onClass(1)));
        View sp5 = new View(activity);
        bar.addView(sp5, new LinearLayout.LayoutParams((int) (6 * d), 1));
        Button hudBtn = makeBarButton("HUD", d, v -> cycleChatMode());
        hudBtn.setOnLongClickListener(v -> {
            if (overlayView != null)
                overlayView.setShowNametags(!overlayView.isShowNametags());
            return true;
        });
        bar.addView(hudBtn);
        actionBar = bar;

        RelativeLayout.LayoutParams barParams = new RelativeLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        barParams.addRule(RelativeLayout.ALIGN_PARENT_TOP);
        barParams.addRule(RelativeLayout.CENTER_HORIZONTAL);
        barParams.topMargin = (int) (5 * d);
        root.addView(bar, barParams);

        // Center-screen GameText
        gameTextView = new TextView(activity);
        gameTextView.setTextSize(22f);
        gameTextView.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        gameTextView.setTextColor(Color.WHITE);
        gameTextView.setGravity(Gravity.CENTER);
        gameTextView.setShadowLayer(4f, 1.5f, 1.5f, Color.BLACK);
        gameTextView.setVisibility(View.GONE);
        RelativeLayout.LayoutParams gtParams = new RelativeLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        gtParams.addRule(RelativeLayout.CENTER_IN_PARENT);
        root.addView(gameTextView, gtParams);

        // F5 network stats panel (top-right, under the killfeed area)
        statsView = new TextView(activity);
        statsView.setTextSize(10.5f);
        statsView.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        statsView.setTextColor(0xFFD8E4F2);
        statsView.setShadowLayer(2.5f, 1f, 1f, Color.BLACK);
        statsView.setPadding((int) (8 * d), (int) (6 * d), (int) (8 * d), (int) (6 * d));
        GradientDrawable statsBg = new GradientDrawable();
        statsBg.setColor(0xB8050608);
        statsBg.setCornerRadius(0f);
        statsBg.setStroke((int) Math.max(1, d), 0xFF8C8C8C);
        statsView.setBackground(statsBg);
        statsView.setVisibility(View.GONE);
        RelativeLayout.LayoutParams statsParams = new RelativeLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        statsParams.addRule(RelativeLayout.ALIGN_PARENT_TOP);
        statsParams.addRule(RelativeLayout.ALIGN_PARENT_RIGHT);
        statsParams.rightMargin = (int) (8 * d);
        statsParams.topMargin = (int) (150 * d);
        root.addView(statsView, statsParams);

        // F10 restore pill: the one touch target left when the interface
        // is hidden, so a phone without F-keys is never stuck.
        restoreBtn = makeBarButton("HUD", d, v -> setHudHidden(false));
        restoreBtn.setAlpha(0.55f);
        restoreBtn.setVisibility(View.GONE);
        RelativeLayout.LayoutParams restoreParams = new RelativeLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, (int) (28 * d));
        restoreParams.addRule(RelativeLayout.ALIGN_PARENT_TOP);
        restoreParams.addRule(RelativeLayout.CENTER_HORIZONTAL);
        restoreParams.topMargin = (int) (5 * d);
        root.addView(restoreBtn, restoreParams);
    }

    /** sampaux3 client face when valid, else bold/normal sans. */
    private Typeface clientTypeface(boolean bold) {
        if (auxFont != null)
            return bold ? Typeface.create(auxFont, Typeface.BOLD) : auxFont;
        return Typeface.create(Typeface.SANS_SERIF, bold ? Typeface.BOLD : Typeface.NORMAL);
    }

    // ---- PC interface toggles (F5/F6/F7/F9/F10/F11/TAB) ----

    /** Returns true when the key is a SA-MP client key we consumed. */
    boolean onSampKey(int keyCode) {
        switch (keyCode) {
            case KeyEvent.KEYCODE_F5:
                statsOn = !statsOn;
                applyVisibility();
                return true;
            case KeyEvent.KEYCODE_F6:
                showChatInput();
                return true;
            case KeyEvent.KEYCODE_F7:
                cycleChatMode();
                return true;
            case KeyEvent.KEYCODE_F9:
                killfeedOn = !killfeedOn;
                applyVisibility();
                return true;
            case KeyEvent.KEYCODE_F10:
                setHudHidden(!hudHidden);
                return true;
            case KeyEvent.KEYCODE_F11:
                if (overlayView != null)
                    overlayView.setShowNametags(!overlayView.isShowNametags());
                return true;
            case KeyEvent.KEYCODE_TAB:
                showScoreboard();
                return true;
            default:
                return false;
        }
    }

    private void cycleChatMode() {
        chatMode = (chatMode + 1) % 3;
        applyVisibility();
    }

    private void setHudHidden(boolean hidden) {
        hudHidden = hidden;
        applyVisibility();
    }

    private void applyVisibility() {
        if (chatView != null)
            chatView.setVisibility(!hudHidden && chatMode == 0 ? View.VISIBLE : View.GONE);
        if (statusView != null)
            statusView.setVisibility(!hudHidden && chatMode < 2 ? View.VISIBLE : View.GONE);
        if (actionBar != null)
            actionBar.setVisibility(hudHidden ? View.GONE : View.VISIBLE);
        if (restoreBtn != null)
            restoreBtn.setVisibility(hudHidden ? View.VISIBLE : View.GONE);
        if (statsView != null)
            statsView.setVisibility(statsOn && !hudHidden ? View.VISIBLE : View.GONE);
        if (gameTextView != null && hudHidden)
            gameTextView.setVisibility(View.GONE);
        if (overlayView != null) {
            overlayView.setHudHidden(hudHidden);
            overlayView.setShowKillfeed(killfeedOn && chatMode < 2);
            overlayView.setShowTextDraws(chatMode < 2);
        }
    }

    private Button makeBarButton(String label, float d, View.OnClickListener onClick) {
        Button b = new Button(activity);
        b.setText(label);
        b.setTextSize(10.5f);
        b.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        b.setTextColor(0xFFFFFFFF);
        b.setPadding((int) (10 * d), 0, (int) (10 * d), 0);
        b.setMinWidth(0);
        b.setMinimumWidth(0);
        b.setAllCaps(false);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0xAA0C1116);
        bg.setCornerRadius(5 * d);
        bg.setStroke((int) Math.max(1, d), 0x887BA7D6);
        b.setBackground(bg);
        b.setLayoutParams(new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, (int) (28 * d)));
        b.setOnClickListener(onClick);
        return b;
    }

    void updateOverlays(String overlays, String killfeed, String textDraws, String dlStatus, String dlTaskRaw) {
        if (overlayView != null)
            overlayView.update(overlays, killfeed, textDraws, composeDlStatus(dlStatus));

        if (dlTaskRaw != null && !dlTaskRaw.isEmpty()) {
            String[] p = dlTaskRaw.split("\n", 3);
            if (p.length == 3) {
                try {
                    final int seq = Integer.parseInt(p[0]);
                    final String urlStr = p[1];
                    final String destPath = p[2];
                    if (seq != activeDownloadSeq) {
                        activeDownloadSeq = seq;
                        startModelDownload(seq, urlStr, destPath);
                    }
                } catch (NumberFormatException ignored) {
                }
            }
        }
    }

    /**
     * While the Java HTTP downloader runs, native only knows the file
     * queue; substitute the live bytes/speed measured here into the
     * structured DL1 status the overlay banner parses.
     */
    private String composeDlStatus(String dlStatus) {
        if (!httpDlActive || dlStatus == null || !dlStatus.startsWith("DL1\t"))
            return dlStatus;
        String[] c = dlStatus.split("\t", -1);
        if (c.length < 7)
            return dlStatus;
        long total = httpDlTotal > 0 ? httpDlTotal : parseLongOr(c[5], -1);
        String name = httpDlName.isEmpty() ? c[3] : httpDlName;
        return "DL1\t" + c[1] + "\t" + c[2] + "\t" + name + "\t"
                + httpDlDone + "\t" + total + "\t" + httpDlSpeed;
    }

    private static long parseLongOr(String v, long fallback) {
        try {
            return Long.parseLong(v.trim());
        } catch (NumberFormatException e) {
            return fallback;
        }
    }

    private void startModelDownload(final int seq, final String urlStr, final String destPath) {
        new Thread(() -> {
            boolean ok = false;
            httpDlName = new File(destPath).getName();
            httpDlDone = 0;
            httpDlTotal = -1;
            httpDlSpeed = 0;
            httpDlActive = true;
            HttpURLConnection conn = null;
            InputStream in = null;
            FileOutputStream out = null;
            File tmpFile = null;
            try {
                File outFile = new File(destPath);
                if (outFile.getParentFile() != null)
                    outFile.getParentFile().mkdirs();
                tmpFile = new File(destPath + ".temp");
                URL url = new URL(urlStr);
                conn = (HttpURLConnection) url.openConnection();
                conn.setInstanceFollowRedirects(true);
                conn.setConnectTimeout(10000);
                conn.setReadTimeout(15000);
                conn.setRequestProperty("User-Agent", "SAMP/0.3");
                int code = conn.getResponseCode();
                if (code >= 200 && code < 300) {
                    long contentLength = conn.getContentLengthLong();
                    if (contentLength > 0)
                        httpDlTotal = contentLength;
                    in = conn.getInputStream();
                    out = new FileOutputStream(tmpFile);
                    byte[] buf = new byte[16384];
                    int n;
                    long startedMs = System.currentTimeMillis();
                    long lastSpeedMs = startedMs;
                    long lastSpeedBytes = 0;
                    while ((n = in.read(buf)) > 0) {
                        out.write(buf, 0, n);
                        httpDlDone += n;
                        long nowMs = System.currentTimeMillis();
                        if (nowMs - lastSpeedMs >= 250) {
                            long instant = (httpDlDone - lastSpeedBytes) * 1000L
                                    / Math.max(1, nowMs - lastSpeedMs);
                            // Smooth so the banner does not jitter per chunk.
                            httpDlSpeed = httpDlSpeed == 0 ? instant
                                    : (httpDlSpeed * 2 + instant) / 3;
                            lastSpeedMs = nowMs;
                            lastSpeedBytes = httpDlDone;
                        }
                    }
                    out.flush();
                    out.close();
                    out = null;
                    if (tmpFile.length() > 0) {
                        if (outFile.exists()) outFile.delete();
                        ok = tmpFile.renameTo(outFile) || outFile.exists();
                    }
                } else {
                    Log.w("SampDL", "HTTP " + code + " for " + urlStr);
                }
            } catch (Exception e) {
                Log.w("SampDL", "Download failed " + urlStr + " -> " + destPath + ": " + e.getMessage());
                ok = false;
            } finally {
                try { if (in != null) in.close(); } catch (Exception ignored) {}
                try { if (out != null) out.close(); } catch (Exception ignored) {}
                if (conn != null) conn.disconnect();
                if (!ok && tmpFile != null && tmpFile.exists()) tmpFile.delete();
            }
            httpDlActive = false;
            final boolean result = ok;
            handler.post(() -> host.onDownloadDone(seq, result));
        }, "samp-dl-http").start();
    }

    void update(String hud, String chatLinesRaw, String dialogRaw, String gameTextRaw, String extraRaw) {
        if (extraRaw != null && !extraRaw.isEmpty()) {
            String[] ep = extraRaw.split("\n", -1);
            if (ep.length >= 2) {
                try {
                    int seq = Integer.parseInt(ep[0].trim());
                    if (seq != lastAudioSeq) {
                        lastAudioSeq = seq;
                        String url = ep[1].trim();
                        if (audioPlayer != null) {
                            try { audioPlayer.stop(); } catch (Throwable ignored) {}
                            audioPlayer.release();
                            audioPlayer = null;
                        }
                        if (!url.isEmpty()) {
                            try {
                                audioPlayer = new MediaPlayer();
                                audioPlayer.setDataSource(url);
                                audioPlayer.setOnPreparedListener(MediaPlayer::start);
                                audioPlayer.prepareAsync();
                            } catch (Throwable t) {
                                Log.w("SampAudio", "stream failed: " + t.getMessage());
                            }
                        }
                    }
                } catch (NumberFormatException ignored) {}
            }
            if (ep.length >= 3 && overlayView != null) {
                boolean sel = "1".equals(ep[2].trim());
                overlayView.setSelectMode(sel, id -> host.onClickTextDraw(id));
            }
        }
        if (statsView != null && hud != null && statsOn) {
            String stats = "Network stats\n" + hud.replace(" | ", "\n")
                    + "\nF7 chat  F9 killfeed  F10 HUD";
            if (!stats.contentEquals(statsView.getText()))
                statsView.setText(stats);
        }
        if (statusView != null && hud != null) {
            if (!hud.contentEquals(statusView.getText()))
                statusView.setText(hud);
            // Remember the real server hostname so TAB doesn't switch to "Server closed the connection"
            String[] sp = hud.split("\\|");
            if (sp.length >= 2) {
                String candidate = sp[1].trim();
                int idx = candidate.lastIndexOf(" (ID ");
                if (idx > 0) candidate = candidate.substring(0, idx).trim();
                if (!candidate.isEmpty()
                        && !candidate.startsWith("Connecting")
                        && !candidate.startsWith("Connected")
                        && !candidate.startsWith("Starting")
                        && !candidate.startsWith("Server closed")
                        && !candidate.startsWith("Lost connection")
                        && !candidate.startsWith("Rejected")) {
                    lastHostName = candidate;
                }
            }
        }

        if (chatView != null && chatLinesRaw != null) {
            ArrayList<String> rawLines = new ArrayList<>();
            for (String line : chatLinesRaw.split("\n")) {
                if (!line.isEmpty())
                    rawLines.add(line);
            }
            ArrayList<String> stamps = stampChatLines(rawLines);
            int from = Math.max(0, rawLines.size() - chatPageSize);
            SpannableStringBuilder sb = new SpannableStringBuilder();
            boolean first = true;
            for (int i = from; i < rawLines.size(); i++) {
                String line = rawLines.get(i);
                int tab = line.indexOf('\t');
                int baseColor = Color.WHITE;
                String msg = line;
                if (tab == 6) {
                    try {
                        baseColor = 0xFF000000 | Integer.parseInt(line.substring(0, 6), 16);
                        msg = line.substring(7);
                    } catch (NumberFormatException ignored) {
                    }
                }
                if (!first)
                    sb.append('\n');
                first = false;
                if (timestampOn && i < stamps.size() && !stamps.get(i).isEmpty()) {
                    int st = sb.length();
                    sb.append(stamps.get(i)).append(' ');
                    sb.setSpan(new ForegroundColorSpan(0xFFAAAAAA), st, sb.length(),
                            Spannable.SPAN_EXCLUSIVE_EXCLUSIVE);
                }
                appendColored(sb, msg, baseColor);
            }
            chatView.setText(sb);
        }

        if (gameTextRaw != null && !gameTextRaw.isEmpty() && gameTextView != null) {
            String[] parts = gameTextRaw.split("\n", 4);
            if (parts.length == 4) {
                try {
                    int seq = Integer.parseInt(parts[0]);
                    int timeMs = Math.max(800, Math.min(10000, Integer.parseInt(parts[1])));
                    if (seq != lastGameTextSeq) {
                        lastGameTextSeq = seq;
                        gameTextView.setText(stripGameTextCodes(parts[3]));
                        gameTextView.setVisibility(View.VISIBLE);
                        handler.removeCallbacks(hideGameText);
                        handler.postDelayed(hideGameText, timeMs);
                    }
                } catch (NumberFormatException ignored) {
                }
            }
        }

        if (dialogRaw != null) {
            if (dialogRaw.isEmpty()) {
                if (sampDialog != null) {
                    dismissDialogOnly();
                }
                return;
            }
            String[] parts = dialogRaw.split("\n", 7);
            if (parts.length >= 6) {
                try {
                    int seq = Integer.parseInt(parts[0]);
                    int dlgId = Integer.parseInt(parts[1]);
                    int style = Integer.parseInt(parts[2]);
                    String caption = parts[3];
                    String btn1 = parts[4];
                    String btn2 = parts[5];
                    String info = parts.length >= 7 ? parts[6] : "";
                    if (seq != lastDialogSeq) {
                        lastDialogSeq = seq;
                        showPcDialog(dlgId, style, caption, btn1, btn2, info);
                    }
                } catch (NumberFormatException ignored) {
                }
            }
        }
    }

    /**
     * Client-side /timestamp: native chat has no times, so stamp each line
     * when it first appears. The deque appends at the end and drops from
     * the front; align the new list against the previous one by the
     * longest suffix/prefix overlap and only stamp the genuinely new tail.
     */
    private ArrayList<String> stampChatLines(ArrayList<String> lines) {
        int shift = prevChatLines.size();
        for (int cand = 0; cand <= prevChatLines.size(); cand++) {
            int overlap = Math.min(prevChatLines.size() - cand, lines.size());
            boolean match = true;
            for (int i = 0; i < overlap; i++) {
                if (!prevChatLines.get(cand + i).equals(lines.get(i))) {
                    match = false;
                    break;
                }
            }
            if (match) {
                shift = cand;
                break;
            }
        }
        String now = new java.text.SimpleDateFormat("[HH:mm:ss]", java.util.Locale.US)
                .format(new java.util.Date());
        ArrayList<String> stamps = new ArrayList<>();
        for (int i = 0; i < lines.size(); i++) {
            int prevIdx = shift + i;
            if (prevIdx < prevChatStamps.size())
                stamps.add(prevChatStamps.get(prevIdx));
            else
                stamps.add(now);
        }
        prevChatLines.clear();
        prevChatLines.addAll(lines);
        prevChatStamps.clear();
        prevChatStamps.addAll(stamps);
        return stamps;
    }

    private void showPcDialog(int dialogId, int style, String caption, String btn1, String btn2, String info) {
        dismissDialogOnly();
        if (activity.isFinishing() || activity.isDestroyed())
            return;
        ensureSampGuiLoaded();

        float d = activity.getResources().getDisplayMetrics().density;
        int screenW = activity.getResources().getDisplayMetrics().widthPixels;
        int screenH = activity.getResources().getDisplayMetrics().heightPixels;
        selectedListItem = 0;

        LinearLayout panel = new LinearLayout(activity);
        panel.setOrientation(LinearLayout.VERTICAL);
        GradientDrawable outerBg = new GradientDrawable();
        outerBg.setColor(0xD8050608);
        outerBg.setCornerRadius(0f);
        outerBg.setStroke((int) Math.max(1, d), 0xFF8C8C8C);
        panel.setBackground(outerBg);

        // 1:1 PC Caption bar from sampgui.png Rect(17, 269, 241, 287)
        FrameLayout capFrame = new FrameLayout(activity);
        if (sgCaption != null) {
            NineSliceDrawable capBg = nineSlice(sgCaption, 6, 4, 6f);
            capBg.setAlpha(217);
            capFrame.setBackground(capBg);
        } else {
            capFrame.setBackgroundColor(0xDD0A0A0A);
        }
        TextView titleView = new TextView(activity);
        SpannableStringBuilder titleSp = new SpannableStringBuilder();
        appendColored(titleSp, caption, 0xFFD2D2D2);
        titleView.setText(titleSp);
        titleView.setTextSize(12f);
        titleView.setTypeface(clientTypeface(true));
        titleView.setShadowLayer(1.5f, 1f, 1f, Color.BLACK);
        titleView.setSingleLine(true);
        titleView.setEllipsize(TextUtils.TruncateAt.END);
        titleView.setPadding((int) (8 * d), (int) (4 * d), (int) (8 * d), (int) (4 * d));
        capFrame.addView(titleView);
        panel.addView(capFrame, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        // Body area (sharp PC spacing)
        LinearLayout bodyWrap = new LinearLayout(activity);
        bodyWrap.setOrientation(LinearLayout.VERTICAL);
        bodyWrap.setPadding((int) (10 * d), (int) (8 * d), (int) (10 * d), (int) (8 * d));

        final EditText[] inputHolder = new EditText[1];
        int maxListH = (int) (screenH * 0.52f);

        if (style == 2 || style == 4 || style == 5) {
            // LIST / TABLIST / TABLIST_HEADERS using sampgui.png listbox + scrollbar + crimson highlight
            String[] rows = info.split("\n");
            int startRow = (style == 5 && rows.length > 0) ? 1 : 0;
            if (style == 5 && rows.length > 0) {
                bodyWrap.addView(makeTabRow(rows[0], true, false, 0xFFA9C4E4, d));
            }
            int scrollW = (int) (14 * d);
            LinearLayout listOuter = new LinearLayout(activity);
            listOuter.setOrientation(LinearLayout.HORIZONTAL);
            GradientDrawable lb = new GradientDrawable();
            lb.setColor(0x99000000);
            lb.setCornerRadius(0f);
            lb.setStroke((int) Math.max(1, d), 0xFFB0B0B0);
            listOuter.setBackground(lb);
            int p = (int) Math.max(1, d);
            listOuter.setPadding(p, p, p, p);

            FrameLayout listFrame = new FrameLayout(activity);
            if (sgListBg != null) {
                NineSliceDrawable listBg = nineSlice(sgListBg, 8, 8, 8f);
                listBg.setAlpha(217);
                listFrame.setBackground(listBg);
            }
            ScrollView sc = new ScrollView(activity);
            sc.setVerticalScrollBarEnabled(false);
            LinearLayout listBox = new LinearLayout(activity);
            listBox.setOrientation(LinearLayout.VERTICAL);

            final LinearLayout[] rowViews = new LinearLayout[Math.max(0, rows.length - startRow)];
            for (int r = startRow; r < rows.length; r++) {
                final int itemIndex = r - startRow;
                final LinearLayout rv = makeTabRow(rows[r], false, itemIndex == 0, 0xFFFFFFFF, d);
                rv.setOnClickListener(v -> {
                    long nowMs = System.currentTimeMillis();
                    boolean doubleClick = itemIndex == lastRowClicked && nowMs - lastRowClickMs < 450;
                    lastRowClicked = itemIndex;
                    lastRowClickMs = nowMs;
                    selectedListItem = itemIndex;
                    for (int k = 0; k < rowViews.length; k++) {
                        if (rowViews[k] != null)
                            rowViews[k].setBackgroundColor(k == itemIndex ? 0xCC8A0C12 : 0x00000000);
                    }
                    if (doubleClick) {
                        dismissDialogOnly();
                        host.onSendDialogResponse(dialogId, 1, itemIndex, "");
                    }
                });
                rowViews[itemIndex] = rv;
                listBox.addView(rv, new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            }
            sc.addView(listBox);
            listFrame.addView(sc, new FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
            listOuter.addView(listFrame, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));
            listOuter.addView(makeSampScrollbar(sc, listBox, scrollW, maxListH, d),
                    new LinearLayout.LayoutParams(scrollW, ViewGroup.LayoutParams.MATCH_PARENT));

            int estH = Math.min(maxListH, Math.max((int) (110 * d), rowViews.length * (int) (24 * d)));
            bodyWrap.addView(listOuter, new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, estH));
        } else {
            // MSGBOX / INPUT / PASSWORD
            ScrollView bodyScroll = new ScrollView(activity);
            LinearLayout content = new LinearLayout(activity);
            content.setOrientation(LinearLayout.VERTICAL);

            TextView body = new TextView(activity);
            SpannableStringBuilder bsp = new SpannableStringBuilder();
            appendColored(bsp, info, 0xFFBEBEBE);
            body.setText(bsp);
            body.setTextSize(11.5f);
            body.setTypeface(clientTypeface(true));
            body.setShadowLayer(1.5f, 1f, 1f, Color.BLACK);
            body.setLineSpacing(0f, 1.12f);
            content.addView(body);
            bodyScroll.addView(content);
            bodyWrap.addView(bodyScroll, new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

            if (style == 1 || style == 3) {
                EditText et = new EditText(activity);
                et.setSingleLine(true);
                et.setTextColor(Color.WHITE);
                et.setHintTextColor(0xFF777777);
                et.setTextSize(12f);
                et.setInputType(style == 3
                        ? (InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD)
                        : InputType.TYPE_CLASS_TEXT);
                if (sgEditBg != null) {
                    et.setBackground(nineSlice(sgEditBg, 6, 6, 6f));
                } else {
                    GradientDrawable inBg = new GradientDrawable();
                    inBg.setColor(0xDD000000);
                    inBg.setCornerRadius(0f);
                    inBg.setStroke((int) Math.max(1, d), 0xFFAAAAAA);
                    et.setBackground(inBg);
                }
                et.setPadding((int) (8 * d), (int) (5 * d), (int) (8 * d), (int) (5 * d));
                LinearLayout.LayoutParams etParams = new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT, (int) (32 * d));
                etParams.topMargin = (int) (8 * d);
                bodyWrap.addView(et, etParams);
                inputHolder[0] = et;
                et.setOnEditorActionListener((v, actionId, event) -> {
                    dismissDialogOnly();
                    host.onSendDialogResponse(dialogId, 1, selectedListItem, et.getText().toString());
                    return true;
                });
            }
        }
        panel.addView(bodyWrap);

        // PC-style button row using sampgui.png button sprite Rect(0, 0, 136, 54)
        LinearLayout btnRow = new LinearLayout(activity);
        btnRow.setOrientation(LinearLayout.HORIZONTAL);
        btnRow.setGravity(Gravity.CENTER);
        LinearLayout.LayoutParams rowParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rowParams.bottomMargin = (int) (8 * d);

        Button b1 = makeDialogButton(btn1.isEmpty() ? "OK" : btn1, d);
        b1.setOnClickListener(v -> {
            String txt = inputHolder[0] != null ? inputHolder[0].getText().toString() : "";
            dismissDialogOnly();
            host.onSendDialogResponse(dialogId, 1, selectedListItem, txt);
        });
        btnRow.addView(b1);

        if (btn2 != null && !btn2.isEmpty()) {
            View gap = new View(activity);
            btnRow.addView(gap, new LinearLayout.LayoutParams((int) (8 * d), 1));
            Button b2 = makeDialogButton(btn2, d);
            b2.setOnClickListener(v -> {
                String txt = inputHolder[0] != null ? inputHolder[0].getText().toString() : "";
                dismissDialogOnly();
                host.onSendDialogResponse(dialogId, 0, selectedListItem, txt);
            });
            btnRow.addView(b2);
        }
        panel.addView(btnRow, rowParams);

        host.onTypingChanged(true);
        sampDialog = new Dialog(activity);
        sampDialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
        sampDialog.setContentView(panel);
        sampDialog.setCancelable(btn2 != null && !btn2.isEmpty());
        sampDialog.setCanceledOnTouchOutside(false);
        sampDialog.setOnCancelListener(dlg -> {
            String txt = inputHolder[0] != null ? inputHolder[0].getText().toString() : "";
            host.onSendDialogResponse(dialogId, 0, selectedListItem, txt);
        });
        sampDialog.setOnDismissListener(dlg -> {
            sampDialog = null;
            host.onTypingChanged(false);
        });
        Window w = sampDialog.getWindow();
        if (w != null) {
            w.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            w.setDimAmount(0f);
            int targetW = (style == 2 || style == 4 || style == 5)
                    ? Math.min((int) (screenW * 0.56f), (int) (560 * d))
                    : Math.min((int) (screenW * 0.52f), (int) (460 * d));
            w.setLayout(targetW, ViewGroup.LayoutParams.WRAP_CONTENT);
            if (inputHolder[0] != null)
                w.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_VISIBLE);
        }
        sampDialog.show();
        if (inputHolder[0] != null)
            inputHolder[0].requestFocus();
    }

    private LinearLayout makeTabRow(String raw, boolean header, boolean selected, int defColor, float d) {
        LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setPadding((int) (6 * d), (int) (3 * d), (int) (6 * d), (int) (3 * d));
        row.setBackgroundColor(selected ? 0xCC8A0C12 : 0x00000000);
        String[] cols = raw.split("\t", -1);
        for (int c = 0; c < cols.length; c++) {
            TextView tv = new TextView(activity);
            SpannableStringBuilder sp = new SpannableStringBuilder();
            appendColored(sp, cols[c], defColor);
            tv.setText(sp);
            tv.setTextSize(11f);
            tv.setTypeface(clientTypeface(header || selected));
            tv.setShadowLayer(1.5f, 0.8f, 0.8f, Color.BLACK);
            tv.setSingleLine(true);
            tv.setEllipsize(TextUtils.TruncateAt.END);
            float wt = (cols.length == 1) ? 1f : (c == 0 ? 1.5f : 1f);
            tv.setLayoutParams(new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, wt));
            row.addView(tv);
        }
        return row;
    }

    private LinearLayout makeSampScrollbar(ScrollView sc, LinearLayout list, int scrollW, int estH, float d) {
        LinearLayout sbCol = new LinearLayout(activity);
        sbCol.setOrientation(LinearLayout.VERTICAL);
        sbCol.setBackgroundColor(0xCC0A0A0A);
        if (sgScrollUp != null) {
            ImageView up = new ImageView(activity);
            up.setImageBitmap(sgScrollUp);
            up.setScaleType(ImageView.ScaleType.FIT_XY);
            up.setOnClickListener(v -> sc.smoothScrollBy(0, -(int) (90 * d)));
            sbCol.addView(up, new LinearLayout.LayoutParams(scrollW, scrollW));
        }
        FrameLayout trackBox = new FrameLayout(activity);
        if (sgScrollTrack != null) {
            ImageView tr = new ImageView(activity);
            tr.setImageBitmap(sgScrollTrack);
            tr.setScaleType(ImageView.ScaleType.FIT_XY);
            trackBox.addView(tr, new FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        }
        final View thumbView;
        if (sgScrollThumb != null) {
            View th = new View(activity);
            // Vertical 9-slice: end caps fixed, middle stretches with list size.
            int capY = Math.max(1, Math.round(6f * d));
            th.setBackground(new NineSliceDrawable(sgScrollThumb,
                    Math.max(1, sgScrollThumb.getWidth() / 2 - 1), 6,
                    Math.max(1, scrollW / 2 - 1), capY));
            thumbView = th;
        } else {
            View th = new View(activity);
            th.setBackgroundColor(0xFFB8B8B8);
            thumbView = th;
        }
        final int thumbH = Math.max((int) (22 * d), (int) (estH * 0.22f));
        final FrameLayout.LayoutParams thumbLp = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, thumbH);
        trackBox.addView(thumbView, thumbLp);
        sc.setOnScrollChangeListener((v, scrollX, scrollY, oldScrollX, oldScrollY) -> {
            int maxScroll = Math.max(1, list.getHeight() - sc.getHeight());
            int avail = Math.max(0, trackBox.getHeight() - thumbH);
            thumbLp.topMargin = Math.min(avail, Math.max(0, Math.round(avail * (scrollY / (float) maxScroll))));
            thumbView.setLayoutParams(thumbLp);
        });
        sbCol.addView(trackBox, new LinearLayout.LayoutParams(scrollW, 0, 1f));
        if (sgScrollDown != null) {
            ImageView dn = new ImageView(activity);
            dn.setImageBitmap(sgScrollDown);
            dn.setScaleType(ImageView.ScaleType.FIT_XY);
            dn.setOnClickListener(v -> sc.smoothScrollBy(0, (int) (90 * d)));
            sbCol.addView(dn, new LinearLayout.LayoutParams(scrollW, scrollW));
        }
        return sbCol;
    }

    private Button makeDialogButton(String text, float d) {
        Button b = new Button(activity);
        SpannableStringBuilder sp = new SpannableStringBuilder();
        appendColored(sp, text, 0xFFDCDCDC);
        b.setText(sp);
        b.setAllCaps(false);
        b.setTextSize(11f);
        b.setTypeface(clientTypeface(true));
        b.setShadowLayer(1.5f, 1f, 1f, Color.BLACK);
        b.setMinWidth((int) (88 * d));
        b.setMinimumHeight(0);
        b.setPadding((int) (14 * d), 0, (int) (14 * d), 0);
        if (sgButton != null) {
            NineSliceDrawable normal = nineSlice(sgButton, 10, 8, 10f);
            NineSliceDrawable pressed = nineSlice(sgButton, 10, 8, 10f);
            pressed.setColorFilter(new LightingColorFilter(0xFF8A8A8A, 0x00000000));
            StateListDrawable states = new StateListDrawable();
            states.addState(new int[]{android.R.attr.state_pressed}, pressed);
            states.addState(new int[]{}, normal);
            b.setBackground(states);
        } else {
            GradientDrawable bg = new GradientDrawable();
            bg.setColor(0xDD1A1A1A);
            bg.setCornerRadius(0f);
            bg.setStroke((int) Math.max(1, d), 0xFFBBBBBB);
            b.setBackground(bg);
        }
        b.setLayoutParams(new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, (int) (28 * d)));
        return b;
    }

    private void showChatInput() {
        if (chatInputDialog != null || activity.isFinishing() || activity.isDestroyed())
            return;
        final EditText input = new EditText(activity);
        input.setSingleLine(true);
        input.setHint("Type chat or /command");
        input.setInputType(InputType.TYPE_CLASS_TEXT);
        int pad = (int) (14 * activity.getResources().getDisplayMetrics().density);
        input.setPadding(pad, pad, pad, pad);

        host.onTypingChanged(true);
        chatInputDialog = new AlertDialog.Builder(activity)
                .setTitle("SA-MP Chat")
                .setView(input)
                .setPositiveButton("Send", (d, w) -> {
                    String text = input.getText().toString().trim();
                    if (!text.isEmpty()) {
                        chatHistory.add(text);
                        chatHistoryIdx = -1;
                        if (text.equals("/q") || text.equals("/quit")) {
                            activity.finish();
                        } else if (!handleClientCommand(text)) {
                            host.onSendChat(text);
                        }
                    }
                })
                .setNegativeButton("Cancel", null)
                .create();
        chatInputDialog.setOnDismissListener(d -> {
            chatInputDialog = null;
            host.onTypingChanged(false);
        });
        input.setOnKeyListener((v, keyCode, event) -> {
            if (event.getAction() != KeyEvent.ACTION_DOWN || chatHistory.isEmpty())
                return false;
            if (keyCode == KeyEvent.KEYCODE_DPAD_UP) {
                chatHistoryIdx = chatHistoryIdx < 0 ? chatHistory.size() - 1
                        : Math.max(0, chatHistoryIdx - 1);
                input.setText(chatHistory.get(chatHistoryIdx));
                input.setSelection(input.getText().length());
                return true;
            }
            if (keyCode == KeyEvent.KEYCODE_DPAD_DOWN && chatHistoryIdx >= 0) {
                chatHistoryIdx++;
                if (chatHistoryIdx >= chatHistory.size()) {
                    chatHistoryIdx = -1;
                    input.setText("");
                } else {
                    input.setText(chatHistory.get(chatHistoryIdx));
                    input.setSelection(input.getText().length());
                }
                return true;
            }
            return false;
        });
        chatInputDialog.show();
        input.requestFocus();
        if (chatInputDialog.getWindow() != null)
            chatInputDialog.getWindow().setSoftInputMode(
                    WindowManager.LayoutParams.SOFT_INPUT_STATE_VISIBLE);
    }

    /**
     * PC client-side chat commands, handled locally like the real client
     * (never sent to the server): /pagesize 10-20, /fontsize -3..5,
     * /timestamp. Returns true when consumed.
     */
    private boolean handleClientCommand(String text) {
        String lower = text.toLowerCase(java.util.Locale.US);
        if (lower.equals("/timestamp")) {
            timestampOn = !timestampOn;
            return true;
        }
        if (lower.startsWith("/pagesize")) {
            int v = parseIntOr(text.substring("/pagesize".length()).trim(), -1);
            if (v >= 10 && v <= 20)
                chatPageSize = v;
            return true;
        }
        if (lower.startsWith("/fontsize")) {
            int v = parseIntOr(text.substring("/fontsize".length()).trim(), 99);
            if (v >= -3 && v <= 5) {
                chatFontSize = 11.5f + v;
                if (chatView != null)
                    chatView.setTextSize(chatFontSize);
            }
            return true;
        }
        return false;
    }

    private static int parseIntOr(String v, int fallback) {
        try {
            return Integer.parseInt(v);
        } catch (NumberFormatException e) {
            return fallback;
        }
    }

    /**
     * 9-slice draw of a sampgui.png sprite: corners keep a fixed on-screen
     * size and only the edges/center stretch, so borders never fatten or
     * thin out with dialog width. That fixed-size border is the DXUT
     * inScaled=false semantics the PC dialog uses (elements are not scaled
     * by the resolution factor); caption/button heights are likewise fixed
     * dp in the layouts below.
     */
    static final class NineSliceDrawable extends Drawable {
        private final Bitmap bmp;
        private final int srcCornerX;
        private final int srcCornerY;
        private final int dstCornerX;
        private final int dstCornerY;
        private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG);
        private final Rect src = new Rect();
        private final Rect dst = new Rect();
        private int alpha = 255;

        NineSliceDrawable(Bitmap bmp, int srcCornerX, int srcCornerY,
                          int dstCornerX, int dstCornerY) {
            this.bmp = bmp;
            this.srcCornerX = Math.max(1, Math.min(srcCornerX, bmp.getWidth() / 2));
            this.srcCornerY = Math.max(1, Math.min(srcCornerY, bmp.getHeight() / 2));
            this.dstCornerX = Math.max(1, dstCornerX);
            this.dstCornerY = Math.max(1, dstCornerY);
        }

        @Override
        public void draw(Canvas canvas) {
            Rect b = getBounds();
            int w = b.width(), h = b.height();
            if (w <= 0 || h <= 0)
                return;
            int sw = bmp.getWidth(), sh = bmp.getHeight();
            int dcx = Math.min(dstCornerX, w / 2);
            int dcy = Math.min(dstCornerY, h / 2);
            int[] sx = {0, srcCornerX, sw - srcCornerX, sw};
            int[] sy = {0, srcCornerY, sh - srcCornerY, sh};
            int[] dx = {b.left, b.left + dcx, b.right - dcx, b.right};
            int[] dy = {b.top, b.top + dcy, b.bottom - dcy, b.bottom};
            paint.setAlpha(alpha);
            for (int row = 0; row < 3; row++) {
                for (int col = 0; col < 3; col++) {
                    if (dx[col + 1] <= dx[col] || dy[row + 1] <= dy[row])
                        continue;
                    src.set(sx[col], sy[row], sx[col + 1], sy[row + 1]);
                    dst.set(dx[col], dy[row], dx[col + 1], dy[row + 1]);
                    canvas.drawBitmap(bmp, src, dst, paint);
                }
            }
        }

        @Override
        public void setAlpha(int a) {
            alpha = a;
            invalidateSelf();
        }

        @Override
        public void setColorFilter(android.graphics.ColorFilter cf) {
            paint.setColorFilter(cf);
            invalidateSelf();
        }

        @Override
        @SuppressWarnings("deprecation")
        public int getOpacity() {
            return android.graphics.PixelFormat.TRANSLUCENT;
        }
    }

    private NineSliceDrawable nineSlice(Bitmap bmp, int srcCx, int srcCy, float dstDp) {
        int dst = Math.max(1, Math.round(dstDp
                * activity.getResources().getDisplayMetrics().density));
        return new NineSliceDrawable(bmp, srcCx, srcCy, dst, dst);
    }

    private void ensureSampGuiLoaded() {
        if (sampGuiLoaded) return;
        sampGuiLoaded = true;
        File base = activity.getExternalFilesDir(null);
        File root = (base != null && base.getParentFile() != null) ? base.getParentFile() : base;
        File f = null;
        File[] candidates = new File[] {
                root != null ? new File(root, "sampgui.png") : null,
                root != null ? new File(root, "SAMP/sampgui.png") : null,
                base != null ? new File(base, "sampgui.png") : null,
                new File("/storage/emulated/0/Android/data/com.sampmobile.shy/sampgui.png")
        };
        for (File c : candidates) {
            if (c != null && c.exists() && c.length() > 0) {
                f = c;
                break;
            }
        }
        if (f == null) return;
        try {
            Bitmap atlas = BitmapFactory.decodeFile(f.getAbsolutePath());
            if (atlas == null || atlas.getWidth() < 300 || atlas.getHeight() < 300) return;
            float sx = atlas.getWidth() / 512f;
            float sy = atlas.getHeight() / 512f;
            sgCaption = cropScaled(atlas, 17, 269, 241, 287, sx, sy);
            sgButton = cropScaled(atlas, 0, 0, 136, 54, sx, sy);
            sgEditBg = cropScaled(atlas, 7, 81, 247, 123, sx, sy);
            sgListBg = cropScaled(atlas, 7, 123, 241, 265, sx, sy);
            sgScrollUp = cropScaled(atlas, 243, 124, 265, 144, sx, sy);
            sgScrollTrack = cropScaled(atlas, 243, 144, 265, 155, sx, sy);
            sgScrollDown = cropScaled(atlas, 243, 155, 265, 176, sx, sy);
            sgScrollThumb = cropScaled(atlas, 266, 123, 286, 167, sx, sy);
            atlas.recycle();
        } catch (Throwable t) {
            Log.w("SampGUI", "Failed to load sampgui.png: " + t.getMessage());
        }
    }

    private static Bitmap cropScaled(Bitmap src, int l, int t, int r, int b, float sx, float sy) {
        int x = Math.max(0, Math.round(l * sx));
        int y = Math.max(0, Math.round(t * sy));
        int w = Math.max(1, Math.min(src.getWidth() - x, Math.round((r - l) * sx)));
        int h = Math.max(1, Math.min(src.getHeight() - y, Math.round((b - t) * sy)));
        return Bitmap.createBitmap(src, x, y, w, h);
    }

    void showScoreboardWithData(String raw) {
        if (scoreDialog != null || activity.isFinishing() || activity.isDestroyed())
            return;
        ensureSampGuiLoaded();
        float d = activity.getResources().getDisplayMetrics().density;
        int screenW = activity.getResources().getDisplayMetrics().widthPixels;
        int screenH = activity.getResources().getDisplayMetrics().heightPixels;
        // Exact PC 800x600 aspect ratio (wide landscape box, using raw Dialog so Android doesn't clamp width)
        int panelH = (int) (screenH * 0.72f);
        int panelW = Math.min((int) (screenW * 0.74f), Math.round(panelH * (800f / 600f)));
        int headerH = (int) (38 * d);
        int listH = Math.max((int) (140 * d), panelH - headerH);
        int scrollW = (int) (14 * d);

        // Use remembered real hostname so disconnected state doesn't overwrite it
        String hostTitle = lastHostName;
        int onlineCount = 0;
        if (statusView != null) {
            String st = statusView.getText().toString();
            for (String seg : st.split("\\|")) {
                String t = seg.trim();
                if (t.endsWith(" online")) {
                    try { onlineCount = Integer.parseInt(t.replace(" online", "").trim()); }
                    catch (NumberFormatException ignored) {}
                }
            }
        }

        String[] lines = (raw != null && !raw.isEmpty()) ? raw.split("\n") : new String[0];
        int rowCount = 0;
        for (String ln : lines) if (!ln.isEmpty()) rowCount++;
        int shownPlayers = Math.max(onlineCount, rowCount);

        // Sharp-corner outer container (exact PC SA-MP ScoreBoard: no rounded corners, no footer Close button)
        LinearLayout panel = new LinearLayout(activity);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setBackgroundColor(0xB8000000);

        // Header bar (hostname left, Players: N right)
        LinearLayout titleRow = new LinearLayout(activity);
        titleRow.setOrientation(LinearLayout.HORIZONTAL);
        titleRow.setGravity(Gravity.CENTER_VERTICAL);
        titleRow.setPadding((int) (8 * d), (int) (4 * d), (int) (8 * d), (int) (2 * d));

        TextView hostTv = new TextView(activity);
        hostTv.setText(hostTitle);
        hostTv.setTextColor(0xFFEAEAEA);
        hostTv.setTextSize(10.5f);
        hostTv.setTypeface(clientTypeface(true));
        hostTv.setShadowLayer(2f, 1f, 1f, Color.BLACK);
        hostTv.setSingleLine(true);
        hostTv.setEllipsize(TextUtils.TruncateAt.END);
        hostTv.setPadding(0, 0, (int) (16 * d), 0);
        titleRow.addView(hostTv, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        TextView countTv = new TextView(activity);
        countTv.setText("Players: " + shownPlayers);
        countTv.setTextColor(0xFFEAEAEA);
        countTv.setTextSize(10.5f);
        countTv.setTypeface(clientTypeface(true));
        countTv.setShadowLayer(2f, 1f, 1f, Color.BLACK);
        titleRow.addView(countTv);
        panel.addView(titleRow);

        // Blue-gray lowercase column headers matching PC ScoreBoard.cpp (id | name | score | ping)
        LinearLayout colHdr = new LinearLayout(activity);
        colHdr.setOrientation(LinearLayout.HORIZONTAL);
        colHdr.setPadding((int) (6 * d), (int) (1 * d), scrollW + (int) (4 * d), (int) (3 * d));
        colHdr.addView(makeScoreCell("id", 0xFF8CAAD6, true, 0.085f));
        colHdr.addView(makeScoreCell("name", 0xFF8CAAD6, true, 0.4375f));
        colHdr.addView(makeScoreCell("score", 0xFF8CAAD6, true, 0.2656f));
        colHdr.addView(makeScoreCell("ping", 0xFF8CAAD6, true, 0.2119f));
        panel.addView(colHdr);

        // List area backed directly by sampgui.png Rect(7,123,241,265) + PC scrollbar strip on right
        LinearLayout listOuter = new LinearLayout(activity);
        listOuter.setOrientation(LinearLayout.HORIZONTAL);
        GradientDrawable listBorder = new GradientDrawable();
        listBorder.setColor(0x99000000);
        listBorder.setCornerRadius(0f);
        listBorder.setStroke((int) Math.max(1, d), 0xFFB0B0B0);
        listOuter.setBackground(listBorder);
        int padB = (int) Math.max(1, d);
        listOuter.setPadding(padB, padB, padB, padB);

        FrameLayout listFrame = new FrameLayout(activity);
        if (sgListBg != null) {
            NineSliceDrawable listBg = nineSlice(sgListBg, 8, 8, 8f);
            listBg.setAlpha(224);
            listFrame.setBackground(listBg);
        }

        ScrollView sc = new ScrollView(activity);
        sc.setVerticalScrollBarEnabled(false); // PC scrollbar is rendered explicitly on right from sampgui.png
        LinearLayout list = new LinearLayout(activity);
        list.setOrientation(LinearLayout.VERTICAL);

        final LinearLayout[] rowRefs = new LinearLayout[Math.max(1, rowCount)];
        int rIdx = 0;
        for (String line : lines) {
            if (line.isEmpty()) continue;
            String[] cols = line.split("\t", 5);
            if (cols.length < 3) continue;
            int col = Color.WHITE;
            try { col = 0xFF000000 | Integer.parseInt(cols[1], 16); } catch (NumberFormatException ignored) {}
            String score = cols.length >= 4 ? cols[3] : "0";
            String ping = cols.length >= 5 ? cols[4] : "0";

            final int myIdx = rIdx;
            final LinearLayout row = new LinearLayout(activity);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setPadding((int) (5 * d), (int) (2 * d), (int) (4 * d), (int) (2 * d));
            // Classic SA-MP crimson-red selected row highlight (exact match to PC screenshot)
            row.setBackgroundColor(myIdx == 0 ? 0xCC8A0C12 : 0x00000000);
            row.addView(makeScoreCell(cols[0], myIdx == 0 ? Color.WHITE : col, myIdx == 0, 0.085f));
            row.addView(makeScoreCell(cols[2], myIdx == 0 ? Color.WHITE : col, myIdx == 0, 0.4375f));
            row.addView(makeScoreCell(score, myIdx == 0 ? Color.WHITE : col, myIdx == 0, 0.2656f));
            row.addView(makeScoreCell(ping, myIdx == 0 ? Color.WHITE : col, myIdx == 0, 0.2119f));
            final int rowPlayerId;
            int parsedPid = -1;
            try { parsedPid = Integer.parseInt(cols[0].trim()); } catch (NumberFormatException ignored) {}
            rowPlayerId = parsedPid;
            row.setOnClickListener(v -> {
                long nowMs = System.currentTimeMillis();
                boolean doubleClick = myIdx == lastRowClicked && nowMs - lastRowClickMs < 450;
                lastRowClicked = myIdx;
                lastRowClickMs = nowMs;
                for (int k = 0; k < rowRefs.length; k++) {
                    if (rowRefs[k] != null)
                        rowRefs[k].setBackgroundColor(k == myIdx ? 0xCC8A0C12 : 0x00000000);
                }
                if (doubleClick && rowPlayerId >= 0)
                    host.onClickPlayer(rowPlayerId);
            });
            rowRefs[rIdx++] = row;
            list.addView(row);
        }
        sc.addView(list);
        listFrame.addView(sc, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        listOuter.addView(listFrame, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));

        // PC scrollbar strip from sampgui.png (up arrow / track + thumb / down arrow)
        listOuter.addView(makeSampScrollbar(sc, list, scrollW, listH, d),
                new LinearLayout.LayoutParams(scrollW, ViewGroup.LayoutParams.MATCH_PARENT));

        panel.addView(listOuter, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, listH));

        host.onTypingChanged(true);
        scoreDialog = new Dialog(activity);
        scoreDialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
        scoreDialog.setContentView(panel);
        scoreDialog.setCancelable(true);
        scoreDialog.setCanceledOnTouchOutside(true);
        scoreDialog.setOnDismissListener(dlg -> {
            scoreDialog = null;
            host.onTypingChanged(false);
        });
        Window sw = scoreDialog.getWindow();
        if (sw != null) {
            sw.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            sw.setDimAmount(0f);
            sw.setLayout(panelW, ViewGroup.LayoutParams.WRAP_CONTENT);
        }
        scoreDialog.show();
    }

    private TextView makeScoreCell(String text, int color, boolean header, float weight) {
        TextView tv = new TextView(activity);
        tv.setText(text);
        tv.setTextColor(color);
        tv.setTextSize(10.5f);
        tv.setTypeface(clientTypeface(header));
        tv.setShadowLayer(1.5f, 0.8f, 0.8f, Color.BLACK);
        tv.setSingleLine(true);
        tv.setEllipsize(TextUtils.TruncateAt.END);
        tv.setLayoutParams(new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, weight));
        return tv;
    }

    private void showScoreboard() {
        if (activity instanceof GameActivity)
            ((GameActivity) activity).openSampScoreboard();
    }

    private void dismissDialogOnly() {
        if (sampDialog != null) {
            sampDialog.dismiss();
            sampDialog = null;
        }
    }

    void dismissAll() {
        handler.removeCallbacks(hideGameText);
        dismissDialogOnly();
        if (scoreDialog != null) {
            scoreDialog.dismiss();
            scoreDialog = null;
        }
        if (chatInputDialog != null) {
            chatInputDialog.dismiss();
            chatInputDialog = null;
        }
    }

    /** Appends SA-MP text with embedded {RRGGBB} hex colors into a SpannableStringBuilder. */
    private static void appendColored(SpannableStringBuilder out, String text, int defaultColor) {
        if (text == null || text.isEmpty())
            return;
        int curColor = defaultColor;
        int i = 0;
        int segStart = 0;
        int len = text.length();
        while (i < len) {
            if (text.charAt(i) == '{' && i + 7 < len && text.charAt(i + 7) == '}') {
                String hex = text.substring(i + 1, i + 7);
                int parsed = parseHex6(hex);
                if (parsed >= 0) {
                    if (i > segStart) {
                        int s = out.length();
                        out.append(text, segStart, i);
                        out.setSpan(new ForegroundColorSpan(curColor), s, out.length(),
                                Spannable.SPAN_EXCLUSIVE_EXCLUSIVE);
                    }
                    curColor = 0xFF000000 | parsed;
                    i += 8;
                    segStart = i;
                    continue;
                }
            }
            i++;
        }
        if (len > segStart) {
            int s = out.length();
            out.append(text, segStart, len);
            out.setSpan(new ForegroundColorSpan(curColor), s, out.length(),
                    Spannable.SPAN_EXCLUSIVE_EXCLUSIVE);
        }
    }

    private static int parseHex6(String hex) {
        try {
            return Integer.parseInt(hex, 16);
        } catch (NumberFormatException e) {
            return -1;
        }
    }

    private static String stripGameTextCodes(String s) {
        return s.replaceAll("~[a-zA-Z]~", "");
    }
}
