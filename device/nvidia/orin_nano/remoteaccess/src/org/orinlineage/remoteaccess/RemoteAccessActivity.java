/*
 * SPDX-License-Identifier: Apache-2.0
 */
package org.orinlineage.remoteaccess;

import android.app.Activity;
import android.app.AlertDialog;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;

import java.io.IOException;
import java.util.Map;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * Remote access settings: on/off, username + password, LAN access, full device control, compatibility mode,
 * addresses and the fingerprints to compare in the viewer. orinvnc decides what is allowed (it replies with the
 * reason when not); this screen only shows its state.
 */
public class RemoteAccessActivity extends Activity {
    private final Handler mMain = new Handler(Looper.getMainLooper());
    private final ExecutorService mIo = Executors.newSingleThreadExecutor();
    private final Runnable mListener = this::reload;

    private TextView mWarning;
    private Switch mEnable;
    private TextView mCredentials;
    private Switch mLan;
    private Switch mFull;
    private Switch mCompat;
    private TextView mStatus;
    private TextView mFingerprints;
    private boolean mUpdating;
    private String mUsername = "";

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(16);
        root.setPadding(pad, pad, pad, pad);

        mWarning = text(root, getString(R.string.default_password_warning), 16);
        mWarning.setTextColor(getColor(android.R.color.holo_red_light));
        mWarning.setOnClickListener(v -> changeCredentials());

        header(root, R.string.section_access);
        mEnable = toggle(root, R.string.enable_title, getString(R.string.not_running));
        mEnable.setOnCheckedChangeListener((b, on) -> {
            if (mUpdating) return;
            OrinVnc.setEnabled(on);
            mMain.postDelayed(this::reload, 1500);
        });
        mCredentials = row(root, getString(R.string.credentials_title), "");
        mCredentials.setOnClickListener(v -> changeCredentials());
        mLan = toggle(root, R.string.lan_title, getString(R.string.lan_summary));
        mLan.setOnCheckedChangeListener((b, on) -> {
            if (!mUpdating) send(null, "LAN", on ? "1" : "0");
        });
        mFull = toggle(root, R.string.full_title, getString(R.string.full_summary_limited));
        mFull.setOnCheckedChangeListener((b, on) -> {
            if (mUpdating) return;
            if (!on) {
                send(null, "FULL", "0");
                return;
            }
            new AlertDialog.Builder(this)
                    .setTitle(R.string.full_title)
                    .setMessage(R.string.full_confirm)
                    .setPositiveButton(R.string.ok, (d, w) -> send(null, "FULL", "1"))
                    .setNegativeButton(R.string.cancel, (d, w) -> reload())
                    .setOnCancelListener(d -> reload())
                    .show();
        });
        mCompat = toggle(root, R.string.compat_title, getString(R.string.compat_summary));
        mCompat.setOnCheckedChangeListener((b, on) -> {
            if (mUpdating) return;
            if (!on) {
                send(null, "COMPAT", "0");
                return;
            }
            EditText pw = new EditText(this);
            pw.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
            pw.setHint(R.string.password_hint);
            new AlertDialog.Builder(this)
                    .setTitle(R.string.compat_title)
                    .setMessage(R.string.compat_dialog)
                    .setView(pw)
                    .setPositiveButton(R.string.ok, (d, w) -> send(null, "COMPAT", "1", pw.getText().toString()))
                    .setNegativeButton(R.string.cancel, (d, w) -> reload())
                    .setOnCancelListener(d -> reload())
                    .show();
        });

        header(root, R.string.section_status);
        mStatus = text(root, "", 14);
        header(root, R.string.section_identity);
        mFingerprints = text(root, "", 13);
        mFingerprints.setTextIsSelectable(true);
        header(root, R.string.section_steps);
        text(root, getString(R.string.steps), 14);

