package io.github.opencreatorcfw.happyscreen;

/** Where a printer's Moonraker is, as it is typed and shown. */
final class PrinterAddress {
    static final int DEFAULT_PORT = 7125;

    final String host;
    final int port;

    PrinterAddress(String host, int port) {
        this.host = host;
        this.port = port;
    }

    /**
     * "host", "host:port", "[IPv6]:port" or a pasted URL such as
     * http://host:7125/. null when it cannot be an address.
     */
    static PrinterAddress parse(String typed) {
        String h = typed.trim();
        int scheme = h.indexOf("://");
        if (scheme >= 0) {
            h = h.substring(scheme + 3);
        }
        int slash = h.indexOf('/');
        if (slash >= 0) {
            h = h.substring(0, slash);
        }
        String port = null;
        int bracket = h.indexOf(']');
        if (h.startsWith("[") && bracket > 0) {
            String rest = h.substring(bracket + 1);
            if (!rest.isEmpty() && !rest.startsWith(":")) {
                return null;
            }
            port = rest.isEmpty() ? null : rest.substring(1);
            h = h.substring(1, bracket);
        } else if (h.indexOf(':') >= 0 && h.indexOf(':') == h.lastIndexOf(':')) {  // not IPv6
            port = h.substring(h.indexOf(':') + 1);
            h = h.substring(0, h.indexOf(':'));
        }
        if (!h.matches("[A-Za-z0-9.:-]+")) {
            return null;
        }
        if (port == null) {
            return new PrinterAddress(h, DEFAULT_PORT);
        }
        if (!port.matches("[0-9]{1,5}")) {
            return null;
        }
        int number = Integer.parseInt(port);
        return number < 1 || number > 65535 ? null : new PrinterAddress(h, number);
    }

    /** Without the usual port. */
    static String text(String host, int port) {
        if (port == DEFAULT_PORT) {
            return host;
        }
        return (host.indexOf(':') >= 0 ? "[" + host + "]" : host) + ":" + port;
    }
}
