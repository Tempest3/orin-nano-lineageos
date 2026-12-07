/*
 * SPDX-License-Identifier: Apache-2.0
 */
package org.orinlineage.remoteaccess;

import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import android.os.SystemProperties;

import java.io.BufferedReader;
import java.io.IOException;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.HashMap;
import java.util.Map;

/**
 * Client for orinvnc's control socket (/dev/socket/orinvnc; protocol: vnc/src/Control.h). orinvnc enforces every
 * rule (full control only with a changed password and LAN access off, ...); this class only relays requests.
 */
final class OrinVnc {
    static final String SOCKET = "orinvnc";
    static final String ENABLE_PROP = "persist.orinvnc.enable";

    private OrinVnc() {}

    static boolean enabled() {
        return SystemProperties.getBoolean(ENABLE_PROP, false);
    }

    static void setEnabled(boolean on) {
        SystemProperties.set(ENABLE_PROP, on ? "1" : "0");
    }

    static LocalSocket connect() throws IOException {
        LocalSocket s = new LocalSocket();
        try {
            s.connect(new LocalSocketAddress(SOCKET, LocalSocketAddress.Namespace.RESERVED));
            s.setSoTimeout(15000);  // password hashing on the server side takes a moment
        } catch (IOException e) {
            s.close();
            throw e;
        }
        return s;
    }

    /** STATUS as key=value pairs. */
    static Map<String, String> status() throws IOException {
        Map<String, String> out = new HashMap<>();
        try (LocalSocket s = connect()) {
            send(s, "STATUS");
            BufferedReader in = reader(s);
            String first = in.readLine();
            if (!"OK".equals(first)) throw new IOException("STATUS: " + first);
            for (String line; (line = in.readLine()) != null; ) {
                int eq = line.indexOf('=');
                if (eq > 0) out.put(line.substring(0, eq), line.substring(eq + 1));
            }
        }
        return out;
    }

    /** Sends one request; returns null on success, else orinvnc's reason. */
    static String request(String... fields) throws IOException {
        for (String f : fields) {
            if (f.indexOf('\t') >= 0 || f.indexOf('\n') >= 0 || f.indexOf('\r') >= 0) {
                return "Tabs and line breaks are not allowed.";
            }
        }
        try (LocalSocket s = connect()) {
            send(s, String.join("\t", fields));
            String reply = reader(s).readLine();
            if ("OK".equals(reply)) return null;
            if (reply != null && reply.startsWith("ERR\t")) return reply.substring(4);
            throw new IOException("unexpected reply");
        }
    }

    static void send(LocalSocket s, String line) throws IOException {
        OutputStream out = s.getOutputStream();
        out.write((line + "\n").getBytes(StandardCharsets.UTF_8));
        out.flush();
    }

    static BufferedReader reader(LocalSocket s) throws IOException {
        return new BufferedReader(new InputStreamReader(s.getInputStream(), StandardCharsets.UTF_8));
    }
}
