// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Android impl: JNI into the activity to read display-cutout insets.
// Activity exposes `int[] getDisplayCutoutInsets()` returning
// {left, right, top, bottom} populated from
// WindowInsets.Type.displayCutout() in an OnApplyWindowInsetsListener.
// If the activity doesn't define the method (apps that customize their
// activity from the ge template), we return zeros.

#include "CutoutInsets.h"

#include <SDL3/SDL_system.h>
#include <jni.h>
#include <spdlog/spdlog.h>

namespace ge {

SafeAreaInsets queryDisplayCutoutInsets() {
    SafeAreaInsets out{};
    JNIEnv* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    if (!env) return out;
    jobject activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!activity) return out;
    jclass cls = env->GetObjectClass(activity);
    jmethodID m = env->GetMethodID(cls, "getDisplayCutoutInsets", "()[I");
    if (!m) {
        env->ExceptionClear();
        env->DeleteLocalRef(cls);
        env->DeleteLocalRef(activity);
        return out;
    }
    jintArray arr = static_cast<jintArray>(env->CallObjectMethod(activity, m));
    if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
        env->DeleteLocalRef(cls);
        env->DeleteLocalRef(activity);
        return out;
    }
    if (arr && env->GetArrayLength(arr) == 4) {
        jint vals[4] = {0, 0, 0, 0};
        env->GetIntArrayRegion(arr, 0, 4, vals);
        // JNI returns left/right/top/bottom; screen is y-down (SDL/sokol),
        // so top → y0 (smaller-y edge), bottom → y1 (larger-y edge).
        out.x0 = float(vals[0]);   // left
        out.x1 = float(vals[1]);   // right
        out.y0 = float(vals[2]);   // top in y-down
        out.y1 = float(vals[3]);   // bottom
    }
    if (arr) env->DeleteLocalRef(arr);
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
    return out;
}

namespace {

// Calls an activity method returning int[4] {left, right, top, bottom} in
// pixels. False when the method is missing, throws, or returns null.
bool queryInsetsMethod(const char* name, SafeAreaInsets& out) {
    JNIEnv* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    if (!env) return false;
    jobject activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!activity) return false;
    jclass cls = env->GetObjectClass(activity);
    jmethodID m = env->GetMethodID(cls, name, "()[I");
    bool ok = false;
    if (!m) {
        env->ExceptionClear();
    } else {
        jintArray arr = static_cast<jintArray>(env->CallObjectMethod(activity, m));
        if (env->ExceptionCheck()) {
            env->ExceptionDescribe();
            env->ExceptionClear();
        } else if (arr && env->GetArrayLength(arr) == 4) {
            jint vals[4] = {0, 0, 0, 0};
            env->GetIntArrayRegion(arr, 0, 4, vals);
            // left/right/top/bottom → x0/x1/y0/y1 (y-down), as above.
            out.x0 = float(vals[0]);
            out.x1 = float(vals[1]);
            out.y0 = float(vals[2]);
            out.y1 = float(vals[3]);
            ok = true;
        }
        if (arr) env->DeleteLocalRef(arr);
    }
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
    return ok;
}

} // namespace

bool queryUiSafeInsets(SafeAreaInsets& out) {
    return queryInsetsMethod("getUiSafeInsets", out);
}

bool querySystemGestureInsets(SafeAreaInsets& out) {
    return queryInsetsMethod("getSystemGestureInsets", out);
}

} // namespace ge
