// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
package ge;

import android.app.Activity;
import android.app.Application;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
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
 * over the app channel and calls {@link #handoff} with the offer once the
 * download is complete. This class trusts none of it: it copies the
 * download into its own directory, and the copy, and again the bytes written
 * into the PackageInstaller session, must hash to the offered sha256; the APK
 * must be this app's own package
 * (whatever it is, `.dev` included), carry the offered versionCode, be newer
 * than the running build and be signed by the running build's signer. Android
 * checks the signature again when it installs.
 *
 * <p>It commits when the app is paused, or at once when the update is ready
 * within moments of a launch. Android asks the user to confirm unless this app
 * installed the running build itself; the confirmation is shown when the app is
 * next in front, and after the install the app is reopened if it was in front.
 *
 * <p>Android 14+ will not let a receiver start an activity from the
 * background, and the install has just killed the app, so that reopen is a
 * try that often fails (logged "Background activity launch blocked"). Whatever
 * the outcome, if no activity is up shortly after the update the app posts a
 * notification, "Updated — tap to reopen", whose tap Android always honours.
 * The run's mute (a lab run is silent) rides along in a token only this app
 * can read, so the new version comes up as quiet as the old one was.
 */
public final class GeDevUpdate {
    private static final String TAG = "ge.devupdate";
    private static final String ACTION_STATUS = "ge.devupdate.STATUS";
    /** An update ready this soon after the app came up is "the next launch". */
    private static final long LAUNCH_WINDOW_MS = 20_000;
    /** How long a pending reopen stays valid across the install. */
    private static final long REOPEN_MS = 120_000;
    private static final int BUFFER = 64 << 10;
    /** The Intent extra of an update's own reopen: a token proving it. */
    static final String REOPEN_EXTRA = "ge.reopen";
    private static final String REOPEN_TOKEN_FILE = "ge-update-reopen-token";
    /** How long a reopen token stays good: the notification may wait. */
    private static final long TOKEN_MS = 24L * 60 * 60 * 1000;
    /** How long after the update with no activity up before the notification. */
    private static final long NOTIFY_AFTER_MS = 2_500;
    /** Silent: a lab is quiet, and a default channel plays the notification sound. */
    private static final String CHANNEL = "ge_dev_update_silent";
    private static final int NOTIFICATION_ID = 0x6e64;
    private static final String POST_NOTIFICATIONS = "android.permission.POST_NOTIFICATIONS";
    private static final int REQUEST_NOTIFICATIONS = 0x6e65;
    private static final String PREFS = "ge-devupdate";

    private static GeDevUpdate instance;
    /** Staging is one step at a time: a handoff and a restage never interleave. */
    private static final Object STAGING = new Object();
    private static final java.util.regex.Pattern SHA256 = java.util.regex.Pattern.compile("[0-9a-f]{64}");
    /** Matches spyder's devbuild.MaxSize and src/devupdate.cpp. */
    private static final long MAX_SIZE = 512L << 20;

    private final Context app;
    private final PackageInstaller installer;
    private final Handler main = new Handler(Looper.getMainLooper());
    /** Where the native follower downloads (ge-update-<sha256>.apk); it owns those files. */
    private final File dir;
    /** This class's own copy of the build it verified and installs; nothing else writes here. */
    private final File stageDir;
    private final long startedAt = SystemClock.elapsedRealtime();

    // Main thread only.
    private Activity front;
    private int staged = -1;
    private boolean committed;
    private Intent approval;
    private long version;
    // The build being installed, kept so it can be staged again (from
    // stageDir) when the first-time "Install unknown apps" grant aborts
    // Android's install.
    private String sha256;
    private long size;
    private boolean grantedAtCommit;

    private GeDevUpdate(Activity activity) {
        app = activity.getApplicationContext();
        installer = app.getPackageManager().getPackageInstaller();
        dir = new File(app.getCacheDir(), "ge-update");
        if (!dir.isDirectory() && !dir.mkdirs()) Log.w(TAG, "cannot create " + dir);
        stageDir = new File(app.getCacheDir(), "ge-update-stage");
        if (!stageDir.isDirectory() && !stageDir.mkdirs()) Log.w(TAG, "cannot create " + stageDir);
        clearStage(null);  // a previous run's copy has no session any more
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
     * {@code launchedFromShell}: adb's shell started this process (a lab run
     * or a person at adb); nobody is there to answer a permission dialog, so
     * it is not shown.
     */
    public static synchronized String attach(Activity activity, boolean launchedFromShell) {
        if (instance == null) {
            String missing = missingDeclarations(activity);
            if (missing != null) {
                // A game whose own src/debug manifest replaced ge's: the class
                // is here but Android would refuse or never report the install.
                Log.w(TAG, "self-update off: this build's manifest lacks " + missing
                        + " (copy them from ge's android-shared/src/debug/AndroidManifest.xml)");
                return null;
            }
            instance = new GeDevUpdate(activity);
        }
        // An activity is up: any "tap to reopen" notice has done its job.
        if (activity.getSystemService(NotificationManager.class) != null) {
            activity.getSystemService(NotificationManager.class).cancel(NOTIFICATION_ID);
        }
        if (!launchedFromShell) askForNotifications(activity);
        return instance.dir.getPath();
    }

    /**
     * Android 13+ asks before an app may post notifications. Ask once, ever,
     * so that "tap to reopen" can be shown after an update; a lab device is
     * better given the grant with `adb shell pm grant <package>
     * android.permission.POST_NOTIFICATIONS` (spyder does that when it installs
     * or launches a debug build), and a process the shell launched never asks.
     */
    private static void askForNotifications(Activity activity) {
        if (Build.VERSION.SDK_INT < 33) return;
        try {
            PackageInfo pi = activity.getPackageManager().getPackageInfo(activity.getPackageName(),
                    PackageManager.GET_PERMISSIONS);
            boolean declared = false;
            if (pi.requestedPermissions != null) {
                for (String p : pi.requestedPermissions) declared |= POST_NOTIFICATIONS.equals(p);
            }
            if (!declared) {
                Log.w(TAG, "no \"tap to reopen\" notice after an update: this build's manifest lacks "
                        + "POST_NOTIFICATIONS (copy it from ge's android-shared/src/debug/AndroidManifest.xml)");
                return;
            }
            if (activity.checkSelfPermission(POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED) return;
            SharedPreferences prefs = activity.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
            if (prefs.getBoolean("asked-notifications", false)) return;
            prefs.edit().putBoolean("asked-notifications", true).apply();
            activity.requestPermissions(new String[] {POST_NOTIFICATIONS}, REQUEST_NOTIFICATIONS);
        } catch (Exception e) {
            Log.w(TAG, "cannot ask for notification permission", e);
        }
    }

    /** What the installed manifest lacks for self-update, or null. */
    private static String missingDeclarations(Context c) {
        try {
            PackageInfo pi = c.getPackageManager().getPackageInfo(c.getPackageName(),
                    PackageManager.GET_PERMISSIONS | PackageManager.GET_RECEIVERS);
            boolean permission = false;
            if (pi.requestedPermissions != null) {
                for (String p : pi.requestedPermissions) {
                    if ("android.permission.REQUEST_INSTALL_PACKAGES".equals(p)) permission = true;
                }
            }
            boolean receiver = false;
            if (pi.receivers != null) {
                for (android.content.pm.ActivityInfo r : pi.receivers) {
                    if (Receiver.class.getName().equals(r.name) && !r.exported) receiver = true;
                }
            }
            if (!permission && !receiver) return "REQUEST_INSTALL_PACKAGES and the ge.GeDevUpdate$Receiver entry";
            if (!permission) return "REQUEST_INSTALL_PACKAGES";
            if (!receiver) return "the unexported ge.GeDevUpdate$Receiver entry";
            return null;
        } catch (PackageManager.NameNotFoundException e) {
            return "a readable package entry";
        }
    }

    /**
     * Called on the native follower's thread when the download of the offered
     * build is complete. It is given the offer, never a path: the download is
     * read from this updater's own directory under a name built from the
     * validated hash. Returns null when the build is verified and staged,
     * "retry: why" when nothing is known to be wrong with the build itself
     * (the bytes did not hash to the offer, storage, Android), or
     * "refused: why" for a hash-verified APK that is not an update of this
     * app, which is then never downloaded again (src/devupdate.cpp).
     */
    public static String handoff(String sha256, long version, long size) {
        GeDevUpdate u;
        synchronized (GeDevUpdate.class) {
            u = instance;
        }
        if (u == null) return "retry: updater not attached";
        if (sha256 == null || !SHA256.matcher(sha256).matches()) return "retry: malformed hash";
        if (version < 1 || size < 1 || size > MAX_SIZE) return "retry: malformed offer";
        synchronized (STAGING) {
            try {
                String why = u.prepare(sha256, version, size);
                return why != null ? why : u.install(sha256, version, size, false);
            } catch (Exception e) {
                Log.w(TAG, "staging failed", e);
                return "retry: staging failed: " + e;
            }
        }
    }

    private String refusedMarker() {
        return new File(dir, "refused").getPath();
    }

    private File staged(String sha) {
        return new File(stageDir, sha + ".apk");
    }

    /** Remove every staged copy but keep's (null: all). */
    private void clearStage(String keep) {
        File[] files = stageDir.listFiles();
        if (files == null) return;
        for (File f : files) {
            if (keep == null || !f.getName().equals(keep + ".apk")) {
                if (!f.delete()) Log.w(TAG, "cannot delete " + f);
            }
        }
    }

    /**
     * Copy the download into stageDir while hashing it, then check what the
     * copy is. Only the copy is read after this, so nothing the follower or
     * anyone else does to the download can change the bytes checked or
     * installed. STAGING held.
     */
    private String prepare(String sha256, long offered, long size) throws Exception {
        if (sha256.equals(read(refusedMarker()).trim())) return "refused: this build was refused before";
        File download = new File(dir, "ge-update-" + sha256 + ".apk");
        File part = new File(stageDir, sha256 + ".part");
        File copy = staged(sha256);
        clearStage(null);
        MessageDigest digest = MessageDigest.getInstance("SHA-256");
        long copied = 0;
        try (InputStream in = new FileInputStream(download); OutputStream out = new FileOutputStream(part)) {
            byte[] buf = new byte[BUFFER];
            for (int n; (n = in.read(buf)) != -1;) {
                copied += n;
                if (copied > size) break;
                digest.update(buf, 0, n);
                out.write(buf, 0, n);
            }
        } catch (java.io.FileNotFoundException e) {
            return "retry: no download for " + sha256;
        }
        if (copied != size) {
            part.delete();
            return "retry: download is " + (copied > size ? "over " : "") + copied + " bytes, offer says " + size;
        }
        String got = hex(digest.digest());
        if (!got.equals(sha256)) {
            // The transfer, not the build: download it again (bounded by the follower).
            part.delete();
            return "retry: checksum mismatch: offered " + sha256 + ", received " + got;
        }
        if (!part.renameTo(copy)) {
            part.delete();
            return "retry: cannot keep the verified copy";
        }

        // The bytes are the offered build. What follows is about the build
        // itself, so a failure is permanent for this hash.
        PackageManager pm = app.getPackageManager();
        String own = app.getPackageName();
        long running = versionOf(pm.getPackageInfo(own, 0));
        int flags = Build.VERSION.SDK_INT >= 28 ? PackageManager.GET_SIGNING_CERTIFICATES
                                                : PackageManager.GET_SIGNATURES;
        PackageInfo apk = pm.getPackageArchiveInfo(copy.getPath(), flags);
        PackageInfo self = pm.getPackageInfo(own, flags);
        String refused = null;
        if (apk == null) {
            refused = "not a readable APK";
        } else if (!own.equals(apk.packageName)) {
            refused = "package " + apk.packageName + " is not this app (" + own + ")";
        } else if (versionOf(apk) != offered) {
            refused = "APK versionCode " + versionOf(apk) + " differs from the offered " + offered;
        } else if (offered <= running) {
            refused = "versionCode " + offered + " is not above the running " + running;
        } else if (signers(self).isEmpty() || !signers(apk).equals(signers(self))) {
            refused = "signed by a different key than the running build";
        }
        if (refused != null) {
            write(refusedMarker(), sha256);
            copy.delete();
            Log.w(TAG, "refused versionCode " + offered + " for good: " + refused);
            return "refused: " + refused;
        }
        return null;
    }

    /**
     * Write the verified copy into a PackageInstaller session, hashing the
     * bytes Android will install once more, and hand the session to the main
     * thread to commit. STAGING held.
     */
    private String install(String sha256, long offered, long size, boolean again) throws Exception {
        File copy = staged(sha256);
        if (copy.length() != size) return "retry: the verified copy is gone";
        String own = app.getPackageName();
        long running = versionOf(app.getPackageManager().getPackageInfo(own, 0));
        PackageInstaller.SessionParams params =
                new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL);
        params.setAppPackageName(own);
        params.setSize(size);
        if (Build.VERSION.SDK_INT >= 31) {
            // Silent once this app installed the running build (it holds
            // UPDATE_PACKAGES_WITHOUT_USER_ACTION); otherwise Android asks.
            params.setRequireUserAction(PackageInstaller.SessionParams.USER_ACTION_NOT_REQUIRED);
        }
        int id = installer.createSession(params);
        try {
            MessageDigest digest = MessageDigest.getInstance("SHA-256");
            try (PackageInstaller.Session session = installer.openSession(id);
                 InputStream in = new FileInputStream(copy);
                 OutputStream out = session.openWrite("base.apk", 0, size)) {
                byte[] buf = new byte[BUFFER];
                for (int n; (n = in.read(buf)) != -1;) {
                    digest.update(buf, 0, n);
                    out.write(buf, 0, n);
                }
                session.fsync(out);
            }
            if (!hex(digest.digest()).equals(sha256)) {
                installer.abandonSession(id);
                copy.delete();
                return "retry: the verified copy changed before it was installed";
            }
        } catch (Exception e) {
            installer.abandonSession(id);
            throw e;
        }
        Log.i(TAG, "staged versionCode " + offered + " over " + running + " (session " + id + ")");
        final int session = id;
        main.post(() -> {
            if (staged >= 0 && staged != session) abandon(staged);
            staged = session;
            committed = false;
            approval = null;
            version = offered;
            this.sha256 = sha256;
            this.size = size;
            boolean launching = SystemClock.elapsedRealtime() - startedAt < LAUNCH_WINDOW_MS;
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
                if (sha256 != null) staged(sha256).delete();
                return;
            case PackageInstaller.STATUS_FAILURE_ABORTED:
                if (!grantedAtCommit && installAllowed() && sha256 != null) {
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
        // The next launch's follower downloads it again. Only this build's
        // copy: the main thread never touches a copy being prepared.
        if (sha256 != null) staged(sha256).delete();
    }

    private boolean installAllowed() {
        return Build.VERSION.SDK_INT < 26 || app.getPackageManager().canRequestPackageInstalls();
    }

    /** Stage the same verified copy again; whether it is "again" travels with it. */
    private void restage() {
        final String sha = sha256;
        final long v = version, n = size;
        staged = -1;
        committed = false;
        new Thread(() -> {
            String why;
            synchronized (STAGING) {
                try {
                    why = install(sha, v, n, true);
                } catch (Exception e) {
                    why = "staging failed: " + e;
                }
            }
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

    /** Whether this run's output is muted (native, src/devupdate_android.cpp). */
    private static native boolean nativeOutputMuted();

    private static boolean outputMuted() {
        try {
            return nativeOutputMuted();
        } catch (Throwable t) {  // UnsatisfiedLinkError: a host without the engine library
            Log.w(TAG, "cannot tell whether the run is muted; assuming audible", t);
            return false;
        }
    }

    /** The reopen request: when, and whether the run was muted. */
    private void markReopen() {
        boolean muted = outputMuted();
        Log.i(TAG, "reopen after the install requested; the run is " + (muted ? "muted" : "audible"));
        write(new File(app.getCacheDir(), "ge-update-reopen").getPath(),
              System.currentTimeMillis() + "\n" + (muted ? "1" : "0") + "\n");
    }

    /**
     * The mute a reopened run carries, "1" or "0", when this launch is an
     * update's own reopen (its token matches the one written for it, and is
     * fresh); null for any other launch. The token is consumed.
     */
    static String consumeReopen(Context context, Intent intent) {
        String token = null;
        try {
            token = intent == null ? null : intent.getStringExtra(REOPEN_EXTRA);
        } catch (RuntimeException hostile) {
            // not ours
        }
        if (token == null || token.isEmpty()) return null;
        File file = new File(context.getCacheDir(), REOPEN_TOKEN_FILE);
        String[] lines = read(file.getPath()).split("\n");
        if (lines.length < 3 || !MessageDigest.isEqual(token.getBytes(StandardCharsets.UTF_8),
                                                      lines[0].getBytes(StandardCharsets.UTF_8))) {
            Log.w(TAG, "reopen token not recognised; ignored");
            return null;
        }
        long age;
        try {
            age = System.currentTimeMillis() - Long.parseLong(lines[2].trim());
        } catch (NumberFormatException bad) {
            age = Long.MAX_VALUE;
        }
        file.delete();
        if (age < 0 || age > TOKEN_MS) {
            Log.i(TAG, "reopen token expired; ignored");
            return null;
        }
        Log.i(TAG, "reopened by the update; " + ("1".equals(lines[1].trim()) ? "muted as before" : "audible as before"));
        return "1".equals(lines[1].trim()) ? "1" : "0";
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
                String[] lines = read(marker.getPath()).split("\n");
                marker.delete();
                long when = 0;
                try {
                    when = Long.parseLong(lines[0].trim());
                } catch (NumberFormatException none) {
                    // no reopen requested
                }
                long age = System.currentTimeMillis() - when;
                if (when <= 0 || age < 0 || age > REOPEN_MS) {  // a clock moved back is no request
                    Log.i(TAG, "updated; it was not in front, so it stays closed");
                    return;
                }
                final boolean muted = lines.length > 1 && "1".equals(lines[1].trim());
                final Context app = context.getApplicationContext();
                String token = newToken();
                write(new File(app.getCacheDir(), REOPEN_TOKEN_FILE).getPath(),
                      token + "\n" + (muted ? "1" : "0") + "\n" + System.currentTimeMillis() + "\n");
                Intent launch = reopenIntent(app, token);
                if (launch == null) return;
                try {
                    Log.i(TAG, "updated; reopening (" + (muted ? "muted" : "audible") + ")");
                    app.startActivity(launch);
                } catch (RuntimeException e) {
                    Log.w(TAG, "updated, but Android refused to reopen the app", e);
                }
                // Android 14+ drops that start without a word when the app is
                // in the background, which this receiver is. Give an activity
                // a moment to come up; if none did, ask the owner to tap.
                final PendingResult pending = goAsync();
                new Handler(Looper.getMainLooper()).postDelayed(() -> {
                    try {
                        boolean up;
                        synchronized (GeDevUpdate.class) {
                            up = instance != null;
                        }
                        if (up) {
                            Log.i(TAG, "the app is back up; no notice needed");
                        } else {
                            notifyReopen(app, token);
                        }
                    } finally {
                        pending.finish();
                    }
                }, NOTIFY_AFTER_MS);
            }
        }
    }

    private static String newToken() {
        byte[] b = new byte[16];
        new java.security.SecureRandom().nextBytes(b);
        return hex(b);
    }

    /** The launcher activity's intent, carrying the reopen token. */
    private static Intent reopenIntent(Context app, String token) {
        Intent launch = app.getPackageManager().getLaunchIntentForPackage(app.getPackageName());
        if (launch == null) return null;
        launch.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        launch.putExtra(REOPEN_EXTRA, token);
        return launch;
    }

    /** "Updated — tap to reopen". A tap on a notification may always start the app. */
    private static void notifyReopen(Context app, String token) {
        NotificationManager nm = app.getSystemService(NotificationManager.class);
        if (nm == null) return;
        if (!nm.areNotificationsEnabled()) {
            Log.w(TAG, "updated, and the app could not reopen itself; notifications are off for it "
                    + "(adb shell pm grant " + app.getPackageName() + " " + POST_NOTIFICATIONS + ")");
            return;
        }
        Intent launch = reopenIntent(app, token);
        if (launch == null) return;
        NotificationChannel channel = new NotificationChannel(CHANNEL, "Development build updates",
                NotificationManager.IMPORTANCE_DEFAULT);  // no sound or vibration; HIGH would peek over the game
        channel.setSound(null, null);
        channel.enableVibration(false);
        channel.enableLights(false);
        channel.setShowBadge(false);
        nm.createNotificationChannel(channel);
        PendingIntent tap = PendingIntent.getActivity(app, 0, launch,
                PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
        CharSequence name = app.getApplicationInfo().loadLabel(app.getPackageManager());
        nm.notify(NOTIFICATION_ID, new Notification.Builder(app, CHANNEL)
                .setSmallIcon(android.R.drawable.stat_sys_download_done)
                .setContentTitle("Updated \u2014 tap to reopen")
                .setContentText(name)
                .setContentIntent(tap)
                .setAutoCancel(true)
                .build());
        Log.i(TAG, "updated; posted \"tap to reopen\"");
    }

    // ── helpers ─────────────────────────────────────────────────────────

    private static long versionOf(PackageInfo p) {
        return Build.VERSION.SDK_INT >= 28 ? p.getLongVersionCode() : p.versionCode;
    }

    @SuppressWarnings("deprecation")
    private static Set<String> signers(PackageInfo p) {
        Signature[] sigs;
        if (Build.VERSION.SDK_INT >= 28) {
            // The keys that sign this APK now, for both sides: comparing a
            // history with a current signer would let a rotated-away key pass.
            sigs = p.signingInfo == null ? null : p.signingInfo.getApkContentsSigners();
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

    static String read(String path) {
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

    static void write(String path, String text) {
        try (OutputStream out = new FileOutputStream(path)) {
            out.write(text.getBytes(StandardCharsets.UTF_8));
        } catch (Exception e) {
            Log.w(TAG, "cannot write " + path, e);
        }
    }
}
