package io.github.opencreatorcfw.happyscreen;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URI;
import java.net.URISyntaxException;
import java.nio.ByteBuffer;
import java.nio.charset.CharacterCodingException;
import java.nio.charset.CodingErrorAction;
import java.nio.charset.StandardCharsets;

/** Downloads the selected printer's own happyscreen.cfg, if it has one. Never reuses a local copy. */
final class PrinterConfig {
    private static final int MAX_BYTES = 256 * 1024;

    private PrinterConfig() {}

    /** Installs this connection's download, including after an internal process restart. */
    static void install(File file, byte[] config) throws IOException {
        if (file.exists() && !file.delete()) {
            throw new IOException("Unable to remove the previous printer configuration");
        }
        if (config != null) {
            try (FileOutputStream out = new FileOutputStream(file)) {
                out.write(config);
            }
        }
    }

    /** Call off the UI thread. A 404 means this printer has none. */
    static byte[] download(String host, int port) throws IOException {
        HttpURLConnection connection;
        try {
            URI uri = new URI("http", null, host, port,
                    "/server/files/config/happyscreen.cfg", "date=" + System.currentTimeMillis(), null);
            connection = (HttpURLConnection) uri.toURL().openConnection();
        } catch (URISyntaxException e) {
            throw new IOException("Invalid printer address", e);
        }
        connection.setConnectTimeout(3000);
        connection.setReadTimeout(5000);
        connection.setUseCaches(false);
        connection.setInstanceFollowRedirects(false);
        connection.setRequestProperty("Cache-Control", "no-cache");
        try {
            int status = connection.getResponseCode();
            if (status == HttpURLConnection.HTTP_NOT_FOUND) {
                return null;
            }
            if (status != HttpURLConnection.HTTP_OK) {
                throw new IOException("Moonraker returned HTTP " + status);
            }
            long length = connection.getContentLengthLong();
            if (length > MAX_BYTES) {
                throw new IOException("happyscreen.cfg exceeds 256 KiB");
            }
            ByteArrayOutputStream body = new ByteArrayOutputStream();
            try (InputStream in = connection.getInputStream()) {
                byte[] buffer = new byte[8192];
                int count;
                while ((count = in.read(buffer)) != -1) {
                    if (body.size() + count > MAX_BYTES) {
                        throw new IOException("happyscreen.cfg exceeds 256 KiB");
                    }
                    body.write(buffer, 0, count);
                }
            }
            if (length >= 0 && body.size() != length) {
                throw new IOException("Incomplete happyscreen.cfg download");
            }
            byte[] bytes = body.toByteArray();
            return hasSettings(bytes) ? bytes : null;
        } finally {
            connection.disconnect();
        }
    }

    // Only what can't be a config at all, like an error page: the screen on the
    // printer skips lines it doesn't know, and so does this one.
    private static boolean hasSettings(byte[] bytes) throws IOException {
        final String content;
        try {
            content = StandardCharsets.UTF_8.newDecoder()
                    .onMalformedInput(CodingErrorAction.REPORT)
                    .decode(ByteBuffer.wrap(bytes)).toString();
        } catch (CharacterCodingException e) {
            throw new IOException("happyscreen.cfg is not UTF-8", e);
        }
        for (String line : content.split("\n")) {
            String text = line.trim();
            if (text.isEmpty() || text.startsWith("#") || text.startsWith(";")) {
                continue;
            }
            if (text.startsWith("[")) {
                return true;
            }
            throw new IOException("happyscreen.cfg is not a config file");
        }
        return false;  // empty: as good as none
    }
}