        ScrollView scroll = new ScrollView(this);
        scroll.addView(root);
        setContentView(scroll);
    }

    @Override
    protected void onResume() {
        super.onResume();
        RemoteAccessApp.sListeners.add(mListener);
        reload();
    }

    @Override
    protected void onPause() {
        super.onPause();
        RemoteAccessApp.sListeners.remove(mListener);
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        mIo.shutdown();
    }

    private void reload() {
        mIo.execute(() -> {
            Map<String, String> st = null;
            if (OrinVnc.enabled()) {
                try {
                    st = OrinVnc.status();
                } catch (IOException e) {
                    st = null;
                }
            }
            final Map<String, String> status = st;
            mMain.post(() -> show(status));
        });
    }

    private void show(Map<String, String> st) {
        if (isDestroyed()) return;
        mUpdating = true;
        boolean running = st != null;
        mEnable.setChecked(OrinVnc.enabled());
        mWarning.setVisibility(running && "1".equals(st.get("password_default")) ? View.VISIBLE : View.GONE);
        for (View v : new View[] {mCredentials, mLan, mFull, mCompat}) v.setEnabled(running);
        if (running) {
            mUsername = st.getOrDefault("username", "");
            mCredentials.setText(getString(R.string.credentials_title) + "\n"
                    + getString(R.string.credentials_summary, mUsername));
            mLan.setChecked("1".equals(st.get("lan")));
            boolean full = "1".equals(st.get("full"));
            mFull.setChecked(full);
            String fullSummary = full ? getString(R.string.full_summary_on) : getString(R.string.full_summary_limited);
            if (!full && "1".equals(st.get("password_default"))) {
                fullSummary += "\n" + getString(R.string.full_needs_password);
            } else if (!full && "1".equals(st.get("lan"))) {
                fullSummary += "\n" + getString(R.string.full_needs_lan_off);
            }
            setSummary(mFull, getString(R.string.full_title), fullSummary);
            mCompat.setChecked("1".equals(st.get("compat")));
            setSummary(mEnable, getString(R.string.enable_title),
                    getString(R.string.enable_summary, st.getOrDefault("port", "5900")));
            String lan = st.getOrDefault("lan_addresses", "");
            String ts = st.getOrDefault("tailscale", "");
            mStatus.setText(getString(R.string.addresses,
                    lan.isEmpty() ? getString(R.string.none) : lan.replace(",", ", "),
                    ts.isEmpty() ? getString(R.string.none) : ts,
                    st.getOrDefault("clients", "0")));
            mFingerprints.setText(getString(R.string.fingerprints,
                    st.getOrDefault("tls_sha256", "?"), st.getOrDefault("rsa_fingerprint", "?")));
        } else {
            setSummary(mEnable, getString(R.string.enable_title), getString(R.string.not_running));
            mStatus.setText(R.string.not_running);
            mFingerprints.setText("");
        }
        mUpdating = false;
    }

    private void changeCredentials() {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(20), dp(8), dp(20), 0);
        EditText user = new EditText(this);
        user.setHint(R.string.username_hint);
        user.setText(mUsername);
        user.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        EditText pw = new EditText(this);
        pw.setHint(R.string.password_hint);
        pw.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
        EditText pw2 = new EditText(this);
        pw2.setHint(R.string.password_confirm_hint);
        pw2.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
        TextView note = new TextView(this);
        note.setText(R.string.credentials_note);
        box.addView(user);
        box.addView(pw);
        box.addView(pw2);
        box.addView(note);
        new AlertDialog.Builder(this)
                .setTitle(R.string.credentials_dialog_title)
                .setView(box)
                .setPositiveButton(R.string.ok, (d, w) -> {
                    String p = pw.getText().toString();
                    if (!p.equals(pw2.getText().toString())) {
                        error(getString(R.string.passwords_differ));
                        return;
                    }
                    send(null, "CREDENTIALS", user.getText().toString().trim(), p);
                })
                .setNegativeButton(R.string.cancel, null)
                .show();
    }

    /** Sends a request off the main thread; shows orinvnc's reason if refused; then reloads. */
    private void send(Runnable after, String... fields) {
        mIo.execute(() -> {
            String err;
            try {
                err = OrinVnc.request(fields);
            } catch (IOException e) {
                err = getString(R.string.error_socket);
            }
            final String reason = err;
            mMain.post(() -> {
                if (reason != null) error(reason);
                if (after != null) after.run();
                reload();
            });
        });
    }

    private void error(String reason) {
        if (isDestroyed()) return;
        new AlertDialog.Builder(this)
                .setTitle(R.string.error_title)
                .setMessage(reason)
                .setPositiveButton(R.string.ok, null)
                .show();
    }

    // ---- layout helpers ----

    private int dp(int v) {
        return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics());
    }

    private TextView text(LinearLayout parent, String s, int sp) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setPadding(0, dp(6), 0, dp(6));
        parent.addView(t);
        return t;
    }

    private void header(LinearLayout parent, int res) {
        TextView t = text(parent, getString(res), 14);
        t.setPadding(0, dp(20), 0, dp(4));
        t.setTextColor(getColor(android.R.color.holo_blue_light));
    }

    private TextView row(LinearLayout parent, String title, String summary) {
        TextView t = text(parent, title + (summary.isEmpty() ? "" : "\n" + summary), 16);
        t.setPadding(0, dp(12), 0, dp(12));
        t.setBackgroundResource(android.R.drawable.list_selector_background);
        return t;
    }

    private Switch toggle(LinearLayout parent, int title, String summary) {
        Switch s = new Switch(this);
        setSummary(s, getString(title), summary);
        s.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16);
        s.setGravity(Gravity.CENTER_VERTICAL);
        s.setPadding(0, dp(12), 0, dp(12));
        parent.addView(s);
        return s;
    }

    private static void setSummary(Switch s, String title, String summary) {
        s.setText(title + "\n" + summary);
    }
}
