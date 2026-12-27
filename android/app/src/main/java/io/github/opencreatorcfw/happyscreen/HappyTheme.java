package io.github.opencreatorcfw.happyscreen;

import android.app.Activity;
import android.app.Dialog;
import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.util.DisplayMetrics;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.util.HashMap;
import java.util.Map;

/**
 * happyscreen's look for the app's own (Android) screens: the [theme]
 * colours from happyscreen.cfg and the user's override, and Montserrat, the
 * font LVGL's built-in fonts come from.
 */
final class HappyTheme {
    final int bg, surface, raised, border, text, textDim, primary, onPrimary, danger, disabled;
    final Typeface font;
    private final boolean light, gradients;
    // Theme::scale_r: happyscreen's design is 480x272, and grows with the screen
    private final float scale;

    HappyTheme(Context context, File... configs) {
        Map<String, Integer> c = new HashMap<>();
        for (File f : configs) {
            readTheme(f, c);
        }
        light = Integer.valueOf(1).equals(c.get("mode"));
        gradients = !Integer.valueOf(0).equals(c.get("gradients"));
        if (light) {  // Theme::col's light palette
            c.put("bg_colour", 0xE9EDF1);
            c.put("surface_colour", 0xFFFFFF);
            c.put("raised_colour", 0xD5DCE3);
            c.put("border_colour", 0xCBD3DB);
            c.put("text_colour", 0x1E2429);
            c.put("text_dim_colour", 0x5B6670);
            c.put("danger_colour", 0xC62828);
        }
        bg = c.getOrDefault("bg_colour", 0x282B30);
        surface = c.getOrDefault("surface_colour", bg);
        raised = c.getOrDefault("raised_colour", 0x2F3237);
        border = c.getOrDefault("border_colour", raised);
        text = c.getOrDefault("text_colour", 0xFAFAFA);
        textDim = c.getOrDefault("text_dim_colour", 0x9E9E9E);
        primary = c.getOrDefault("primary_colour", 0x2196F3);
        onPrimary = c.getOrDefault("on_primary_colour", 0xFFFFFF);
        danger = c.getOrDefault("danger_colour", 0xD32F2F);
        disabled = c.getOrDefault("disabled_colour", 0x757575);
        Typeface tf;
        try {
            tf = Typeface.createFromAsset(context.getAssets(), "Montserrat-Medium.ttf");
        } catch (RuntimeException e) {
            tf = Typeface.DEFAULT;
        }
        font = tf;
        DisplayMetrics dm = context.getResources().getDisplayMetrics();
        // the same whichever way round it is held
        scale = Math.min(Math.max(dm.widthPixels, dm.heightPixels) / 480f,
                         Math.min(dm.widthPixels, dm.heightPixels) / 272f);
    }

    /** Later files win, as the override does over the main config. */
    private static void readTheme(File f, Map<String, Integer> out) {
        if (f == null || !f.exists()) {
            return;
        }
        try (BufferedReader r = new BufferedReader(new FileReader(f))) {
            String section = "";
            String line;
            while ((line = r.readLine()) != null) {
                String t = line.trim();
                if (t.isEmpty() || t.startsWith("#") || t.startsWith(";")) {
                    continue;
                }
                if (t.startsWith("[")) {
                    section = t;
                    continue;
                }
                int sep = t.indexOf(':') >= 0 ? t.indexOf(':') : t.indexOf('=');
                if (sep < 0) {
                    continue;
                }
                String key = t.substring(0, sep).trim();
                String val = t.substring(sep + 1).trim();
                int hash = val.indexOf('#');
                if (hash >= 0) {
                    val = val.substring(0, hash).trim();
                }
                if (section.equals("[ui]") && key.equals("gradients")) {
                    out.put(key, val.matches("(?i)false|0|no|off") ? 0 : 1);
                }
                if (!section.equals("[theme]")) {
                    continue;
                }
                if (key.equals("mode")) {
                    out.put(key, val.equals("light") ? 1 : 0);
                    continue;
                }
                try {
                    out.put(key, Integer.decode(val) & 0xFFFFFF);
                } catch (NumberFormatException ignored) {
                    // not a colour
                }
            }
        } catch (Exception ignored) {
            // unreadable: defaults
        }
    }

    static int opaque(int rgb) {
        return 0xFF000000 | rgb;
    }

    static int alpha(int rgb, int a) {
        return (a << 24) | (rgb & 0xFFFFFF);
    }

