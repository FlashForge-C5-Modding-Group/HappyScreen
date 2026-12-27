package io.github.opencreatorcfw.happyscreen;

import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
import java.util.concurrent.Executor;

/** Checks printer retries and delayed network replies without Android or a printer. */
public final class PrinterConnectionCheckTest {
    public static void main(String[] args) {
        allPrintersRefreshSilently();
        refreshKeepsStatusUntilReply();
        discoverySupersedesPendingChecks();
        forgettingAndClosingStopChecks();
        addresses();
        System.out.println("Printer address and background refresh tests passed");
    }

    private static final PrinterConnectionCheck.State ONLINE = PrinterConnectionCheck.State.ONLINE;
    private static final PrinterConnectionCheck.State OFFLINE = PrinterConnectionCheck.State.OFFLINE;
    private static final PrinterConnectionCheck.State UNCHECKED = PrinterConnectionCheck.State.UNCHECKED;

    private static void allPrintersRefreshSilently() {
        Fixture f = new Fixture();
        f.online.add("first:7125");
        f.check.watch("first", 7125);
        f.check.watch("first", 80);
        f.check.watch("third", 7126);
        f.check.refresh();
        require(f.check.state("first", 7125) == UNCHECKED && f.notifications.isEmpty(), "No checking state is shown");
        f.check.refresh();
        require(f.background.pending.size() == 3, "Does not overlap pending checks");
        f.finishChecks();
        require(f.check.state("first", 7125) == ONLINE && f.check.state("first", 80) == OFFLINE,
                "Each host and port is checked independently");
        int notifications = f.notifications.size();
        f.check.refresh();
        f.finishChecks();
        require(f.notifications.size() == notifications, "Unchanged replies do not notify the UI");
        f.online.add("third:7126");
        f.check.refresh();
        f.finishChecks();
        require(f.notifications.size() == notifications + 1 && f.check.state("third", 7126) == ONLINE,
                "Only changed states notify the UI");
    }

    private static void refreshKeepsStatusUntilReply() {
        Fixture f = new Fixture();
        f.online.add("printer:7125");
        f.check.watch("printer", 7125);
        f.check.refresh();
        f.finishChecks();
        f.online.clear();
        f.check.refresh();
        f.background.run(0);
        require(f.check.state("printer", 7125) == ONLINE, "Keeps the result until the reply is on the UI thread");
        f.main.run(0);
        require(f.check.state("printer", 7125) == OFFLINE, "Notices a printer going offline");
    }

    private static void discoverySupersedesPendingChecks() {
        Fixture f = new Fixture();
        f.check.watch("printer", 7125);
        f.check.refresh();
        f.background.run(0);
        f.check.found("printer", 7125);
        f.main.run(0);
        require(f.check.state("printer", 7125) == ONLINE, "An old failed probe cannot undo network discovery");
        int notifications = f.notifications.size();
        f.check.found("printer", 7125);
        require(f.notifications.size() == notifications, "Repeated discovery does not notify the UI");
        f.check.found("other", 7126);
        f.check.refresh();
        require(f.background.pending.size() == 2, "Rechecks saved and discovered printers");
    }

    private static void forgettingAndClosingStopChecks() {
        Fixture f = new Fixture();
        f.check.watch("forgotten", 7125);
        f.check.refresh();
        f.background.run(0);
        f.check.remove("forgotten", 7125);
        f.main.run(0);
        f.check.refresh();
        require(f.notifications.isEmpty() && f.background.pending.isEmpty(),
                "A forgotten printer's pending failure is ignored and checks stop");
        f.check.watch("printer", 7125);
        f.check.refresh();
        f.check.cancel();
        f.finishChecks();
        f.check.refresh();
        require(f.notifications.isEmpty() && f.background.pending.isEmpty(), "Closing discards every printer");
    }

    private static void addresses() {
        String[][] good = {{"192.168.1.50", "192.168.1.50", "7125"}, {" http://printer.local:80/ ", "printer.local", "80"},
                {"k1-max", "k1-max", "7125"}, {"fe80::1", "fe80::1", "7125"}, {"[fe80::1]:81", "fe80::1", "81"}};
        for (String[] g : good) {
            PrinterAddress a = PrinterAddress.parse(g[0]);
            require(a != null && a.host.equals(g[1]) && a.port == Integer.parseInt(g[2]), "Reads " + g[0]);
            PrinterAddress again = PrinterAddress.parse(PrinterAddress.text(a.host, a.port));
            require(again.host.equals(a.host) && again.port == a.port, "Reads back what it shows for " + g[0]);
        }
        for (String bad : new String[]{"", " ", "http://", ":7125", "host:", "host:0", "host:70000", "host:x", "a b",
                "[fe80::1]x"}) {
            require(PrinterAddress.parse(bad) == null, "Refuses '" + bad + "'");
        }
    }

    private static final class Fixture {
        final QueueExecutor background = new QueueExecutor();
        final QueueExecutor main = new QueueExecutor();
        final Set<String> online = new HashSet<>();
        final List<String> notifications = new ArrayList<>();
        final PrinterConnectionCheck check = new PrinterConnectionCheck(background, main, (host, port) -> {
            return online.contains(host + ":" + port);
        }, (host, port, state) -> {
            notifications.add(host + ":" + port + "=" + state);
        });

        void finishChecks() {
            while (!background.pending.isEmpty()) {
                background.run(0);
            }
            while (!main.pending.isEmpty()) {
                main.run(0);
            }
        }
    }

    private static final class QueueExecutor implements Executor {
        private final List<Runnable> pending = new ArrayList<>();

        @Override
        public void execute(Runnable task) {
            pending.add(task);
        }

        void run(int index) {
            pending.remove(index).run();
        }
    }

    private static void require(boolean condition, String message) {
        if (!condition) {
            throw new AssertionError(message);
        }
    }
}
