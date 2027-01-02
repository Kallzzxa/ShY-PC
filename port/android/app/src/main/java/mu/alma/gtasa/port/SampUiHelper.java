package mu.alma.gtasa.port;

import android.app.Activity;
import android.app.AlertDialog;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.GradientDrawable;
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
    }

    private final Activity activity;
    private final Host host;
    private final Handler handler = new Handler(Looper.getMainLooper());

    private TextView statusView;
    private TextView chatView;
    private TextView gameTextView;
    private SampOverlayView overlayView;
    private AlertDialog sampDialog;
    private AlertDialog scoreDialog;
    private AlertDialog chatInputDialog;

    private int lastDialogSeq = -1;
    private int lastGameTextSeq = -1;
    private int activeDownloadSeq = -1;
    private int selectedListItem = 0;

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

        // Hardware-accelerated 60 FPS overlay (nametags, 3D labels, killfeed, textdraws, 0.3.DL download banner)
        overlayView = new SampOverlayView(activity);
        root.addView(overlayView, new RelativeLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        // Compact status line (top-left, under FPS counter)
        statusView = new TextView(activity);
        statusView.setTextColor(0xFFD8E4F2);
        statusView.setTextSize(10.5f);
        statusView.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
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
        chatView.setTextSize(11.5f);
        chatView.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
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
        bar.addView(makeBarButton("SPAWN", d, v -> host.onSpawn()));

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
            overlayView.update(overlays, killfeed, textDraws, dlStatus);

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

    private void startModelDownload(final int seq, final String urlStr, final String destPath) {
        new Thread(() -> {
            boolean ok = false;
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
                    in = conn.getInputStream();
                    out = new FileOutputStream(tmpFile);
                    byte[] buf = new byte[16384];
                    int n;
                    while ((n = in.read(buf)) > 0)
                        out.write(buf, 0, n);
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
            final boolean result = ok;
            handler.post(() -> host.onDownloadDone(seq, result));
        }, "samp-dl-http").start();
    }

    void update(String hud, String chatLinesRaw, String dialogRaw, String gameTextRaw) {
        if (statusView != null && hud != null) {
            if (!hud.contentEquals(statusView.getText()))
                statusView.setText(hud);
        }

        if (chatView != null && chatLinesRaw != null) {
            SpannableStringBuilder sb = new SpannableStringBuilder();
            String[] lines = chatLinesRaw.split("\n");
            boolean first = true;
            for (String line : lines) {
                if (line.isEmpty())
                    continue;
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

    private void showPcDialog(int dialogId, int style, String caption, String btn1, String btn2, String info) {
        dismissDialogOnly();
        if (activity.isFinishing() || activity.isDestroyed())
            return;

        float d = activity.getResources().getDisplayMetrics().density;
        selectedListItem = 0;

        LinearLayout panel = new LinearLayout(activity);
        panel.setOrientation(LinearLayout.VERTICAL);
        GradientDrawable panelBg = new GradientDrawable();
        panelBg.setColor(0xDD0B0E12);
        panelBg.setCornerRadius(6 * d);
        panelBg.setStroke((int) Math.max(1, d), 0x88A9C4E4);
        panel.setBackground(panelBg);
        panel.setPadding((int) (14 * d), (int) (10 * d), (int) (14 * d), (int) (12 * d));

        // Title bar (PC style)
        TextView titleView = new TextView(activity);
        SpannableStringBuilder titleSp = new SpannableStringBuilder();
        appendColored(titleSp, caption, 0xFFA9C4E4);
        titleView.setText(titleSp);
        titleView.setTextSize(14f);
        titleView.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        titleView.setShadowLayer(2f, 1f, 1f, Color.BLACK);
        titleView.setPadding(0, 0, 0, (int) (8 * d));
        panel.addView(titleView);

        View divider = new View(activity);
        divider.setBackgroundColor(0x44FFFFFF);
        panel.addView(divider, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, (int) Math.max(1, d)));

        final EditText[] inputHolder = new EditText[1];
        ScrollView bodyScroll = new ScrollView(activity);
        LinearLayout.LayoutParams scrollParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        scrollParams.topMargin = (int) (8 * d);
        scrollParams.weight = 1f;

        if (style == 2 || style == 4 || style == 5) {
            // LIST / TABLIST / TABLIST_HEADERS
            LinearLayout listBox = new LinearLayout(activity);
            listBox.setOrientation(LinearLayout.VERTICAL);
            String[] rows = info.split("\n");
            int startRow = (style == 5 && rows.length > 0) ? 1 : 0;
            if (style == 5 && rows.length > 0) {
                TextView hdr = new TextView(activity);
                SpannableStringBuilder hsp = new SpannableStringBuilder();
                appendColored(hsp, rows[0].replace('\t', ' '), 0xFFA9C4E4);
                hdr.setText(hsp);
                hdr.setTextSize(12f);
                hdr.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
                hdr.setPadding((int) (6 * d), (int) (4 * d), (int) (6 * d), (int) (5 * d));
                listBox.addView(hdr);
            }
            final TextView[] rowViews = new TextView[Math.max(0, rows.length - startRow)];
            for (int r = startRow; r < rows.length; r++) {
                final int itemIndex = r - startRow;
                final TextView rv = new TextView(activity);
                SpannableStringBuilder rsp = new SpannableStringBuilder();
                appendColored(rsp, rows[r].replace("\t", "    "), Color.WHITE);
                rv.setText(rsp);
                rv.setTextSize(12.5f);
                rv.setShadowLayer(1.5f, 0.5f, 0.5f, Color.BLACK);
                rv.setPadding((int) (8 * d), (int) (6 * d), (int) (8 * d), (int) (6 * d));
                rv.setBackgroundColor(itemIndex == 0 ? 0x66A02020 : 0x00000000);
                rv.setOnClickListener(v -> {
                    selectedListItem = itemIndex;
                    for (int k = 0; k < rowViews.length; k++) {
                        if (rowViews[k] != null)
                            rowViews[k].setBackgroundColor(k == itemIndex ? 0x66A02020 : 0x00000000);
                    }
                });
                rowViews[itemIndex] = rv;
                listBox.addView(rv, new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            }
            bodyScroll.addView(listBox);
        } else {
            // MSGBOX / INPUT / PASSWORD
            LinearLayout content = new LinearLayout(activity);
            content.setOrientation(LinearLayout.VERTICAL);
            TextView body = new TextView(activity);
            SpannableStringBuilder bsp = new SpannableStringBuilder();
            appendColored(bsp, info, 0xFFEAEAEA);
            body.setText(bsp);
            body.setTextSize(12.5f);
            body.setShadowLayer(1.5f, 0.5f, 0.5f, Color.BLACK);
            body.setLineSpacing(0f, 1.12f);
            content.addView(body);

            if (style == 1 || style == 3) {
                EditText et = new EditText(activity);
                et.setSingleLine(true);
                et.setTextColor(Color.WHITE);
                et.setHintTextColor(0xFF8899AA);
                et.setTextSize(13f);
                et.setInputType(style == 3
                        ? (InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD)
                        : InputType.TYPE_CLASS_TEXT);
                GradientDrawable inBg = new GradientDrawable();
                inBg.setColor(0xCC000000);
                inBg.setCornerRadius(4 * d);
                inBg.setStroke((int) Math.max(1, d), 0xAAFFFFFF);
                et.setBackground(inBg);
                et.setPadding((int) (10 * d), (int) (7 * d), (int) (10 * d), (int) (7 * d));
                LinearLayout.LayoutParams etParams = new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                etParams.topMargin = (int) (10 * d);
                content.addView(et, etParams);
                inputHolder[0] = et;
            }
            bodyScroll.addView(content);
        }
        panel.addView(bodyScroll, scrollParams);

        // PC-style button row
        LinearLayout btnRow = new LinearLayout(activity);
        btnRow.setOrientation(LinearLayout.HORIZONTAL);
        btnRow.setGravity(Gravity.CENTER);
        LinearLayout.LayoutParams rowParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rowParams.topMargin = (int) (12 * d);

        Button b1 = makeDialogButton(btn1.isEmpty() ? "OK" : btn1, d);
        b1.setOnClickListener(v -> {
            String txt = inputHolder[0] != null ? inputHolder[0].getText().toString() : "";
            dismissDialogOnly();
            host.onSendDialogResponse(dialogId, 1, selectedListItem, txt);
        });
        btnRow.addView(b1);

        if (btn2 != null && !btn2.isEmpty()) {
            View gap = new View(activity);
            btnRow.addView(gap, new LinearLayout.LayoutParams((int) (10 * d), 1));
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
        sampDialog = new AlertDialog.Builder(activity)
                .setView(panel)
                .setCancelable(btn2 != null && !btn2.isEmpty())
                .create();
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
            if (inputHolder[0] != null)
                w.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_VISIBLE);
        }
        sampDialog.show();
        if (inputHolder[0] != null)
            inputHolder[0].requestFocus();
    }

    private Button makeDialogButton(String text, float d) {
        Button b = new Button(activity);
        SpannableStringBuilder sp = new SpannableStringBuilder();
        appendColored(sp, text, Color.WHITE);
        b.setText(sp);
        b.setAllCaps(false);
        b.setTextSize(12.5f);
        b.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        b.setMinWidth((int) (96 * d));
        b.setPadding((int) (14 * d), 0, (int) (14 * d), 0);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0xDD1A1F26);
        bg.setCornerRadius(14 * d);
        bg.setStroke((int) Math.max(1, d), 0xCCFFFFFF);
        b.setBackground(bg);
        b.setLayoutParams(new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, (int) (34 * d)));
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
                    if (!text.isEmpty())
                        host.onSendChat(text);
                })
                .setNegativeButton("Cancel", null)
                .create();
        chatInputDialog.setOnDismissListener(d -> {
            chatInputDialog = null;
            host.onTypingChanged(false);
        });
        chatInputDialog.show();
        input.requestFocus();
        if (chatInputDialog.getWindow() != null)
            chatInputDialog.getWindow().setSoftInputMode(
                    WindowManager.LayoutParams.SOFT_INPUT_STATE_VISIBLE);
    }

    void showScoreboardWithData(String raw) {
        if (scoreDialog != null || activity.isFinishing() || activity.isDestroyed())
            return;
        float d = activity.getResources().getDisplayMetrics().density;
        int screenW = activity.getResources().getDisplayMetrics().widthPixels;
        int screenH = activity.getResources().getDisplayMetrics().heightPixels;
        int panelW = (int) (screenW * 0.72f);
        int listH = Math.max((int) (180 * d), (int) (screenH * 0.62f));

        // Parse hostname + online count from HUD status line ("SA-MP 0.3.DL | Host (ID X) | 75ms | 443 online")
        String hostTitle = "SA-MP 0.3.DL-R1";
        int onlineCount = 0;
        if (statusView != null) {
            String st = statusView.getText().toString();
            String[] sp = st.split("\\|");
            if (sp.length >= 2) {
                hostTitle = sp[1].trim();
                int idx = hostTitle.lastIndexOf(" (ID ");
                if (idx > 0) hostTitle = hostTitle.substring(0, idx).trim();
            }
            for (String seg : sp) {
                String t = seg.trim();
                if (t.endsWith(" online")) {
                    try { onlineCount = Integer.parseInt(t.replace(" online", "").trim()); }
                    catch (NumberFormatException ignored) {}
                }
            }
        }

        // Sharp-corner translucent dark panel matching SA-MP 0.3.DL-R1 PC ScoreBoard.cpp
        LinearLayout panel = new LinearLayout(activity);
        panel.setOrientation(LinearLayout.VERTICAL);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0xD9050608);
        bg.setCornerRadius(0f);
        bg.setStroke((int) Math.max(1, d), 0x7790A8C0);
        panel.setBackground(bg);

        // Title bar: left = server hostname, right = "Players: N"
        LinearLayout titleRow = new LinearLayout(activity);
        titleRow.setOrientation(LinearLayout.HORIZONTAL);
        titleRow.setGravity(Gravity.CENTER_VERTICAL);
        titleRow.setBackgroundColor(0xE60B0E12);
        titleRow.setPadding((int) (12 * d), (int) (8 * d), (int) (12 * d), (int) (6 * d));

        TextView hostTv = new TextView(activity);
        hostTv.setText(hostTitle);
        hostTv.setTextColor(0xFFDDE6F0);
        hostTv.setTextSize(13f);
        hostTv.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        hostTv.setShadowLayer(2f, 1f, 1f, Color.BLACK);
        hostTv.setSingleLine(true);
        hostTv.setEllipsize(TextUtils.TruncateAt.END);
        titleRow.addView(hostTv, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        String[] lines = (raw != null && !raw.isEmpty()) ? raw.split("\n") : new String[0];
        int rowCount = 0;
        for (String ln : lines) if (!ln.isEmpty()) rowCount++;
        int shownPlayers = Math.max(onlineCount, rowCount);

        TextView countTv = new TextView(activity);
        countTv.setText("Players: " + shownPlayers);
        countTv.setTextColor(0xFFC8D4E0);
        countTv.setTextSize(12f);
        countTv.setTypeface(Typeface.SANS_SERIF, Typeface.NORMAL);
        countTv.setShadowLayer(2f, 1f, 1f, Color.BLACK);
        titleRow.addView(countTv);
        panel.addView(titleRow);

        // Column header strip with exact PC proportions (id 8.5% | name 44% | score 26.5% | ping 21%)
        LinearLayout colHdr = new LinearLayout(activity);
        colHdr.setOrientation(LinearLayout.HORIZONTAL);
        colHdr.setBackgroundColor(0xDD11151B);
        colHdr.setPadding((int) (12 * d), (int) (4 * d), (int) (12 * d), (int) (4 * d));
        colHdr.addView(makeScoreCell("id", 0xFFA9C4E4, true, 0.085f));
        colHdr.addView(makeScoreCell("name", 0xFFA9C4E4, true, 0.4375f));
        colHdr.addView(makeScoreCell("score", 0xFFA9C4E4, true, 0.2656f));
        colHdr.addView(makeScoreCell("ping", 0xFFA9C4E4, true, 0.2119f));
        panel.addView(colHdr);

        View sep = new View(activity);
        sep.setBackgroundColor(0x558FA8C2);
        panel.addView(sep, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, (int) Math.max(1, d)));

        ScrollView sc = new ScrollView(activity);
        sc.setVerticalScrollBarEnabled(true);
        sc.setScrollbarFadingEnabled(false);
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
            row.setPadding((int) (12 * d), (int) (4 * d), (int) (12 * d), (int) (4 * d));
            final int baseBg = (myIdx % 2 == 1) ? 0x16FFFFFF : 0x00000000;
            row.setBackgroundColor(myIdx == 0 ? 0x663B5978 : baseBg);
            row.addView(makeScoreCell(cols[0], col, false, 0.085f));
            row.addView(makeScoreCell(cols[2], col, false, 0.4375f));
            row.addView(makeScoreCell(score, col, false, 0.2656f));
            row.addView(makeScoreCell(ping, col, false, 0.2119f));
            row.setOnClickListener(v -> {
                for (int k = 0; k < rowRefs.length; k++) {
                    if (rowRefs[k] != null)
                        rowRefs[k].setBackgroundColor(k == myIdx ? 0x663B5978 : ((k % 2 == 1) ? 0x16FFFFFF : 0x00000000));
                }
            });
            rowRefs[rIdx++] = row;
            list.addView(row);
        }
        sc.addView(list);
        panel.addView(sc, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, listH));

        // Subtle footer Close button
        LinearLayout footer = new LinearLayout(activity);
        footer.setGravity(Gravity.CENTER);
        footer.setBackgroundColor(0xE60B0E12);
        footer.setPadding((int) (8 * d), (int) (5 * d), (int) (8 * d), (int) (5 * d));
        Button close = makeDialogButton("Close", d);
        close.setOnClickListener(v -> {
            if (scoreDialog != null)
                scoreDialog.dismiss();
        });
        footer.addView(close);
        panel.addView(footer);

        host.onTypingChanged(true);
        scoreDialog = new AlertDialog.Builder(activity).setView(panel).create();
        scoreDialog.setOnDismissListener(dlg -> {
            scoreDialog = null;
            host.onTypingChanged(false);
        });
        Window sw = scoreDialog.getWindow();
        if (sw != null) {
            sw.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            sw.setLayout(panelW, ViewGroup.LayoutParams.WRAP_CONTENT);
        }
        scoreDialog.show();
    }

    private TextView makeScoreCell(String text, int color, boolean header, float weight) {
        TextView tv = new TextView(activity);
        tv.setText(text);
        tv.setTextColor(color);
        tv.setTextSize(header ? 11.5f : 11.5f);
        tv.setTypeface(Typeface.SANS_SERIF, header ? Typeface.BOLD : Typeface.NORMAL);
        tv.setShadowLayer(1.5f, 0.5f, 0.5f, Color.BLACK);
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
