// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Android half of ge::tts: ge.GeTts, a debug-source-set class reached through
// the activity's class loader, the way devupdate_android.cpp reaches
// ge.GeDevUpdate. A release build compiles this file to nothing and carries
// no such class (tools/check_android_release_clean.py).

#include "tts_platform.h"

#ifndef NDEBUG

#include <cstdlib>
#include <mutex>

#include <SDL3/SDL_system.h>
#include <jni.h>
#include <spdlog/spdlog.h>

namespace ge::tts::platform {

namespace {

bool cleared(JNIEnv* env) {
    if (!env->ExceptionCheck()) return false;
    env->ExceptionDescribe();
    env->ExceptionClear();
    return true;
}

struct Bridge {
    jclass cls = nullptr;  // global ref
    jmethodID say = nullptr, stop = nullptr, report = nullptr;
    bool tried = false;
    std::uint64_t last = 0;  // the utterance asked for, when there is no class to ask
};

Bridge& bridge() {
    static Bridge b;
    return b;
}

std::mutex& mu() {
    static std::mutex m;
    return m;
}

// ge.GeTts through the activity's class loader: FindClass from a native
// thread sees only the system loader. Looked up once.
bool load(JNIEnv* jni, jobject activity) {
    Bridge& b = bridge();
    if (b.tried) return b.cls != nullptr;
    b.tried = true;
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
    jstring name = (cleared(jni) || !loadClass) ? nullptr : jni->NewStringUTF("ge.GeTts");
    auto local = (cleared(jni) || !name) ? nullptr : static_cast<jclass>(jni->CallObjectMethod(loader, loadClass, name));
    if (!cleared(jni) && local) {
        jmethodID say = jni->GetStaticMethodID(local, "say", "(Landroid/app/Activity;Ljava/lang/String;J)V");
        jmethodID stop = cleared(jni) ? nullptr : jni->GetStaticMethodID(local, "stop", "()V");
        jmethodID report = cleared(jni) ? nullptr : jni->GetStaticMethodID(local, "report", "()Ljava/lang/String;");
        if (!cleared(jni) && say && stop && report) {
            b.cls = static_cast<jclass>(jni->NewGlobalRef(local));
            b.say = say;
            b.stop = stop;
            b.report = report;
        }
        jni->DeleteLocalRef(local);
    }
    if (name) jni->DeleteLocalRef(name);
    if (loaderClass) jni->DeleteLocalRef(loaderClass);
    if (loader) jni->DeleteLocalRef(loader);
    if (activityClass) jni->DeleteLocalRef(activityClass);
    if (!b.cls) SPDLOG_WARN("tts: ge.GeTts is not in this build; nothing will be spoken");
    return b.cls != nullptr;
}

} // namespace

void say(const std::string& text, std::uint64_t utterance) {
    std::lock_guard lk(mu());
    bridge().last = utterance;
    auto* jni = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());  // attaches this thread
    jobject activity = jni ? static_cast<jobject>(SDL_GetAndroidActivity()) : nullptr;
    if (!activity) return;
    if (load(jni, activity)) {
        jstring jtext = jni->NewStringUTF(text.c_str());
        if (!cleared(jni) && jtext) {
            jni->CallStaticVoidMethod(bridge().cls, bridge().say, activity, jtext, jlong(utterance));
            cleared(jni);
            jni->DeleteLocalRef(jtext);
        }
    }
    jni->DeleteLocalRef(activity);
}

void stop() {
    std::lock_guard lk(mu());
    Bridge& b = bridge();
    if (!b.cls) return;
    auto* jni = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    if (!jni) return;
    jni->CallStaticVoidMethod(b.cls, b.stop);
    cleared(jni);
}

Report report() {
    std::lock_guard lk(mu());
    Bridge& b = bridge();
    if (!b.cls) return {b.last, b.last ? 3 : 0, false, "no speech engine in this build"};
    auto* jni = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    if (!jni) return {b.last, 3, false, "no Java environment"};
    auto js = static_cast<jstring>(jni->CallStaticObjectMethod(b.cls, b.report));
    if (cleared(jni) || !js) return {b.last, 3, false, "ge.GeTts.report threw"};
    const char* c = jni->GetStringUTFChars(js, nullptr);
    if (!c) jni->ExceptionClear();
    const std::string s = c ? c : "";
    if (c) jni->ReleaseStringUTFChars(js, c);
    jni->DeleteLocalRef(js);
    // "utterance state volumeZero error"
    Report r;
    char* end = nullptr;
    r.utterance = std::strtoull(s.c_str(), &end, 10);
    r.state = int(std::strtol(end, &end, 10));
    r.volumeZero = std::strtol(end, &end, 10) != 0;
    if (*end == ' ') ++end;
    r.error = end;
    return r;
}

} // namespace ge::tts::platform

#endif
