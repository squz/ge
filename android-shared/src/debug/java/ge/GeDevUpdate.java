// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
package ge;

import android.app.Activity;
import android.app.Application;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.content.pm.PackageInstaller;
import android.content.pm.PackageManager;
import android.content.pm.Signature;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.util.Log;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.Arrays;
import java.util.HashSet;
import java.util.Set;

/**
 * 🎯T254 A development build installs its own newer builds.
 *
 * <p>Debug source set only (android-shared/ge-dev.init.gradle): a release or
 * Play build carries neither this class nor REQUEST_INSTALL_PACKAGES, and
 * tools/check_android_release_clean.py fails one that does.
 *
 * <p>The native follower (src/devupdate.cpp) pulls the build spyder offers
 * over the app channel and calls {@link #handoff} with the complete file. This
 * class trusts none of it: the bytes written into the PackageInstaller session
 * must hash to the offered sha256, and the APK must be this app's own package
 * (whatever it is, `.dev` included), carry the offered versionCode, be newer
 * than the running build and be signed by the running build's signer. Android
 * checks the signature again when it installs.
 *
 * <p>It commits when the app is paused, or at once when the update is ready
 * within moments of a launch. Android asks the user to confirm unless this app
 * installed the running build itself; the confirmation is shown when the app is
 * next in front, and after the install the app is reopened if it was in front.
 */
public final class GeDevUpdate {
    private static final String TAG = "ge.devupdate";
    private static final String ACTION_STATUS = "ge.devupdate.STATUS";
    /** An update ready this soon after the app came up is "the next launch". */
    private static final long LAUNCH_WINDOW_MS = 20_000;
    /** How long a pending reopen stays valid across the install. */
    private static final long REOPEN_MS = 120_000;
    private static final int BUFFER = 64 << 10;

    private static GeDevUpdate instance;

    private final Context app;
    private final PackageInstaller installer;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final File dir;
    private final long startedAt = SystemClock.elapsedRealtime();

    // Main thread only.
    private Activity front;
    private int staged = -1;
    private boolean committed;
    private Intent approval;
    private long version;
    // The build being installed, kept so it can be staged again when the
    // first-time "Install unknown apps" grant aborts Android's install.
    private File file;
    private String sha256;
    private long size;
    private boolean grantedAtCommit;
    private boolean restaging;

    private GeDevUpdate(Activity activity) {
        app = activity.getApplicationContext();
        installer = app.getPackageManager().getPackageInstaller();
        dir = new File(app.getCacheDir(), "ge-update");
        if (!dir.isDirectory() && !dir.mkdirs()) Log.w(TAG, "cannot create " + dir);
        // A session staged by a process that died before committing has no
        // reader: the follower re-stages the cached file at the next offer.
        for (PackageInstaller.SessionInfo s : installer.getMySessions()) {
            if (!s.isCommitted() && app.getPackageName().equals(s.getAppPackageName())) {
                try {
                    installer.abandonSession(s.getSessionId());
                } catch (RuntimeException gone) {
                    Log.w(TAG, "stale session already closed");
                }
            }
        }
        ((Application) app).registerActivityLifecycleCallbacks(new Application.ActivityLifecycleCallbacks() {
            @Override public void onActivityResumed(Activity a) { resumed(a); }
            @Override public void onActivityPaused(Activity a) { paused(a); }
            @Override public void onActivityCreated(Activity a, Bundle b) {}
            @Override public void onActivityStarted(Activity a) {}
            @Override public void onActivityStopped(Activity a) {}
            @Override public void onActivitySaveInstanceState(Activity a, Bundle b) {}
            @Override public void onActivityDestroyed(Activity a) {}
        });
        front = activity;  // attach runs in onCreate, before the first resume
    }

    /**
     * Called by ge.GeActivity (by reflection, debuggable builds only) from
     * onCreate. Returns the directory the native follower caches downloads in.
     */
    public static synchronized String attach(Activity activity) {
        if (instance == null) instance = new GeDevUpdate(activity);
        return instance.dir.getPath();
    }

    /**
     * Called on the native follower's thread with a complete download. Returns
     * null when the build is verified and staged, else why it was refused.
     */
    public static String handoff(String path, String sha256, long version, long size) {
        GeDevUpdate u;
        synchronized (GeDevUpdate.class) {
            u = instance;
        }
        if (u == null) return "updater not attached";
        try {
            return u.stage(new File(path), sha256, version, size);
        } catch (Exception e) {
            Log.w(TAG, "staging failed", e);
            return "staging failed: " + e;
        }
    }

    private String refusedMarker() {
        return new File(dir, "refused").getPath();
    }

