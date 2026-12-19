#pragma once
#include <fake-jni/fake-jni.h>

// com.bight.android.app.BGAndroidInfo: the device description passed to BGCoreJNIBridge.init().
// The engine reads these fields over JNI.
class BGAndroidInfo : public FakeJni::JObject {
public:
    DEFINE_CLASS_NAME("com/bight/android/app/BGAndroidInfo")

    std::shared_ptr<FakeJni::JString> appBundle, appPath, appVersion, clientVersion, deviceName, language, locale,
        manufacturerName, writablePath, deviceVersion;
    FakeJni::JFloat density = 2.0f, densityDPI = 320.0f, screenScale = 1.0f;
    FakeJni::JInt dpiFromCategory = 320, height = 0, model = 0, orientation = 2, scaledDensity = 2, screenOverride = -1,
        width = 0, xdpi = 320, ydpi = 320, sdk_int = 34;
    FakeJni::JBoolean mbExternalStorageUnusable = false;

    static std::shared_ptr<BGAndroidInfo> create(int widthPx, int heightPx, float density);
};
