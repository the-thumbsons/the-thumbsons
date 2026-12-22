#include "android_info.h"
#include "../host_paths.h"
#include "../language.h"
#include <string>

using namespace FakeJni;

std::shared_ptr<BGAndroidInfo> BGAndroidInfo::create(int widthPx, int heightPx, float dens) {
    auto i = std::make_shared<BGAndroidInfo>();
    std::string apk = HostPaths::apkPath();
    auto slash = apk.find_last_of('/');
    i->appPath = std::make_shared<JString>(apk);
    i->appBundle = std::make_shared<JString>(apk.substr(slash + 1));
    i->appVersion = std::make_shared<JString>("4.69.5");
    i->clientVersion = std::make_shared<JString>("4.69.5");
    i->deviceName = std::make_shared<JString>("Thumbsons Mac");
    i->manufacturerName = std::make_shared<JString>("Apple");
    i->language = std::make_shared<JString>(Language::current().language);
    i->locale = std::make_shared<JString>(Language::current().locale);
    i->writablePath = std::make_shared<JString>(HostPaths::dataDir() + "files");
    i->deviceVersion = std::make_shared<JString>("14");
    i->width = widthPx;
    i->height = heightPx;
    i->density = dens;
    i->densityDPI = 160.0f * dens;
    i->dpiFromCategory = (int)(160.0f * dens);
    i->xdpi = i->ydpi = (int)(160.0f * dens);
    i->scaledDensity = (int)dens;
    i->model = 2;  // tablet-class device
    return i;
}

BEGIN_NATIVE_DESCRIPTOR(BGAndroidInfo)
    {Field<&BGAndroidInfo::appBundle>{}, "appBundle"},
    {Field<&BGAndroidInfo::appPath>{}, "appPath"},
    {Field<&BGAndroidInfo::appVersion>{}, "appVersion"},
    {Field<&BGAndroidInfo::clientVersion>{}, "clientVersion"},
    {Field<&BGAndroidInfo::deviceName>{}, "deviceName"},
    {Field<&BGAndroidInfo::language>{}, "language"},
    {Field<&BGAndroidInfo::locale>{}, "locale"},
    {Field<&BGAndroidInfo::manufacturerName>{}, "manufacturerName"},
    {Field<&BGAndroidInfo::writablePath>{}, "writablePath"},
    {Field<&BGAndroidInfo::deviceVersion>{}, "deviceVersion"},
    {Field<&BGAndroidInfo::density>{}, "density"},
    {Field<&BGAndroidInfo::densityDPI>{}, "densityDPI"},
    {Field<&BGAndroidInfo::screenScale>{}, "screenScale"},
    {Field<&BGAndroidInfo::dpiFromCategory>{}, "dpiFromCategory"},
    {Field<&BGAndroidInfo::height>{}, "height"},
    {Field<&BGAndroidInfo::model>{}, "model"},
    {Field<&BGAndroidInfo::orientation>{}, "orientation"},
    {Field<&BGAndroidInfo::scaledDensity>{}, "scaledDensity"},
    {Field<&BGAndroidInfo::screenOverride>{}, "screenOverride"},
    {Field<&BGAndroidInfo::width>{}, "width"},
    {Field<&BGAndroidInfo::xdpi>{}, "xdpi"},
    {Field<&BGAndroidInfo::ydpi>{}, "ydpi"},
    {Field<&BGAndroidInfo::sdk_int>{}, "sdk_int"},
    {Field<&BGAndroidInfo::mbExternalStorageUnusable>{}, "mbExternalStorageUnusable"},
END_NATIVE_DESCRIPTOR
