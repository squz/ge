// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
#include "internal.h"
#include <SDL3/SDL.h>
#include <jni.h>

namespace ge::dropship::detail {
namespace {
string call(const char* method, const string& scope, const string& input, const string* msg = nullptr,
            const string* sig = nullptr) {
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    auto error = std::runtime_error(string("Dropship Android ") + method + " failed");
    if (!env || env->PushLocalFrame(20) != 0) throw error;
    struct Frame {
        JNIEnv* env;
        ~Frame() { env->PopLocalFrame(nullptr); }
    } frame{env};
    auto check = [&](auto x) {
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            throw error;
        }
        if (!x) throw error;
        return x;
    };
    auto activity = check(static_cast<jobject>(SDL_GetAndroidActivity()));
    auto getLoader = check(env->GetMethodID(check(env->GetObjectClass(activity)), "getClassLoader",
                                            "()Ljava/lang/ClassLoader;"));
    auto loader = check(env->CallObjectMethod(activity, getLoader));
    auto load = check(env->GetMethodID(check(env->GetObjectClass(loader)), "loadClass",
                                       "(Ljava/lang/String;)Ljava/lang/Class;"));
    auto cls = static_cast<jclass>(
        check(env->CallObjectMethod(loader, load, check(env->NewStringUTF("ge.Dropship")))));
    auto fn = check(env->GetStaticMethodID(cls, method,
                                           msg ? "(Landroid/app/Activity;Ljava/lang/String;[B[B[B)[B"
                                               : "(Landroid/app/Activity;Ljava/lang/String;[B)[B"));
    auto array = [&](const string& s) {
        if (s.size() > INT32_MAX) throw error;
        auto a = check(env->NewByteArray(s.size()));
        env->SetByteArrayRegion(a, 0, s.size(), reinterpret_cast<const jbyte*>(s.data()));
        return check(a);
    };
    auto name = check(env->NewStringUTF(scope.c_str()));
    auto result = static_cast<jbyteArray>(
        check(msg ? env->CallStaticObjectMethod(cls, fn, activity, name, array(input), array(*msg),
                                                array(*sig))
                  : env->CallStaticObjectMethod(cls, fn, activity, name, array(input))));
    string out(env->GetArrayLength(result), '\0');
    env->GetByteArrayRegion(result, 0, out.size(), reinterpret_cast<jbyte*>(out.data()));
    check(result);
    return out;
}
} // namespace
string sha256(const string& bytes) { return call("digest", "", bytes); }
bool verifyDer(const string& spki, const string& msg, const string& sig) {
    const string prefix("\x30\x59\x30\x13\x06\x07\x2a\x86\x48\xce\x3d\x02\x01\x06\x08\x2a\x86\x48\xce"
                        "\x3d\x03\x01\x07\x03\x42\x00\x04",
                        27);
    return spki.size() == 91 && spki.starts_with(prefix) && call("verify", "", spki, &msg, &sig) == "\1";
}
namespace {
string scopeFor(const string& app, const string& tenant) {
    return "ge.dropship." + encode(sha256(app + "/" + tenant));
}
} // namespace
// Android store builds leave Dropship out entirely (the app compiles it only
// into beta builds). A build that compiles it without GE_DROPSHIP_BETA is
// production here, and inert.
string resolveEnvironment(const string& app) {
#if GE_DS_DEVELOPMENT
    (void)app;
    return "development";
#elif GE_DROPSHIP_BETA
    return call("packageName", "", "") == app ? "beta" : "production";
#else
    (void)app;
    return "production";
#endif
}
bool hasState(const string& app, const string& tenant) {
    return call("exists", scopeFor(app, tenant), "") == "\1";
}
bool appForeground() {
    try {
        return call("foreground", "", "") == "\1";
    } catch (const std::exception&) {
        return false; // unknown: stay quiet
    }
}
Device openDevice(const string& app, const string& tenant, const string& environment) {
    string scope = scopeFor(app, tenant);
    Device d;
    d.spki = call("open", scope, "");
    d.platform = "android";
    d.environment = environment;
    d.signDer = [scope](auto& msg) { return call("sign", scope, msg); };
    d.read = [scope] { return call("read", scope, ""); };
    d.write = [scope](auto& s) { call("write", scope, s); };
    return d;
}
} // namespace ge::dropship::detail

namespace ge::dropship {
std::optional<std::string> takeIncomingLink() {
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    if (!env || env->PushLocalFrame(16) != 0) return std::nullopt;
    // The activity and every other local reference die with the frame.
    struct Frame {
        JNIEnv* env;
        ~Frame() { env->PopLocalFrame(nullptr); }
    } frame{env};
    auto* activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!activity) return std::nullopt;
    std::optional<std::string> out;
    auto failed = [&] {
        if (!env->ExceptionCheck()) return false;
        env->ExceptionClear();
        return true;
    };
    jclass activityClass = env->GetObjectClass(activity);
    jmethodID getLoader = env->GetMethodID(activityClass, "getClassLoader", "()Ljava/lang/ClassLoader;");
    jobject loader = failed() ? nullptr : env->CallObjectMethod(activity, getLoader);
    jmethodID load = (failed() || !loader) ? nullptr
                         : env->GetMethodID(env->GetObjectClass(loader), "loadClass",
                                            "(Ljava/lang/String;)Ljava/lang/Class;");
    auto cls = (failed() || !load) ? nullptr
                   : static_cast<jclass>(env->CallObjectMethod(loader, load, env->NewStringUTF("ge.GeActivity")));
    jmethodID take = (failed() || !cls) ? nullptr
                         : env->GetStaticMethodID(cls, "takeIncomingLink", "()Ljava/lang/String;");
    auto link = (failed() || !take) ? nullptr : static_cast<jstring>(env->CallStaticObjectMethod(cls, take));
    if (!failed() && link) {
        const char* chars = env->GetStringUTFChars(link, nullptr);
        if (chars) {
            out = std::string(chars);
            env->ReleaseStringUTFChars(link, chars);
        }
    }
    return out;
}
} // namespace ge::dropship
