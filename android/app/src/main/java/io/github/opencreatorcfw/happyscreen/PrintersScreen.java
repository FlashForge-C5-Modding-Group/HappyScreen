package io.github.opencreatorcfw.happyscreen;

import android.app.Dialog;
import android.content.res.Configuration;
import android.graphics.drawable.ColorDrawable;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.util.Log;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * The printers, as a page of happyscreen: those that are saved, those on the
 * network, and what concerns the app rather than a printer. A tap on a printer
 * shows it. It lies over the running screen, or stands alone before there is one.
 */
final class PrintersScreen {
    private static final String TAG = "happyscreen";
    private static final int CHECK_EVERY_MS = 5000;

    private final MainActivity app;
    private final SavedPrinters saved;
    private final HappyTheme theme;
    private final Dialog dialog;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final PrinterConnectionCheck connection;
    private final Map<String, Card> cards = new LinkedHashMap<>();
    private final List<PrinterScanner.Printer> found = new ArrayList<>();
    private final LinearLayout savedBox;
    private final LinearLayout foundBox;
    private final TextView savedLabel;
    private final Setting network;
    private final Setting update;
    private PrinterScanner scanner;
    private String connecting;  // key of the printer that is being connected to
    private String failed;      // and of the one that this did not work for
    private String failure;
    private boolean retry;      // it is the last one used: once it is on, try again
    private boolean closed;

