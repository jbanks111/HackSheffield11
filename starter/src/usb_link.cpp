#include "usb_link.h"

#include <atomic>
#include <mutex>

#ifdef __ANDROID__
#include <SDL3/SDL.h> // SDL_GetAndroidJNIEnv
#include <jni.h>
#endif

namespace {
std::mutex g_mutex;
std::vector<uint8_t> g_incoming;
#ifdef __ANDROID__
std::string g_status = "USB: starting";
#else
std::string g_status = "USB: Android only";
#endif
std::atomic<bool> g_connected{false};
std::atomic<bool> g_isHost{false};

#ifdef __ANDROID__
jclass g_linkClass = nullptr;
jmethodID g_sendMethod = nullptr;
#endif
} // namespace

namespace usb {

bool isConnected() { return g_connected; }
bool isHost() { return g_isHost; }

std::vector<uint8_t> takeIncoming() {
    std::lock_guard<std::mutex> lock(g_mutex);
    std::vector<uint8_t> out;
    out.swap(g_incoming);
    return out;
}

std::string status() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_status;
}

void send(const uint8_t* data, size_t length) {
#ifdef __ANDROID__
    if (!g_connected || !g_linkClass || length == 0) return;
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    if (!env) return;
    jbyteArray array = env->NewByteArray(static_cast<jsize>(length));
    env->SetByteArrayRegion(array, 0, static_cast<jsize>(length), reinterpret_cast<const jbyte*>(data));
    env->CallStaticVoidMethod(g_linkClass, g_sendMethod, array);
    env->DeleteLocalRef(array);
#else
    (void)data;
    (void)length;
#endif
}

} // namespace usb

#ifdef __ANDROID__
// Called from UsbLink.java (on its threads). Names must match the Java class org.libsdl.app.UsbLink.
extern "C" {

JNIEXPORT void JNICALL Java_org_libsdl_app_UsbLink_nativeOnConnected(JNIEnv* env, jclass cls, jboolean isHost) {
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!g_linkClass) {
            g_linkClass = static_cast<jclass>(env->NewGlobalRef(cls));
            g_sendMethod = env->GetStaticMethodID(g_linkClass, "send", "([B)V");
        }
        g_incoming.clear();
    }
    g_isHost = isHost;
    g_connected = true;
}

JNIEXPORT void JNICALL Java_org_libsdl_app_UsbLink_nativeOnBytes(JNIEnv* env, jclass, jbyteArray data, jint length) {
    std::lock_guard<std::mutex> lock(g_mutex);
    const size_t oldSize = g_incoming.size();
    g_incoming.resize(oldSize + static_cast<size_t>(length));
    env->GetByteArrayRegion(data, 0, length, reinterpret_cast<jbyte*>(g_incoming.data() + oldSize));
}

JNIEXPORT void JNICALL Java_org_libsdl_app_UsbLink_nativeOnDisconnected(JNIEnv*, jclass) {
    g_connected = false;
}

JNIEXPORT void JNICALL Java_org_libsdl_app_UsbLink_nativeOnStatus(JNIEnv* env, jclass, jstring status) {
    const char* chars = env->GetStringUTFChars(status, nullptr);
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_status = chars ? chars : "";
    }
    env->ReleaseStringUTFChars(status, chars);
}

} // extern "C"
#endif
