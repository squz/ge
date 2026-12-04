// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Native glass effects on Android (🎯T219.2 / 🎯T219.5), for direct builds:
// JNI into ge.GeDeviceEffects (android-shared/src/main/java/ge/), loaded
// through the activity's class loader because the SDL game thread's
// FindClass only sees system classes.

#include "effects_internal.h"

#include <SDL3/SDL.h>
#include <jni.h>
#include <spdlog/spdlog.h>

namespace ge::detail::native {

namespace {

constexpr const char* kHelperClass = "ge.GeDeviceEffects";

struct Jni {
    JNIEnv* env = nullptr;
    jobject activity = nullptr;
    jclass helper = nullptr;

    Jni() {
        env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
        if (!env) return;
        activity = static_cast<jobject>(SDL_GetAndroidActivity());
        if (!activity) return;
        jclass actCls = env->GetObjectClass(activity);
        jmethodID getCl = env->GetMethodID(actCls, "getClassLoader",
                                           "()Ljava/lang/ClassLoader;");
        jobject loader = getCl ? env->CallObjectMethod(activity, getCl) : nullptr;
        if (loader) {
            jclass clCls = env->GetObjectClass(loader);
            jmethodID loadClass = env->GetMethodID(
                clCls, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
            jstring name = env->NewStringUTF(kHelperClass);
            helper = static_cast<jclass>(env->CallObjectMethod(loader, loadClass, name));
            env->DeleteLocalRef(name);
            env->DeleteLocalRef(clCls);
            env->DeleteLocalRef(loader);
        }
        env->DeleteLocalRef(actCls);
        clearException();
    }
    ~Jni() {
        if (!env) return;
        if (helper) env->DeleteLocalRef(helper);
        if (activity) env->DeleteLocalRef(activity);
    }
    bool ok() const { return env && activity && helper; }
    bool clearException() {
        if (!env || !env->ExceptionCheck()) return false;
        env->ExceptionDescribe();
        env->ExceptionClear();
        return true;
    }
    std::string str(jstring s) {
        if (!s) return {};
        const char* c = env->GetStringUTFChars(s, nullptr);
        std::string out = c ? c : "";
        if (c) env->ReleaseStringUTFChars(s, c);
        env->DeleteLocalRef(s);
        return out;
    }
};

} // namespace

bool haptic(std::uint8_t style) {
    Jni j;
    if (!j.ok()) {
        SPDLOG_WARN("ge::haptics: {} not played ({} unavailable)",
                    glassHapticStyleName(style), kHelperClass);
        return false;
    }
    jmethodID m = j.env->GetStaticMethodID(
        j.helper, "haptic", "(Landroid/app/Activity;I)Ljava/lang/String;");
    if (!m) { j.clearException(); return false; }
    const std::string how = j.str(static_cast<jstring>(
        j.env->CallStaticObjectMethod(j.helper, m, j.activity, jint(style))));
    if (j.clearException()) return false;
    SPDLOG_INFO("ge::haptics: {} via {}", glassHapticStyleName(style), how);
    return true;
}

bool share(const std::string& text, const std::string& url) {
    Jni j;
    if (!j.ok()) return false;
    jmethodID m = j.env->GetStaticMethodID(
        j.helper, "share",
        "(Landroid/app/Activity;Ljava/lang/String;Ljava/lang/String;)Z");
    if (!m) { j.clearException(); return false; }
    jstring jt = j.env->NewStringUTF(text.c_str());
    jstring ju = j.env->NewStringUTF(url.c_str());
    const jboolean ok = j.env->CallStaticBooleanMethod(j.helper, m, j.activity, jt, ju);
    j.env->DeleteLocalRef(jt);
    j.env->DeleteLocalRef(ju);
    if (j.clearException()) return false;
    SPDLOG_INFO("ge::share: chooser {} (text={}B url={})",
                ok ? "opened" : "skipped", text.size(), url);
    return ok == JNI_TRUE;
}

bool requestReview() {
    // Play In-App Review lives in a Play Core library ge does not bundle.
    SPDLOG_WARN("ge::requestReview: Play In-App Review is not wired into ge "
                "direct builds on Android; no prompt shown");
    return false;
}

} // namespace ge::detail::native
