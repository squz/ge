// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Android half of commentary_clip.h: ge.GeClipRecorder, a debug-source-set
// class around the device's H.264 encoder and MP4 writer, reached through the
// activity's class loader. A release build compiles this file to nothing and
// carries no such class.

#ifndef NDEBUG

#include "commentary_clip.h"

#include <SDL3/SDL_system.h>
#include <jni.h>
#include <spdlog/spdlog.h>

namespace ge::commentary::clip {

namespace {

// One call into Java, as in commentary_ears_android.cpp: the calling thread
// never returns to Java, so a call's local references go with its frame.
class Call {
public:
    Call() : env_(static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv())) {
        if (env_ && env_->PushLocalFrame(16) != 0) {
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

private:
    JNIEnv* env_;
};

struct Java {
    jclass cls = nullptr;  // global
    jmethodID begin = nullptr, frame = nullptr, end = nullptr, abandon = nullptr;
};

// FindClass on a native thread sees only the system's classes, so the
// activity's loader is asked.
Java load(const Call& env) {
    Java out;
    auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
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
    jstring name = env->NewStringUTF("ge.GeClipRecorder");
    if (env.threw()) return out;
    jobject found = env->CallObjectMethod(loader, loadClass, name);
    if (env.threw() || !found) return out;
    const auto method = [&](const char* n, const char* sig) -> jmethodID {
        jmethodID m = env->GetStaticMethodID(static_cast<jclass>(found), n, sig);
        return env.threw() ? nullptr : m;
    };
    out.begin = method("begin", "(Ljava/lang/String;IIII)Ljava/lang/String;");
    out.frame = method("frame", "(Ljava/nio/ByteBuffer;J)Ljava/lang/String;");
    out.end = method("end", "()Ljava/lang/String;");
    out.abandon = method("abandon", "()V");
    if (out.begin && out.frame && out.end && out.abandon) out.cls = static_cast<jclass>(env->NewGlobalRef(found));
    return out;
}

// The filming thread's bindings; it lives for the process.
const Java& java(const Call& env) {
    thread_local Java j;
    if (!j.cls) j = load(env);
    return j;
}

// What a call answered: "" is success, anything else why not.
bool answered(const Call& env, jobject answer, std::string& why) {
    if (env.threw() || !answer) {
        why = "the video encoder could not be reached";
        return false;
    }
    const auto text = static_cast<jstring>(answer);
    const char* c = env->GetStringUTFChars(text, nullptr);
    if (!c) {
        env.threw();
        why = "the video encoder gave no answer";
        return false;
    }
    why = c;
    env->ReleaseStringUTFChars(text, c);
    return why.empty();
}

class DeviceEncoder final : public Encoder {
public:
    bool begin(const std::string& path, Size size, int fps, int bitrate, std::string& why) override {
        const Call env;
        if (!env || !java(env).cls) return unreachable(why);
        jstring to = env->NewStringUTF(path.c_str());
        if (env.threw() || !to) return unreachable(why);
        return answered(env,
                        env->CallStaticObjectMethod(java(env).cls, java(env).begin, to, jint(size.w), jint(size.h),
                                                    jint(fps), jint(bitrate)),
                        why);
    }
    bool frame(const std::uint8_t* i420, std::size_t bytes, std::int64_t ptsUs, std::string& why) override {
        const Call env;
        if (!env || !java(env).cls) return unreachable(why);
        // Java reads it and never writes: the buffer is only this call's.
        jobject pixels = env->NewDirectByteBuffer(const_cast<std::uint8_t*>(i420), jlong(bytes));
        if (env.threw() || !pixels) return unreachable(why);
        return answered(env, env->CallStaticObjectMethod(java(env).cls, java(env).frame, pixels, jlong(ptsUs)), why);
    }
    bool end(std::string& why) override {
        const Call env;
        if (!env || !java(env).cls) return unreachable(why);
        return answered(env, env->CallStaticObjectMethod(java(env).cls, java(env).end), why);
    }
    void abandon() override {
        const Call env;
        if (env && java(env).cls) env->CallStaticVoidMethod(java(env).cls, java(env).abandon);
    }

private:
    static bool unreachable(std::string& why) {
        why = "the video encoder could not be reached";
        return false;
    }
};

} // namespace

std::unique_ptr<Encoder> deviceEncoder(std::string& why) {
    const Call env;
    if (!env || !SDL_GetAndroidActivity()) {
        why = "the app is not on screen";
        return nullptr;
    }
    if (!java(env).cls) {
        why = "ge.GeClipRecorder is not in this build";
        return nullptr;
    }
    return std::make_unique<DeviceEncoder>();
}

} // namespace ge::commentary::clip

#endif  // NDEBUG
