package mu.alma.gtasa.port;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.view.View;
import android.view.MotionEvent;

import java.io.File;

/**
 * Hardware-accelerated VSYNC overlay for SA-MP 0.3.DL-R1 (1:1 PC visuals):
 *  - Smooth 60-120 FPS projected 3D player nametags (sharp 1px black border, PC red HP #B92228 / #4B0B14,
 *    armour #C8C8C8 / #222222, crisp 4-way outlined Name (ID) & ChatBubble)
 *  - Projected 3D Text Labels ({RRGGBB} colors supported)
 *  - 2D TextDraws (scaled from SA-MP 640x480 virtual canvas)
 *  - 1:1 PC Killfeed using user's gtaweap3.ttf weapon icon glyphs (exact ReSAMP DeathWindow.cpp map)
 *  - Loads sampaux3.ttf & gtaweap3.ttf directly from the game folder when present
 */
final class SampOverlayView extends View {

    private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint outlinePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint weapPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint weapBgPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint barBorderPaint = new Paint();
    private final Paint barBgPaint = new Paint();
    private final Paint barFillPaint = new Paint();
    private final Paint panelPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint borderPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF rect = new RectF();

    private Typeface auxFont;
    private Typeface weaponFont;
    private boolean fontsLoaded = false;

    private String overlayRaw = "";
    private String killfeedRaw = "";
    private String textDrawRaw = "";
    private String dlStatus = "";
    // PC interface toggles (F7 cycle / F9 killfeed / F10 hide interface,
    // nametags via long-press HUD or F11). Download banner stays visible
    // under F10 so a model download is never silently hidden on touch.
    private boolean showNametags = true;
    private boolean showKillfeed = true;
    private boolean showTextDraws = true;
    private boolean hudHidden = false;
    void setShowNametags(boolean on) { showNametags = on; postInvalidateOnAnimation(); }
    boolean isShowNametags() { return showNametags; }
    void setShowKillfeed(boolean on) { showKillfeed = on; postInvalidateOnAnimation(); }
    void setShowTextDraws(boolean on) { showTextDraws = on; postInvalidateOnAnimation(); }
    void setHudHidden(boolean on) { hudHidden = on; postInvalidateOnAnimation(); }
    private boolean selectMode = false;
    private java.util.function.IntConsumer clickListener;
    void setSelectMode(boolean on, java.util.function.IntConsumer listener) {
        selectMode = on;
        clickListener = listener;
        setClickable(on);
    }
    @Override
    public boolean onTouchEvent(MotionEvent e) {
        if (!selectMode || clickListener == null) return false;
        if (e.getAction() != MotionEvent.ACTION_UP) return true;
        float w = getWidth(), h = getHeight();
        int hitId = -1;
        for (String line : textDrawRaw.split("\n")) {
            if (line.isEmpty()) continue;
            String[] c = line.split("\t", -1);
            if (c.length < 13) continue;
            try {
                if (Integer.parseInt(c[12]) == 0) continue;
                float tx = Float.parseFloat(c[0]) * w;
                float ty = Float.parseFloat(c[1]) * h;
                float lw = Math.max(40f, Float.parseFloat(c[7]) * w);
                float lh = Math.max(24f, Float.parseFloat(c[8]) * h);
                int flags = Integer.parseInt(c[6]);
                float bx = tx;
                if ((flags & 4) != 0) bx = tx - lw / 2f;
                else if ((flags & 8) != 0) bx = tx - lw;
                if (e.getX() >= bx && e.getX() <= bx + lw && e.getY() >= ty && e.getY() <= ty + lh)
                    hitId = Integer.parseInt(c[11]);
            } catch (NumberFormatException ignored) {}
        }
        clickListener.accept(hitId);
        return true;
    }

