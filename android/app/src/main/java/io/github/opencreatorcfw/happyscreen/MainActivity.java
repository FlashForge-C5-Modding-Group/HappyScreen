package io.github.opencreatorcfw.happyscreen;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.res.Configuration;
import android.hardware.display.DisplayManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Process;
import android.util.Log;
import android.view.Display;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.Toast;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;

public class MainActivity extends Activity {
    private static final String TAG = "happyscreen";
    private static final String PREFS = "printer";
    private static final String KEY_LATER = "update_later";
    static final String EXTRA_CONNECT = "connect_selected_printer";
    static final String EXTRA_CONFIG = "printer_config";
    private SavedPrinters saved;
    private PrintersScreen printers;
    private File configFile;
    private File printerFile;
    private boolean started;
    private boolean exitRequested;
    private int startedOrientation;
    private boolean updateCheckRunning;
    private UpdateChecker.Release update;  // newer than this, once one is found
    private String updateText;
    private String shownPrinter;
    // the last printer is connected to by itself, until something is tapped
    boolean connectByItself = true;
    private int connectionAttempt;

    // the display can switch rates under us (power saving, a mode change)
    private final DisplayManager.DisplayListener displayListener = new DisplayManager.DisplayListener() {
        @Override public void onDisplayAdded(int displayId) {}
        @Override public void onDisplayRemoved(int displayId) {}
        @Override public void onDisplayChanged(int displayId) {
            Display d = getWindowManager().getDefaultDisplay();
            if (started && d != null && d.getDisplayId() == displayId) {
                HappyNative.setRefreshRate(d.getRefreshRate());
            }
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        applyKeepScreenOn();
        saved = new SavedPrinters(getSharedPreferences(PREFS, MODE_PRIVATE));
        HappyNative.setActivity(this);
        File files = getFilesDir();
        configFile = new File(files, "happyscreen.cfg");
        // This connection's copy of the printer's happyscreen.cfg
        printerFile = new File(getCacheDir(), "happyscreen.cfg");

        try {
            // replaced on every start, so an update of the app brings its own
            copyAsset("happyscreen.cfg", configFile);
            copyLanguages(new File(files, "languages"));
            if (!HappyNative.isStarted()) {
                clearPrinterConfig();
            }
        } catch (IOException e) {
            Log.e(TAG, "unable to prepare configuration", e);
            Toast.makeText(this, "Unable to prepare configuration", Toast.LENGTH_LONG).show();
            finish();
            return;
        }

        boolean preparedRestart = RestartActivity.consumePreparedRestart(this);
        boolean connect = preparedRestart && getIntent().getBooleanExtra(EXTRA_CONNECT, false);
        byte[] printerConfig = getIntent().getByteArrayExtra(EXTRA_CONFIG);
        getIntent().removeExtra(EXTRA_CONNECT);
        getIntent().removeExtra(EXTRA_CONFIG);
        if (HappyNative.isStarted() || (connect && saved.hasCurrent() && savedInstanceState == null)) {
            try {
                // Activity recreation reattaches the running UI and keeps
                // the configuration already loaded for this session.
                if (!HappyNative.isStarted()) {
                    installPrinterConfig(printerConfig);
                }
                startUi();
            } catch (IOException e) {
                Log.w(TAG, "unable to prepare printer configuration", e);
                connectByItself = false;
                showInitialPrinters();
                Toast.makeText(this, "Unable to prepare printer configuration: " + e.getMessage(),
                        Toast.LENGTH_LONG).show();
            }
        } else {
            showInitialPrinters();
        }
        // not when it starts again for another printer, nor for a build of one's own
        if (savedInstanceState == null && !preparedRestart && !HappyNative.isStarted()
                && UpdateChecker.isReleaseVersion(BuildConfig.VERSION_NAME)) {
            checkForUpdates(false);
        }
    }

    @Override
    protected void onRestart() {
        super.onRestart();
        if (!started) {
            showPrinters();
        }
    }

    @Override
    protected void onStop() {
        // A background download must not reopen the printer UI after resuming.
        cancelConnection();
        if (printers != null) {
            printers.close();
        }
        super.onStop();
    }

    private void showInitialPrinters() {
        HappyTheme theme = theme();
        View background = new View(this);
        background.setBackgroundColor(HappyTheme.opaque(theme.bg));
        setContentView(background);
        showPrinters();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            goFullscreen();
        }
    }

    /** Back opens the printers; it never leaves the screen. */
    @Override
    @SuppressWarnings("deprecation")
    public void onBackPressed() {
        showPrinters();
    }