    PrintersScreen(MainActivity app, SavedPrinters saved, HappyTheme theme) {
        this.app = app;
        this.saved = saved;
        this.theme = theme;
        connection = new PrinterConnectionCheck(task -> new Thread(task, "printer-status").start(),
                app::runOnUiThread, PrinterScanner::isOnline, this::stateChanged);

        int gap = theme.gap();
        LinearLayout page = column();
        LinearLayout header = theme.header(app, "Printers", app.isStarted() ? v -> close() : null);
        Button exit = theme.button(new Button(app), false);
        exit.setText("Exit");
        exit.setMinHeight(theme.r(26));
        exit.setMinimumHeight(theme.r(26));
        exit.setOnClickListener(v -> app.exitApp());
        header.addView(exit, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, theme.r(26)));
        page.addView(header, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, theme.r(34)));

        savedBox = column();
        foundBox = column();
        savedLabel = label("Your printers");
        Button add = theme.button(new Button(app), false);
        add.setText("Add printer");
        add.setOnClickListener(v -> edit(null));
        network = new Setting("On this network", "Search again", v -> search());
        update = new Setting("HappyScreen " + BuildConfig.VERSION_NAME, "Check", v -> app.updateTapped());
        Setting home = new Setting("Home screen", "", null);
        home.detail.setText("Open HappyScreen with the home button");
        home.button.setOnClickListener(v -> {
            app.setHomeEnabled(!app.isHomeEnabled());
            showHome(home.button);
        });
        showHome(home.button);

        // side by side where there is room, as happyscreen does
        boolean wide = app.getResources().getConfiguration().orientation == Configuration.ORIENTATION_LANDSCAPE;
        LinearLayout left = column();
        left.setPadding(gap, gap, gap, gap);
        LinearLayout right = left;
        LinearLayout.LayoutParams rest = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f);
        if (wide) {
            right = column();
            right.setPadding(0, gap, gap, gap);
            LinearLayout both = new LinearLayout(app);
            both.setBaselineAligned(false);
            both.addView(scrolling(left), new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));
            both.addView(scrolling(right), new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));
            page.addView(both, rest);
        } else {
            page.addView(scrolling(left), rest);
        }
        put(left, savedLabel);
        put(left, savedBox);
        put(left, add);
        put(right, network.box);
        put(right, foundBox);
        put(right, home.box);
        put(right, update.box);

        dialog = new Dialog(app, android.R.style.Theme_DeviceDefault_NoActionBar_Fullscreen);
        dialog.setContentView(page);
        dialog.setCancelable(app.isStarted());
        dialog.setOnDismissListener(d -> close());
        Window window = dialog.getWindow();
        window.setBackgroundDrawable(new ColorDrawable(HappyTheme.opaque(theme.bg)));
        window.setLayout(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            WindowManager.LayoutParams lp = window.getAttributes();
            lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            window.setAttributes(lp);
        }
        MainActivity.avoidCutout(page);
    }

    void show() {
        for (PrinterScanner.Printer p : saved.all()) {
            connection.watch(p.host, p.port);
        }
        list();
        showUpdateState();
        dialog.show();
        MainActivity.fillScreen(dialog.getWindow());
        search();
        handler.postDelayed(new Runnable() {
            @Override
            public void run() {
                connection.refresh();
                handler.postDelayed(this, CHECK_EVERY_MS);
            }
        }, CHECK_EVERY_MS);
        if (!app.isStarted() && app.connectByItself && saved.hasCurrent()) {
            PrinterScanner.Printer last = saved.find(saved.currentHost(), saved.currentPort());
            if (last != null) {
                connect(last, false);
            }
        }
    }

    /**
     * Done when it returns, so that another can be opened right away: a dialog
     * only tells of its dismissal later.
     */
    void close() {
        if (closed) {
            return;
        }
        closed = true;
        connection.cancel();
        handler.removeCallbacksAndMessages(null);
        if (scanner != null) {
            scanner.stop();
        }
        dialog.dismiss();
        app.printersClosed();
    }

    // --- the lists ----------------------------------------------------------

    /** A printer in either list. */
    private final class Card {
        final PrinterScanner.Printer printer;
        final LinearLayout box = new LinearLayout(app);
        private final TextView title = theme.line(new TextView(app), 15, false);
        private final TextView detail = theme.text(new TextView(app), 11, true);

        Card(PrinterScanner.Printer p, boolean isSaved) {
            printer = p;
            box.setGravity(Gravity.CENTER_VERTICAL);
            box.setMinimumHeight(theme.r(46));
            box.setPadding(2 * theme.gap(), theme.gap(), theme.gap(), theme.gap());
            LinearLayout words = column();
            title.setText(p.title());
            words.addView(title);
            LinearLayout.LayoutParams below = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            below.topMargin = theme.r(3);
            words.addView(detail, below);
            box.addView(words, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            box.setOnClickListener(v -> connect(printer, true));
            if (isSaved) {
                Button edit = theme.button(new Button(app), false);
                edit.setText("Edit");
                edit.setOnClickListener(v -> edit(printer));
                LinearLayout.LayoutParams beside = new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                beside.leftMargin = theme.gap();
                box.addView(edit, beside);
            }
            refresh();
        }

        void refresh() {
            boolean inUse = app.isShowing(printer);
            boolean isFailed = printer.key().equals(failed);
            theme.card(box, inUse);
            title.setTextColor(HappyTheme.opaque(inUse ? theme.onPrimary : theme.text));
            String state;
            if (printer.key().equals(connecting)) {
                state = "connecting…";
            } else if (isFailed) {
                state = failure;
            } else if (inUse) {
                state = "in use";
            } else {
                switch (connection.state(printer.host, printer.port)) {
                    case ONLINE: state = "online"; break;
                    case OFFLINE: state = "offline"; break;
                    default: state = ""; break;
                }
            }
            String text = printer.title().equals(printer.address()) ? "" : printer.address();
            text += text.isEmpty() || state.isEmpty() ? state : ", " + state;
            detail.setText(text.isEmpty() ? " " : text.substring(0, 1).toUpperCase(Locale.ROOT) + text.substring(1));
            detail.setTextColor(inUse ? HappyTheme.alpha(theme.onPrimary, 0xC8) : HappyTheme.opaque(theme.textDim));
        }
    }

    private void list() {
        cards.clear();
        savedBox.removeAllViews();
        foundBox.removeAllViews();
        List<PrinterScanner.Printer> all = saved.all();
        for (PrinterScanner.Printer p : all) {
            show(p, savedBox, true);
        }
        for (PrinterScanner.Printer p : found) {
            show(p, foundBox, false);
        }
        savedLabel.setText(all.isEmpty() ? "Pick a printer on the network, or add yours" : "Your printers");
        savedBox.setVisibility(all.isEmpty() ? View.GONE : View.VISIBLE);
        foundBox.setVisibility(foundBox.getChildCount() == 0 ? View.GONE : View.VISIBLE);
    }

    private void show(PrinterScanner.Printer p, LinearLayout box, boolean isSaved) {
        if (!cards.containsKey(p.key())) {
            Card card = new Card(p, isSaved);
            cards.put(p.key(), card);
            put(box, card.box);
        }
    }

    private void refreshCards() {
        for (Card card : cards.values()) {
            card.refresh();
        }
    }

    private void stateChanged(String host, int port, PrinterConnectionCheck.State state) {
        Card card = cards.get(host + ":" + port);
        if (card == null) {
            return;
        }
        if (retry && state == PrinterConnectionCheck.State.ONLINE && card.printer.key().equals(failed)) {
            connect(card.printer, false);
            return;
        }
        card.refresh();
    }

    private void search() {
        if (scanner != null) {
            scanner.stop();
        }
        connection.refresh();
        network.detail.setText("Searching…");
        network.button.setEnabled(false);
        scanner = new PrinterScanner(app, new PrinterScanner.Listener() {
            @Override
            public void onFound(PrinterScanner.Printer p) {
                PrinterScanner.Printer known = saved.find(p.host, p.port);
                if (known != null ? known.name == null && p.name != null : !cards.containsKey(p.key())) {
                    if (known != null) {
                        saved.learnName(p.host, p.port, p.name);
                    } else {
                        found.add(p);
                    }
                    list();
                }
                connection.found(p.host, p.port);
            }

            @Override
            public void onFinished(int probed) {
                int n = foundBox.getChildCount();
                network.detail.setText(n > 0 ? "Tap one to add it"
                        : saved.all().isEmpty() ? "No printers found" : "No others found");
                network.button.setEnabled(true);
            }
        });
        scanner.start();
    }

    // --- one printer --------------------------------------------------------

    private void connect(PrinterScanner.Printer p, boolean tapped) {
        if (tapped) {
            app.connectByItself = false;
        }
        if (app.isShowing(p)) {
            close();
            return;
        }
        connecting = p.key();
        failed = null;
        refreshCards();
        app.connectToPrinter(p, error -> {
            Log.w(TAG, "unable to load the configuration of " + p.key(), error);
            connecting = null;
            failed = p.key();
            failure = connection.state(p.host, p.port) == PrinterConnectionCheck.State.ONLINE
                    ? "could not read its happyscreen.cfg: " + error.getMessage() : "does not answer";
            retry = !tapped;
            refreshCards();
        });
    }

    /** Its name and address; null for one to add. */
    private void edit(PrinterScanner.Printer old) {
        app.connectByItself = false;
        retry = false;
        EditText name = theme.input(new EditText(app));
        name.setSingleLine(true);
        name.setHint("Optional");
        name.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_WORDS);
        name.setImeOptions(EditorInfo.IME_ACTION_NEXT | EditorInfo.IME_FLAG_NO_EXTRACT_UI);
        EditText address = theme.input(new EditText(app));
        address.setSingleLine(true);
        address.setHint("192.168.1.50");
        address.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        address.setImeOptions(EditorInfo.IME_ACTION_DONE | EditorInfo.IME_FLAG_NO_EXTRACT_UI);
        if (old != null) {
            name.setText(old.name);
            address.setText(old.address());
        }
        TextView hint = theme.text(new TextView(app), 11, true);
        hint.setText("The printer's IP address or name");

        // beside each other on a low screen: the keyboard takes half of it
        boolean wide = app.getResources().getConfiguration().orientation == Configuration.ORIENTATION_LANDSCAPE;
        LinearLayout fields = wide ? new LinearLayout(app) : column();
        for (Object[] field : new Object[][]{{"Name", name}, {"Address", address}}) {
            LinearLayout one = column();
            put(one, label((String) field[0]));
            put(one, (View) field[1]);
            LinearLayout.LayoutParams lp = wide
                    ? new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
                    : new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                                                    ViewGroup.LayoutParams.WRAP_CONTENT);
            if (fields.getChildCount() > 0) {
                lp.leftMargin = wide ? theme.gap() : 0;
                lp.topMargin = wide ? 0 : theme.gap();
            }
            fields.addView(one, lp);
        }
        LinearLayout body = column();
        put(body, fields);
        put(body, hint);

        HappyTheme.Popup popup = theme.popup(app, old == null ? "Add printer" : "Edit printer", body);
        if (old != null && !app.isShowing(old)) {
            Button remove = popup.addButton("Remove", false, v -> {
                popup.dialog.dismiss();
                saved.remove(old);
                connection.remove(old.host, old.port);
                list();
            });
            remove.setTextColor(HappyTheme.opaque(theme.danger));
            popup.spacer();
        }
        popup.addButton("Cancel", false, v -> popup.dialog.dismiss());
        Runnable save = () -> {
            PrinterAddress typed = PrinterAddress.parse(address.getText().toString());
            if (typed == null) {
                hint.setText("That is not an address. It looks like 192.168.1.50");
                hint.setTextColor(HappyTheme.opaque(theme.danger));
                address.requestFocus();
                return;
            }
            popup.dialog.dismiss();
            String called = name.getText().toString().trim();
            save(old, new PrinterScanner.Printer(typed.host, typed.port, called.isEmpty() ? null : called));
        };
        popup.addButton("Save", true, v -> save.run());
        address.setOnEditorActionListener((v, action, event) -> {
            if (action == EditorInfo.IME_ACTION_DONE) {
                save.run();
                return true;
            }
            return false;
        });
        popup.dialog.setOnDismissListener(d -> MainActivity.fillScreen(dialog.getWindow()));
        popup.show();
    }

    private void save(PrinterScanner.Printer old, PrinterScanner.Printer p) {
        boolean moved = old != null && !old.key().equals(p.key());
        boolean showing = old != null && app.isShowing(old);
        if (old == null) {
            saved.add(p);
        } else {
            saved.replace(old, p);
        }
        if (moved) {
            app.moveSettings(old, p);
            connection.remove(old.host, old.port);
        }
        connection.watch(p.host, p.port);
        list();
        connection.refresh();
        // the one on the screen follows its new address, and the first is what is wanted
        if ((showing && moved) || (old == null && !app.isStarted())) {
            connect(p, true);
        }
    }

    // --- the app itself -------------------------------------------------------

    /** A line with something to do at its right. */
    private final class Setting {
        final LinearLayout box = new LinearLayout(app);
        final TextView detail = theme.text(new TextView(app), 11, true);
        final Button button = theme.button(new Button(app), false);

        Setting(String title, String action, View.OnClickListener onTap) {
            theme.panel(box);
            box.setGravity(Gravity.CENTER_VERTICAL);
            box.setMinimumHeight(theme.r(46));
            box.setPadding(2 * theme.gap(), theme.gap(), theme.gap(), theme.gap());
            LinearLayout words = column();
            TextView name = theme.line(new TextView(app), 13, false);
            name.setText(title);
            words.addView(name);
            LinearLayout.LayoutParams below = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            below.topMargin = theme.r(3);
            words.addView(detail, below);
            box.addView(words, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            button.setText(action);
            button.setOnClickListener(onTap);
            LinearLayout.LayoutParams beside = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            beside.leftMargin = theme.gap();
            box.addView(button, beside);
        }
    }

    private void showHome(Button button) {
        boolean on = app.isHomeEnabled();
        theme.button(button, on);
        button.setText(on ? "On" : "Off");
    }

    void showUpdateState() {
        String text = app.updateText();
        update.detail.setText(text == null ? "Looks for a new version when it starts" : text);
        theme.button(update.button, app.hasUpdate());
        update.button.setText(app.hasUpdate() ? "Update" : "Check");
    }

    // --- layout ---------------------------------------------------------------

    private LinearLayout column() {
        LinearLayout box = new LinearLayout(app);
        box.setOrientation(LinearLayout.VERTICAL);
        return box;
    }

    private ScrollView scrolling(View content) {
        ScrollView scroll = new ScrollView(app);
        scroll.addView(content);
        return scroll;
    }

    private TextView label(String text) {
        TextView v = theme.text(new TextView(app), 12, true);
        v.setText(text);
        return v;
    }

    /** One gap below what is there. */
    private void put(LinearLayout box, View v) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = box.getChildCount() > 0 ? theme.gap() : 0;
        box.addView(v, lp);
    }
}