    private String stage(File file, String sha256, long offered, long size) throws Exception {
        if (sha256.equals(read(refusedMarker()))) return "this build was refused before";
        PackageManager pm = app.getPackageManager();
        String own = app.getPackageName();
        long running = versionOf(pm.getPackageInfo(own, 0));
        if (file.length() != size) return "download is " + file.length() + " bytes, offer says " + size;

        PackageInstaller.SessionParams params =
                new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL);
        params.setAppPackageName(own);
        params.setSize(size);
        if (Build.VERSION.SDK_INT >= 31) {
            // Silent once this app installed the running build; otherwise Android asks.
            params.setRequireUserAction(PackageInstaller.SessionParams.USER_ACTION_NOT_REQUIRED);
        }
        int id = installer.createSession(params);
        String refused = null;
        try {
            // Hash exactly the bytes Android will install.
            MessageDigest digest = MessageDigest.getInstance("SHA-256");
            try (PackageInstaller.Session session = installer.openSession(id);
                 InputStream in = new FileInputStream(file);
                 OutputStream out = session.openWrite("base.apk", 0, size)) {
                byte[] buf = new byte[BUFFER];
                for (int n; (n = in.read(buf)) != -1;) {
                    digest.update(buf, 0, n);
                    out.write(buf, 0, n);
                }
                session.fsync(out);
            }
            String got = hex(digest.digest());
            if (!got.equals(sha256)) {
                refused = "checksum mismatch: offered " + sha256 + ", received " + got;
                if (!file.delete()) Log.w(TAG, "cannot delete corrupt download");
            } else {
                int flags = Build.VERSION.SDK_INT >= 28 ? PackageManager.GET_SIGNING_CERTIFICATES
                                                        : PackageManager.GET_SIGNATURES;
                PackageInfo apk = pm.getPackageArchiveInfo(file.getPath(), flags);
                PackageInfo self = pm.getPackageInfo(own, flags);
                if (apk == null) {
                    refused = "not a readable APK";
                } else if (!own.equals(apk.packageName)) {
                    refused = "package " + apk.packageName + " is not this app (" + own + ")";
                } else if (versionOf(apk) != offered) {
                    refused = "APK versionCode " + versionOf(apk) + " differs from the offered " + offered;
                } else if (offered <= running) {
                    refused = "versionCode " + offered + " is not above the running " + running;
                } else if (!signers(apk).equals(signers(self)) || signers(self).isEmpty()) {
                    refused = "signed by a different key than the running build";
                }
            }
        } catch (Exception e) {
            installer.abandonSession(id);
            throw e;
        }
        if (refused != null) {
            installer.abandonSession(id);
            write(refusedMarker(), sha256);
            Log.w(TAG, "refused versionCode " + offered + ": " + refused);
            return refused;
        }
        Log.i(TAG, "staged versionCode " + offered + " over " + running + " (session " + id + ")");
        final int session = id;
        main.post(() -> {
            if (staged >= 0 && staged != session) abandon(staged);
            staged = session;
            committed = false;
            approval = null;
            version = offered;
            this.file = file;
            this.sha256 = sha256;
            this.size = size;
            boolean launching = SystemClock.elapsedRealtime() - startedAt < LAUNCH_WINDOW_MS;
            boolean again = restaging;
            restaging = false;
            if (front == null) {
                commit("app paused");
            } else if (again) {
                commit("after the install permission was granted");
            } else if (launching) {
                commit("next launch");
            } else {
                Log.i(TAG, "versionCode " + offered + " waits for the app to be paused");
            }
        });
        return null;
    }

    // ── lifecycle (main thread) ─────────────────────────────────────────

    private void resumed(Activity a) {
        front = a;
        if (approval != null) confirm();
    }

    private void paused(Activity a) {
        if (front == a) front = null;
        if (staged >= 0 && !committed) commit("app paused");
    }

    private void commit(String when) {
        committed = true;
        grantedAtCommit = installAllowed();
        // Reopen the app after the install only when it is in front now.
        if (front != null) markReopen();
        Intent status = new Intent(ACTION_STATUS).setClass(app, Receiver.class);
        int flags = PendingIntent.FLAG_UPDATE_CURRENT | (Build.VERSION.SDK_INT >= 31 ? PendingIntent.FLAG_MUTABLE : 0);
        PendingIntent callback = PendingIntent.getBroadcast(app, staged, status, flags);
        try (PackageInstaller.Session session = installer.openSession(staged)) {
            Log.i(TAG, "installing versionCode " + version + " (" + when + ")");
            session.commit(callback.getIntentSender());
        } catch (Exception e) {
            Log.w(TAG, "commit failed", e);
            abandon(staged);
        }
    }

    private void confirm() {
        Activity a = front;
        Intent i = approval;
        if (a == null || i == null) return;
        approval = null;
        markReopen();  // the user is about to tap Update with the app in front
        try {
            Log.i(TAG, "asking the user to confirm versionCode " + version);
            a.startActivity(i);
        } catch (RuntimeException e) {
            Log.w(TAG, "cannot show the install confirmation", e);
        }
    }

    private void status(Intent intent) {
        int session = intent.getIntExtra(PackageInstaller.EXTRA_SESSION_ID, -1);
        int code = intent.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE);
        String message = intent.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE);
        if (session != staged) return;
        switch (code) {
            case PackageInstaller.STATUS_PENDING_USER_ACTION:
                approval = intent.getParcelableExtra(Intent.EXTRA_INTENT);
                Log.i(TAG, "Android asks the user to confirm versionCode " + version
                        + (front == null ? " when the app is next in front" : ""));
                if (front != null) confirm();
                return;
            case PackageInstaller.STATUS_SUCCESS:
                Log.i(TAG, "installed versionCode " + version);
                return;
            case PackageInstaller.STATUS_FAILURE_ABORTED:
                if (!grantedAtCommit && installAllowed() && file != null) {
                    // The first update on a device: Android sent the user to
                    // "Install unknown apps", and granting it ended this
                    // install. Stage the same verified file again and ask once more.
                    Log.i(TAG, "install permission granted; asking again for versionCode " + version);
                    restage();
                    return;
                }
                // The user said no. Ask again at the next launch.
                Log.i(TAG, "install of versionCode " + version + " cancelled");
                break;
            default:
                Log.w(TAG, "install of versionCode " + version + " failed: status " + code + " " + message);
                break;
        }
        new File(app.getCacheDir(), "ge-update-reopen").delete();
        staged = -1;
        committed = false;
    }

    private boolean installAllowed() {
        return Build.VERSION.SDK_INT < 26 || app.getPackageManager().canRequestPackageInstalls();
    }

    private void restage() {
        final File f = file;
        final String sha = sha256;
        final long v = version, n = size;
        staged = -1;
        committed = false;
        restaging = true;
        new Thread(() -> {
            String why = handoff(f.getPath(), sha, v, n);
            if (why != null) Log.w(TAG, "could not stage versionCode " + v + " again: " + why);
        }, "ge-devupdate").start();
    }

    private void abandon(int id) {
        try {
            installer.abandonSession(id);
        } catch (RuntimeException gone) {
            Log.w(TAG, "session already closed");
        }
        if (id == staged) {
            staged = -1;
            committed = false;
        }
    }

    private void markReopen() {
        write(new File(app.getCacheDir(), "ge-update-reopen").getPath(),
              Long.toString(System.currentTimeMillis()));
    }

    /** Install status and MY_PACKAGE_REPLACED (debug manifest, not exported). */
    public static final class Receiver extends BroadcastReceiver {
        @Override
        public void onReceive(Context context, Intent intent) {
            if (ACTION_STATUS.equals(intent.getAction())) {
                GeDevUpdate u;
                synchronized (GeDevUpdate.class) {
                    u = instance;
                }
                if (u != null) {
                    u.status(intent);
                } else {
                    Log.i(TAG, "install status " + intent.getIntExtra(PackageInstaller.EXTRA_STATUS, -99)
                            + " for a previous run");
                }
            } else if (Intent.ACTION_MY_PACKAGE_REPLACED.equals(intent.getAction())) {
                File marker = new File(context.getCacheDir(), "ge-update-reopen");
                String at = read(marker.getPath());
                marker.delete();
                long when = 0;
                try {
                    when = Long.parseLong(at.trim());
                } catch (NumberFormatException none) {
                    // no reopen requested
                }
                if (System.currentTimeMillis() - when > REOPEN_MS) {
                    Log.i(TAG, "updated; it was not in front, so it stays closed");
                    return;
                }
                Intent launch = context.getPackageManager().getLaunchIntentForPackage(context.getPackageName());
                if (launch == null) return;
                launch.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                try {
                    Log.i(TAG, "updated; reopening");
                    context.startActivity(launch);
                } catch (RuntimeException e) {
                    Log.w(TAG, "updated, but Android refused to reopen the app", e);
                }
            }
        }
    }

    // ── helpers ─────────────────────────────────────────────────────────

    private static long versionOf(PackageInfo p) {
        return Build.VERSION.SDK_INT >= 28 ? p.getLongVersionCode() : p.versionCode;
    }

    @SuppressWarnings("deprecation")
    private static Set<String> signers(PackageInfo p) {
        Signature[] sigs;
        if (Build.VERSION.SDK_INT >= 28) {
            sigs = p.signingInfo == null ? null
                    : p.signingInfo.hasMultipleSigners() ? p.signingInfo.getApkContentsSigners()
                                                         : p.signingInfo.getSigningCertificateHistory();
        } else {
            sigs = p.signatures;
        }
        Set<String> out = new HashSet<>();
        if (sigs != null) {
            for (Signature s : sigs) out.add(Arrays.toString(s.toByteArray()));
        }
        return out;
    }

    private static String hex(byte[] bytes) {
        StringBuilder s = new StringBuilder();
        for (byte b : bytes) s.append(String.format("%02x", b));
        return s.toString();
    }

    private static String read(String path) {
        File f = new File(path);
        if (!f.isFile()) return "";
        try (InputStream in = new FileInputStream(f)) {
            byte[] b = new byte[(int) Math.min(f.length(), 4096)];
            int n = in.read(b);
            return n <= 0 ? "" : new String(b, 0, n, StandardCharsets.UTF_8);
        } catch (Exception e) {
            return "";
        }
    }

    private static void write(String path, String text) {
        try (OutputStream out = new FileOutputStream(path)) {
            out.write(text.getBytes(StandardCharsets.UTF_8));
        } catch (Exception e) {
            Log.w(TAG, "cannot write " + path, e);
        }
    }
}