    /** Loads its configuration and shows it. An attempt that still runs is given up. */
    void connectToPrinter(PrinterScanner.Printer p, java.util.function.Consumer<IOException> onError) {
        final String host = p.host;
        final int port = p.port;
        final int attempt = ++connectionAttempt;
        new Thread(() -> {
            try {
                byte[] config = PrinterConfig.download(host, port);
                runOnUiThread(() -> {
                    if (!isCurrentAttempt(attempt)) {
                        return;
                    }
                    try {
                        boolean restart = started || HappyNative.isStarted();
                        if (!restart) {
                            installPrinterConfig(config);
                        }
                        saved.use(host, port, p.name);
                        if (p.name == null) {
                            learnName(host, port);
                        }
                        if (restart) {
                            // Carry this download into the new process; the
                            // running UI keeps its own configuration until then.
                            RestartActivity.restart(this, config);
                        } else {
                            startUi();
                        }
                        if (printers != null) {
                            printers.close();
                        }
                    } catch (IOException e) {
                        onError.accept(e);
                    }
                });
            } catch (IOException e) {
                runOnUiThread(() -> {
                    if (!isCurrentAttempt(attempt)) {
                        return;
                    }
                    onError.accept(e);
                });
            }
        }, "printer-config").start();
    }

    private boolean isCurrentAttempt(int attempt) {
        return attempt == connectionAttempt && !isFinishing() && !isDestroyed();
    }

    private void cancelConnection() {
        connectionAttempt++;
    }

    private void clearPrinterConfig() throws IOException {
        PrinterConfig.install(printerFile, null);
    }

    private void installPrinterConfig(byte[] config) throws IOException {
        PrinterConfig.install(printerFile, config);
    }

    /** Where what was set up or changed in the app is kept, for each printer. */
    private String settingsPath(String host, int port) {
        File folder = new File(getFilesDir(), "printers");
        //noinspection ResultOfMethodCallIgnored
        folder.mkdirs();
        return new File(folder, host.replaceAll("[^A-Za-z0-9.-]", "_") + "_" + port).getAbsolutePath();
    }

    /** The look of the printer that is chosen, for the app's own dialogs. */
    private HappyTheme theme() {
        if (!saved.hasCurrent()) {
            return new HappyTheme(this, configFile);
        }
        String own = settingsPath(saved.currentHost(), saved.currentPort());
        return printerFile.exists()
                ? new HappyTheme(this, configFile, printerFile, new File(own + ".changes.cfg"))
                : new HappyTheme(this, configFile, new File(own + ".cfg"));
    }

