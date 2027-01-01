package mu.alma.gtasa.port;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.view.View;

/**
 * Hardware-accelerated 60 FPS overlay for SA-MP 0.3.DL-R1:
 *  - Projected 3D player nametags (Name (ID), player color, HP/Armour bars, ChatBubble)
 *  - Projected 3D Text Labels ({RRGGBB} colors supported)
 *  - 2D TextDraws (scaled from SA-MP 640x480 virtual canvas)
 *  - PC-style Killfeed (top-right)
 *  - PC-style "Updating models..." download status banner
 */
final class SampOverlayView extends View {

    private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint shadowPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint barBgPaint = new Paint();
    private final Paint barFillPaint = new Paint();
    private final Paint panelPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint borderPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF rect = new RectF();

    private String overlayRaw = "";
    private String killfeedRaw = "";
    private String textDrawRaw = "";
    private String dlStatus = "";

    SampOverlayView(Context context) {
        super(context);
        float d = context.getResources().getDisplayMetrics().density;
        textPaint.setTypeface(Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD));
        textPaint.setTextSize(11.5f * d);
        shadowPaint.setTypeface(Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD));
        shadowPaint.setTextSize(11.5f * d);
        shadowPaint.setColor(0xEE000000);
        barBgPaint.setColor(0xCC000000);
        panelPaint.setColor(0xDD0B0E12);
        borderPaint.setStyle(Paint.Style.STROKE);
        borderPaint.setStrokeWidth(Math.max(1f, d));
        borderPaint.setColor(0xAAA9C4E4);
        setWillNotDraw(false);
    }

    void update(String overlays, String killfeed, String textDraws, String downloadStatus) {
        boolean changed = !eq(overlayRaw, overlays) || !eq(killfeedRaw, killfeed)
                || !eq(textDrawRaw, textDraws) || !eq(dlStatus, downloadStatus);
        if (changed) {
            overlayRaw = overlays != null ? overlays : "";
            killfeedRaw = killfeed != null ? killfeed : "";
            textDrawRaw = textDraws != null ? textDraws : "";
            dlStatus = downloadStatus != null ? downloadStatus : "";
            invalidate();
        }
    }

    private static boolean eq(String a, String b) {
        return a.equals(b != null ? b : "");
    }

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        float w = getWidth();
        float h = getHeight();
        float d = getResources().getDisplayMetrics().density;

        // 1. Projected 3D Nametags & 3D Text Labels
        if (!overlayRaw.isEmpty()) {
            String[] lines = overlayRaw.split("\n");
            for (String line : lines) {
                if (line.isEmpty()) continue;
                char kind = line.charAt(0);
                if (kind == 'N') {
                    drawNametag(canvas, line, w, h, d);
                } else if (kind == 'L') {
                    drawLabel3D(canvas, line, w, h, d);
                }
            }
        }

        // 2. 2D TextDraws (scaled from SA-MP 640x480)
        if (!textDrawRaw.isEmpty()) {
            textPaint.setTextAlign(Paint.Align.LEFT);
            shadowPaint.setTextAlign(Paint.Align.LEFT);
            String[] lines = textDrawRaw.split("\n");
            for (String line : lines) {
                if (line.isEmpty()) continue;
                String[] c = line.split("\t", 5);
                if (c.length < 5) continue;
                try {
                    float tx = Float.parseFloat(c[0]) * w;
                    float ty = Float.parseFloat(c[1]) * h;
                    int col = 0xFF000000 | Integer.parseInt(c[2], 16);
                    float lh = Float.parseFloat(c[3]);
                    String txt = stripSampCodes(c[4]);
                    if (txt.isEmpty()) continue;
                    float sz = Math.max(9f * d, Math.min(24f * d, lh * 9f * d));
                    textPaint.setTextSize(sz);
                    shadowPaint.setTextSize(sz);
                    textPaint.setColor(col);
                    canvas.drawText(txt, tx + 1.5f, ty + sz, shadowPaint);
                    canvas.drawText(txt, tx, ty + sz - 0.5f, textPaint);
                } catch (NumberFormatException ignored) {
                }
            }
        }

        // 3. Killfeed (top-right, below money HUD)
        if (!killfeedRaw.isEmpty()) {
            float sz = 10.5f * d;
            textPaint.setTextSize(sz);
            shadowPaint.setTextSize(sz);
            textPaint.setTextAlign(Paint.Align.RIGHT);
            shadowPaint.setTextAlign(Paint.Align.RIGHT);
            float y = 92f * d;
            float x = w - 12f * d;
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
                    String entry = killer.isEmpty()
                            ? (victim + " [" + wep + "]")
                            : (killer + "  [" + wep + "]  " + victim);
                    textPaint.setColor(killer.isEmpty() ? vc : kc);
                    canvas.drawText(entry, x + 1.5f, y + 1.5f, shadowPaint);
                    canvas.drawText(entry, x, y, textPaint);
                    y += 14f * d;
                } catch (NumberFormatException ignored) {
                }
            }
        }

        // 4. PC-style 0.3.DL Model Download Banner (centered)
        if (!dlStatus.isEmpty()) {
            float bw = Math.min(w * 0.72f, 380f * d);
            float bh = 46f * d;
            float left = (w - bw) * 0.5f;
            float top = 42f * d;
            rect.set(left, top, left + bw, top + bh);
            canvas.drawRoundRect(rect, 6f * d, 6f * d, panelPaint);
            canvas.drawRoundRect(rect, 6f * d, 6f * d, borderPaint);

            float sz = 12f * d;
            textPaint.setTextSize(sz);
            shadowPaint.setTextSize(sz);
            textPaint.setTextAlign(Paint.Align.CENTER);
            shadowPaint.setTextAlign(Paint.Align.CENTER);
            textPaint.setColor(0xFFA9C4E4);
            canvas.drawText(dlStatus, w * 0.5f + 1f, top + 28f * d + 1f, shadowPaint);
            canvas.drawText(dlStatus, w * 0.5f, top + 28f * d, textPaint);
        }
    }

    private void drawNametag(Canvas canvas, String line, float w, float h, float d) {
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
            shadowPaint.setTextSize(sz);
            textPaint.setTextAlign(Paint.Align.CENTER);
            shadowPaint.setTextAlign(Paint.Align.CENTER);

            // Health bar
            float barW = 46f * d;
            float barH = 4.5f * d;
            float barLeft = sx - barW * 0.5f;
            canvas.drawRect(barLeft - 1f, sy - 1f, barLeft + barW + 1f, sy + barH + 1f, barBgPaint);
            barFillPaint.setColor(0xFFDD2222);
            canvas.drawRect(barLeft, sy, barLeft + barW * (hp / 100f), sy + barH, barFillPaint);

            // Armour bar (if > 0)
            float textY = sy - 5f * d;
            if (ar > 0) {
                float aTop = sy - barH - 3f * d;
                canvas.drawRect(barLeft - 1f, aTop - 1f, barLeft + barW + 1f, aTop + barH + 1f, barBgPaint);
                barFillPaint.setColor(0xFFEEEEEE);
                canvas.drawRect(barLeft, aTop, barLeft + barW * (ar / 100f), aTop + barH, barFillPaint);
                textY = aTop - 4f * d;
            }

            // Player name (ID)
            textPaint.setColor(col);
            canvas.drawText(label, sx + 1.2f, textY + 1.2f, shadowPaint);
            canvas.drawText(label, sx, textY, textPaint);

            // Optional floating chat bubble
            if (!bubble.isEmpty()) {
                textPaint.setColor(0xFFE8F4FF);
                canvas.drawText(stripSampCodes(bubble), sx + 1.2f, textY - 13f * d + 1.2f, shadowPaint);
                canvas.drawText(stripSampCodes(bubble), sx, textY - 13f * d, textPaint);
            }
        } catch (NumberFormatException ignored) {
        }
    }

    private void drawLabel3D(Canvas canvas, String line, float w, float h, float d) {
        String[] c = line.split("\t", 5);
        if (c.length < 5) return;
        try {
            float sx = Float.parseFloat(c[1]) * w;
            float sy = Float.parseFloat(c[2]) * h;
            int col = 0xFF000000 | Integer.parseInt(c[3], 16);
            String[] rows = stripSampCodes(c[4]).split("\\|");
            float sz = 10f * d;
            textPaint.setTextSize(sz);
            shadowPaint.setTextSize(sz);
            textPaint.setTextAlign(Paint.Align.CENTER);
            shadowPaint.setTextAlign(Paint.Align.CENTER);
            textPaint.setColor(col);
            float y = sy - (rows.length - 1) * 6f * d;
            for (String r : rows) {
                canvas.drawText(r, sx + 1.2f, y + 1.2f, shadowPaint);
                canvas.drawText(r, sx, y, textPaint);
                y += 12f * d;
            }
        } catch (NumberFormatException ignored) {
        }
    }

    private static String stripSampCodes(String s) {
        return s.replaceAll("\\{[0-9a-fA-F]{6}\\}", "").replaceAll("~[a-zA-Z]~", "");
    }
}
