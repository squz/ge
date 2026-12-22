// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T254 Android half of the dev self-updater: the running build's identity
// comes from ge.GeDevBridge (GE_VERSION_CODE, GE_UPDATE_DIR: engine-owned,
// set after launch extras and never taken from them), and the verified
// install is ge.GeDevUpdate.handoff, a debug-source-set class reached
// through the activity's class loader. It is given the offer, never a path. A release build compiles this file to nothing and
// carries no such class (tools/check_android_release_clean.py).

#include "devupdate.h"

#ifndef NDEBUG

#include <cstdlib>
#include <fstream>
#include <string>

#include <ge/audio.h>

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
    if (!c) env->ExceptionClear();  // OutOfMemoryError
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

// ge.GeDevUpdate writes the hash it refused for good to <dir>/refused.
bool refusedBefore(const std::string& sha256) {
    const std::string dir = cacheDir();
    if (dir.empty()) return false;
    std::ifstream in(dir + "/refused");
    std::string line;
    if (!in || !std::getline(in, line)) return false;
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r' || line.back() == ' ')) line.pop_back();
    return line == sha256;
}

Handoff handoff(const Offer& offer) {
    auto* jni = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());  // attaches this thread
    jobject activity = jni ? static_cast<jobject>(SDL_GetAndroidActivity()) : nullptr;
    if (!activity) return {Verdict::Retry, "no Android activity to install from"};
    // Every JNI call below is followed by a pending-exception check before
    // the next one: calling into JNI with an exception pending aborts.
    Handoff out{Verdict::Retry, "ge.GeDevUpdate is not in this build"};
    jclass activityClass = jni->GetObjectClass(activity);
    jmethodID getLoader = (cleared(jni) || !activityClass)
                              ? nullptr
                              : jni->GetMethodID(activityClass, "getClassLoader", "()Ljava/lang/ClassLoader;");
    jobject loader = (cleared(jni) || !getLoader) ? nullptr : jni->CallObjectMethod(activity, getLoader);
    jclass loaderClass = (cleared(jni) || !loader) ? nullptr : jni->FindClass("java/lang/ClassLoader");
    jmethodID loadClass =
        (cleared(jni) || !loaderClass)
            ? nullptr
            : jni->GetMethodID(loaderClass, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
    jstring name = (cleared(jni) || !loadClass) ? nullptr : jni->NewStringUTF("ge.GeDevUpdate");
    auto updater =
        (cleared(jni) || !name) ? nullptr : static_cast<jclass>(jni->CallObjectMethod(loader, loadClass, name));
    if (!cleared(jni) && updater) {
        jmethodID m = jni->GetStaticMethodID(updater, "handoff", "(Ljava/lang/String;JJ)Ljava/lang/String;");
        if (cleared(jni) || !m) {
            out = {Verdict::Retry, "ge.GeDevUpdate.handoff missing"};
        } else {
            jstring jsha = jni->NewStringUTF(offer.sha256.c_str());
            if (cleared(jni) || !jsha) {
                out = {Verdict::Retry, "out of memory"};
            } else {
                auto r = static_cast<jstring>(
                    jni->CallStaticObjectMethod(updater, m, jsha, jlong(offer.version), jlong(offer.size)));
                if (cleared(jni)) {
                    out = {Verdict::Retry, "ge.GeDevUpdate.handoff threw"};
                } else if (!r) {
                    out = parseHandoff(nullptr);
                } else {
                    const std::string answer = takeString(jni, r);
                    out = parseHandoff(answer.c_str());
                }
                jni->DeleteLocalRef(jsha);
            }
        }
        jni->DeleteLocalRef(updater);
    }
    if (name) jni->DeleteLocalRef(name);
    if (loaderClass) jni->DeleteLocalRef(loaderClass);
    if (loader) jni->DeleteLocalRef(loader);
    if (activityClass) jni->DeleteLocalRef(activityClass);
    jni->DeleteLocalRef(activity);
    return out;
}

}  // namespace ge::devupdate::platform

// ge.GeDevUpdate asks, as it marks the app for reopening after an update,
// whether this run is muted (a lab run is silent), so the reopened one is too.
extern "C" JNIEXPORT jboolean JNICALL Java_ge_GeDevUpdate_nativeOutputMuted(JNIEnv*, jclass) {
    return ge::audio::outputMuted() ? JNI_TRUE : JNI_FALSE;
}

#endif  // NDEBUG