    private void startUi() throws IOException {
        started = true;
        shownPrinter = saved.currentHost() + ":" + saved.currentPort();
        startedOrientation = getResources().getConfiguration().orientation;
        preferHighestRefreshRate();
        getSystemService(DisplayManager.class).registerDisplayListener(displayListener, null);
        // full screen first, so the surface the display is sized from is
        // the whole screen and not the area between the system bars
        goFullscreen();
        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(HappyTheme.opaque(theme().bg));
        avoidCutout(root);
        File thumbs = new File(getCacheDir(), "thumbnails");
        //noinspection ResultOfMethodCallIgnored
        thumbs.mkdirs();
        HappyNative.Start start = new HappyNative.Start(getFilesDir().getAbsolutePath(), printerFile.getAbsolutePath(),
                settingsPath(saved.currentHost(), saved.currentPort()), saved.currentHost(), saved.currentPort(),
                thumbs.getAbsolutePath());
        root.addView(new HappySurfaceView(this, start),
                new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT,
                                             FrameLayout.LayoutParams.MATCH_PARENT));
        setContentView(root);
    }

    /** The screen is laid out once, for the way the phone is held: turned, it starts again. */
    @Override
    public void onConfigurationChanged(Configuration config) {
        super.onConfigurationChanged(config);
        if (started && config.orientation != startedOrientation) {
            restartUi();
        } else if (!started && printers != null) {
            printers.close();
            showPrinters();
        }
    }

    /** From the screen's own Settings, on its thread. */
    @SuppressWarnings("unused")
    void showPrintersFromNative() {
        runOnUiThread(this::showPrinters);
    }

    // A printer's screen is looked at more than touched. The setting, once the
    // native side has read it; kept for the next activity.
    private static volatile boolean keepScreenOn = true;

    @SuppressWarnings("unused")
    void keepScreenOnFromNative(boolean on) {
        keepScreenOn = on;
        runOnUiThread(this::applyKeepScreenOn);
    }

    private void applyKeepScreenOn() {
        if (keepScreenOn) {
            getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        } else {
            getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        }
    }

    /** A setting that only counts after a restart; its thread waits for it. */
    @SuppressWarnings("unused")
    void restartFromNative() {
        runOnUiThread(this::restartUi);
    }

    private void restartUi() {
        try {
            byte[] config = null;
            if (printerFile.exists()) {
                config = new byte[(int) printerFile.length()];
                try (java.io.DataInputStream in = new java.io.DataInputStream(new java.io.FileInputStream(printerFile))) {
                    in.readFully(config);
                }
            }
            RestartActivity.restart(this, config);
        } catch (IOException e) {
            Log.e(TAG, "unable to restart", e);
        }
    }

    @Override
    protected void onDestroy() {
        connectionAttempt++;
        if (printers != null) {
            printers.close();
        }
        HappyNative.setActivity(null);
        if (started) {
            getSystemService(DisplayManager.class).unregisterDisplayListener(displayListener);
        }
        super.onDestroy();
        // The native UI and its Moonraker connection live for the process's
        // lifetime. An explicit exit stops them after the Activity cleans up.
        if (exitRequested) {
            Process.killProcess(Process.myPid());
        }
    }

    void exitApp() {
        exitRequested = true;
        if (printers != null) {
            printers.close();
        }
        finishAndRemoveTask();
    }

    /**
     * Many 90/120Hz phones run apps at 60Hz unless the window asks for more.
     * Ask for the fastest mode at the current resolution; the system may still
     * lower it (battery saver, thermal limits).
     */
    @SuppressWarnings("deprecation")
    private void preferHighestRefreshRate() {
        Display display = getWindowManager().getDefaultDisplay();
        Display.Mode current = display.getMode();
        Display.Mode best = current;
        for (Display.Mode m : display.getSupportedModes()) {
            if (m.getPhysicalWidth() == current.getPhysicalWidth()
                    && m.getPhysicalHeight() == current.getPhysicalHeight()
                    && m.getRefreshRate() > best.getRefreshRate()) {
                best = m;
            }
        }
        Log.i(TAG, "display modes: current " + current.getRefreshRate() + "Hz, requesting "
                + best.getRefreshRate() + "Hz");
        WindowManager.LayoutParams lp = getWindow().getAttributes();
        lp.preferredDisplayModeId = best.getModeId();
        getWindow().setAttributes(lp);
    }

    /** The list of printers; there is only a way back from it to a printer that shows. */
    private void showPrinters() {
        if (printers == null) {
            printers = new PrintersScreen(this, saved, theme());
            printers.show();
        }
    }

    void printersClosed() {
        cancelConnection();
        printers = null;
        goFullscreen();
    }

    /** Whether this is the printer on the screen, whatever is saved by now. */
    boolean isShowing(PrinterScanner.Printer p) {
        return started && p.key().equals(shownPrinter);
    }

    boolean isStarted() {
        return started;
    }

    /** What was set up or changed in the app goes along to a printer's new address. */
    void moveSettings(PrinterScanner.Printer from, PrinterScanner.Printer to) {
        for (String kind : new String[]{".cfg", ".changes.cfg"}) {
            File old = new File(settingsPath(from.host, from.port) + kind);
            File moved = new File(settingsPath(to.host, to.port) + kind);
            if (old.exists() && !moved.exists() && !old.renameTo(moved)) {
                Log.w(TAG, "unable to move " + old);
            }
        }
    }

    // --- updates -----------------------------------------------------------

    /**
     * Asks GitHub for a newer release. By itself, at the start, it only speaks up
     * about one, and once: after Later it is only in the list of printers.
     */
    void checkForUpdates(boolean asked) {
        if (updateCheckRunning) {
            return;
        }
        updateCheckRunning = true;
        updateState(asked ? "Checking…" : null);
        UpdateChecker.check((release, error) -> runOnUiThread(() -> {
            updateCheckRunning = false;
            if (isFinishing() || isDestroyed()) {
                return;
            }
            if (error != null) {
                Log.w(TAG, "update check failed: " + error);
                updateState(asked ? "Could not check: " + error : null);
                return;
            }
            if (!UpdateChecker.isNewer(release.tag, BuildConfig.VERSION_NAME)) {
                update = null;
                updateState("This is the newest version");
                return;
            }
            update = release;
            updateState(release.tag + " is available");
            if (asked || !release.tag.equals(getSharedPreferences(PREFS, MODE_PRIVATE).getString(KEY_LATER, null))) {
                showUpdatePrompt(release);
            }
        }));
    }

    private void updateState(String text) {
        updateText = text;
        if (printers != null) {
            printers.showUpdateState();
        }
    }

    String updateText() {
        return updateText;
    }

    /** The button beside it: to the release that was found, or to look for one. */
    void updateTapped() {
        if (update != null) {
            showUpdatePrompt(update);
        } else {
            checkForUpdates(true);
        }
    }

    boolean hasUpdate() {
        return update != null;
    }

    private void showUpdatePrompt(final UpdateChecker.Release release) {
        HappyTheme.Popup popup = theme().popup(this, "Update available",
                "HappyScreen " + release.tag + " is out. This is " + BuildConfig.VERSION_NAME + ".\n\n"
                        + "Download happyscreen.apk from the page that opens, and open it to install it."
                        + " Your printers and settings are kept.");
        popup.addButton("Later", false, v -> {
            getSharedPreferences(PREFS, MODE_PRIVATE).edit().putString(KEY_LATER, release.tag).apply();
            popup.dialog.dismiss();
        });
        popup.addButton("Open page", true, v -> {
            popup.dialog.dismiss();
            openUpdateRelease(release);
        });
        popup.dialog.setOnDismissListener(d -> goFullscreen());
        popup.show();
    }

    /** Leave downloads and installation to the browser and Android. */
    private void openUpdateRelease(UpdateChecker.Release release) {
        try {
            startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(release.pageUrl))
                    .addCategory(Intent.CATEGORY_BROWSABLE));
        } catch (ActivityNotFoundException e) {
            Log.w(TAG, "unable to open the release page", e);
            showUpdateMessage("Cannot open browser",
                    "Download happyscreen.apk from this release and install it manually:\n\n"
                            + release.pageUrl);
        }
    }

    private void showUpdateMessage(String title, String message) {
        HappyTheme.Popup popup = theme().popup(this, title, message);
        popup.addButton("OK", true, v -> popup.dialog.dismiss());
        popup.dialog.setOnDismissListener(d -> goFullscreen());
        popup.show();
    }

    /** A typed-in printer gets its hostname as its name once it answers. */
    private void learnName(String host, int port) {
        new Thread(() -> {
            String body = PrinterScanner.httpGet(host, port, "/printer/info");
            try {
                String name = new org.json.JSONObject(body).getJSONObject("result").optString("hostname", "");
                if (!name.isEmpty()) {
                    saved.learnName(host, port, name);
                }
            } catch (Exception ignored) {
                // not reachable yet; it keeps showing its address
            }
        }).start();
    }

    private void copyAsset(String name, File dest) throws IOException {
        try (InputStream in = getAssets().open(name); OutputStream out = new FileOutputStream(dest)) {
            byte[] buf = new byte[8192];
            int n;
            while ((n = in.read(buf)) > 0) {
                out.write(buf, 0, n);
            }
        }
    }

    private void copyLanguages(File folder) throws IOException {
        //noinspection ResultOfMethodCallIgnored
        folder.mkdirs();
        String[] names = getAssets().list("languages");
        for (String name : names == null ? new String[0] : names) {
            copyAsset("languages/" + name, new File(folder, name));
        }
    }

    private ComponentName homeAlias() {
        return new ComponentName(this, MainActivity.class.getPackage().getName() + ".HomeAlias");
    }

    boolean isHomeEnabled() {
        return getPackageManager().getComponentEnabledSetting(homeAlias())
                == PackageManager.COMPONENT_ENABLED_STATE_ENABLED;
    }

    void setHomeEnabled(boolean enabled) {
        getPackageManager().setComponentEnabledSetting(homeAlias(),
                enabled ? PackageManager.COMPONENT_ENABLED_STATE_ENABLED
                        : PackageManager.COMPONENT_ENABLED_STATE_DEFAULT,
                PackageManager.DONT_KILL_APP);
    }

    private void goFullscreen() {
        fillScreen(getWindow());
    }

    /** The whole screen, without the system's bars. */
    @SuppressWarnings("deprecation")
    static void fillScreen(Window window) {
        // the insets controller needs the decor; it may not exist before setContentView
        View decor = window.getDecorView();
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            window.setDecorFitsSystemWindows(false);
            hideBars(window);
        } else {
            decor.setSystemUiVisibility(
                    View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                            | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                            | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                            | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                            | View.SYSTEM_UI_FLAG_FULLSCREEN
                            | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
        }
    }

    /** Only that: a pop-up still makes room for the keyboard. */
    @SuppressWarnings("deprecation")
    static void hideBars(Window window) {
        View decor = window.getDecorView();
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            WindowInsetsController c = window.getInsetsController();
            if (c != null) {
                c.hide(WindowInsets.Type.statusBars() | WindowInsets.Type.navigationBars());
                c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            }
        } else {
            decor.setSystemUiVisibility(View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_FULLSCREEN
                    | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
        }
    }

    /** Not under a camera in the screen. */
    static void avoidCutout(View root) {
        root.setOnApplyWindowInsetsListener((v, insets) -> {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P && insets.getDisplayCutout() != null) {
                v.setPadding(insets.getDisplayCutout().getSafeInsetLeft(), insets.getDisplayCutout().getSafeInsetTop(),
                        insets.getDisplayCutout().getSafeInsetRight(), insets.getDisplayCutout().getSafeInsetBottom());
            }
            return insets;
        });
    }
}
