package mu.alma.gtasa.port;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.view.View;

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
    private final Paint tagTextPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint tagOutlinePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint weapPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint weapBgPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint barBorderPaint = new Paint();
    private final Paint barBgPaint = new Paint();
    private final Paint barFillPaint = new Paint();
    private final Paint tdBoxPaint = new Paint();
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

    SampOverlayView(Context context) {
        super(context);
        float d = context.getResources().getDisplayMetrics().density;
        textPaint.setTypeface(Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD));
        textPaint.setTextSize(11f * d);
        outlinePaint.setTypeface(Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD));
        outlinePaint.setTextSize(11f * d);
        outlinePaint.setColor(Color.BLACK);
        // 1:1 PC nametag font: crisp normal-weight Arial-like sans-serif
        tagTextPaint.setTypeface(Typeface.create(Typeface.SANS_SERIF, Typeface.NORMAL));
        tagOutlinePaint.setTypeface(Typeface.create(Typeface.SANS_SERIF, Typeface.NORMAL));
        tagOutlinePaint.setColor(Color.BLACK);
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
        auxFont = loadGameFont(root, base, "sampaux3.ttf");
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
        if (!overlayRaw.isEmpty()) {
            String[] lines = overlayRaw.split("\n");
            for (String line : lines) {
                if (line.isEmpty()) continue;
                char kind = line.charAt(0);
                if (kind == 'N') {
                    drawNametag(canvas, line, w, h, d, out);
                } else if (kind == 'L') {
                    drawLabel3D(canvas, line, w, h, d, out);
                }
            }
        }

        // 2. 2D TextDraws (11-column format, exact ABGR->ARGB colors, boxes, alignment, ~r~/~g~/~b~/~n~ tags)
        if (!textDrawRaw.isEmpty()) {
            String[] lines = textDrawRaw.split("\n");
            for (String line : lines) {
                if (line.isEmpty()) continue;
                String[] c = line.split("\t", 11);
                if (c.length < 11) continue;
                try {
                    float tx = Float.parseFloat(c[0]) * w;
                    float ty = Float.parseFloat(c[1]) * h;
                    int col = parseArgbHex(c[2], 0xFFE1E1E1);
                    float lw = Float.parseFloat(c[3]) * w;
                    float lhBox = Float.parseFloat(c[4]) * h;
                    int boxCol = parseArgbHex(c[5], 0x80000000);
                    int flags = Integer.parseInt(c[6]);
                    int style = Integer.parseInt(c[7]);
                    float letterH = Float.parseFloat(c[8]);
                    int tdOutline = Integer.parseInt(c[9]);
                    String rawTxt = c[10];

                    boolean useBox = (flags & 0x01) != 0;
                    boolean alignRight = (flags & 0x04) != 0;
                    boolean alignCenter = (flags & 0x08) != 0;

                    if (style == 4) {
                        // Sprite TextDraw: lineW/lineH are width & height from (tx, ty)
                        float sw = Math.max(2f, lw);
                        float sh = Math.max(2f, lhBox);
                        tdBoxPaint.setColor((boxCol & 0xFF000000) != 0 ? boxCol : (col & 0x88FFFFFF));
                        canvas.drawRect(tx, ty, tx + sw, ty + sh, tdBoxPaint);
                        continue;
                    }

                    if (rawTxt.isEmpty()) continue;
                    float sz = Math.max(8f * d, Math.min(26f * d, letterH * 8.5f * d));
                    textPaint.setTextSize(sz);
                    outlinePaint.setTextSize(sz);
                    float tdOut = tdOutline > 0 ? Math.max(1f, Math.min(2.5f * d, tdOutline * 0.8f * d)) : out;

                    String[] rows = rawTxt.replace("~N~", "~n~").split("~n~", -1);
                    float lineStep = sz * 1.18f;
                    float maxRowW = 0f;
                    for (String r : rows) {
                        float rw = textPaint.measureText(stripSampCodes(r));
                        if (rw > maxRowW) maxRowW = rw;
                    }
                    float totalH = rows.length * lineStep;

                    if (useBox && (boxCol >>> 24) > 0) {
                        float padX = 4f * d;
                        float padY = 2f * d;
                        float bLeft, bRight;
                        if (alignCenter) {
                            float bw = lhBox > 4f ? lhBox : (maxRowW + padX * 2f);
                            bLeft = tx - bw * 0.5f;
                            bRight = tx + bw * 0.5f;
                        } else if (alignRight) {
                            bRight = tx + padX;
                            bLeft = Math.min(tx - maxRowW - padX, lw > 0f ? lw : (tx - maxRowW - padX));
                        } else {
                            bLeft = tx - padX;
                            bRight = Math.max(tx + maxRowW + padX, lw > tx ? lw : (tx + maxRowW + padX));
                        }
                        tdBoxPaint.setColor(boxCol);
                        canvas.drawRect(bLeft, ty - padY, bRight, ty + totalH + padY, tdBoxPaint);
                    }

                    Paint.Align align = alignCenter ? Paint.Align.CENTER
                            : (alignRight ? Paint.Align.RIGHT : Paint.Align.LEFT);
                    textPaint.setTextAlign(align);
                    outlinePaint.setTextAlign(align);

                    float curY = ty + sz;
                    for (String r : rows) {
                        drawGameTextColoredLine(canvas, r, tx, curY, col, tdOut, align);
                        curY += lineStep;
                    }
                } catch (NumberFormatException ignored) {
                }
            }
        }

        // 3. 1:1 PC Killfeed (top-right, below money HUD, real gtaweap3.ttf weapon glyphs!)
        if (!killfeedRaw.isEmpty()) {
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

        // 4. PC-style 0.3.DL Model Download Banner (sharp corners matching sampgui)
        if (!dlStatus.isEmpty()) {
            float bw = Math.min(w * 0.68f, 360f * d);
            float bh = 38f * d;
            float left = (w - bw) * 0.5f;
            float top = 42f * d;
            rect.set(left, top, left + bw, top + bh);
            canvas.drawRect(rect, panelPaint);
            canvas.drawRect(rect, borderPaint);

            float sz = 11.5f * d;
            textPaint.setTextSize(sz);
            outlinePaint.setTextSize(sz);
            textPaint.setTextAlign(Paint.Align.CENTER);
            outlinePaint.setTextAlign(Paint.Align.CENTER);
            drawOutlinedText(canvas, dlStatus, w * 0.5f, top + 23f * d, 0xFFA9C4E4, out);
        }
    }

    private void drawNametag(Canvas canvas, String line, float w, float h, float d, float out) {
        String[] c = line.split("\t", 10);
        if (c.length < 8) return;
        try {
            float sx = Float.parseFloat(c[1]) * w;
            float sy = Float.parseFloat(c[2]) * h;
            int col = 0xFF000000 | Integer.parseInt(c[3], 16);
            int hp = Math.max(0, Math.min(100, Integer.parseInt(c[4])));
            int ar = Math.max(0, Math.min(100, Integer.parseInt(c[5])));
            String label = c[6] + " (" + c[7] + ")";
            boolean paused = c.length >= 9 && "1".equals(c[8]);
            String bubble = c.length >= 10 ? c[9] : "";

            float sz = 9.0f * d;
            tagTextPaint.setTextSize(sz);
            tagOutlinePaint.setTextSize(sz);
            tagTextPaint.setTextAlign(Paint.Align.CENTER);
            tagOutlinePaint.setTextAlign(Paint.Align.CENTER);

            // 1:1 ReSAMP PlayerTags.cpp proportions (41x6 border, 38x4 inner bar, #B92228/#4B0B14 HP, #C8C8C8/#282828 Armour)
            float sc = Math.max(1f, d * 0.44f);
            float border = Math.max(1f, Math.round(sc));
            float innerW = 38f * sc;
            float innerH = Math.max(3f, 4f * sc);
            float barLeft = Math.round(sx - innerW * 0.5f);
            float barTop = Math.round(sy);

            canvas.drawRect(barLeft - border, barTop - border, barLeft + innerW + border, barTop + innerH + border, barBorderPaint);
            barBgPaint.setColor(0xFF4B0B14);
            canvas.drawRect(barLeft, barTop, barLeft + innerW, barTop + innerH, barBgPaint);
            barFillPaint.setColor(0xFFB92228);
            canvas.drawRect(barLeft, barTop, barLeft + innerW * (hp / 100f), barTop + innerH, barFillPaint);

            float textBottom = barTop - 3f * d;
            if (ar > 0) {
                float aTop = Math.round(barTop - innerH - border * 2f - 1.5f * sc);
                canvas.drawRect(barLeft - border, aTop - border, barLeft + innerW + border, aTop + innerH + border, barBorderPaint);
                barBgPaint.setColor(0xFF282828);
                canvas.drawRect(barLeft, aTop, barLeft + innerW, aTop + innerH, barBgPaint);
                barFillPaint.setColor(0xFFC8C8C8);
                canvas.drawRect(barLeft, aTop, barLeft + innerW * (ar / 100f), aTop + innerH, barFillPaint);
                textBottom = aTop - 3f * d;
            }

            // Player name (ID) with razor-sharp 1px 4-way black outline matching PC DrawLittleText
            float tOff = Math.max(1f, 0.35f * d);
            tagTextPaint.setColor(col);
            canvas.drawText(label, sx - tOff, textBottom, tagOutlinePaint);
            canvas.drawText(label, sx + tOff, textBottom, tagOutlinePaint);
            canvas.drawText(label, sx, textBottom - tOff, tagOutlinePaint);
            canvas.drawText(label, sx, textBottom + tOff, tagOutlinePaint);
            canvas.drawText(label, sx, textBottom, tagTextPaint);

            // Exact ReSAMP PlayerTags.cpp paused hourglass badge from sampaux3.ttf
            if (paused) {
                float bx = barLeft - 9f * sc;
                float by = barTop + innerH + 2f * sc;
                if (auxFont != null) {
                    Typeface prev = weapPaint.getTypeface();
                    weapPaint.setTypeface(auxFont);
                    weapBgPaint.setTypeface(auxFont);
                    weapBgPaint.setTextSize(12f * sc);
                    weapPaint.setTextSize(12f * sc);
                    weapBgPaint.setTextAlign(Paint.Align.CENTER);
                    weapPaint.setTextAlign(Paint.Align.CENTER);
                    canvas.drawText("C", bx + 0.5f * sc, by + 1f * sc, weapBgPaint);
                    weapPaint.setColor(0xFFE3E1E3);
                    canvas.drawText("E", bx, by, weapPaint);
                    weapPaint.setTypeface(prev);
                    weapBgPaint.setTypeface(prev);
                } else {
                    tagTextPaint.setColor(0xFFE3E1E3);
                    canvas.drawText("||", bx, by, tagTextPaint);
                }
            }

            // Optional floating chat bubble
            if (!bubble.isEmpty()) {
                drawOutlinedText(canvas, stripSampCodes(bubble), sx, textBottom - 12f * d, 0xFFE8F4FF, out);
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

    private static int parseArgbHex(String hex, int fallback) {
        try {
            return (int) Long.parseLong(hex, 16);
        } catch (NumberFormatException e) {
            return fallback;
        }
    }

    private void drawGameTextColoredLine(Canvas canvas, String raw, float x, float y,
                                         int defaultColor, float off, Paint.Align align) {
        // Quick path when no color tags exist
        if (raw.indexOf('~') < 0 && raw.indexOf('{') < 0) {
            drawOutlinedText(canvas, raw, x, y, defaultColor, off);
            return;
        }
        String clean = stripSampCodes(raw);
        if (clean.isEmpty()) return;
        float totalW = textPaint.measureText(clean);
        float drawX = (align == Paint.Align.CENTER) ? (x - totalW * 0.5f)
                : (align == Paint.Align.RIGHT ? (x - totalW) : x);
        textPaint.setTextAlign(Paint.Align.LEFT);
        outlinePaint.setTextAlign(Paint.Align.LEFT);

        int curCol = defaultColor;
        int i = 0, len = raw.length();
        StringBuilder seg = new StringBuilder();
        while (i < len) {
            char ch = raw.charAt(i);
            if (ch == '~' && i + 2 < len && raw.charAt(i + 2) == '~') {
                if (seg.length() > 0) {
                    String s = seg.toString();
                    drawOutlinedText(canvas, s, drawX, y, curCol, off);
                    drawX += textPaint.measureText(s);
                    seg.setLength(0);
                }
                char tag = Character.toLowerCase(raw.charAt(i + 1));
                switch (tag) {
                    case 'r': curCol = 0xFFCC2222; break;
                    case 'g': curCol = 0xFF33AA33; break;
                    case 'b': curCol = 0xFF3388EE; break;
                    case 'y': curCol = 0xFFEEDD33; break;
                    case 'p': curCol = 0xFFBB44DD; break;
                    case 'l': curCol = 0xFF111111; break;
                    case 'w': case 's': curCol = 0xFFFFFFFF; break;
                    default: break;
                }
                i += 3;
                continue;
            }
            if (ch == '{' && i + 7 < len && raw.charAt(i + 7) == '}') {
                if (seg.length() > 0) {
                    String s = seg.toString();
                    drawOutlinedText(canvas, s, drawX, y, curCol, off);
                    drawX += textPaint.measureText(s);
                    seg.setLength(0);
                }
                curCol = 0xFF000000 | (parseArgbHex(raw.substring(i + 1, i + 7), defaultColor & 0xFFFFFF) & 0xFFFFFF);
                i += 8;
                continue;
            }
            seg.append(ch);
            i++;
        }
        if (seg.length() > 0) {
            drawOutlinedText(canvas, seg.toString(), drawX, y, curCol, off);
        }
        textPaint.setTextAlign(align);
        outlinePaint.setTextAlign(align);
    }

    private static String stripSampCodes(String s) {
        return s.replaceAll("\\{[0-9a-fA-F]{6}\\}", "").replaceAll("~[a-zA-Z]~", "");
    }
}
