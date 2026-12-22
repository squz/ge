// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T254 Android half of the dev self-updater: the running build's identity
// comes from ge.GeActivity (GE_VERSION_CODE, GE_UPDATE_DIR, set only in a
// debuggable build that carries ge.GeDevUpdate), and the verified install is
// ge.GeDevUpdate.handoff, a debug-source-set class reached through the
// activity's class loader. A release build compiles this file to nothing and
// carries no such class (tools/check_android_release_clean.py).

#include "devupdate.h"

#ifndef NDEBUG

#include <cstdlib>
#include <string>

#include <SDL3/SDL_system.h>
#include <jni.h>
#include <spdlog/spdlog.h>

namespace ge::devupdate::platform {

namespace {
std::string env(const char* key) {
    const char* v = std::getenv(key);
    return v ? v : "";
}

std::string takeString(JNIEnv* env, jstring s) {
    if (!s) return {};
    const char* c = env->GetStringUTFChars(s, nullptr);
    std::string out = c ? c : "";
    if (c) env->ReleaseStringUTFChars(s, c);
    env->DeleteLocalRef(s);
    return out;
}

bool cleared(JNIEnv* env) {
    if (!env->ExceptionCheck()) return false;
    env->ExceptionDescribe();
    env->ExceptionClear();
    return true;
}
}  // namespace

bool supported() { return !env("GE_UPDATE_DIR").empty() && versionCode() > 0; }

std::int64_t versionCode() {
    try {
        return std::stoll(env("GE_VERSION_CODE"));
    } catch (...) {
        return 0;
    }
}

std::string cacheDir() { return env("GE_UPDATE_DIR"); }

std::string handoff(const std::string& path, const Offer& offer) {
    auto* jni = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());  // attaches this thread
    jobject activity = jni ? static_cast<jobject>(SDL_GetAndroidActivity()) : nullptr;
    if (!activity) return "no Android activity to install from";
    std::string why;
    jclass activityClass = jni->GetObjectClass(activity);
    jmethodID getLoader = jni->GetMethodID(activityClass, "getClassLoader", "()Ljava/lang/ClassLoader;");
    jobject loader = getLoader ? jni->CallObjectMethod(activity, getLoader) : nullptr;
    jclass loaderClass = jni->FindClass("java/lang/ClassLoader");
    jmethodID loadClass =
        loaderClass ? jni->GetMethodID(loaderClass, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;") : nullptr;
    jstring name = jni->NewStringUTF("ge.GeDevUpdate");
    auto updater = (loader && loadClass) ? static_cast<jclass>(jni->CallObjectMethod(loader, loadClass, name)) : nullptr;
    if (cleared(jni) || !updater) {
        why = "ge.GeDevUpdate is not in this build";
    } else {
        jmethodID m = jni->GetStaticMethodID(updater, "handoff",
                                             "(Ljava/lang/String;Ljava/lang/String;JJ)Ljava/lang/String;");
        if (cleared(jni) || !m) {
            why = "ge.GeDevUpdate.handoff missing";
        } else {
            jstring jpath = jni->NewStringUTF(path.c_str());
            jstring jsha = jni->NewStringUTF(offer.sha256.c_str());
            auto r = static_cast<jstring>(jni->CallStaticObjectMethod(updater, m, jpath, jsha, jlong(offer.version),
                                                                      jlong(offer.size)));
            if (cleared(jni)) {
                why = "ge.GeDevUpdate.handoff threw";
            } else {
                why = takeString(jni, r);
            }
            jni->DeleteLocalRef(jpath);
            jni->DeleteLocalRef(jsha);
        }
        jni->DeleteLocalRef(updater);
    }
    jni->DeleteLocalRef(name);
    if (loaderClass) jni->DeleteLocalRef(loaderClass);
    if (loader) jni->DeleteLocalRef(loader);
    jni->DeleteLocalRef(activityClass);
    jni->DeleteLocalRef(activity);
    return why;
}

}  // namespace ge::devupdate::platform

#endif  // NDEBUG