    SampOverlayView(Context context) {
        super(context);
        float d = context.getResources().getDisplayMetrics().density;
        textPaint.setTypeface(Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD));
        textPaint.setTextSize(11f * d);
        outlinePaint.setTypeface(Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD));
        outlinePaint.setTextSize(11f * d);
        outlinePaint.setColor(Color.BLACK);
        weapBgPaint.setColor(Color.BLACK);
        weapPaint.setColor(Color.WHITE);
        barBorderPaint.setColor(Color.BLACK);
        barBgPaint.setColor(0xFF4B0B14);
        panelPaint.setColor(0xD8050608);
        borderPaint.setStyle(Paint.Style.STROKE);
        borderPaint.setStrokeWidth(Math.max(1f, d));
        borderPaint.setColor(0xFF8C8C8C);
        setWillNotDraw(false);
        ensureFontsLoaded(context);
    }

    private void ensureFontsLoaded(Context context) {
        if (fontsLoaded) return;
        fontsLoaded = true;
        File base = context.getExternalFilesDir(null);
        File root = (base != null && base.getParentFile() != null) ? base.getParentFile() : base;
        weaponFont = loadGameFont(root, base, "gtaweap3.ttf");
        auxFont = loadAuxFont(context);
        if (weaponFont != null) {
            weapPaint.setTypeface(weaponFont);
            weapBgPaint.setTypeface(weaponFont);
        }
    }

    private static Typeface loadGameFont(File root, File base, String name) {
        File[] candidates = new File[] {
                root != null ? new File(root, name) : null,
                root != null ? new File(root, "SAMP/" + name) : null,
                base != null ? new File(base, name) : null,
                new File("/storage/emulated/0/Android/data/com.sampmobile.shy/" + name)
        };
        for (File f : candidates) {
            if (f != null && f.exists() && f.length() > 0) {
                try {
                    return Typeface.createFromFile(f);
                } catch (Throwable ignored) {
                }
            }
        }
        return null;
    }

    /**
     * sampaux3.ttf from the player's own game folder, used as the SA-MP
     * client face for chat / killfeed names / nametags / dialogs when it
     * really carries a text glyph set. A symbol-only face (no lowercase or
     * digits) is rejected so chat can never turn into weapon icons; the
     * caller then falls back to bold sans, exactly as before.
     */
    static Typeface loadAuxFont(Context context) {
        File base = context.getExternalFilesDir(null);
        File root = (base != null && base.getParentFile() != null) ? base.getParentFile() : base;
        Typeface tf = loadGameFont(root, base, "sampaux3.ttf");
        if (tf == null)
            return null;
        Paint probe = new Paint();
        probe.setTypeface(tf);
        probe.setTextSize(20f);
        String need = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 .,!?()[]:/-_'";
        for (int i = 0; i < need.length(); i++) {
            if (!probe.hasGlyph(String.valueOf(need.charAt(i))))
                return null;
        }
        if (probe.measureText("Hello") <= probe.measureText("Hi"))
            return null;
        return tf;
    }

    /** Client text face: sampaux3 when valid, else bold sans. */
    private void applyClientFont() {
        Typeface tf = auxFont != null ? auxFont
                : Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD);
        textPaint.setTypeface(tf);
        outlinePaint.setTypeface(tf);
    }

    void update(String overlays, String killfeed, String textDraws, String downloadStatus) {
        boolean changed = !eq(overlayRaw, overlays) || !eq(killfeedRaw, killfeed)
                || !eq(textDrawRaw, textDraws) || !eq(dlStatus, downloadStatus);
        if (changed) {
            overlayRaw = overlays != null ? overlays : "";
            killfeedRaw = killfeed != null ? killfeed : "";
            textDrawRaw = textDraws != null ? textDraws : "";
            dlStatus = downloadStatus != null ? downloadStatus : "";
            postInvalidateOnAnimation();
        }
    }

    private static boolean eq(String a, String b) {
        return a.equals(b != null ? b : "");
    }

    private void drawOutlinedText(Canvas canvas, String text, float x, float y, int color, float off) {
        textPaint.setColor(color);
        canvas.drawText(text, x - off, y, outlinePaint);
        canvas.drawText(text, x + off, y, outlinePaint);
        canvas.drawText(text, x, y - off, outlinePaint);
        canvas.drawText(text, x, y + off, outlinePaint);
        canvas.drawText(text, x, y, textPaint);
    }

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        float w = getWidth();
        float h = getHeight();
        float d = getResources().getDisplayMetrics().density;
        float out = Math.max(1f, 0.75f * d);

        // 1. Projected 3D Nametags & 3D Text Labels (smooth VSYNC updates)
        applyClientFont();
        if (!hudHidden && !overlayRaw.isEmpty()) {
            String[] lines = overlayRaw.split("\n");
            for (String line : lines) {
                if (line.isEmpty()) continue;
                char kind = line.charAt(0);
                if (kind == 'N') {
                    if (showNametags)
                        drawNametag(canvas, line, w, h, d, out);
                } else if (kind == 'L') {
                    drawLabel3D(canvas, line, w, h, d, out);
                }
            }
        }

        // 2. 2D TextDraws (scaled from SA-MP 640x480)
        if (!hudHidden && showTextDraws && !textDrawRaw.isEmpty()) {
            // TextDraws keep the game face, not the client (sampaux) face.
            Typeface gameFace = Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD);
            textPaint.setTypeface(gameFace);
            outlinePaint.setTypeface(gameFace);
            textPaint.setTextAlign(Paint.Align.LEFT);
            outlinePaint.setTextAlign(Paint.Align.LEFT);
            String[] lines = textDrawRaw.split("\n");
            for (String line : lines) {
                if (line.isEmpty()) continue;
                String[] c = line.split("\t", -1);
                if (c.length < 5) continue;
                try {
                    float tx = Float.parseFloat(c[0]) * w;
                    float ty = Float.parseFloat(c[1]) * h;
                    int col = 0xFF000000 | Integer.parseInt(c[2], 16);
                    float lh = Float.parseFloat(c[3]);
                    String txt = stripSampCodes(c[4]);
                    int style = c.length > 5 ? Integer.parseInt(c[5]) : 1;
                    int flags = c.length > 6 ? Integer.parseInt(c[6]) : 0;
                    float lw = c.length > 7 ? Float.parseFloat(c[7]) * w : 0f;
                    float lhh = c.length > 8 ? Float.parseFloat(c[8]) * h : 0f;
                    int boxCol = c.length > 9 ? Integer.parseInt(c[9], 16) : 0;
                    int boxAlpha = c.length > 10 ? Integer.parseInt(c[10]) : 0;
                    int modelId = c.length > 13 ? Integer.parseInt(c[13]) : 0;
                    // Native side draws font 4 sprites (real TXD texture) and
                    // font 5 model previews itself; nativeReady says it has
                    // this one, so the fallbacks below stay out of the way.
                    boolean nativeReady = c.length > 14 && Integer.parseInt(c[14]) != 0;
                    int bgCol = c.length > 15 ? Integer.parseInt(c[15], 16) : 0;
                    int bgAlpha = c.length > 16 ? Integer.parseInt(c[16]) : 0;
                    int letterAlpha = c.length > 17 ? Integer.parseInt(c[17]) : 255;
                    if (letterAlpha > 0 && letterAlpha < 255)
                        col = (letterAlpha << 24) | (col & 0xFFFFFF);
                    if ((style == 4 || style == 5) && nativeReady) continue;
                    if (style == 5) {
                        // Preview not rendered natively (yet): background rect
                        // in the preview backdrop colour + the model id, so the
                        // slot is visible and clickable instead of blank.
                        if (lw > 1f && lhh > 1f) {
                            float bx = tx, by = ty;
                            if ((flags & 4) != 0) bx = tx - lw / 2f;
                            else if ((flags & 8) != 0) bx = tx - lw;
                            int a = bgAlpha == 0 ? 255 : bgAlpha;
                            panelPaint.setColor((a << 24) | bgCol);
                            canvas.drawRect(bx, by, bx + lw, by + lhh, panelPaint);
                            panelPaint.setColor(0xD8050608);
                            float sz = Math.max(8f * d, Math.min(13f * d, lhh * 0.32f));
                            textPaint.setTextSize(sz);
                            outlinePaint.setTextSize(sz);
                            textPaint.setTextAlign(Paint.Align.CENTER);
                            outlinePaint.setTextAlign(Paint.Align.CENTER);
                            drawOutlinedText(canvas, String.valueOf(modelId),
                                    bx + lw / 2f, by + lhh / 2f + sz * 0.35f, col, out);
                            textPaint.setTextAlign(Paint.Align.LEFT);
                            outlinePaint.setTextAlign(Paint.Align.LEFT);
                        }
                        continue;
                    }
                    // Box / sprite textdraws: SA-MP draws a filled rect sized by
                    // lineWidth x lineHeight (style 4 = sprite "txd:name" in text,
                    // tinted box here only until the real texture loads).
                    boolean useBox = (flags & 1) != 0 || style == 4;
                    if (useBox && lw > 1f && lhh > 1f) {
                        float bx = tx, by = ty;
                        if ((flags & 4) != 0) bx = tx - lw / 2f;       // center
                        else if ((flags & 8) != 0) bx = tx - lw;       // right
                        panelPaint.setColor((boxAlpha << 24) | boxCol);
                        canvas.drawRect(bx, by, bx + lw, by + lhh, panelPaint);
                        panelPaint.setColor(0xD8050608);
                        if (style == 4) continue; // sprite body drawn as its box
                    }
                    if (txt.isEmpty()) continue;
                    float sz = Math.max(9f * d, Math.min(24f * d, lh * 9f * d));
                    textPaint.setTextSize(sz);
                    outlinePaint.setTextSize(sz);
                    drawOutlinedText(canvas, txt, tx, ty + sz, col, out);
                } catch (NumberFormatException ignored) {
                }
            }
        }

        // 3. 1:1 PC Killfeed (top-right, below money HUD, real gtaweap3.ttf weapon glyphs!)
        applyClientFont();
        if (!hudHidden && showKillfeed && !killfeedRaw.isEmpty()) {
            float sz = 10.5f * d;
            float iconSz = 16f * d;
            textPaint.setTextSize(sz);
            outlinePaint.setTextSize(sz);
            weapPaint.setTextSize(iconSz);
            weapBgPaint.setTextSize(iconSz + 3f * d);
            textPaint.setTextAlign(Paint.Align.RIGHT);
            outlinePaint.setTextAlign(Paint.Align.RIGHT);
            weapPaint.setTextAlign(Paint.Align.CENTER);
            weapBgPaint.setTextAlign(Paint.Align.CENTER);
            float y = 94f * d;
            float rightX = w - 10f * d;
            for (String line : killfeedRaw.split("\n")) {
                if (line.isEmpty()) continue;
                String[] c = line.split("\t", 5);
                if (c.length < 5) continue;
                try {
                    int kc = 0xFF000000 | Integer.parseInt(c[0], 16);
                    String killer = c[1];
                    int wep = Integer.parseInt(c[2]);
                    int vc = 0xFF000000 | Integer.parseInt(c[3], 16);
                    String victim = c[4];

                    float vWidth = textPaint.measureText(victim);
                    drawOutlinedText(canvas, victim, rightX, y, vc, out);

                    float iconCenterX = rightX - vWidth - 13f * d;
                    if (weaponFont != null) {
                        String glyph = getWeaponGlyph(wep);
                        canvas.drawText("G", iconCenterX, y + 3f * d, weapBgPaint);
                        int wCol = (wep == 200) ? 0xFF1111AA : ((wep == 201) ? 0xFFAA1111 : Color.WHITE);
                        weapPaint.setColor(wCol);
                        canvas.drawText(glyph, iconCenterX, y + 2f * d, weapPaint);
                    } else {
                        String tag = "[" + wep + "]";
                        drawOutlinedText(canvas, tag, rightX - vWidth - 4f * d, y, Color.WHITE, out);
                    }

                    if (!killer.isEmpty()) {
                        float killerX = rightX - vWidth - 27f * d;
                        drawOutlinedText(canvas, killer, killerX, y, kc, out);
                    }
                    y += 17f * d;
                } catch (NumberFormatException ignored) {
                }
            }
        }

        // 4. PC-style 0.3.DL model download banner (sharp corners matching
        // sampgui): per-file name, percent, bytes and speed, plus a bar.
        // Structured status from native/Java HTTP progress:
        //   DL1 \t done \t total \t fileName \t bytesDone \t bytesTotal \t bytesPerSec
        // Anything else is drawn as the old single line (cache check etc.).
        if (!dlStatus.isEmpty()) {
            drawDownloadBanner(canvas, w, d, out);
        }
    }

    private void drawDownloadBanner(Canvas canvas, float w, float d, float out) {
        String title = dlStatus;
        String fileName = "";
        long bytesDone = -1, bytesTotal = -1, bytesPerSec = 0;
        int filesDone = -1, filesTotal = -1;
        if (dlStatus.startsWith("DL1\t")) {
            String[] c = dlStatus.split("\t", -1);
            if (c.length >= 7) {
                try {
                    filesDone = Integer.parseInt(c[1]);
                    filesTotal = Integer.parseInt(c[2]);
                    fileName = c[3];
                    bytesDone = Long.parseLong(c[4]);
                    bytesTotal = Long.parseLong(c[5]);
                    bytesPerSec = Long.parseLong(c[6]);
                    title = "Downloading models... [" + filesDone + "/" + filesTotal + "]";
                } catch (NumberFormatException ignored) {
                    fileName = "";
                }
            }
        }
        boolean structured = !fileName.isEmpty();
        float bw = Math.min(w * 0.72f, 400f * d);
        float bh = (structured ? 64f : 38f) * d;
        float left = (w - bw) * 0.5f;
        float top = 42f * d;
        rect.set(left, top, left + bw, top + bh);
        panelPaint.setColor(0xD8050608);
        canvas.drawRect(rect, panelPaint);
        canvas.drawRect(rect, borderPaint);

        float sz = 11.5f * d;
        textPaint.setTextSize(sz);
        outlinePaint.setTextSize(sz);
        textPaint.setTextAlign(Paint.Align.CENTER);
        outlinePaint.setTextAlign(Paint.Align.CENTER);
        drawOutlinedText(canvas, title, w * 0.5f, top + 17f * d, 0xFFA9C4E4, out);
        if (!structured)
            return;

        float pad = 10f * d;
        float innerL = left + pad;
        float innerR = left + bw - pad;
        float frac;
        String pct;
        if (bytesTotal > 0 && bytesDone >= 0) {
            frac = Math.max(0f, Math.min(1f, bytesDone / (float) bytesTotal));
            pct = Math.round(frac * 100f) + "%";
        } else if (filesTotal > 0) {
            frac = Math.max(0f, Math.min(1f, filesDone / (float) filesTotal));
            pct = Math.round(frac * 100f) + "%";
        } else {
            frac = 0f;
            pct = "--%";
        }
        // File name left, percent right (fixed-size text: inScaled=false).
        float small = 10.5f * d;
        textPaint.setTextSize(small);
        outlinePaint.setTextSize(small);
        textPaint.setTextAlign(Paint.Align.LEFT);
        outlinePaint.setTextAlign(Paint.Align.LEFT);
        String shownName = fileName;
        float nameMax = (innerR - innerL) - textPaint.measureText(pct) - 8f * d;
        while (shownName.length() > 4 && textPaint.measureText(shownName) > nameMax)
            shownName = shownName.substring(0, shownName.length() - 4) + "...";
        drawOutlinedText(canvas, shownName, innerL, top + 33f * d, Color.WHITE, out);
        textPaint.setTextAlign(Paint.Align.RIGHT);
        outlinePaint.setTextAlign(Paint.Align.RIGHT);
        drawOutlinedText(canvas, pct, innerR, top + 33f * d, Color.WHITE, out);

        // Progress bar: sampgui-style sharp rect, crimson fill like the
        // dialog selection / health bar family.
        float barTop = top + 39f * d;
        float barH = 7f * d;
        float border = Math.max(1f, d);
        canvas.drawRect(innerL - border, barTop - border, innerR + border, barTop + barH + border, barBorderPaint);
        barBgPaint.setColor(0xFF222222);
        canvas.drawRect(innerL, barTop, innerR, barTop + barH, barBgPaint);
        barFillPaint.setColor(0xFFB92228);
        canvas.drawRect(innerL, barTop, innerL + (innerR - innerL) * frac, barTop + barH, barFillPaint);

        String detail;
        if (bytesTotal > 0 && bytesDone >= 0)
            detail = formatBytes(bytesDone) + " / " + formatBytes(bytesTotal);
        else if (bytesDone > 0)
            detail = formatBytes(bytesDone);
        else
            detail = "waiting for data...";
        if (bytesPerSec > 0)
            detail += "   " + formatBytes(bytesPerSec) + "/s";
        textPaint.setTextAlign(Paint.Align.CENTER);
        outlinePaint.setTextAlign(Paint.Align.CENTER);
        drawOutlinedText(canvas, detail, w * 0.5f, top + 59f * d, 0xFFD8E4F2, out);
    }

    static String formatBytes(long bytes) {
        if (bytes < 1024)
            return bytes + " B";
        if (bytes < 1024 * 1024)
            return String.format(java.util.Locale.US, "%.1f KB", bytes / 1024f);
        if (bytes < 1024L * 1024 * 1024)
            return String.format(java.util.Locale.US, "%.2f MB", bytes / (1024f * 1024f));
        return String.format(java.util.Locale.US, "%.2f GB", bytes / (1024f * 1024f * 1024f));
    }

    private void drawNametag(Canvas canvas, String line, float w, float h, float d, float out) {
        String[] c = line.split("\t", 9);
        if (c.length < 8) return;
        try {
            float sx = Float.parseFloat(c[1]) * w;
            float sy = Float.parseFloat(c[2]) * h;
            int col = 0xFF000000 | Integer.parseInt(c[3], 16);
            int hp = Math.max(0, Math.min(100, Integer.parseInt(c[4])));
            int ar = Math.max(0, Math.min(100, Integer.parseInt(c[5])));
            String label = c[6] + " (" + c[7] + ")";
            String bubble = c.length >= 9 ? c[8] : "";

            float sz = 10.5f * d;
            textPaint.setTextSize(sz);
            outlinePaint.setTextSize(sz);
            textPaint.setTextAlign(Paint.Align.CENTER);
            outlinePaint.setTextAlign(Paint.Align.CENTER);

            // 1:1 SA-MP PC Health Bar (sharp 1px black border, #B92228 fill over #4B0B14 background)
            float barW = 46f * d;
            float barH = 5f * d;
            float border = Math.max(1f, d);
            float barLeft = sx - barW * 0.5f;
            canvas.drawRect(barLeft - border, sy - border, barLeft + barW + border, sy + barH + border, barBorderPaint);
            barBgPaint.setColor(0xFF4B0B14);
            canvas.drawRect(barLeft, sy, barLeft + barW, sy + barH, barBgPaint);
            barFillPaint.setColor(0xFFB92228);
            canvas.drawRect(barLeft, sy, barLeft + barW * (hp / 100f), sy + barH, barFillPaint);

            // 1:1 SA-MP PC Armour Bar (only when armour > 0, #C8C8C8 over #222222)
            float textY = sy - 5f * d;
            if (ar > 0) {
                float aTop = sy - barH - border * 2f - 1.5f * d;
                canvas.drawRect(barLeft - border, aTop - border, barLeft + barW + border, aTop + barH + border, barBorderPaint);
                barBgPaint.setColor(0xFF222222);
                canvas.drawRect(barLeft, aTop, barLeft + barW, aTop + barH, barBgPaint);
                barFillPaint.setColor(0xFFC8C8C8);
                canvas.drawRect(barLeft, aTop, barLeft + barW * (ar / 100f), aTop + barH, barFillPaint);
                textY = aTop - 4f * d;
            }

            // Player name (ID) with crisp 4-way black outline
            drawOutlinedText(canvas, label, sx, textY, col, out);

            // Optional floating chat bubble
            if (!bubble.isEmpty()) {
                drawOutlinedText(canvas, stripSampCodes(bubble), sx, textY - 13f * d, 0xFFE8F4FF, out);
            }
        } catch (NumberFormatException ignored) {
        }
    }

    private void drawLabel3D(Canvas canvas, String line, float w, float h, float d, float out) {
        String[] c = line.split("\t", 5);
        if (c.length < 5) return;
        try {
            float sx = Float.parseFloat(c[1]) * w;
            float sy = Float.parseFloat(c[2]) * h;
            int col = 0xFF000000 | Integer.parseInt(c[3], 16);
            String[] rows = stripSampCodes(c[4]).split("\\|");
            float sz = 10f * d;
            textPaint.setTextSize(sz);
            outlinePaint.setTextSize(sz);
            textPaint.setTextAlign(Paint.Align.CENTER);
            outlinePaint.setTextAlign(Paint.Align.CENTER);
            float y = sy - (rows.length - 1) * 6f * d;
            for (String r : rows) {
                drawOutlinedText(canvas, r, sx, y, col, out);
                y += 12f * d;
            }
        } catch (NumberFormatException ignored) {
        }
    }

    // Exact weapon ID -> gtaweap3.ttf glyph map from ReSAMP DeathWindow.cpp:166-256
    private static String getWeaponGlyph(int weapon) {
        switch (weapon) {
            case 0: return "%";
            case 1: return "B";
            case 2: return ">";
            case 3: return "(";
            case 4: return "C";
            case 5: return "?";
            case 6: return "&";
            case 7: return "\"";
            case 8: return "!";
            case 9: return "1";
            case 10: case 11: case 12: case 13: return "E";
            case 14: return "$";
            case 15: return "#";
            case 16: return "@";
            case 17: return "D";
            case 22: return "6";
            case 23: return "2";
            case 24: return "3";
            case 25: return "=";
            case 26: return "0";
            case 27: return "+";
            case 28: return "I";
            case 29: return "8";
            case 30: return "H";
            case 31: return "5";
            case 32: return "7";
            case 33: return ".";
            case 34: return "A";
            case 35: return "4";
            case 36: return ")";
            case 37: return "P";
            case 38: return "F";
            case 39: return "<";
            case 40: return ";";
            case 41: return "/";
            case 42: return ",";
            case 46: return ":";
            case 49: return "L";
            case 50: return "R";
            case 51: return "Q";
            case 53: return "J";
            case 54: return "K";
            case 200: case 201: return "N";
            default: return "J";
        }
    }

    private static String stripSampCodes(String s) {
        return s.replaceAll("\\{[0-9a-fA-F]{6}\\}", "").replaceAll("~[a-zA-Z]~", "");
    }
}