    /** A length of happyscreen's design, in this screen's pixels. */
    int r(float v) {
        return Math.round(v * scale);
    }

    int gap() {
        return r(6);
    }

    /** share/255 of a, the rest of b. */
    private static int mix(int a, int b, int share) {
        int out = 0;
        for (int shift = 0; shift <= 16; shift += 8) {
            int x = (a >> shift) & 0xFF, y = (b >> shift) & 0xFF;
            out |= ((x * share + y * (255 - share)) / 255) << shift;
        }
        return out;
    }

    /** Theme::paint: a fill the text reads on, lit from above. */
    private GradientDrawable paint(int colour, float opacity) {
        int level = (3 * (colour >> 16 & 0xFF) + 4 * (colour >> 8 & 0xFF) + (colour & 0xFF)) / 8;
        if (light && level < 170) {
            colour = mix(colour, 0xFFFFFF, 140);
        } else if (!light && level > 170) {
            colour = mix(colour, 0, 170);
        }
        int alpha = Math.round(opacity * 255);
        GradientDrawable d = gradients
                ? new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM, new int[]{
                        alpha(mix(0xFFFFFF, colour, 28), alpha), alpha(mix(0, colour, light ? 16 : 56), alpha)})
                : flat(alpha(colour, alpha), 0);
        d.setCornerRadius(r(7));
        return d;
    }

    private GradientDrawable flat(int fill, int stroke) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(fill);
        d.setCornerRadius(r(7));
        if (stroke != 0) {
            d.setStroke(1, stroke);
        }
        return d;
    }

    /** A fill that shows the accent, or darkens, under a finger. */
    private StateListDrawable pressable(int fill, int pressed) {
        StateListDrawable d = new StateListDrawable();
        d.addState(new int[]{-android.R.attr.state_enabled}, paint(raised, 1f));
        d.addState(new int[]{android.R.attr.state_pressed}, paint(pressed, 1f));
        d.addState(new int[]{}, paint(fill, 1f));
        return d;
    }

    TextView text(TextView v, float size, boolean dim) {
        v.setTypeface(font);
        v.setTextSize(TypedValue.COMPLEX_UNIT_PX, r(size));
        v.setTextColor(opaque(dim ? textDim : text));
        v.setIncludeFontPadding(false);
        return v;
    }

    /** One line, cut off with dots where it does not fit. */
    TextView line(TextView v, float size, boolean dim) {
        text(v, size, dim);
        v.setSingleLine(true);
        v.setEllipsize(android.text.TextUtils.TruncateAt.END);
        return v;
    }

    /** A row of a list that can be tapped; the accent is for the one in use. */
    void card(View v, boolean accent) {
        int fill = accent ? primary : surface;
        v.setBackground(pressable(fill, mix(0, fill, 50)));
    }

    /** A row with a setting. */
    void panel(View v) {
        v.setBackground(paint(surface, 1f));
    }

    EditText input(EditText v) {
        text(v, 14, false);
        v.setHintTextColor(opaque(textDim));
        v.setPadding(r(8), r(8), r(8), r(8));
        StateListDrawable bgd = new StateListDrawable();
        bgd.addState(new int[]{android.R.attr.state_focused}, flat(opaque(bg), opaque(primary)));
        bgd.addState(new int[]{}, flat(opaque(bg), opaque(border)));
        v.setBackground(bgd);
        if (android.os.Build.VERSION.SDK_INT >= 29) {
            GradientDrawable cursor = new GradientDrawable();
            cursor.setColor(opaque(primary));
            cursor.setSize(r(1), 0);
            v.setTextCursorDrawable(cursor);
        }
        return v;
    }

    /** The system's square one does not suit rounded corners. */
    private static void noFocusBox(View v) {
        if (android.os.Build.VERSION.SDK_INT >= 26) {
            v.setDefaultFocusHighlightEnabled(false);
        }
    }

    /** happyscreen's grey button; {@code accent} for the main action. */
    Button button(Button b, boolean accent) {
        b.setAllCaps(false);
        b.setTypeface(font);
        b.setTextSize(TypedValue.COMPLEX_UNIT_PX, r(13));
        b.setBackground(pressable(accent ? primary : raised, accent ? mix(0, primary, 50) : primary));
        b.setStateListAnimator(null);
        b.setTextColor(new ColorStateList(
                new int[][]{{-android.R.attr.state_enabled}, {android.R.attr.state_pressed}, {}},
                new int[]{opaque(disabled), opaque(onPrimary), opaque(accent ? onPrimary : text)}));
        b.setPadding(r(12), 0, r(12), 0);
        b.setMinWidth(r(52));
        b.setMinimumWidth(r(52));
        b.setMinHeight(r(34));
        b.setMinimumHeight(r(34));
        noFocusBox(b);
        return b;
    }

    /** The bar at the top of a page: a back arrow, unless there is no way back, and its title. */
    LinearLayout header(Context context, String title, View.OnClickListener back) {
        LinearLayout bar = new LinearLayout(context);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setBackgroundColor(opaque(surface));
        bar.setPadding(2 * gap(), 0, gap(), 0);
        bar.setMinimumHeight(r(34));
        LinearLayout touch = new LinearLayout(context);
        touch.setGravity(Gravity.CENTER_VERTICAL);
        if (back != null) {
            touch.setOnClickListener(back);
            noFocusBox(touch);
            touch.setContentDescription("Back");
            View arrow = new View(context) {
                private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
                private final Path path = new Path();

                @Override
                protected void onDraw(Canvas canvas) {
                    paint.setColor(opaque(text));
                    paint.setStyle(Paint.Style.STROKE);
                    paint.setStrokeCap(Paint.Cap.ROUND);
                    paint.setStrokeWidth(r(2.2f));
                    path.rewind();
                    path.moveTo(r(7.5f), r(2));
                    path.lineTo(r(2), r(7.5f));
                    path.lineTo(r(7.5f), r(13));
                    canvas.drawPath(path, paint);
                }
            };
            LinearLayout.LayoutParams size = new LinearLayout.LayoutParams(r(10), r(15));
            size.rightMargin = 2 * gap();
            touch.addView(arrow, size);
        }
        TextView label = line(new TextView(context), 16, false);
        label.setText(title);
        touch.addView(label);
        bar.addView(touch, new LinearLayout.LayoutParams(0, r(34), 1f));
        return bar;
    }

    /** One of happyscreen's pop-ups: a title, the given body and a row of buttons. */
    final class Popup {
        final Dialog dialog;
        private final LinearLayout buttons;

        Popup(Activity activity, String title, View body) {
            dialog = new Dialog(activity);
            dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
            LinearLayout panel = new LinearLayout(activity);
            panel.setOrientation(LinearLayout.VERTICAL);
            panel.setBackground(flat(opaque(surface), opaque(border)));
            panel.setPadding(r(12), r(12), r(12), r(12));

            TextView t = line(new TextView(activity), 16, false);
            t.setText(title);
            panel.addView(t);
            // what gives way on a low screen, or over a keyboard, is the body
            ScrollView scroll = new ScrollView(activity);
            scroll.addView(body);
            LinearLayout.LayoutParams rest = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f);
            rest.topMargin = rest.bottomMargin = r(9);
            panel.addView(scroll, rest);

            buttons = new LinearLayout(activity);
            buttons.setGravity(Gravity.CENTER_VERTICAL | Gravity.END);
            panel.addView(buttons, new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

            dialog.setContentView(panel);
            Window w = dialog.getWindow();
            if (w != null) {
                w.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
                int width = activity.getResources().getDisplayMetrics().widthPixels;
                w.setLayout(Math.min(width - 2 * gap(), r(360)), ViewGroup.LayoutParams.WRAP_CONTENT);
                w.addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
                w.setDimAmount(0.5f);
                w.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
            }
        }

        /** Buttons added after this sit at the right. */
        void spacer() {
            buttons.addView(new View(dialog.getContext()), new LinearLayout.LayoutParams(0, 1, 1f));
        }

        Button addButton(String label, boolean accent, View.OnClickListener onClick) {
            Button b = button(new Button(dialog.getContext()), accent);
            b.setText(label);
            b.setOnClickListener(onClick);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            if (buttons.getChildCount() > 0) {
                lp.leftMargin = gap();
            }
            buttons.addView(b, lp);
            return b;
        }

        void show() {
            dialog.show();
            MainActivity.hideBars(dialog.getWindow());
        }
    }

    Popup popup(Activity activity, String title, View body) {
        return new Popup(activity, title, body);
    }

    Popup popup(Activity activity, String title, String message) {
        TextView body = text(new TextView(activity), 13, false);
        body.setText(message);
        body.setLineSpacing(r(2), 1f);
        return popup(activity, title, body);
    }
}
