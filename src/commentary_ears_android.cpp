// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Android half of commentary_ears.h: ge.GeCommandEars, a debug-source-set
// class around the platform's on-device recogniser, reached through the
// activity's class loader. A release build compiles this file to nothing and
// carries no such class.

#ifndef NDEBUG

#include "commentary_ears.h"

#include <SDL3/SDL_system.h>
#include <jni.h>
#include <spdlog/spdlog.h>

#include <utility>

namespace ge::commentary::ears {

namespace {

// One call into Java. The calling thread is a native one that never returns to
// Java, so a local reference lives until it is freed: all of a call's go with
// its frame, whichever way the call ends, and so does an exception it left.
class Call {
public:
    explicit Call(jint refs = 16) : env_(static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv())) {
        if (env_ && env_->PushLocalFrame(refs) != 0) {
            env_->ExceptionClear();
            env_ = nullptr;
        }
    }
    ~Call() {
        if (!env_) return;
        threw();
        env_->PopLocalFrame(nullptr);
    }
    Call(const Call&) = delete;
    Call& operator=(const Call&) = delete;

    explicit operator bool() const { return env_ != nullptr; }
    JNIEnv* operator->() const { return env_; }
    // Whether the last step threw; the exception is logged and gone.
    bool threw() const {
        if (!env_->ExceptionCheck()) return false;
        env_->ExceptionDescribe();
        env_->ExceptionClear();
        return true;
    }
    // Null while the activity is being torn down or made again.
    jobject activity() const { return static_cast<jobject>(SDL_GetAndroidActivity()); }

private:
    JNIEnv* env_;
};

struct Java {
    jclass cls = nullptr;  // global
    jmethodID available = nullptr, start = nullptr, feed = nullptr, end = nullptr, cancel = nullptr;
};

// FindClass on a native thread sees only the system's classes, so the
// activity's loader is asked.
Java load(const Call& env) {
    Java out;
    jobject activity = env.activity();
    if (!activity) return out;
    jmethodID getLoader =
        env->GetMethodID(env->GetObjectClass(activity), "getClassLoader", "()Ljava/lang/ClassLoader;");
    if (env.threw()) return out;
    jobject loader = env->CallObjectMethod(activity, getLoader);
    if (env.threw() || !loader) return out;
    jclass loaderClass = env->FindClass("java/lang/ClassLoader");
    if (env.threw()) return out;
    jmethodID loadClass = env->GetMethodID(loaderClass, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
    if (env.threw()) return out;
    jstring name = env->NewStringUTF("ge.GeCommandEars");
    if (env.threw()) return out;
    jobject found = env->CallObjectMethod(loader, loadClass, name);
    if (env.threw() || !found) return out;
    const auto method = [&](const char* n, const char* sig) -> jmethodID {
        jmethodID m = env->GetStaticMethodID(static_cast<jclass>(found), n, sig);
        return env.threw() ? nullptr : m;
    };
    out.available = method("available", "(Landroid/content/Context;)Ljava/lang/String;");
    out.start = method("start", "(Landroid/content/Context;I[Ljava/lang/String;)Z");
    out.feed = method("feed", "(I[B)V");
    out.end = method("end", "(I)V");
    out.cancel = method("cancel", "(I)V");
    if (out.available && out.start && out.feed && out.end && out.cancel)
        out.cls = static_cast<jclass>(env->NewGlobalRef(found));
    return out;
}

// Looked up until it is found: with no activity there is no answer yet. All
// calls come from the one thread (commentary_ears.h), so no lock.
const Java& java(const Call& env) {
    static Java j;
    if (!j.cls) j = load(env);
    return j;
}

} // namespace

bool available(std::string& why) {
    why.clear();
    const Call env;
    if (!env) {
        why = "the recogniser could not be asked for";
        return false;
    }
    // Before the class is looked for: that needs the activity too.
    jobject activity = env.activity();
    if (!activity) {
        why = "the app is not on screen";
        return false;
    }
    if (!java(env).cls) {
        why = "ge.GeCommandEars is not in this build";
        return false;
    }
    auto s = static_cast<jstring>(env->CallStaticObjectMethod(java(env).cls, java(env).available, activity));
    if (env.threw() || !s) {
        why = "the recogniser could not be asked for";
        return false;
    }
    const char* c = env->GetStringUTFChars(s, nullptr);
    why = c ? c : "the recogniser gave no answer";
    if (c) env->ReleaseStringUTFChars(s, c);
    return why.empty();
}

bool start(int id, const std::vector<std::string>& phrases) {
    const Call env(jint(phrases.size()) + 16);
    if (!env || !java(env).cls) return false;
    jobject activity = env.activity();
    if (!activity) return false;
    jclass str = env->FindClass("java/lang/String");
    if (env.threw()) return false;
    // Each step is checked before the next: no JNI call may be made while an
    // exception is pending.
    jstring none = env->NewStringUTF("");
    if (env.threw() || !none) return false;
    jobjectArray list = env->NewObjectArray(jsize(phrases.size()), str, none);
    if (env.threw() || !list) return false;
    for (std::size_t i = 0; i < phrases.size(); ++i) {
        jstring phrase = env->NewStringUTF(phrases[i].c_str());
        if (env.threw() || !phrase) return false;
        env->SetObjectArrayElement(list, jsize(i), phrase);
        if (env.threw()) return false;
        env->DeleteLocalRef(phrase);
    }
    const bool ok = env->CallStaticBooleanMethod(java(env).cls, java(env).start, activity, jint(id), list) == JNI_TRUE;
    return !env.threw() && ok;
}

void feed(int id, const std::int16_t* pcm, std::size_t samples) {
    const Call env;
    if (!env || !java(env).cls) return;
    const auto n = jsize(samples * sizeof *pcm);
    jbyteArray bytes = env->NewByteArray(n);
    if (env.threw() || !bytes) return;
    env->SetByteArrayRegion(bytes, 0, n, reinterpret_cast<const jbyte*>(pcm));
    env->CallStaticVoidMethod(java(env).cls, java(env).feed, jint(id), bytes);
}

void end(int id) {
    const Call env;
    if (env && java(env).cls) env->CallStaticVoidMethod(java(env).cls, java(env).end, jint(id));
}

void cancel(int id) {
    const Call env;
    if (env && java(env).cls) env->CallStaticVoidMethod(java(env).cls, java(env).cancel, jint(id));
}

} // namespace ge::commentary::ears

// Called from Java, which frees these calls' own references when they return.
extern "C" JNIEXPORT void JNICALL Java_ge_GeCommandEars_nativeWords(JNIEnv* env, jclass, jint id, jobjectArray readings,
                                                                    jboolean last) {
    std::vector<std::string> out;
    const jsize n = readings ? env->GetArrayLength(readings) : 0;
    for (jsize i = 0; i < n; ++i) {
        auto words = static_cast<jstring>(env->GetObjectArrayElement(readings, i));
        const char* c = words ? env->GetStringUTFChars(words, nullptr) : nullptr;
        if (!c && env->ExceptionCheck()) {  // out of memory: answer with what there is
            env->ExceptionClear();
            break;
        }
        if (c) {
            out.emplace_back(c);
            env->ReleaseStringUTFChars(words, c);
        }
        if (words) env->DeleteLocalRef(words);
    }
    ge::commentary::ears::heard(int(id), std::move(out), last == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL Java_ge_GeCommandEars_nativeFailed(JNIEnv*, jclass, jint id, jint code) {
    ge::commentary::ears::failed(int(id), int(code));
}

#endif  // NDEBUG
