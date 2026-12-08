// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T227: the hinge of a foldable, from Jetpack WindowManager.
//
// A separate source set (android-shared/src/window/java) because it needs
// the androidx.window dependency; ge's Android template adds both:
//
//     java.srcDirs += "${rootDir}/<ge>/android-shared/src/window/java"
//     implementation 'androidx.window:window:1.5.1'
//     implementation 'androidx.window:window-java:1.5.1'
//
// GeActivity starts it by reflection in onStart and stops it in onStop, so
// an app without this source set still builds (and reports no hinge).
//
// Jetpack reports a FoldingFeature only while a hinge crosses this
// activity's window: unfolded (FLAT) or partly open (HALF_OPENED). Folded
// onto a cover screen, or on a non-foldable, the list holds no
// FoldingFeature and native sees state 0 (FoldState::None).
package ge;

import android.graphics.Rect;
import android.os.Build;

import androidx.core.util.Consumer;
import androidx.window.java.layout.WindowInfoTrackerCallbackAdapter;
import androidx.window.layout.DisplayFeature;
import androidx.window.layout.FoldingFeature;
import androidx.window.layout.WindowInfoTracker;
import androidx.window.layout.WindowLayoutInfo;

import java.util.concurrent.Executor;

public final class GeWindowLayout {
    private final WindowInfoTrackerCallbackAdapter tracker;
    private final Consumer<WindowLayoutInfo> listener;

    private GeWindowLayout(GeActivity activity) {
        tracker = new WindowInfoTrackerCallbackAdapter(
            WindowInfoTracker.getOrCreate(activity));
        listener = GeWindowLayout::report;
        Executor main = Build.VERSION.SDK_INT >= Build.VERSION_CODES.P
            ? activity.getMainExecutor()
            : Runnable::run;
        tracker.addWindowLayoutInfoListener(activity, main, listener);
    }

    // Called by GeActivity.onStart (reflection).
    public static GeWindowLayout start(GeActivity activity) {
        return new GeWindowLayout(activity);
    }

    // Called by GeActivity.onStop (reflection).
    public void stop() {
        tracker.removeWindowLayoutInfoListener(listener);
    }

    private static void report(WindowLayoutInfo info) {
        for (DisplayFeature f : info.getDisplayFeatures()) {
            if (!(f instanceof FoldingFeature)) continue;
            FoldingFeature fold = (FoldingFeature) f;
            Rect b = fold.getBounds();
            int state = fold.getState() == FoldingFeature.State.HALF_OPENED ? 2 : 1;
            boolean vertical =
                fold.getOrientation() == FoldingFeature.Orientation.VERTICAL;
            GeActivity.nativeOnFoldChanged(state, vertical, fold.isSeparating(),
                                           b.left, b.top, b.right, b.bottom);
            return;
        }
        GeActivity.nativeOnFoldChanged(0, false, false, 0, 0, 0, 0);
    }
}
