// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
package ge;

import android.app.Activity;
import android.app.ActivityManager;
import android.content.pm.PackageManager;
import android.os.Build;
import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyProperties;
import android.util.AtomicFile;
import java.io.File;
import java.io.FileOutputStream;
import java.security.*;
import java.security.spec.ECGenParameterSpec;
import java.security.spec.X509EncodedKeySpec;

// Called on Dropship's own native thread (and digest/verify also on the game
// thread). No private key bytes cross JNI.
public final class Dropship {
    private static final String STORE = "AndroidKeyStore";

    // The running package, which must be the tenant's app for a beta decision.
    public static byte[] packageName(Activity activity, String scope, byte[] unused) {
        return activity.getPackageName().getBytes(java.nio.charset.StandardCharsets.UTF_8);
    }

    // State exists: an earlier pairing or attempt. Creates nothing.
    public static byte[] exists(Activity activity, String scope, byte[] unused) {
        AtomicFile f = file(activity, scope);
        return new byte[]{(byte)(f.getBaseFile().exists() ? 1 : 0)};
    }

    // Visible to the user by the platform's own process importance, so a
    // lifecycle event the game never saw cannot keep Dropship online.
    public static byte[] foreground(Activity activity, String scope, byte[] unused) {
        ActivityManager.RunningAppProcessInfo info = new ActivityManager.RunningAppProcessInfo();
        ActivityManager.getMyMemoryState(info);
        boolean visible = info.importance <= ActivityManager.RunningAppProcessInfo.IMPORTANCE_VISIBLE;
        return new byte[]{(byte)(visible ? 1 : 0)};
    }

    public static byte[] digest(Activity activity, String scope, byte[] message) throws Exception {
        return MessageDigest.getInstance("SHA-256").digest(message);
    }

    public static byte[] verify(Activity activity, String scope, byte[] spki, byte[] message,
                                byte[] signature) throws Exception {
        try {
            PublicKey key = KeyFactory.getInstance("EC").generatePublic(new X509EncodedKeySpec(spki));
            Signature s = Signature.getInstance("SHA256withECDSA");
            s.initVerify(key);
            s.update(message);
            return new byte[]{(byte)(s.verify(signature) ? 1 : 0)};
        } catch (GeneralSecurityException invalid) {
            return new byte[]{0};
        }
    }

    public static byte[] open(Activity activity, String scope, byte[] unused) throws Exception {
        KeyStore keys = KeyStore.getInstance(STORE);
        keys.load(null);
        if (!keys.containsAlias(scope)) {
            KeyPairGenerator generator = KeyPairGenerator.getInstance(KeyProperties.KEY_ALGORITHM_EC, STORE);
            KeyGenParameterSpec.Builder spec = new KeyGenParameterSpec.Builder(scope, KeyProperties.PURPOSE_SIGN)
                .setAlgorithmParameterSpec(new ECGenParameterSpec("secp256r1"))
                .setDigests(KeyProperties.DIGEST_SHA256);
            if (Build.VERSION.SDK_INT >= 28 && activity.getPackageManager()
                    .hasSystemFeature(PackageManager.FEATURE_STRONGBOX_KEYSTORE)) {
                spec.setIsStrongBoxBacked(true);
            }
            generator.initialize(spec.build());
            generator.generateKeyPair();
        }
        return keys.getCertificate(scope).getPublicKey().getEncoded();
    }

    public static byte[] sign(Activity activity, String scope, byte[] message) throws Exception {
        KeyStore keys = KeyStore.getInstance(STORE);
        keys.load(null);
        Signature s = Signature.getInstance("SHA256withECDSA");
        s.initSign((PrivateKey)keys.getKey(scope, null));
        s.update(message);
        return s.sign();
    }

    private static AtomicFile file(Activity activity, String scope) {
        return new AtomicFile(new File(activity.getNoBackupFilesDir(), scope));
    }

    public static byte[] read(Activity activity, String scope, byte[] unused) throws Exception {
        AtomicFile f = file(activity, scope);
        return f.getBaseFile().exists() ? f.readFully() : new byte[0];
    }

    public static byte[] write(Activity activity, String scope, byte[] data) throws Exception {
        AtomicFile f = file(activity, scope);
        FileOutputStream out = f.startWrite();
        try {
            out.write(data);
            out.getFD().sync();
            f.finishWrite(out);
        } catch (Exception e) {
            f.failWrite(out);
            throw e;
        }
        // AtomicFile logs some failures without throwing.
        if (!java.util.Arrays.equals(data, f.readFully())) throw new java.io.IOException("Dropship write failed");
        return new byte[0];
    }
}
