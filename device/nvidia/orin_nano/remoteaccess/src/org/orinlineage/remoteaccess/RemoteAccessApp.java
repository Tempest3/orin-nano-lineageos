/*
 * SPDX-License-Identifier: Apache-2.0
 */
package org.orinlineage.remoteaccess;

import android.app.Application;
import android.app.KeyguardManager;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.Intent;
import android.net.LocalSocket;
import android.net.nsd.NsdManager;
import android.net.nsd.NsdServiceInfo;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;

import java.io.IOException;
import java.io.InputStream;
import java.util.Map;
import java.util.concurrent.CopyOnWriteArrayList;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Persistent process (uid system). While orinvnc runs it keeps a WATCH connection to it:
 *  - reports the device-locked state (orinvnc's limited mode drops input while locked; without this connection
 *    orinvnc treats the device as locked),
 *  - on every settings change: the "change the default password" notification and the mDNS announcement
 *    (_rfb._tcp, only while LAN access is on).
 */
public class RemoteAccessApp extends Application {
    private static final String TAG = "OrinRemoteAccess";
    private static final String CHANNEL = "remote_access";
    private static final int NOTIFICATION_ID = 1;
    private static final String MDNS_TYPE = "_rfb._tcp";

    static final CopyOnWriteArrayList<Runnable> sListeners = new CopyOnWriteArrayList<>();

    private final Handler mMain = new Handler(Looper.getMainLooper());
    private NsdManager mNsd;
    private NsdManager.RegistrationListener mRegistration;
    private int mRegisteredPort = -1;

    @Override
    public void onCreate() {
        super.onCreate();
        NotificationManager nm = getSystemService(NotificationManager.class);
        nm.createNotificationChannel(new NotificationChannel(CHANNEL, getString(R.string.notification_channel),
                NotificationManager.IMPORTANCE_DEFAULT));
        mNsd = getSystemService(NsdManager.class);
        Thread watcher = new Thread(this::watchLoop, "orinvnc-watch");
        watcher.setDaemon(true);
        watcher.start();
    }

    /** Re-reads orinvnc's status (any thread). */
    void refresh() {
        new Thread(() -> {
            Map<String, String> st = null;
            if (OrinVnc.enabled()) {
                try {
                    st = OrinVnc.status();
                } catch (IOException e) {
                    Log.w(TAG, "status: " + e.getMessage());
                }
            }
            final Map<String, String> status = st;
            mMain.post(() -> apply(status));
        }, "orinvnc-status").start();
    }

    private void apply(Map<String, String> st) {
        boolean defaultPassword = st != null && "1".equals(st.get("password_default"));
        boolean lan = st != null && "1".equals(st.get("lan"));
        int port = -1;
        try {
            if (st != null) port = Integer.parseInt(st.get("port"));
        } catch (NumberFormatException | NullPointerException e) {
            port = -1;
        }
        updateNotification(defaultPassword);
        updateMdns(lan ? port : -1);
        for (Runnable r : sListeners) r.run();
    }

    private void updateNotification(boolean show) {
        NotificationManager nm = getSystemService(NotificationManager.class);
        if (!show) {
            nm.cancel(NOTIFICATION_ID);
            return;
        }
        PendingIntent open = PendingIntent.getActivity(this, 0,
                new Intent(this, RemoteAccessActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK),
                PendingIntent.FLAG_IMMUTABLE);
        Notification n = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.ic_remote_access)
                .setContentTitle(getString(R.string.notification_title))
                .setContentText(getString(R.string.notification_text))
                .setContentIntent(open)
                .setOngoing(true)
                .build();
        nm.notify(NOTIFICATION_ID, n);
    }

    private void updateMdns(int port) {
        if (port == mRegisteredPort) return;
        if (mRegistration != null) {
            try {
                mNsd.unregisterService(mRegistration);
            } catch (IllegalArgumentException e) {
                // already gone
            }
            mRegistration = null;
        }
        mRegisteredPort = port;
        if (port <= 0) return;
        NsdServiceInfo info = new NsdServiceInfo();
        info.setServiceName(getString(R.string.mdns_name));
        info.setServiceType(MDNS_TYPE);
        info.setPort(port);
        mRegistration = new NsdManager.RegistrationListener() {
            @Override
            public void onServiceRegistered(NsdServiceInfo i) {
                Log.i(TAG, "mDNS: announced " + i.getServiceName());
            }

            @Override
            public void onRegistrationFailed(NsdServiceInfo i, int error) {
                Log.w(TAG, "mDNS: registration failed " + error);
            }

            @Override
            public void onServiceUnregistered(NsdServiceInfo i) {
                Log.i(TAG, "mDNS: withdrawn");
            }

            @Override
            public void onUnregistrationFailed(NsdServiceInfo i, int error) {
                Log.w(TAG, "mDNS: unregistration failed " + error);
            }
        };
        mNsd.registerService(info, NsdManager.PROTOCOL_DNS_SD, mRegistration);
    }

    private static String readLine(InputStream in) throws IOException {
        StringBuilder sb = new StringBuilder();
        while (true) {
            int c = in.read();
            if (c < 0) return null;
            if (c == '\n') return sb.toString();
            sb.append((char) c);
            if (sb.length() > 4096) throw new IOException("line too long");
        }
    }

    private void watchLoop() {
        KeyguardManager km = getSystemService(KeyguardManager.class);
        boolean wasConnected = true;
        while (true) {
            if (!OrinVnc.enabled()) {
                if (wasConnected) refresh();
                wasConnected = false;
                sleep(3000);
                continue;
            }
            try (LocalSocket s = OrinVnc.connect()) {
                s.setSoTimeout(0);
                OrinVnc.send(s, "WATCH");
                InputStream in = s.getInputStream();
                if (!"OK".equals(readLine(in))) throw new IOException("WATCH refused");
                wasConnected = true;
                Log.i(TAG, "watching orinvnc");
                refresh();
                final AtomicBoolean dead = new AtomicBoolean(false);
                Thread reader = new Thread(() -> {
                    try {
                        for (String line; (line = readLine(in)) != null; ) {
                            if (line.equals("CHANGED")) refresh();
                        }
                    } catch (IOException e) {
                        // closed
                    }
                    dead.set(true);
                }, "orinvnc-events");
                reader.setDaemon(true);
                reader.start();
                Boolean last = null;
                while (!dead.get() && OrinVnc.enabled()) {
                    boolean locked = km.isDeviceLocked();
                    if (last == null || last != locked) {
                        OrinVnc.send(s, "LOCKED\t" + (locked ? "1" : "0"));
                        last = locked;
                    }
                    sleep(500);
                }
            } catch (IOException e) {
                if (wasConnected) Log.i(TAG, "orinvnc not reachable: " + e.getMessage());
                wasConnected = false;
            }
            refresh();
            sleep(2000);
        }
    }

    private static void sleep(long ms) {
        try {
            Thread.sleep(ms);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
    }
}
