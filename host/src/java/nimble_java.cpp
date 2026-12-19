// EA Nimble's Java layer in C++. Mirrors the behaviour of the com.ea.nimble Java classes shipped in the
// game's APK (component manager, BaseNativeCallback, SynergyEnvironment start-up sequence, ...), written
// from their documented interfaces so the engine's native half of Nimble sees what it expects.
#include "nimble_java.h"
#include "game_java.h"
#include "java_std.h"
#include "prefs.h"
#include "../bionic_extras.h"
#include "../host_paths.h"
#include <fake-jni/fake-jni.h>
#include <jnivm.h>
#include <FileUtil.h>
#include <log.h>
#include <nlohmann/json.hpp>
#include <curl/curl.h>
#include <arpa/inet.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>
#include <vector>

using namespace FakeJni;
using JavaStd::JObj;
using JavaStd::JStr;
using JavaStd::str;
using json = nlohmann::json;

namespace nimble {

// =============================================================================================================
// Shared state and helpers
const char* TAG = "Nimble";
Baron::Jvm* g_vm = nullptr;
std::function<void*(const char*)> g_resolve;
std::mutex g_configMutex;
std::string g_serverBase = "http://127.0.0.1:4242";
int g_logThreshold = 300;  // Log.LEVEL_INFO

const char* PACKAGE = "com.ea.game.simpsons4_row";
const char* APP_VERSION = "4.69.5";
const char* NIMBLE_VERSION = "1.57.0.16";

// The Android device the game believes it runs on (kept consistent with BGAndroidInfo / Build.*).
const char* DEVICE_MANUFACTURER = "Google";
const char* DEVICE_MODEL = "Pixel Tablet";
const char* DEVICE_BRAND = "google";
const char* DEVICE_CODENAME = "tangorpro";
const char* DEVICE_FINGERPRINT = "google/tangorpro/tangorpro:14/UQ1A.240105.002/11129216:user/release-keys";
const char* OS_VERSION = "14";

std::string serverBase() {
    std::lock_guard<std::mutex> l(g_configMutex);
    return g_serverBase;
}

void* resolveSymbol(const char* name) {
    return g_resolve ? g_resolve(name) : nullptr;
}

std::string lower(std::string s) {
    for(auto& c : s)
        c = (char)tolower((unsigned char)c);
    return s;
}

std::string randomHex(int bytes) {
    std::vector<unsigned char> b((size_t)bytes);
    arc4random_buf(b.data(), b.size());
    static const char* hex = "0123456789abcdef";
    std::string r;
    for(unsigned char c : b) {
        r += hex[c >> 4];
        r += hex[c & 15];
    }
    return r;
}

long long nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

std::string urlEncode(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string r;
    for(unsigned char c : s) {
        if(isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            r += (char)c;
        } else {
            r += '%';
            r += hex[c >> 4];
            r += hex[c & 15];
        }
    }
    return r;
}

// String.format-style rendering of a Nimble log message ("%s", "%d", ... take the next argument).
std::string formatJava(const std::string& fmt, const std::shared_ptr<JArray<JObject>>& args) {
    if(!args || args->getSize() == 0)
        return fmt;  // LogImpl.writeWithTitle only calls String.format when there are arguments
    std::string out;
    size_t next = 0;
    size_t count = args ? (size_t)args->getSize() : 0;
    for(size_t i = 0; i < fmt.size(); i++) {
        char c = fmt[i];
        if(c != '%' || i + 1 >= fmt.size()) {
            out += c;
            continue;
        }
        size_t j = i + 1;
        if(fmt[j] == '%') {
            out += '%';
            i = j;
            continue;
        }
        if(fmt[j] == 'n') {
            out += '\n';
            i = j;
            continue;
        }
        while(j < fmt.size() && strchr("0123456789.-+# $", fmt[j]))
            j++;
        if(j >= fmt.size()) {
            out += fmt.substr(i);
            break;
        }
        if(next < count)
            out += JavaStd::toString((*args)[(JInt)next++]);
        else
            out += "<missing>";
        i = j;
    }
    return out;
}

// ---- JSON <-> Java objects ------------------------------------------------------------------------------
JObj jsonToJava(const json& j) {
    switch(j.type()) {
    case json::value_t::object: {
        auto m = std::make_shared<JavaHashMap>();
        for(auto it = j.begin(); it != j.end(); ++it)
            m->put(str(it.key()), jsonToJava(it.value()));
        return m;
    }
    case json::value_t::array: {
        auto a = std::make_shared<JavaArrayList>();
        for(auto& e : j)
            a->items.push_back(jsonToJava(e));
        return a;
    }
    case json::value_t::string:
        return str(j.get<std::string>());
    case json::value_t::boolean:
        return std::make_shared<JavaBoolean>(j.get<bool>() ? JNI_TRUE : JNI_FALSE);
    case json::value_t::number_integer:
    case json::value_t::number_unsigned: {
        long long v = j.get<long long>();
        if(v >= INT32_MIN && v <= INT32_MAX)
            return std::make_shared<JavaInteger>((JInt)v);
        return std::make_shared<JavaLong>((JLong)v);
    }
    case json::value_t::number_float:
        return std::make_shared<JavaDouble>(j.get<double>());
    default:
        return nullptr;
    }
}

json javaToJson(const JObj& o) {
    if(!o)
        return nullptr;
    if(auto s = std::dynamic_pointer_cast<JString>(o))
        return s->asStdString();
    if(auto b = std::dynamic_pointer_cast<JavaBoolean>(o))
        return (bool)b->v;
    if(auto i = std::dynamic_pointer_cast<JavaInteger>(o))
        return i->v;
    if(auto l = std::dynamic_pointer_cast<JavaLong>(o))
        return l->v;
    if(auto n = std::dynamic_pointer_cast<JavaNumber>(o))
        return n->value();
    if(auto m = std::dynamic_pointer_cast<JavaMap>(o)) {
        json r = json::object();
        for(auto& e : m->entries)
            r[JavaStd::toString(e.first)] = javaToJson(e.second);
        return r;
    }
    if(auto c = std::dynamic_pointer_cast<JavaCollection>(o)) {
        json r = json::array();
        for(auto& e : c->items)
            r.push_back(javaToJson(e));
        return r;
    }
    if(auto a = std::dynamic_pointer_cast<JArray<JObject>>(o)) {
        json r = json::array();
        for(JInt i = 0; i < a->getSize(); i++)
            r.push_back(javaToJson((*a)[i]));
        return r;
    }
    return JavaStd::toString(o);
}

// Typed form for persistence files, so values come back as the same Java types.
json toTagged(const JObj& o) {
    if(!o)
        return json{{"n", nullptr}};
    if(auto s = std::dynamic_pointer_cast<JString>(o))
        return json{{"s", s->asStdString()}};
    if(auto b = std::dynamic_pointer_cast<JavaBoolean>(o))
        return json{{"b", (bool)b->v}};
    if(auto i = std::dynamic_pointer_cast<JavaInteger>(o))
        return json{{"i", i->v}};
    if(auto l = std::dynamic_pointer_cast<JavaLong>(o))
        return json{{"l", l->v}};
    if(auto f = std::dynamic_pointer_cast<JavaFloat>(o))
        return json{{"f", f->v}};
    if(auto n = std::dynamic_pointer_cast<JavaNumber>(o))
        return json{{"d", n->value()}};
    if(auto d = std::dynamic_pointer_cast<JavaDate>(o))
        return json{{"t", d->ms}};
    if(auto m = std::dynamic_pointer_cast<JavaMap>(o)) {
        json r = json::array();
        for(auto& e : m->entries)
            r.push_back(json::array({toTagged(e.first), toTagged(e.second)}));
        return json{{"m", r}};
    }
    if(auto c = std::dynamic_pointer_cast<JavaCollection>(o)) {
        json r = json::array();
        for(auto& e : c->items)
            r.push_back(toTagged(e));
        return json{{"a", r}};
    }
    if(auto y = std::dynamic_pointer_cast<JByteArray>(o)) {
        std::string hex;
        static const char* h = "0123456789abcdef";
        auto p = (const unsigned char*)y->getArray();
        for(JInt i = 0; i < y->getSize(); i++) {
            hex += h[p[i] >> 4];
            hex += h[p[i] & 15];
        }
        return json{{"y", hex}};
    }
    return json{{"s", JavaStd::toString(o)}};
}

JObj fromTagged(const json& j) {
    if(!j.is_object() || j.empty())
        return nullptr;
    auto it = j.begin();
    const std::string& t = it.key();
    const json& v = it.value();
    if(t == "s")
        return str(v.get<std::string>());
    if(t == "b")
        return std::make_shared<JavaBoolean>(v.get<bool>() ? JNI_TRUE : JNI_FALSE);
    if(t == "i")
        return std::make_shared<JavaInteger>(v.get<JInt>());
    if(t == "l")
        return std::make_shared<JavaLong>(v.get<JLong>());
    if(t == "f")
        return std::make_shared<JavaFloat>(v.get<JFloat>());
    if(t == "d")
        return std::make_shared<JavaDouble>(v.get<JDouble>());
    if(t == "t")
        return std::make_shared<JavaDate>(v.get<JLong>());
    if(t == "m") {
        auto m = std::make_shared<JavaHashMap>();
        for(auto& e : v)
            if(e.is_array() && e.size() == 2)
                m->put(fromTagged(e[0]), fromTagged(e[1]));
        return m;
    }
    if(t == "a") {
        auto a = std::make_shared<JavaArrayList>();
        for(auto& e : v)
            a->items.push_back(fromTagged(e));
        return a;
    }
    if(t == "y") {
        std::string hex = v.get<std::string>();
        auto a = std::make_shared<JByteArray>((JInt)(hex.size() / 2));
        auto p = (unsigned char*)a->getArray();
        for(size_t i = 0; i + 1 < hex.size(); i += 2)
            p[i / 2] = (unsigned char)std::stoi(hex.substr(i, 2), nullptr, 16);
        return a;
    }
    return nullptr;
}

// =============================================================================================================
// The worker thread: Utility.runOnWorkerThread / AsyncTask.SERIAL_EXECUTOR. Native callbacks and broadcasts
// are delivered here, one at a time, like on Android.
class Worker {
public:
    void post(std::function<void()> f) {
        {
            std::lock_guard<std::mutex> l(m_);
            q_.push_back(std::move(f));
            if(!started_) {
                started_ = true;
                std::thread([this] { run(); }).detach();
            }
        }
        cv_.notify_one();
    }
    static bool onWorker() { return t_isWorker; }

private:
    void run() {
        pthread_setname_np("NimbleWorker");
        t_isWorker = true;
        FakeJni::JniEnvContext ctx(*g_vm);
        for(;;) {
            std::function<void()> f;
            {
                std::unique_lock<std::mutex> l(m_);
                cv_.wait(l, [&] { return !q_.empty(); });
                f = std::move(q_.front());
                q_.pop_front();
            }
            FakeJni::LocalFrame frame(*g_vm);
            f();
        }
    }
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> q_;
    bool started_ = false;
    static thread_local bool t_isWorker;
};
thread_local bool Worker::t_isWorker = false;
Worker g_worker;

// BaseNativeCallback.nativeCallback(int id, Object... args), on the worker thread.
using FnNativeCallback = void (*)(JNIEnv*, jclass, jint, jobjectArray);
FnNativeCallback nativeCallbackFn() {
    static FnNativeCallback fn = (FnNativeCallback)resolveSymbol("Java_com_ea_nimble_bridge_BaseNativeCallback_nativeCallback");
    return fn;
}

void callNativeNow(int id, const std::vector<JObj>& args) {
    auto fn = nativeCallbackFn();
    if(!fn) {
        Log::error(TAG, "BaseNativeCallback.nativeCallback is missing from the game library");
        return;
    }
    auto& env = FakeJni::JniEnvContext().getJniEnv();
    auto arr = std::make_shared<JArray<JObject>>((JInt)args.size());
    for(size_t i = 0; i < args.size(); i++)
        (*arr)[(JInt)i] = args[i];
    JNIEnv* jenv = (JNIEnv*)&env;
    jclass cls = jenv->FindClass("com/ea/nimble/bridge/BaseNativeCallback");
    fn(jenv, cls, id, (jobjectArray)env.createLocalReference(arr));
}

void sendNativeCallback(int id, std::vector<JObj> args) {
    if(Worker::onWorker()) {
        callNativeNow(id, args);
        return;
    }
    g_worker.post([id, args = std::move(args)] { callNativeNow(id, args); });
}

// =============================================================================================================
// Enums
#define NIMBLE_ENUM(Cls, jname)                                                                                \
    class Cls : public JavaEnum {                                                                              \
    public:                                                                                                    \
        DEFINE_CLASS_NAME(jname, JavaEnum)                                                                     \
        using JavaEnum::JavaEnum;
#define NIMBLE_ENUM_END };

NIMBLE_ENUM(HttpMethod, "com/ea/nimble/IHttpRequest$Method")
static std::shared_ptr<HttpMethod> GET, HEAD, POST, PUT, DELETE;
NIMBLE_ENUM_END
std::shared_ptr<HttpMethod> HttpMethod::GET = std::make_shared<HttpMethod>("GET", 0);
std::shared_ptr<HttpMethod> HttpMethod::HEAD = std::make_shared<HttpMethod>("HEAD", 1);
std::shared_ptr<HttpMethod> HttpMethod::POST = std::make_shared<HttpMethod>("POST", 2);
std::shared_ptr<HttpMethod> HttpMethod::PUT = std::make_shared<HttpMethod>("PUT", 3);
std::shared_ptr<HttpMethod> HttpMethod::DELETE = std::make_shared<HttpMethod>("DELETE", 4);

NIMBLE_ENUM(NetworkStatus, "com/ea/nimble/Network$Status")
static std::shared_ptr<NetworkStatus> UNKNOWN, NONE, DEAD, OK;
NIMBLE_ENUM_END
std::shared_ptr<NetworkStatus> NetworkStatus::UNKNOWN = std::make_shared<NetworkStatus>("UNKNOWN", 0);
std::shared_ptr<NetworkStatus> NetworkStatus::NONE = std::make_shared<NetworkStatus>("NONE", 1);
std::shared_ptr<NetworkStatus> NetworkStatus::DEAD = std::make_shared<NetworkStatus>("DEAD", 2);
std::shared_ptr<NetworkStatus> NetworkStatus::OK = std::make_shared<NetworkStatus>("OK", 3);

NIMBLE_ENUM(PersistenceStorage, "com/ea/nimble/Persistence$Storage")
static std::shared_ptr<PersistenceStorage> DOCUMENT, CACHE, TEMP;
NIMBLE_ENUM_END
std::shared_ptr<PersistenceStorage> PersistenceStorage::DOCUMENT = std::make_shared<PersistenceStorage>("DOCUMENT", 0);
std::shared_ptr<PersistenceStorage> PersistenceStorage::CACHE = std::make_shared<PersistenceStorage>("CACHE", 1);
std::shared_ptr<PersistenceStorage> PersistenceStorage::TEMP = std::make_shared<PersistenceStorage>("TEMP", 2);

NIMBLE_ENUM(MergePolicy, "com/ea/nimble/PersistenceService$PersistenceMergePolicy")
static std::shared_ptr<MergePolicy> OVERWRITE, SOURCE_FIRST, TARGET_FIRST;
NIMBLE_ENUM_END
std::shared_ptr<MergePolicy> MergePolicy::OVERWRITE = std::make_shared<MergePolicy>("OVERWRITE", 0);
std::shared_ptr<MergePolicy> MergePolicy::SOURCE_FIRST = std::make_shared<MergePolicy>("SOURCE_FIRST", 1);
std::shared_ptr<MergePolicy> MergePolicy::TARGET_FIRST = std::make_shared<MergePolicy>("TARGET_FIRST", 2);

NIMBLE_ENUM(NimbleConfiguration, "com/ea/nimble/NimbleConfiguration")
static std::shared_ptr<NimbleConfiguration> UNKNOWN, INTEGRATION, STAGE, LIVE, CUSTOMIZED, MANUAL;
static std::shared_ptr<NimbleConfiguration> fromName(JStr name) {
    std::string n = lower(str(name));
    for(auto& c : {UNKNOWN, INTEGRATION, STAGE, LIVE, CUSTOMIZED, MANUAL})
        if(lower(c->enumName) == n)
            return c;
    return UNKNOWN;
}
std::shared_ptr<FakeJni::JString> configToString() { return str(lower(enumName)); }
NIMBLE_ENUM_END
std::shared_ptr<NimbleConfiguration> NimbleConfiguration::UNKNOWN = std::make_shared<NimbleConfiguration>("UNKNOWN", 0);
std::shared_ptr<NimbleConfiguration> NimbleConfiguration::INTEGRATION = std::make_shared<NimbleConfiguration>("INTEGRATION", 1);
std::shared_ptr<NimbleConfiguration> NimbleConfiguration::STAGE = std::make_shared<NimbleConfiguration>("STAGE", 2);
std::shared_ptr<NimbleConfiguration> NimbleConfiguration::LIVE = std::make_shared<NimbleConfiguration>("LIVE", 3);
std::shared_ptr<NimbleConfiguration> NimbleConfiguration::CUSTOMIZED = std::make_shared<NimbleConfiguration>("CUSTOMIZED", 4);
std::shared_ptr<NimbleConfiguration> NimbleConfiguration::MANUAL = std::make_shared<NimbleConfiguration>("MANUAL", 5);

// com.ea.nimble.Error$Code
class ErrorCode : public JavaEnum {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/Error$Code", JavaEnum)
    int value = 0;
    ErrorCode(const char* n, int o, int v) : JavaEnum(n, o), value(v) {}
    JInt intValue() { return value; }
    static std::shared_ptr<ErrorCode> UNKNOWN, SYSTEM_UNEXPECTED, NOT_READY, UNSUPPORTED, NOT_AVAILABLE, NOT_IMPLEMENTED,
        MISSING_CALLBACK, INVALID_ARGUMENT, NETWORK_UNSUPPORTED_CONNECTION_TYPE, NETWORK_NO_CONNECTION, NETWORK_UNREACHABLE,
        NETWORK_OVERSIZE_DATA, NETWORK_OPERATION_CANCELLED, NETWORK_INVALID_SERVER_RESPONSE, NETWORK_TIMEOUT,
        NETWORK_CONNECTION_ERROR, SYNERGY_SERVER_FULL, SYNERGY_GET_DIRECTION_TIMEOUT, SYNERGY_GET_EA_DEVICE_ID_FAILURE,
        SYNERGY_VALIDATE_EA_DEVICE_ID_FAILURE, SYNERGY_GET_ANONYMOUS_ID_FAILURE, SYNERGY_ENVIRONMENT_UPDATE_FAILURE,
        SYNERGY_PURCHASE_VERIFICATION_FAILURE, SYNERGY_GET_NONCE_FAILURE, SYNERGY_GET_AGE_COMPLIANCE_FAILURE;
};
#define NIMBLE_CODE(n, o, v) std::shared_ptr<ErrorCode> ErrorCode::n = std::make_shared<ErrorCode>(#n, o, v);
NIMBLE_CODE(UNKNOWN, 0, 0)
NIMBLE_CODE(SYSTEM_UNEXPECTED, 1, 100)
NIMBLE_CODE(NOT_READY, 2, 101)
NIMBLE_CODE(UNSUPPORTED, 3, 102)
NIMBLE_CODE(NOT_AVAILABLE, 4, 103)
NIMBLE_CODE(NOT_IMPLEMENTED, 5, 104)
NIMBLE_CODE(INVALID_ARGUMENT, 6, 301)
NIMBLE_CODE(MISSING_CALLBACK, 7, 300)
NIMBLE_CODE(NETWORK_UNSUPPORTED_CONNECTION_TYPE, 8, 1001)
NIMBLE_CODE(NETWORK_NO_CONNECTION, 9, 1002)
NIMBLE_CODE(NETWORK_UNREACHABLE, 10, 1003)
NIMBLE_CODE(NETWORK_OVERSIZE_DATA, 11, 1004)
NIMBLE_CODE(NETWORK_OPERATION_CANCELLED, 12, 1005)
NIMBLE_CODE(NETWORK_INVALID_SERVER_RESPONSE, 13, 1006)
NIMBLE_CODE(NETWORK_TIMEOUT, 14, 1007)
NIMBLE_CODE(NETWORK_CONNECTION_ERROR, 15, 1010)
NIMBLE_CODE(SYNERGY_SERVER_FULL, 16, 2001)
NIMBLE_CODE(SYNERGY_GET_DIRECTION_TIMEOUT, 17, 2002)
NIMBLE_CODE(SYNERGY_GET_EA_DEVICE_ID_FAILURE, 18, 2003)
NIMBLE_CODE(SYNERGY_VALIDATE_EA_DEVICE_ID_FAILURE, 19, 2004)
NIMBLE_CODE(SYNERGY_GET_ANONYMOUS_ID_FAILURE, 20, 2005)
NIMBLE_CODE(SYNERGY_ENVIRONMENT_UPDATE_FAILURE, 21, 2006)
NIMBLE_CODE(SYNERGY_PURCHASE_VERIFICATION_FAILURE, 22, 2007)
NIMBLE_CODE(SYNERGY_GET_NONCE_FAILURE, 23, 2008)
NIMBLE_CODE(SYNERGY_GET_AGE_COMPLIANCE_FAILURE, 24, 2009)
#undef NIMBLE_CODE

// =============================================================================================================
// Errors: com.ea.nimble.Error extends java.lang.Exception
class NimbleError : public JavaException {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/Error", JavaException)
    static JStr ERROR_DOMAIN;
    std::string domain = "NimbleError";
    int code = 0;
    std::shared_ptr<JavaThrowable> cause;
    NimbleError() = default;
    NimbleError(std::string d, int c, std::string m) : JavaException(std::move(m)), domain(std::move(d)), code(c) {}
    NimbleError(JStr d, JInt c, JStr m) : NimbleError(str(d), c, str(m)) {}
    NimbleError(JStr d, JInt c, JStr m, std::shared_ptr<JavaThrowable> t) : NimbleError(str(d), c, str(m)) { cause = t; }
    NimbleError(std::shared_ptr<ErrorCode> c, JStr m) : NimbleError("NimbleError", c ? c->value : 0, str(m)) {}
    NimbleError(std::shared_ptr<ErrorCode> c, JStr m, std::shared_ptr<JavaThrowable> t)
        : NimbleError("NimbleError", c ? c->value : 0, str(m)) {
        cause = t;
    }
    JStr getDomain() { return str(domain); }
    JInt getCode() { return code; }
    JBoolean isError(std::shared_ptr<ErrorCode> c) { return c && domain == "NimbleError" && c->value == code; }
    std::shared_ptr<JavaThrowable> getCause() { return cause; }
    JStr errorToString() { return str("Error Domain:" + domain + " Code:" + std::to_string(code) + " Message:" + message); }
};
JStr NimbleError::ERROR_DOMAIN = std::make_shared<JString>("NimbleError");

std::shared_ptr<NimbleError> makeError(const std::shared_ptr<ErrorCode>& c, const std::string& msg) {
    return std::make_shared<NimbleError>("NimbleError", c->value, msg);
}

class SynergyServerError : public NimbleError {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/SynergyServerError", NimbleError)
    static JStr ERROR_DOMAIN;
    SynergyServerError() : NimbleError("SynergyServerError", 0, "") {}
    SynergyServerError(JInt c, JStr m) : NimbleError("SynergyServerError", c, str(m)) {}
    SynergyServerError(JInt c, JStr m, std::shared_ptr<JavaThrowable> t) : NimbleError("SynergyServerError", c, str(m)) { cause = t; }
    JBoolean isServerError(JInt c) { return code == c; }
};

class HttpError : public NimbleError {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/HttpError", NimbleError)
    static JStr ERROR_DOMAIN;
    HttpError(JInt c, JStr m) : NimbleError("HttpError", c, str(m)) {}
    HttpError(JInt c, JStr m, std::shared_ptr<JavaThrowable> t) : NimbleError("HttpError", c, str(m)) { cause = t; }
};

class SynergyIdManagerError : public NimbleError {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/SynergyIdManagerError", NimbleError)
    static JStr ERROR_DOMAIN;
    SynergyIdManagerError(int c, std::string m) : NimbleError("NimbleSynergyIdManager", c, std::move(m)) {}
};

JStr SynergyServerError::ERROR_DOMAIN = std::make_shared<JString>("SynergyServerError");
JStr HttpError::ERROR_DOMAIN = std::make_shared<JString>("HttpError");
JStr SynergyIdManagerError::ERROR_DOMAIN = std::make_shared<JString>("NimbleSynergyIdManager");

// =============================================================================================================
// Callbacks. Only BaseNativeCallback ever implements these (the engine can't implement Java interfaces), so the
// C++ classes form one chain and BaseNativeCallback is castable to every callback type it implements in Java.
class NetworkConnectionHandle;
class SynergyNetworkConnectionHandle;
class SynergyRequest;

class BroadcastReceiver : public JObject {
public:
    DEFINE_CLASS_NAME("android/content/BroadcastReceiver")
    virtual void onBroadcast(const std::string& action, std::shared_ptr<JavaHashMap> extras) {}
};
class NetworkConnectionCallback : public BroadcastReceiver {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/NetworkConnectionCallback")
    virtual void onNetworkCallback(std::shared_ptr<NetworkConnectionHandle> h) {}
};
class SynergyNetworkConnectionCallback : public NetworkConnectionCallback {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/SynergyNetworkConnectionCallback")
    virtual void onSynergyCallback(std::shared_ptr<SynergyNetworkConnectionHandle> h) {}
};
class SynergyRequestPreparingCallback : public SynergyNetworkConnectionCallback {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/SynergyRequest$SynergyRequestPreparingCallback")
    virtual void onPrepareRequest(std::shared_ptr<SynergyRequest> r) {}
};
class SafetyNetAttestationCallback : public SynergyRequestPreparingCallback {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/IApplicationEnvironment$SafetyNetAttestationCallback")
    virtual void onAttestation(const std::string& result, std::shared_ptr<NimbleError> e) {}
};

class BaseNativeCallback : public SafetyNetAttestationCallback {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/bridge/BaseNativeCallback", BroadcastReceiver, NetworkConnectionCallback,
                      SynergyNetworkConnectionCallback, SynergyRequestPreparingCallback, SafetyNetAttestationCallback)
    JInt id = 0;
    explicit BaseNativeCallback(JInt i) : id(i) {}
    void onBroadcast(const std::string& action, std::shared_ptr<JavaHashMap> extras) override {
        sendNativeCallback(id, {str(action), extras});
    }
    void onNetworkCallback(std::shared_ptr<NetworkConnectionHandle> h) override;
    void onSynergyCallback(std::shared_ptr<SynergyNetworkConnectionHandle> h) override;
    void onPrepareRequest(std::shared_ptr<SynergyRequest> r) override;
    void onAttestation(const std::string& result, std::shared_ptr<NimbleError> e) override {
        sendNativeCallback(id, {result.empty() ? nullptr : str(result), e});
    }
};

// Callbacks our own Java-side code uses internally (anonymous classes in the Java originals).
class LambdaNetworkCallback : public NetworkConnectionCallback {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/SynergyNetworkConnection$1", NetworkConnectionCallback)
    std::function<void(std::shared_ptr<NetworkConnectionHandle>)> fn;
    void onNetworkCallback(std::shared_ptr<NetworkConnectionHandle> h) override {
        if(fn)
            fn(h);
    }
};

class LogCallback : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/ILog$LogCallback")
    virtual void onLog(int level, const std::string& title, const std::string& message) {}
};
class LogNativeCallback : public LogCallback {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/bridge/LogNativeCallback", LogCallback)
    JInt id = 0;
    explicit LogNativeCallback(JInt i) : id(i) {}
    void onLog(int level, const std::string& title, const std::string& message) override {
        sendNativeCallback(id, {std::make_shared<JavaInteger>(level), str(title), str(message)});
    }
};

// =============================================================================================================
// Local broadcasts (LocalBroadcastManager): delivered asynchronously, in order, on the worker thread.
std::mutex g_busMutex;
std::vector<std::pair<std::string, std::shared_ptr<BroadcastReceiver>>> g_receivers;

void registerReceiver(const std::string& action, const std::shared_ptr<BroadcastReceiver>& r) {
    if(!r || action.empty())
        return;
    std::lock_guard<std::mutex> l(g_busMutex);
    g_receivers.emplace_back(action, r);
}
void unregisterReceiver(const std::shared_ptr<BroadcastReceiver>& r) {
    std::lock_guard<std::mutex> l(g_busMutex);
    g_receivers.erase(std::remove_if(g_receivers.begin(), g_receivers.end(), [&](auto& e) { return e.second == r; }),
                      g_receivers.end());
}
void sendBroadcastValues(const std::string& action, std::vector<std::pair<std::string, JObj>> extras) {
    Log::debug(TAG, "broadcast %s", action.c_str());
    g_worker.post([action, extras = std::move(extras)] {
        std::vector<std::shared_ptr<BroadcastReceiver>> targets;
        {
            std::lock_guard<std::mutex> l(g_busMutex);
            for(auto& e : g_receivers)
                if(e.first == action)
                    targets.push_back(e.second);
        }
        for(auto& t : targets) {
            auto map = std::make_shared<JavaHashMap>();
            for(auto& e : extras)
                map->put(str(e.first), e.second);
            t->onBroadcast(action, map);
        }
    });
}
void sendBroadcast(const std::string& action, const std::vector<std::pair<std::string, std::string>>& extras = {}) {
    std::vector<std::pair<std::string, JObj>> v;
    for(auto& e : extras)
        v.emplace_back(e.first, str(e.second));
    sendBroadcastValues(action, std::move(v));
}

// =============================================================================================================
// Components and the component manager (com.ea.nimble.Component / ComponentManager / BaseCore)
class NimbleComponent : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/Component")
    virtual std::string componentId() { return ""; }
    JStr getComponentId() { return str(componentId()); }
    virtual void setup() {}
    virtual void restore() {}
    virtual void resume() {}
    virtual void suspend() {}
    virtual void cleanup() {}
    virtual void teardown() {}
};

enum class Stage { CREATE, SETUP, READY, SUSPEND };

class ComponentManager {
public:
    void registerComponent(const std::shared_ptr<NimbleComponent>& c, const std::string& id) {
        if(!c || id.empty())
            return;
        std::shared_ptr<NimbleComponent> old;
        Stage stage;
        {
            std::lock_guard<std::recursive_mutex> l(m_);
            for(auto& e : list_) {
                if(e.first == id) {
                    old = e.second;
                    e.second = c;
                }
            }
            if(!old)
                list_.emplace_back(id, c);
            stage = stage_;
        }
        Log::debug(TAG, "component %s registered", id.c_str());
        if(stage < Stage::SETUP)
            return;
        if(old) {
            if(stage >= Stage::SUSPEND)
                old->resume();
            old->cleanup();
            old->teardown();
        }
        c->setup();
        if(stage >= Stage::READY) {
            c->restore();
            if(stage >= Stage::SUSPEND)
                c->suspend();
        }
    }
    std::shared_ptr<NimbleComponent> get(const std::string& id) {
        std::lock_guard<std::recursive_mutex> l(m_);
        for(auto& e : list_)
            if(e.first == id)
                return e.second;
        return nullptr;
    }
    std::vector<std::shared_ptr<NimbleComponent>> withPrefix(const std::string& p) {
        std::lock_guard<std::recursive_mutex> l(m_);
        std::vector<std::shared_ptr<NimbleComponent>> r;
        for(auto& e : list_)
            if(e.first.rfind(p, 0) == 0)
                r.push_back(e.second);
        return r;
    }
    Stage stage() {
        std::lock_guard<std::recursive_mutex> l(m_);
        return stage_;
    }
    void setupAll() { forEach(Stage::SETUP, false, [](auto& c) { c->setup(); }); }
    void restoreAll() { forEach(Stage::READY, false, [](auto& c) { c->restore(); }); }
    void resumeAll() { forEach(Stage::READY, false, [](auto& c) { c->resume(); }); }
    void suspendAll() { forEach(Stage::SUSPEND, true, [](auto& c) { c->suspend(); }); }
    void cleanupAll() { forEach(Stage::CREATE, true, [](auto& c) { c->cleanup(); }); }

private:
    void forEach(Stage s, bool reverse, const std::function<void(std::shared_ptr<NimbleComponent>&)>& f) {
        std::vector<std::shared_ptr<NimbleComponent>> snapshot;
        {
            std::lock_guard<std::recursive_mutex> l(m_);
            stage_ = s;
            for(auto& e : list_)
                snapshot.push_back(e.second);
        }
        if(reverse)
            std::reverse(snapshot.begin(), snapshot.end());
        for(auto& c : snapshot)
            f(c);
    }
    std::recursive_mutex m_;
    std::vector<std::pair<std::string, std::shared_ptr<NimbleComponent>>> list_;
    Stage stage_ = Stage::CREATE;
};
ComponentManager g_components;
void ensureCore();

// =============================================================================================================
// Persistence
class Persistence : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/Persistence")
    std::string identifier;
    std::shared_ptr<PersistenceStorage> storage;
    std::string path;
    std::mutex m;
    std::vector<std::pair<std::string, JObj>> content;
    bool backUp = false, encryption = false;

    void load() {
        std::ifstream f(path);
        if(!f)
            return;
        try {
            json j = json::parse(f);
            for(auto it = j.begin(); it != j.end(); ++it)
                content.emplace_back(it.key(), fromTagged(it.value()));
        } catch(std::exception& e) {
            Log::warn(TAG, "persistence %s unreadable: %s", path.c_str(), e.what());
        }
    }
    void saveLocked() {
        json j = json::object();
        for(auto& e : content)
            j[e.first] = toTagged(e.second);
        auto dir = path.substr(0, path.rfind('/'));
        FileUtil::mkdirRecursive(dir);
        std::string tmp = path + ".tmp";
        {
            std::ofstream f(tmp, std::ios::trunc);
            f << j.dump();
        }
        std::rename(tmp.c_str(), path.c_str());
    }
    JObj find(const std::string& k) {
        for(auto& e : content)
            if(e.first == k)
                return e.second;
        return nullptr;
    }
    void putLocked(const std::string& k, const JObj& v) {
        for(auto it = content.begin(); it != content.end(); ++it) {
            if(it->first == k) {
                if(v)
                    it->second = v;
                else
                    content.erase(it);
                return;
            }
        }
        if(v)
            content.emplace_back(k, v);
    }

    JObj getValue(JStr key) {
        std::lock_guard<std::mutex> l(m);
        return find(str(key));
    }
    void setValue(JStr key, JObj value) {
        std::string k = str(key);
        if(k.empty())
            return;
        std::lock_guard<std::mutex> l(m);
        putLocked(k, value);
        saveLocked();
    }
    JStr getStringValue(JStr key) {
        std::lock_guard<std::mutex> l(m);
        return std::dynamic_pointer_cast<JString>(find(str(key)));
    }
    JBoolean getBoolValue(JStr key) {
        std::lock_guard<std::mutex> l(m);
        auto b = std::dynamic_pointer_cast<JavaBoolean>(find(str(key)));
        return b ? b->v : JNI_FALSE;
    }
    JBoolean hasKey(JStr key) {
        std::lock_guard<std::mutex> l(m);
        return find(str(key)) != nullptr;
    }
    void addEntries(std::shared_ptr<JArray<JObject>> kv) {
        if(!kv)
            return;
        std::lock_guard<std::mutex> l(m);
        for(JInt i = 0; i + 1 < kv->getSize(); i += 2)
            putLocked(JavaStd::toString((*kv)[i]), (*kv)[i + 1]);
        saveLocked();
    }
    void addEntriesFromMap(std::shared_ptr<JavaMap> map) {
        if(!map)
            return;
        std::lock_guard<std::mutex> l(m);
        for(auto& e : map->entries)
            putLocked(JavaStd::toString(e.first), e.second);
        saveLocked();
    }
    void clean() {
        std::lock_guard<std::mutex> l(m);
        content.clear();
        saveLocked();
    }
    void synchronize() {
        std::lock_guard<std::mutex> l(m);
        saveLocked();
    }
    JStr getIdentifier() { return str(identifier); }
    std::shared_ptr<PersistenceStorage> getStorage() { return storage; }
    void setBackUp(JBoolean b) { backUp = b; }
    JBoolean getBackUp() { return backUp; }
    void setEncryption(JBoolean b) { encryption = b; }
    JBoolean getEncryption() { return encryption; }
};

std::string storageDir(const std::shared_ptr<PersistenceStorage>& s) {
    std::string data = HostPaths::dataDir();
    if(s == PersistenceStorage::CACHE)
        return data + "cache/nimble/";
    if(s == PersistenceStorage::TEMP)
        return data + "cache/temp/nimble/";
    return data + "files/nimble/";
}

std::string safeFileName(const std::string& id) {
    std::string r;
    for(char c : id)
        r += (isalnum((unsigned char)c) || c == '.' || c == '-' || c == '_') ? c : '_';
    return r;
}

class IPersistenceService : public NimbleComponent {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/IPersistenceService")
    std::mutex m;
    std::map<std::string, std::shared_ptr<Persistence>> cache;

    std::string componentId() override { return "com.ea.nimble.persistence"; }
    std::shared_ptr<Persistence> open(const std::string& id, std::shared_ptr<PersistenceStorage> s) {
        if(id.empty())
            return nullptr;
        if(!s)
            s = PersistenceStorage::DOCUMENT;
        std::lock_guard<std::mutex> l(m);
        std::string key = s->enumName + "/" + id;
        auto& p = cache[key];
        if(!p) {
            p = std::make_shared<Persistence>();
            p->identifier = id;
            p->storage = s;
            p->path = storageDir(s) + safeFileName(id) + ".json";
            p->load();
        }
        return p;
    }
    std::shared_ptr<Persistence> getPersistence(JStr id, std::shared_ptr<PersistenceStorage> s) { return open(str(id), s); }
    void cleanPersistenceReference(JStr id, std::shared_ptr<PersistenceStorage> s) {
        std::lock_guard<std::mutex> l(m);
        cache.erase((s ? s->enumName : "DOCUMENT") + "/" + str(id));
    }
    void removePersistence(JStr id, std::shared_ptr<PersistenceStorage> s) {
        auto p = open(str(id), s);
        if(p)
            p->clean();
        if(p)
            unlink(p->path.c_str());
        cleanPersistenceReference(id, s);
    }
    void migratePersistence(JStr from, std::shared_ptr<PersistenceStorage> s, JStr to, std::shared_ptr<MergePolicy> policy) {
        auto src = open(str(from), s), dst = open(str(to), s);
        if(!src || !dst || src == dst)
            return;
        std::vector<std::pair<std::string, JObj>> entries;
        {
            std::lock_guard<std::mutex> l(src->m);
            entries = src->content;
        }
        std::lock_guard<std::mutex> l(dst->m);
        for(auto& e : entries) {
            bool exists = dst->find(e.first) != nullptr;
            if(!exists || policy == MergePolicy::OVERWRITE || policy == MergePolicy::SOURCE_FIRST)
                dst->putLocked(e.first, e.second);
        }
        dst->saveLocked();
    }
    void wipeAllDataAndForceTerminate() { Log::warn(TAG, "wipeAllDataAndForceTerminate requested (ignored)"); }
};
class PersistenceServiceImpl : public IPersistenceService {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/PersistenceServiceImpl", IPersistenceService)
};
std::shared_ptr<PersistenceServiceImpl> g_persistence = std::make_shared<PersistenceServiceImpl>();

class PersistenceServiceStatics : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/PersistenceService")
    static std::shared_ptr<IPersistenceService> getComponent() { return g_persistence; }
    static std::shared_ptr<Persistence> getAppPersistence(std::shared_ptr<PersistenceStorage> s) {
        return g_persistence->open("[APPLICATION]", s);
    }
    static std::shared_ptr<Persistence> getPersistenceForNimbleComponent(JStr id, std::shared_ptr<PersistenceStorage> s) {
        std::string i = str(id);
        return i.empty() ? nullptr : g_persistence->open("[COMPONENT]" + i, s);
    }
    static void removePersistenceForNimbleComponent(JStr id, std::shared_ptr<PersistenceStorage> s) {
        std::string i = str(id);
        if(!i.empty())
            g_persistence->removePersistence(str("[COMPONENT]" + i), s);
    }
    static void cleanReferenceToPersistence(JStr id, std::shared_ptr<PersistenceStorage> s) {
        std::string i = str(id);
        if(!i.empty())
            g_persistence->cleanPersistenceReference(str("[COMPONENT]" + i), s);
    }
};

// =============================================================================================================
// Log
class ILog : public NimbleComponent {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/ILog")
    std::shared_ptr<LogCallback> callback;
    std::mutex m;
    std::string componentId() override { return "com.ea.nimble.NimbleLog"; }
    JInt getThresholdLevel() { return g_logThreshold; }
    void setThresholdLevel(JInt l) { g_logThreshold = l; }
    JStr getLogFilePath() { return str(HostPaths::logsDir() + "nimble.log"); }
    void setLogCallback(std::shared_ptr<LogCallback> cb) {
        std::lock_guard<std::mutex> l(m);
        callback = cb;
    }
    void write(int level, const std::string& title, const std::string& msg) {
        if(level < g_logThreshold)
            return;
        const char* t = title.empty() ? "Nimble" : title.c_str();
        if(level >= 500)
            Log::error(TAG, "[%s] %s", t, msg.c_str());
        else if(level >= 400)
            Log::warn(TAG, "[%s] %s", t, msg.c_str());
        else if(level >= 300)
            Log::info(TAG, "[%s] %s", t, msg.c_str());
        else
            Log::debug(TAG, "[%s] %s", t, msg.c_str());
        std::shared_ptr<LogCallback> cb;
        {
            std::lock_guard<std::mutex> l(m);
            cb = callback;
        }
        if(cb)
            cb->onLog(level, title, msg);
    }
    void writeWithTitle(JInt level, JStr title, JStr format, std::shared_ptr<JArray<JObject>> args) {
        if(level < g_logThreshold)
            return;
        write(level, str(title), formatJava(str(format), args));
    }
    void writeWithSource(JInt level, JObj source, JStr format, std::shared_ptr<JArray<JObject>> args) {
        if(level < g_logThreshold)
            return;
        write(level, source ? JavaStd::toString(source) : "", formatJava(str(format), args));
    }
};
class LogImpl : public ILog {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/LogImpl", ILog)
};
std::shared_ptr<LogImpl> g_log = std::make_shared<LogImpl>();

class LogStatics : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/Log")
    static std::shared_ptr<ILog> getComponent() { return g_log; }
};

// =============================================================================================================
// HTTP: com.ea.nimble.HttpRequest / HttpResponse / NetworkConnection, on libcurl, loopback only.
class IHttpRequest : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/IHttpRequest")
    std::shared_ptr<JavaURL> url;
    std::shared_ptr<HttpMethod> method = HttpMethod::GET;
    std::shared_ptr<JavaByteArrayOutputStream> data = std::make_shared<JavaByteArrayOutputStream>();
    std::shared_ptr<JavaHashMap> headers = std::make_shared<JavaHashMap>();
    JDouble timeout = 30;
    JStr targetFilePath;
    JBoolean runInBackground = JNI_FALSE;

    std::shared_ptr<JavaURL> getUrl() { return url; }
    std::shared_ptr<HttpMethod> getMethod() { return method; }
    std::shared_ptr<JByteArray> getData() {
        return data ? data->toByteArray() : std::make_shared<JByteArray>(0);
    }
    std::shared_ptr<JavaMap> getHeaders() { return headers; }
    JDouble getTimeout() { return timeout; }
    JStr getTargetFilePath() { return targetFilePath; }
    JBoolean getRunInBackground() { return runInBackground; }
};
class HttpRequest : public IHttpRequest {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/HttpRequest", IHttpRequest)
    HttpRequest() = default;
    explicit HttpRequest(std::shared_ptr<JavaURL> u) { url = u; }
};

class IHttpResponse : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/IHttpResponse")
    std::shared_ptr<JavaException> error;
    std::shared_ptr<JavaURL> url;
    JBoolean isCompleted_ = JNI_FALSE;
    JInt statusCode = 0;
    std::shared_ptr<JavaHashMap> headers = std::make_shared<JavaHashMap>();
    JLong expectedContentLength = 0;
    JLong downloadedContentLength = 0;
    JLong lastModified = -1;
    std::vector<uint8_t> body;

    std::shared_ptr<JavaInputStream> getDataStream() {
        auto s = std::make_shared<JavaByteArrayInputStream>();
        s->data = body;
        return s;
    }
    JLong getDownloadedContentLength() { return downloadedContentLength; }
    std::shared_ptr<JavaException> getError() { return error; }
    JLong getExpectedContentLength() { return expectedContentLength; }
    std::shared_ptr<JavaMap> getHeaders() { return headers; }
    std::shared_ptr<JavaDate> getLastModified() { return std::make_shared<JavaDate>(lastModified); }
    JInt getStatusCode() { return statusCode; }
    std::shared_ptr<JavaURL> getUrl() { return url; }
    JBoolean isCompleted() { return isCompleted_; }
};
class HttpResponse : public IHttpResponse {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/HttpResponse", IHttpResponse)
};

struct HttpResult {
    long status = 0;
    std::vector<std::pair<std::string, std::string>> headers;
    std::vector<uint8_t> body;
    std::shared_ptr<ErrorCode> error;  // null: transport succeeded
    std::string errorMessage;
    long long contentLength = -1;
    long long lastModified = -1;
    std::string effectiveUrl;
};

// Only the built-in server may be reached: loopback hosts, by address or "localhost".
bool isLoopbackUrl(const std::string& url) {
    auto s = url.find("://");
    if(s == std::string::npos)
        return false;
    std::string scheme = lower(url.substr(0, s));
    if(scheme != "http" && scheme != "https")
        return false;
    size_t hs = s + 3;
    size_t he = url.find_first_of("/?#", hs);
    std::string hp = url.substr(hs, he == std::string::npos ? std::string::npos : he - hs);
    auto at = hp.rfind('@');
    if(at != std::string::npos)
        hp = hp.substr(at + 1);
    std::string host;
    if(!hp.empty() && hp[0] == '[') {
        auto e = hp.find(']');
        host = hp.substr(1, e == std::string::npos ? std::string::npos : e - 1);
    } else {
        host = hp.substr(0, hp.find(':'));
    }
    host = lower(host);
    if(host == "localhost")
        return true;
    in_addr a4;
    if(inet_pton(AF_INET, host.c_str(), &a4) == 1)
        return (ntohl(a4.s_addr) >> 24) == 127;
    in6_addr a6;
    if(inet_pton(AF_INET6, host.c_str(), &a6) == 1)
        return IN6_IS_ADDR_LOOPBACK(&a6);
    return false;
}

struct CurlCtx {
    HttpResult* r;
    FILE* file = nullptr;
    std::atomic<bool>* cancel;
};
size_t curlWrite(char* p, size_t sz, size_t n, void* ud) {
    auto* c = (CurlCtx*)ud;
    size_t len = sz * n;
    if(c->file)
        return fwrite(p, 1, len, c->file);
    c->r->body.insert(c->r->body.end(), (uint8_t*)p, (uint8_t*)p + len);
    return len;
}
size_t curlHeader(char* p, size_t sz, size_t n, void* ud) {
    auto* c = (CurlCtx*)ud;
    std::string line(p, sz * n);
    while(!line.empty() && (line.back() == '\r' || line.back() == '\n'))
        line.pop_back();
    if(line.rfind("HTTP/", 0) == 0) {
        c->r->headers.clear();  // a new response (after 100-continue)
    } else {
        auto colon = line.find(':');
        if(colon != std::string::npos) {
            std::string v = line.substr(colon + 1);
            v.erase(0, v.find_first_not_of(" \t"));
            c->r->headers.emplace_back(line.substr(0, colon), v);
        }
    }
    return sz * n;
}
int curlProgress(void* ud, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    auto* c = (CurlCtx*)ud;
    return c->cancel && c->cancel->load() ? 1 : 0;
}

HttpResult httpPerform(const std::string& method, const std::string& url,
                       const std::vector<std::pair<std::string, std::string>>& headers, const std::vector<uint8_t>& body,
                       double timeoutSec, const std::string& targetFile, std::atomic<bool>* cancel) {
    HttpResult r;
    r.effectiveUrl = url;
    if(!isLoopbackUrl(url)) {
        static std::mutex lm;
        static std::set<std::string> logged;
        std::string origin = url.substr(0, url.find('/', url.find("://") + 3));
        {
            std::lock_guard<std::mutex> l(lm);
            if(logged.insert(origin).second)
                Log::info(TAG, "Not contacting %s: the app only talks to its built-in server", origin.c_str());
        }
        r.error = ErrorCode::NETWORK_UNREACHABLE;
        r.errorMessage = "Request " + url + " failed for unreachable host (offline build)";
        return r;
    }
    static std::once_flag once;
    std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
    CURL* h = curl_easy_init();
    if(!h) {
        r.error = ErrorCode::SYSTEM_UNEXPECTED;
        r.errorMessage = "curl_easy_init failed";
        return r;
    }
    CurlCtx ctx{&r, nullptr, cancel};
    if(!targetFile.empty()) {
        std::string dir = targetFile.substr(0, targetFile.rfind('/'));
        FileUtil::mkdirRecursive(dir);
        ctx.file = fopen(targetFile.c_str(), "wb");
    }
    curl_slist* hl = nullptr;
    for(auto& kv : headers)
        hl = curl_slist_append(hl, (kv.first + ": " + kv.second).c_str());
    hl = curl_slist_append(hl, "Expect:");
    curl_easy_setopt(h, CURLOPT_URL, url.c_str());
    curl_easy_setopt(h, CURLOPT_NOPROXY, "*");
    curl_easy_setopt(h, CURLOPT_PROTOCOLS_STR, "http");  // the built-in server speaks plain http; curl has no TLS
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT_MS, 5000L);
    curl_easy_setopt(h, CURLOPT_TIMEOUT_MS, (long)(std::max(1.0, timeoutSec) * 1000));
    curl_easy_setopt(h, CURLOPT_HTTPHEADER, hl);
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, curlWrite);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &ctx);
    curl_easy_setopt(h, CURLOPT_HEADERFUNCTION, curlHeader);
    curl_easy_setopt(h, CURLOPT_HEADERDATA, &ctx);
    curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, curlProgress);
    curl_easy_setopt(h, CURLOPT_XFERINFODATA, &ctx);
    curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(h, CURLOPT_FILETIME, 1L);
    curl_easy_setopt(h, CURLOPT_USERAGENT, "Dalvik/2.1.0 (Linux; U; Android 14; Pixel Tablet)");
    if(method == "HEAD") {
        curl_easy_setopt(h, CURLOPT_NOBODY, 1L);
    } else if(method == "POST") {
        curl_easy_setopt(h, CURLOPT_POST, 1L);
        curl_easy_setopt(h, CURLOPT_POSTFIELDS, body.empty() ? "" : (const char*)body.data());
        curl_easy_setopt(h, CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)body.size());
    } else if(method != "GET") {
        curl_easy_setopt(h, CURLOPT_CUSTOMREQUEST, method.c_str());
        if(!body.empty()) {
            curl_easy_setopt(h, CURLOPT_POSTFIELDS, (const char*)body.data());
            curl_easy_setopt(h, CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)body.size());
        }
    }
    CURLcode rc = curl_easy_perform(h);
    if(ctx.file)
        fclose(ctx.file);
    curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &r.status);
    curl_off_t cl = -1;
    if(curl_easy_getinfo(h, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &cl) == CURLE_OK)
        r.contentLength = cl;
    long ft = -1;
    if(curl_easy_getinfo(h, CURLINFO_FILETIME, &ft) == CURLE_OK && ft >= 0)
        r.lastModified = (long long)ft * 1000;
    if(rc != CURLE_OK) {
        r.errorMessage = curl_easy_strerror(rc);
        if(rc == CURLE_ABORTED_BY_CALLBACK)
            r.error = ErrorCode::NETWORK_OPERATION_CANCELLED;
        else if(rc == CURLE_OPERATION_TIMEDOUT)
            r.error = ErrorCode::NETWORK_TIMEOUT;
        else if(rc == CURLE_COULDNT_CONNECT || rc == CURLE_COULDNT_RESOLVE_HOST)
            r.error = ErrorCode::NETWORK_UNREACHABLE;
        else
            r.error = ErrorCode::NETWORK_CONNECTION_ERROR;
    }
    curl_slist_free_all(hl);
    curl_easy_cleanup(h);
    return r;
}

class NetworkConnectionHandle : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/NetworkConnectionHandle")
    std::shared_ptr<IHttpRequest> request;
    std::shared_ptr<HttpResponse> response = std::make_shared<HttpResponse>();
    std::shared_ptr<NetworkConnectionCallback> completion, header, progress;
    std::mutex m;
    std::condition_variable cv;
    bool done = false;
    std::atomic<bool> cancelled{false};

    void cancel() { cancelled = true; }
    void waitOn() {
        std::unique_lock<std::mutex> l(m);
        cv.wait(l, [&] { return done; });
    }
    std::shared_ptr<NetworkConnectionCallback> getCompletionCallback() {
        std::lock_guard<std::mutex> l(m);
        return completion;
    }
    std::shared_ptr<NetworkConnectionCallback> getHeaderCallback() {
        std::lock_guard<std::mutex> l(m);
        return header;
    }
    std::shared_ptr<NetworkConnectionCallback> getProgressCallback() {
        std::lock_guard<std::mutex> l(m);
        return progress;
    }
    void setCompletionCallback(std::shared_ptr<NetworkConnectionCallback> cb) {
        std::lock_guard<std::mutex> l(m);
        completion = cb;
    }
    void setHeaderCallback(std::shared_ptr<NetworkConnectionCallback> cb) {
        std::lock_guard<std::mutex> l(m);
        header = cb;
    }
    void setProgressCallback(std::shared_ptr<NetworkConnectionCallback> cb) {
        std::lock_guard<std::mutex> l(m);
        progress = cb;
    }
    std::shared_ptr<IHttpRequest> getRequest() { return request; }
    std::shared_ptr<IHttpResponse> getResponse() { return response; }
};
class NetworkConnection : public NetworkConnectionHandle {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/NetworkConnection", NetworkConnectionHandle)
};

void BaseNativeCallback::onNetworkCallback(std::shared_ptr<NetworkConnectionHandle> h) {
    sendNativeCallback(id, {h});
}

std::string methodName(const std::shared_ptr<HttpMethod>& m) {
    return m ? m->enumName : "GET";
}

// NetworkConnection.run(): performs the request on its own thread, fills the response, then calls back.
// Requests still running, and when the last one ended: quitting waits for these so the town upload lands first.
std::atomic<int> g_httpInFlight{0};
std::atomic<long long> g_httpLastDoneMs{0};
long long steadyMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void startConnection(const std::shared_ptr<NetworkConnection>& c) {
    auto req = c->request;
    std::string url = req && req->url ? req->url->url : "";
    std::string method = methodName(req ? req->method : nullptr);
    std::vector<std::pair<std::string, std::string>> headers;
    if(req && req->headers)
        for(auto& e : req->headers->entries)
            headers.emplace_back(JavaStd::toString(e.first), JavaStd::toString(e.second));
    std::vector<uint8_t> body;
    if(req && req->data)
        body = req->data->data;
    double timeout = req ? req->timeout : 30;
    std::string target;
    if(req && req->targetFilePath && !str(req->targetFilePath).empty())
        target = BionicExtras::rewritePath(str(req->targetFilePath).c_str());
    c->response->url = std::make_shared<JavaURL>(str(url));
    g_httpInFlight++;
    std::thread([c, url, method, headers, body, timeout, target] {
        pthread_setname_np("NimbleNetwork");
        FakeJni::JniEnvContext ctx(*g_vm);
        Log::debug(TAG, "%s %s", method.c_str(), url.c_str());
        HttpResult r = httpPerform(method, url, headers, body, timeout, target, &c->cancelled);
        auto resp = c->response;
        resp->statusCode = (JInt)r.status;
        for(auto& kv : r.headers)
            resp->headers->putString(kv.first, kv.second);
        resp->expectedContentLength = r.contentLength;
        resp->lastModified = r.lastModified;
        resp->body = std::move(r.body);
        resp->downloadedContentLength = target.empty() ? (JLong)resp->body.size() : std::max<JLong>(0, r.contentLength);
        if(r.error) {
            resp->error = makeError(r.error, r.errorMessage);
            Log::info(TAG, "%s %s failed: %s", method.c_str(), url.c_str(), r.errorMessage.c_str());
        } else if(r.status != 200 && r.status != 206) {
            resp->error = std::make_shared<HttpError>(
                (JInt)r.status, str("Request " + url + " failed for HTTP error."));
            Log::info(TAG, "%s %s -> HTTP %ld", method.c_str(), url.c_str(), r.status);
        } else {
            Log::debug(TAG, "%s %s -> %ld (%zu bytes)", method.c_str(), url.c_str(), r.status, resp->body.size());
        }
        resp->isCompleted_ = JNI_TRUE;
        std::shared_ptr<NetworkConnectionCallback> cb;
        {
            std::lock_guard<std::mutex> l(c->m);
            c->done = true;
            cb = c->completion;
        }
        c->cv.notify_all();
        if(cb) {
            FakeJni::LocalFrame frame(*g_vm);
            cb->onNetworkCallback(c);
        }
        g_httpLastDoneMs = steadyMs();
        g_httpInFlight--;
    }).detach();
}

std::shared_ptr<NetworkConnection> sendHttp(std::shared_ptr<IHttpRequest> req, std::shared_ptr<NetworkConnectionCallback> cb) {
    auto c = std::make_shared<NetworkConnection>();
    c->request = req ? req : std::make_shared<HttpRequest>();
    c->completion = cb;
    startConnection(c);
    return c;
}

std::string generateParameterString(const std::shared_ptr<JavaMap>& m) {
    std::string r;
    if(!m)
        return r;
    for(auto& e : m->entries) {
        if(!r.empty())
            r += '&';
        r += urlEncode(JavaStd::toString(e.first)) + "=" + urlEncode(e.second ? JavaStd::toString(e.second) : "");
    }
    return r;
}
std::string generateUrl(const std::string& base, const std::shared_ptr<JavaMap>& params) {
    std::string q = generateParameterString(params);
    if(q.empty())
        return base;
    return base + (base.find('?') == std::string::npos ? "?" : "&") + q;
}

class IOperationalTelemetryDispatch : public NimbleComponent {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/IOperationalTelemetryDispatch")
    std::string componentId() override { return "com.ea.nimble.operationaltelemetrydispatch"; }
    std::shared_ptr<JavaList> getEvents(JStr) { return std::make_shared<JavaArrayList>(); }
    JInt getMaxEventCount(JStr) { return 0; }
    void logEvent(JStr, JStr) {}
    void setMaxEventCount(JStr, JInt) {}
};
class OperationalTelemetryDispatchImpl : public IOperationalTelemetryDispatch {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/OperationalTelemetryDispatchImpl", IOperationalTelemetryDispatch)
};
std::shared_ptr<OperationalTelemetryDispatchImpl> g_telemetry = std::make_shared<OperationalTelemetryDispatchImpl>();

class INetwork : public NimbleComponent {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/INetwork")
    std::string componentId() override { return "com.ea.nimble.network"; }
    void forceRedetectNetworkStatus() {}
    std::shared_ptr<NetworkStatus> getStatus() { return NetworkStatus::OK; }
    JBoolean isNetworkWifi() { return JNI_TRUE; }
    std::shared_ptr<NetworkConnectionHandle> simple(const std::shared_ptr<HttpMethod>& m, std::shared_ptr<JavaURL> url,
                                                    std::shared_ptr<JavaHashMap> headers, std::shared_ptr<JByteArray> body,
                                                    std::shared_ptr<NetworkConnectionCallback> cb) {
        auto req = std::make_shared<HttpRequest>(url);
        req->method = m;
        if(headers)
            req->headers = headers;
        if(body)
            req->data->writeAll(body);
        return sendHttp(req, cb);
    }
    std::shared_ptr<NetworkConnectionHandle> sendDeleteRequest(std::shared_ptr<JavaURL> u, std::shared_ptr<JavaHashMap> h,
                                                               std::shared_ptr<NetworkConnectionCallback> cb) {
        return simple(HttpMethod::DELETE, u, h, nullptr, cb);
    }
    std::shared_ptr<NetworkConnectionHandle> sendGetRequest(std::shared_ptr<JavaURL> u, std::shared_ptr<JavaHashMap> h,
                                                            std::shared_ptr<NetworkConnectionCallback> cb) {
        return simple(HttpMethod::GET, u, h, nullptr, cb);
    }
    std::shared_ptr<NetworkConnectionHandle> sendPostRequest(std::shared_ptr<JavaURL> u, std::shared_ptr<JavaHashMap> h,
                                                             std::shared_ptr<JByteArray> body,
                                                             std::shared_ptr<NetworkConnectionCallback> cb) {
        return simple(HttpMethod::POST, u, h, body, cb);
    }
    std::shared_ptr<NetworkConnectionHandle> sendRequest(std::shared_ptr<HttpRequest> req, std::shared_ptr<NetworkConnectionCallback> cb) {
        return sendHttp(req, cb);
    }
    std::shared_ptr<NetworkConnectionHandle> sendRequestOT(std::shared_ptr<HttpRequest> req, std::shared_ptr<NetworkConnectionCallback> cb,
                                                           std::shared_ptr<IOperationalTelemetryDispatch>) {
        return sendHttp(req, cb);
    }
};
class NetworkImpl : public INetwork {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/NetworkImpl", INetwork)
};
std::shared_ptr<NetworkImpl> g_network = std::make_shared<NetworkImpl>();

class NetworkStatics : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/Network")
    static std::shared_ptr<INetwork> getComponent() { return g_network; }
    static JStr generateParameterString(std::shared_ptr<JavaMap> m) {
        std::string s = nimble::generateParameterString(m);
        return s.empty() ? nullptr : str(s);
    }
    static std::shared_ptr<JavaURL> generateURL(JStr base, std::shared_ptr<JavaMap> m) {
        return std::make_shared<JavaURL>(str(generateUrl(str(base), m)));
    }
    static JStr getHttpProxy() { return nullptr; }
};

// =============================================================================================================
// Application environment
class IApplicationEnvironment : public NimbleComponent {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/IApplicationEnvironment")
    std::mutex m;
    std::string language = "en";
    std::string gameSpecifiedPlayerId;
    std::shared_ptr<JavaHashMap> playerIds = std::make_shared<JavaHashMap>();

    std::string componentId() override { return "com.ea.nimble.applicationEnvironment"; }
    JStr getAdvertisingId() { return str(""); }
    JInt getAgeCompliance() { return 13; }
    JStr getAndroidId() { return str(GameJava::installId("android_id", 8)); }
    JStr getApplicationBundleId() { return str(PACKAGE); }
    JStr getApplicationLanguageCode() {
        std::lock_guard<std::mutex> l(m);
        return str(language);
    }
    JStr getApplicationName() { return str("Tapped Out"); }
    JStr getApplicationVersion() { return str(APP_VERSION); }
    JStr getCachePath() { return str(HostPaths::dataDir() + "cache"); }
    JStr getCarrier() { return str(""); }
    JStr getCurrencyCode() { return str("USD"); }
    JStr getDeviceBrand() { return str(DEVICE_BRAND); }
    JStr getDeviceCodename() { return str(DEVICE_CODENAME); }
    JStr getDeviceFingerprint() { return str(DEVICE_FINGERPRINT); }
    JStr getDeviceManufacturer() { return str(DEVICE_MANUFACTURER); }
    JStr getDeviceModel() { return str(DEVICE_MODEL); }
    JStr getDeviceString() { return str(std::string(DEVICE_MANUFACTURER) + DEVICE_MODEL); }
    JStr getDocumentPath() { return str(GameJava::writablePath()); }
    JStr getGameSpecifiedPlayerId() {
        std::lock_guard<std::mutex> l(m);
        return str(gameSpecifiedPlayerId);
    }
    JStr getGoogleAdvertisingId() { return str(""); }
    JBoolean getIadAttribution() { return JNI_FALSE; }
    JStr getOsVersion() { return str(OS_VERSION); }
    JStr getParameter(JStr key) {
        std::string k = str(key);
        if(k == "androidId")
            return getAndroidId();
        static const std::map<std::string, std::string> p = {
            {"systemName", "Android"}, {"systemVersion", OS_VERSION}, {"platform", "android"},
            {"deviceCodename", DEVICE_CODENAME}, {"deviceModel", DEVICE_MODEL}, {"deviceProduct", DEVICE_CODENAME},
            {"deviceBrand", DEVICE_BRAND}, {"deviceManufacturer", DEVICE_MANUFACTURER}, {"deviceLanguage", "en"},
            {"deviceLocale", "en_US"}, {"deviceAbis", "arm64-v8a"}, {"cpuCoreCount", "8"}, {"cpuChipset", "gs201"},
            {"countryCode", "US"}, {"gaid", ""}, {"limitAdTracking", "true"}};
        auto it = p.find(k);
        return it == p.end() ? nullptr : str(it->second);
    }
    std::shared_ptr<JavaMap> getPlayerIdMap() {
        std::lock_guard<std::mutex> l(m);
        return playerIds;
    }
    JStr getShortApplicationLanguageCode() {
        std::lock_guard<std::mutex> l(m);
        return str(language.substr(0, language.find('-')));
    }
    JStr getTempPath() { return str(HostPaths::dataDir() + "cache/temp"); }
    JBoolean isAppCracked() { return JNI_FALSE; }
    JBoolean isDeviceRooted() { return JNI_FALSE; }
    JBoolean isLimitAdTrackingEnabled() { return JNI_TRUE; }
    void refreshAgeCompliance() {}
    void requestSafetyNetAttestation(std::shared_ptr<JByteArray>, std::shared_ptr<SafetyNetAttestationCallback> cb) {
        if(cb)
            cb->onAttestation("", makeError(ErrorCode::NOT_AVAILABLE, "SafetyNet is not available"));
    }
    void setApplicationLanguageCode(JStr code) {
        {
            std::lock_guard<std::mutex> l(m);
            language = str(code);
        }
        sendBroadcast("nimble.notification.languageChange");
    }
    void setGameSpecifiedPlayerId(JStr id) {
        std::lock_guard<std::mutex> l(m);
        gameSpecifiedPlayerId = str(id);
    }
    void setPlayerId(JStr key, JStr value) {
        {
            std::lock_guard<std::mutex> l(m);
            playerIds->put(key, value);
        }
        sendBroadcast("nimble.notification.playerIdMapChange");
    }
};
class ApplicationEnvironmentImpl : public IApplicationEnvironment {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/ApplicationEnvironmentImpl", IApplicationEnvironment)
};
std::shared_ptr<ApplicationEnvironmentImpl> g_appEnv = std::make_shared<ApplicationEnvironmentImpl>();

class ApplicationEnvironmentStatics : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/ApplicationEnvironment")
    static std::shared_ptr<IApplicationEnvironment> getComponent() { return g_appEnv; }
    static JBoolean isMainApplicationRunning() { return JNI_TRUE; }
    static JBoolean isMainApplicationActive() { return JNI_TRUE; }
};

// =============================================================================================================
// Synergy: requests, responses and connections (com.ea.nimble.SynergyRequest / SynergyResponse / ...)
class IJsonData : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/ISynergyRequest$IJsonData")
    virtual JObj getData() { return nullptr; }
    virtual JInt size() { return 0; }
};

class ISynergyRequest : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/ISynergyRequest")
    JStr api;
    JStr baseUrl;
    std::shared_ptr<HttpRequest> httpRequest = std::make_shared<HttpRequest>();
    std::shared_ptr<IJsonData> jsonData;
    std::shared_ptr<SynergyRequestPreparingCallback> prepareRequestCallback;
    std::shared_ptr<JavaMap> urlParameters;

    JStr getApi() { return api; }
    JStr getBaseUrl() { return baseUrl; }
    std::shared_ptr<IHttpRequest> getHttpRequest() { return httpRequest; }
    std::shared_ptr<IJsonData> getJsonData() { return jsonData; }
    std::shared_ptr<JavaMap> getUrlParameters() { return urlParameters; }
};

class ISynergyResponse : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/ISynergyResponse")
    std::shared_ptr<IHttpResponse> httpResponse;
    std::shared_ptr<NimbleError> error;
    std::shared_ptr<JavaMap> jsonData;
    bool parsed = false;

    void parseData() {
        if(parsed)
            return;
        parsed = true;
        if(!httpResponse || httpResponse->error) {
            jsonData = nullptr;
            error = nullptr;
            return;
        }
        std::string text(httpResponse->body.begin(), httpResponse->body.end());
        try {
            json j = json::parse(text);
            if(!j.is_object())
                throw std::runtime_error("not a JSON object");
            jsonData = std::dynamic_pointer_cast<JavaMap>(jsonToJava(j));
            if(j.contains("resultCode") && j["resultCode"].is_number_integer() && j["resultCode"].get<int>() < 0) {
                std::string msg = j.contains("message") && j["message"].is_string() ? j["message"].get<std::string>() : "";
                error = std::make_shared<SynergyServerError>(j["resultCode"].get<int>(), str(msg));
            }
        } catch(std::exception& e) {
            jsonData = nullptr;
            error = makeError(ErrorCode::NETWORK_INVALID_SERVER_RESPONSE, "Unparseable synergy json response " + text);
        }
    }
    std::shared_ptr<JavaException> getError() {
        if(error || !httpResponse)
            return error;
        return httpResponse->error;
    }
    std::shared_ptr<IHttpResponse> getHttpResponse() { return httpResponse; }
    std::shared_ptr<JavaMap> getJsonData() { return jsonData; }
    JBoolean isCompleted() { return httpResponse ? httpResponse->isCompleted_ : JNI_FALSE; }
};
class SynergyResponse : public ISynergyResponse {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/SynergyResponse", ISynergyResponse)
};

class SynergyNetworkConnectionHandle : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/SynergyNetworkConnectionHandle")
    std::shared_ptr<SynergyRequest> request;
    std::shared_ptr<SynergyResponse> response = std::make_shared<SynergyResponse>();
    std::shared_ptr<SynergyNetworkConnectionCallback> completion, header, progress;
    std::shared_ptr<NetworkConnectionHandle> network;
    std::mutex m;

    void cancel() {
        std::shared_ptr<NetworkConnectionHandle> n;
        {
            std::lock_guard<std::mutex> l(m);
            n = network;
        }
        if(n)
            n->cancel();
    }
    void waitOn() {
        std::shared_ptr<NetworkConnectionHandle> n;
        {
            std::lock_guard<std::mutex> l(m);
            n = network;
        }
        if(n)
            n->waitOn();
    }
    std::shared_ptr<SynergyNetworkConnectionCallback> getCompletionCallback() {
        std::lock_guard<std::mutex> l(m);
        return completion;
    }
    std::shared_ptr<SynergyNetworkConnectionCallback> getHeaderCallback() {
        std::lock_guard<std::mutex> l(m);
        return header;
    }
    std::shared_ptr<SynergyNetworkConnectionCallback> getProgressCallback() {
        std::lock_guard<std::mutex> l(m);
        return progress;
    }
    void setCompletionCallback(std::shared_ptr<SynergyNetworkConnectionCallback> cb) {
        std::lock_guard<std::mutex> l(m);
        completion = cb;
    }
    void setHeaderCallback(std::shared_ptr<SynergyNetworkConnectionCallback> cb) {
        std::lock_guard<std::mutex> l(m);
        header = cb;
    }
    void setProgressCallback(std::shared_ptr<SynergyNetworkConnectionCallback> cb) {
        std::lock_guard<std::mutex> l(m);
        progress = cb;
    }
    std::shared_ptr<ISynergyRequest> getRequest();
    std::shared_ptr<ISynergyResponse> getResponse() { return response; }

    void send();
    void errorPriorToSend(const std::shared_ptr<NimbleError>& e);
    void complete() {
        std::shared_ptr<SynergyNetworkConnectionCallback> cb;
        {
            std::lock_guard<std::mutex> l(m);
            cb = completion;
        }
        if(cb)
            cb->onSynergyCallback(std::static_pointer_cast<SynergyNetworkConnectionHandle>(shared_from_this()));
    }
};
class SynergyNetworkConnection : public SynergyNetworkConnectionHandle {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/SynergyNetworkConnection", SynergyNetworkConnectionHandle)
};

class SynergyRequest : public ISynergyRequest {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/SynergyRequest", ISynergyRequest)
    std::weak_ptr<SynergyNetworkConnectionHandle> connection;
    SynergyRequest(JStr a, std::shared_ptr<HttpMethod> method, std::shared_ptr<SynergyRequestPreparingCallback> cb);
    std::shared_ptr<HttpMethod> getMethod() { return httpRequest->method; }
    void setMethod(std::shared_ptr<HttpMethod> m) { httpRequest->method = m; }
    void send() {
        if(auto c = connection.lock())
            c->send();
    }
    void prepare(const std::shared_ptr<SynergyNetworkConnectionHandle>& c) {
        connection = c;
        if(prepareRequestCallback)
            prepareRequestCallback->onPrepareRequest(std::static_pointer_cast<SynergyRequest>(shared_from_this()));
        else
            send();
    }
    // SynergyRequest.build(): the full URL with Nimble's standard parameters, plus the JSON body.
    bool build(std::string& err);
};

std::shared_ptr<ISynergyRequest> SynergyNetworkConnectionHandle::getRequest() {
    return request;
}

void BaseNativeCallback::onSynergyCallback(std::shared_ptr<SynergyNetworkConnectionHandle> h) {
    sendNativeCallback(id, {h});
}
void BaseNativeCallback::onPrepareRequest(std::shared_ptr<SynergyRequest> r) {
    sendNativeCallback(id, {r});
}

// =============================================================================================================
// Synergy environment (director data) and synergy id manager
class ISynergyEnvironment : public NimbleComponent {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/ISynergyEnvironment")
    std::mutex m;
    json director;  // the getDirectionByPackage response
    std::map<std::string, std::string> urls, overrides;
    std::string eaDeviceId, anonymousId;
    bool dataAvailable = false;
    std::atomic<bool> updating{false};

    std::string componentId() override { return "com.ea.nimble.synergyEnvironment"; }
    std::string directorPath() { return HostPaths::dataDir() + "files/nimble/synergy_environment.json"; }

    void applyDirectorLocked(const json& d) {
        director = d;
        urls.clear();
        if(d.contains("serverData") && d["serverData"].is_array())
            for(auto& e : d["serverData"])
                if(e.contains("key") && e.contains("value") && e["key"].is_string() && e["value"].is_string())
                    urls[e["key"].get<std::string>()] = e["value"].get<std::string>();
    }
    std::string field(const char* k) {
        std::lock_guard<std::mutex> l(m);
        if(!director.is_object() || !director.contains(k))
            return "";
        auto& v = director[k];
        if(v.is_string())
            return v.get<std::string>();
        if(v.is_number_integer())
            return std::to_string(v.get<long long>());
        return "";
    }

    void restore() override {
        // Last known environment first (Java's EnvironmentDataContainer from persistence), then refresh.
        bool restored = false;
        {
            std::ifstream f(directorPath());
            if(f) {
                try {
                    json j = json::parse(f);
                    std::lock_guard<std::mutex> l(m);
                    applyDirectorLocked(j["director"]);
                    eaDeviceId = j.value("eaDeviceId", "");
                    anonymousId = j.value("anonymousId", "");
                    dataAvailable = true;
                    restored = true;
                } catch(std::exception& e) {
                    Log::warn(TAG, "saved synergy environment unreadable: %s", e.what());
                }
            }
        }
        if(restored)
            sendBroadcast("nimble.environment.notification.restored_from_persistent");
        startUpdate();
    }
    void startUpdate() {
        if(updating.exchange(true))
            return;
        sendBroadcast("nimble.environment.notification.startup_requests_started", {{"result", "1"}});
        std::thread([this] {
            pthread_setname_np("NimbleSynergyEnv");
            runStartupSequence();
        }).detach();
    }
    void runStartupSequence();

    // ISynergyEnvironment
    std::shared_ptr<NimbleError> checkAndInitiateSynergyEnvironmentUpdate() {
        startUpdate();
        return nullptr;
    }
    JStr getEADeviceId() {
        std::lock_guard<std::mutex> l(m);
        return eaDeviceId.empty() ? nullptr : str(eaDeviceId);
    }
    JStr nullable(const std::string& s) { return s.empty() ? nullptr : str(s); }
    JStr getEAHardwareId() { return nullable(field("hwId")); }
    JStr getGosMdmAppKey() { return nullable(field("mdmAppKey")); }
    JInt getLatestAppVersionCheckResult() { return 0; }
    JStr getNexusClientId() { return nullable(field("clientId")); }
    JStr getNexusClientSecret() { return nullable(field("clientSecret")); }
    JStr getProductId() { return nullable(field("productId")); }
    JStr getSellId() { return nullable(field("sellId")); }
    JStr getServerUrlWithKey(JStr key) {
        std::string k = str(key);
        std::lock_guard<std::mutex> l(m);
        auto o = overrides.find(k);
        if(o != overrides.end())
            return str(o->second);
        auto it = urls.find(k);
        if(it != urls.end())
            return str(it->second);
        if(k == "synergy.director")
            return str(g_serverBase);
        return nullptr;
    }
    JStr getSynergyDirectorServerUrl(std::shared_ptr<NimbleConfiguration>) { return str(serverBase()); }
    JStr getSynergyId() {
        std::lock_guard<std::mutex> l(m);
        return anonymousId.empty() ? nullptr : str(anonymousId);
    }
    JInt getTrackingPostInterval() {
        std::string v = field("telemetryFreq");
        return v.empty() ? -1 : (JInt)std::atoi(v.c_str());
    }
    JBoolean isDataAvailable() {
        std::lock_guard<std::mutex> l(m);
        return dataAvailable;
    }
    JBoolean isFeatureDisabled(JStr feature) {
        std::string f = str(feature);
        std::lock_guard<std::mutex> l(m);
        if(director.is_object() && director.contains("disabledFeatures") && director["disabledFeatures"].is_array())
            for(auto& e : director["disabledFeatures"])
                if(e.is_string() && e.get<std::string>() == f)
                    return JNI_TRUE;
        return JNI_FALSE;
    }
    JBoolean isUpdateInProgress() { return updating.load(); }
    std::shared_ptr<NimbleError> setServerUrl(JStr key, JStr url) {
        std::string k = str(key);
        if(k.empty())
            return makeError(ErrorCode::INVALID_ARGUMENT, "Provided override URL key is not a valid string, unable to set URL");
        std::lock_guard<std::mutex> l(m);
        if(!url)
            overrides.erase(k);
        else
            overrides[k] = str(url);
        return nullptr;
    }
};
class SynergyEnvironmentImpl : public ISynergyEnvironment {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/SynergyEnvironmentImpl", ISynergyEnvironment)
};
std::shared_ptr<SynergyEnvironmentImpl> g_synergyEnv = std::make_shared<SynergyEnvironmentImpl>();

class SynergyEnvironmentStatics : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/SynergyEnvironment")
    static std::shared_ptr<ISynergyEnvironment> getComponent() { return g_synergyEnv; }
};

class ISynergyIdManager : public NimbleComponent {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/ISynergyIdManager")
    std::mutex m;
    std::string anonymousId, currentId, authenticator;
    std::string componentId() override { return "com.ea.nimble.synergyidmanager"; }
    void restore() override {
        std::lock_guard<std::mutex> l(m);
        anonymousId = Prefs::get(kInstallPrefs).getString("synergy_id");
        if(currentId.empty())
            currentId = anonymousId;
    }
    void anonymousIdChanged(const std::string& id) {
        std::string prevAnon, prevCurrent;
        bool currentChanged = false;
        {
            std::lock_guard<std::mutex> l(m);
            if(id == anonymousId)
                return;
            prevAnon = anonymousId;
            anonymousId = id;
            if(authenticator.empty() && currentId != id) {
                prevCurrent = currentId;
                currentId = id;
                currentChanged = true;
            }
        }
        sendBroadcast("nimble.synergyidmanager.notification.anonymous_synergy_id_changed",
                      {{"previousSynergyId", prevAnon}, {"currentSynergyId", id}});
        if(currentChanged)
            sendBroadcast("nimble.synergyidmanager.notification.synergy_id_changed",
                          {{"previousSynergyId", prevCurrent}, {"currentSynergyId", id}});
    }
    JStr getAnonymousSynergyId() {
        std::lock_guard<std::mutex> l(m);
        return anonymousId.empty() ? nullptr : str(anonymousId);
    }
    JStr getSynergyId() {
        std::lock_guard<std::mutex> l(m);
        return currentId.empty() ? nullptr : str(currentId);
    }
    std::shared_ptr<SynergyIdManagerError> login(JStr synergyId, JStr auth) {
        std::string id = str(synergyId), a = str(auth);
        if(id.empty() || a.empty())
            return std::make_shared<SynergyIdManagerError>(301, "Invalid synergy id or authenticator");
        std::string prev;
        {
            std::lock_guard<std::mutex> l(m);
            prev = currentId;
            currentId = id;
            authenticator = a;
        }
        if(prev != id)
            sendBroadcast("nimble.synergyidmanager.notification.synergy_id_changed",
                          {{"previousSynergyId", prev}, {"currentSynergyId", id}});
        return nullptr;
    }
    std::shared_ptr<SynergyIdManagerError> logout(JStr auth) {
        std::string prev, now;
        {
            std::lock_guard<std::mutex> l(m);
            if(authenticator.empty() || authenticator != str(auth))
                return std::make_shared<SynergyIdManagerError>(101, "Not logged in with that authenticator");
            prev = currentId;
            currentId = anonymousId;
            now = currentId;
            authenticator.clear();
        }
        if(prev != now)
            sendBroadcast("nimble.synergyidmanager.notification.synergy_id_changed",
                          {{"previousSynergyId", prev}, {"currentSynergyId", now}});
        return nullptr;
    }
};
class SynergyIdManagerImpl : public ISynergyIdManager {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/SynergyIdManagerImpl", ISynergyIdManager)
};
std::shared_ptr<SynergyIdManagerImpl> g_synergyIds = std::make_shared<SynergyIdManagerImpl>();

class SynergyIdManagerStatics : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/SynergyIdManager")
    static std::shared_ptr<ISynergyIdManager> getComponent() { return g_synergyIds; }
};

// ---- Synergy request plumbing ---------------------------------------------------------------------------
std::string g_sessionId = randomHex(16);

SynergyRequest::SynergyRequest(JStr a, std::shared_ptr<HttpMethod> method, std::shared_ptr<SynergyRequestPreparingCallback> cb) {
    api = a;
    prepareRequestCallback = cb;
    httpRequest->method = method ? method : HttpMethod::GET;
    httpRequest->headers->putString("Content-Type", "application/json");
    httpRequest->headers->putString("SDK-VERSION", NIMBLE_VERSION);
    httpRequest->headers->putString("SDK-TYPE", "Nimble");
    httpRequest->headers->putString("EAM-SESSION", g_sessionId);
    if(auto id = g_synergyIds->getSynergyId())
        httpRequest->headers->putString("EAM-USER-ID", str(id));
    if(auto sell = g_synergyEnv->getSellId())
        httpRequest->headers->putString("EA-SELL-ID", str(sell));
}

bool SynergyRequest::build(std::string& err) {
    std::string b = str(baseUrl), a = str(api);
    if(b.empty() || a.empty()) {
        err = "Invalid synergy request parameter (" + b + ", " + a + ") to build http request url";
        return false;
    }
    auto params = std::make_shared<JavaHashMap>();
    params->putString("appVer", APP_VERSION);
    params->putString("appLang", "en");
    params->putString("localization", "en");
    params->putString("deviceLanguage", "en");
    params->putString("deviceLocale", "en_US");
    if(auto hw = g_synergyEnv->getEAHardwareId())
        params->putString("hwId", str(hw));
    if(urlParameters)
        params->putAll(urlParameters);
    httpRequest->url = std::make_shared<JavaURL>(str(generateUrl(b + a, params)));
    auto m = httpRequest->method;
    if((m == HttpMethod::POST || m == HttpMethod::PUT) && jsonData && jsonData->size() > 0) {
        std::string body = javaToJson(jsonData->getData()).dump();
        httpRequest->data = std::make_shared<JavaByteArrayOutputStream>();
        httpRequest->data->data.assign(body.begin(), body.end());
    }
    return true;
}

void SynergyNetworkConnectionHandle::errorPriorToSend(const std::shared_ptr<NimbleError>& e) {
    auto r = std::make_shared<HttpResponse>();
    r->error = e;
    r->isCompleted_ = JNI_TRUE;
    response->httpResponse = r;
    complete();
}

void SynergyNetworkConnectionHandle::send() {
    std::string err;
    if(!request || !request->build(err)) {
        errorPriorToSend(makeError(ErrorCode::INVALID_ARGUMENT, err.empty() ? "missing synergy request" : err));
        return;
    }
    auto self = std::static_pointer_cast<SynergyNetworkConnectionHandle>(shared_from_this());
    auto cb = std::make_shared<LambdaNetworkCallback>();
    cb->fn = [self](std::shared_ptr<NetworkConnectionHandle> h) {
        self->response->httpResponse = h->response;
        self->response->parseData();
        self->complete();
    };
    auto conn = std::make_shared<NetworkConnection>();
    conn->request = request->httpRequest;
    conn->completion = cb;
    response->httpResponse = conn->response;
    {
        std::lock_guard<std::mutex> l(m);
        network = conn;
    }
    startConnection(conn);
}

std::shared_ptr<SynergyNetworkConnection> startSynergy(const std::shared_ptr<SynergyRequest>& req,
                                                       const std::shared_ptr<SynergyNetworkConnectionCallback>& cb) {
    auto c = std::make_shared<SynergyNetworkConnection>();
    c->request = req;
    c->completion = cb;
    req->prepare(c);
    return c;
}

class ISynergyNetwork : public NimbleComponent {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/ISynergyNetwork")
    std::string componentId() override { return "com.ea.nimble.synergynetwork"; }
    void resume() override { g_sessionId = randomHex(16); }
    std::shared_ptr<SynergyNetworkConnectionHandle> sendGetRequest(JStr base, JStr api, std::shared_ptr<JavaMap> params,
                                                                   std::shared_ptr<SynergyNetworkConnectionCallback> cb) {
        auto r = std::make_shared<SynergyRequest>(api, HttpMethod::GET, nullptr);
        r->baseUrl = base;
        r->urlParameters = params;
        return startSynergy(r, cb);
    }
    std::shared_ptr<SynergyNetworkConnectionHandle> sendPostRequest(JStr base, JStr api, std::shared_ptr<JavaMap> params,
                                                                    std::shared_ptr<IJsonData> data,
                                                                    std::shared_ptr<SynergyNetworkConnectionCallback> cb) {
        auto r = std::make_shared<SynergyRequest>(api, HttpMethod::POST, nullptr);
        r->baseUrl = base;
        r->urlParameters = params;
        r->jsonData = data;
        return startSynergy(r, cb);
    }
    std::shared_ptr<SynergyNetworkConnectionHandle> sendPostRequestHeaders(JStr base, JStr api, std::shared_ptr<JavaMap> params,
                                                                           std::shared_ptr<IJsonData> data,
                                                                           std::shared_ptr<SynergyNetworkConnectionCallback> cb,
                                                                           std::shared_ptr<JavaMap> headers) {
        auto r = std::make_shared<SynergyRequest>(api, HttpMethod::POST, nullptr);
        r->baseUrl = base;
        r->urlParameters = params;
        r->jsonData = data;
        if(headers)
            r->httpRequest->headers->putAll(headers);
        return startSynergy(r, cb);
    }
    void sendRequest(std::shared_ptr<SynergyRequest> req, std::shared_ptr<SynergyNetworkConnectionCallback> cb) {
        if(!req)
            return;
        startSynergy(req, cb);
    }
};
class SynergyNetworkImpl : public ISynergyNetwork {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/SynergyNetworkImpl", ISynergyNetwork)
};
std::shared_ptr<SynergyNetworkImpl> g_synergyNetwork = std::make_shared<SynergyNetworkImpl>();

class SynergyNetworkStatics : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/SynergyNetwork")
    static std::shared_ptr<ISynergyNetwork> getComponent() { return g_synergyNetwork; }
};

// ---- SynergyEnvironmentUpdater: director -> EA device id -> anonymous uid --------------------------------
// Runs synchronously on its own thread, so it uses the HTTP client directly with the same requests the Java
// updater makes through SynergyNetwork.
json synergyGet(const std::string& base, const std::string& api, std::vector<std::pair<std::string, std::string>> params,
                std::string& err) {
    auto m = std::make_shared<JavaHashMap>();
    m->putString("appVer", APP_VERSION);
    m->putString("appLang", "en");
    m->putString("localization", "en");
    m->putString("deviceLanguage", "en");
    m->putString("deviceLocale", "en_US");
    for(auto& p : params)
        m->putString(p.first, p.second);
    std::string url = generateUrl(base + api, m);
    std::vector<std::pair<std::string, std::string>> headers = {
        {"Content-Type", "application/json"}, {"SDK-VERSION", NIMBLE_VERSION}, {"SDK-TYPE", "Nimble"}, {"EAM-SESSION", g_sessionId}};
    HttpResult r = httpPerform("GET", url, headers, {}, 30, "", nullptr);
    if(r.error) {
        err = r.errorMessage;
        return nullptr;
    }
    if(r.status != 200) {
        err = "HTTP " + std::to_string(r.status);
        return nullptr;
    }
    try {
        json j = json::parse(std::string(r.body.begin(), r.body.end()));
        if(j.contains("resultCode") && j["resultCode"].is_number_integer() && j["resultCode"].get<int>() < 0) {
            err = "server error " + std::to_string(j["resultCode"].get<int>());
            return nullptr;
        }
        return j;
    } catch(std::exception& e) {
        err = std::string("bad JSON: ") + e.what();
        return nullptr;
    }
}

void ISynergyEnvironment::runStartupSequence() {
    FakeJni::JniEnvContext ctx(*g_vm);
    std::string err;
    json dir;
    const int attempts = 20;
    for(int i = 0; i < attempts; i++) {
        dir = synergyGet(serverBase(), "/director/api/android/getDirectionByPackage",
                         {{"packageId", PACKAGE},
                          {"deviceString", std::string(DEVICE_MANUFACTURER) + DEVICE_MODEL},
                          {"deviceCodename", DEVICE_CODENAME},
                          {"manufacturer", DEVICE_MANUFACTURER},
                          {"model", DEVICE_MODEL},
                          {"brand", DEVICE_BRAND},
                          {"fingerprint", DEVICE_FINGERPRINT},
                          {"serverEnvironment", "live"},
                          {"sdkVersion", NIMBLE_VERSION},
                          {"apiVer", "1.0.0"}},
                         err);
        if(!dir.is_null())
            break;
        Log::info(TAG, "Waiting for the built-in server (%s)...", err.c_str());
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    }
    if(dir.is_null() || !dir.is_object()) {
        Log::error(TAG, "Synergy director request failed: %s", err.c_str());
        updating = false;
        sendBroadcast("nimble.environment.notification.startup_requests_finished",
                      {{"result", "0"}, {"error", "Synergy /getDirectionByPackage request failed: " + err}});
        return;
    }
    std::string userUrl, hwId;
    {
        std::lock_guard<std::mutex> l(m);
        applyDirectorLocked(dir);
        auto it = urls.find("synergy.user");
        userUrl = it != urls.end() ? it->second : serverBase();
    }
    hwId = field("hwId");
    std::string androidId = GameJava::installId("android_id", 8);
    auto& prefs = Prefs::get(kInstallPrefs);
    std::string deviceId = prefs.getString("ea_device_id");
    json dev;
    if(deviceId.empty())
        dev = synergyGet(userUrl, "/user/api/android/getDeviceID", {{"apiVer", "1.0.0"}, {"hwId", hwId}, {"androidId", androidId}}, err);
    else
        dev = synergyGet(userUrl, "/user/api/android/validateDeviceID",
                         {{"apiVer", "1.0.0"}, {"hwId", hwId}, {"androidId", androidId}, {"eadeviceid", deviceId}}, err);
    if(dev.is_object() && dev.contains("deviceId") && dev["deviceId"].is_string())
        deviceId = dev["deviceId"].get<std::string>();
    if(deviceId.empty()) {
        Log::error(TAG, "EA device id request failed: %s", err.c_str());
        updating = false;
        sendBroadcast("nimble.environment.notification.startup_requests_finished",
                      {{"result", "0"}, {"error", "GetEADevideId call failed"}});
        return;
    }
    prefs.putString("ea_device_id", deviceId);
    json anon = synergyGet(userUrl, "/user/api/android/getAnonUid",
                           {{"apiVer", "1.0.0"}, {"updatePriority", "false"}, {"hwId", hwId}, {"eadeviceid", deviceId}}, err);
    std::string uid;
    if(anon.is_object() && anon.contains("uid")) {
        auto& u = anon["uid"];
        uid = u.is_string() ? u.get<std::string>() : u.is_number() ? std::to_string(u.get<long long>()) : "";
    }
    if(uid.empty()) {
        Log::error(TAG, "Synergy anonymous id request failed: %s", err.c_str());
        updating = false;
        sendBroadcast("nimble.environment.notification.startup_requests_finished",
                      {{"result", "0"}, {"error", "Synergy \"get anonymous id\" call failed."}});
        return;
    }
    prefs.putString("synergy_id", uid);
    bool changed;
    {
        std::lock_guard<std::mutex> l(m);
        changed = !dataAvailable || eaDeviceId != deviceId || anonymousId != uid;
        eaDeviceId = deviceId;
        anonymousId = uid;
        dataAvailable = true;
        json saved = {{"director", director}, {"eaDeviceId", eaDeviceId}, {"anonymousId", anonymousId}};
        FileUtil::mkdirRecursive(HostPaths::dataDir() + "files/nimble");
        std::ofstream f(directorPath(), std::ios::trunc);
        f << saved.dump();
    }
    updating = false;
    Log::info(TAG, "Synergy environment ready (built-in server, anonymous id %s)", uid.c_str());
    if(changed)
        sendBroadcast("nimble.environment.notification.startup_environment_data_changed");
    sendBroadcast("nimble.environment.notification.startup_requests_finished", {{"result", "1"}});
    g_synergyIds->anonymousIdChanged(uid);
}

// =============================================================================================================
// Smaller components: tracking (off), local notifications, application lifecycle registry
class ITracking : public NimbleComponent {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/tracking/ITracking")
    bool enabled = false, postEnabled = false;
    std::string session = randomHex(16);
    std::string componentId() override { return "com.ea.nimble.tracking"; }
    void addCustomSessionData(JStr, JStr) {}
    void clearCustomSessionData() {}
    JBoolean getEnable() { return enabled; }
    JBoolean getPostEnable() { return postEnabled; }
    JStr getSessionId() { return str(session); }
    void logEvent(JStr, std::shared_ptr<JavaMap>) {}
    void removeCustomSessionData(JStr) {}
    void setEnable(JBoolean b) { enabled = b; }
    void setPostEnable(JBoolean b) { postEnabled = b; }
    void setTrackingAttribute(JStr, JStr) {}
};
class TrackingImpl : public ITracking {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/tracking/Tracking", ITracking)
    static std::shared_ptr<ITracking> getComponent();
};
std::shared_ptr<TrackingImpl> g_tracking = std::make_shared<TrackingImpl>();
std::shared_ptr<ITracking> TrackingImpl::getComponent() {
    return g_tracking;
}

class INimbleLocalNotifications : public NimbleComponent {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/INimbleLocalNotifications")
    std::string componentId() override { return "com.ea.nimble.base.localNotifications"; }
};
class NimbleLocalNotificationsImpl : public INimbleLocalNotifications {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/NimbleLocalNotificationsImpl", INimbleLocalNotifications)
};
std::shared_ptr<NimbleLocalNotificationsImpl> g_localNotifications = std::make_shared<NimbleLocalNotificationsImpl>();
class NimbleLocalNotificationsStatics : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/NimbleLocalNotifications")
    static std::shared_ptr<INimbleLocalNotifications> getComponent() { return g_localNotifications; }
};

class IApplicationLifecycle : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/IApplicationLifecycle")
};
class ApplicationLifecycleImpl : public IApplicationLifecycle {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/ApplicationLifecycleImpl", IApplicationLifecycle)
};
std::shared_ptr<ApplicationLifecycleImpl> g_lifecycle = std::make_shared<ApplicationLifecycleImpl>();
class ApplicationLifecycleStatics : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/ApplicationLifecycle")
    static std::shared_ptr<IApplicationLifecycle> getComponent() { return g_lifecycle; }
    static JBoolean onBackPressed() { return JNI_TRUE; }
};

// =============================================================================================================
// Bridge components whose lifecycle is implemented by the engine (natives)
using FnObj = void (*)(JNIEnv*, jobject);
using FnObjObj = void (*)(JNIEnv*, jobject, jobject);

void callObjNative(const std::string& sym, const std::shared_ptr<JObject>& self, const JObj& arg, bool withArg) {
    void* fn = resolveSymbol(sym.c_str());
    if(!fn) {
        Log::warn(TAG, "%s is missing from the game library", sym.c_str());
        return;
    }
    FakeJni::LocalFrame frame(*g_vm);
    auto& env = frame.getJniEnv();
    JNIEnv* jenv = (JNIEnv*)&env;
    jobject thiz = env.createLocalReference(self);
    if(withArg)
        ((FnObjObj)fn)(jenv, thiz, arg ? env.createLocalReference(arg) : nullptr);
    else
        ((FnObj)fn)(jenv, thiz);
}

class NimbleCppComponent : public NimbleComponent {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/bridge/NimbleCppComponentRegistrar$NimbleCppComponent", NimbleComponent)
    std::string id;
    explicit NimbleCppComponent(std::string i) : id(std::move(i)) {}
    std::string componentId() override { return id; }
    void call(const char* what) {
        Log::debug(TAG, "native component %s: %s", id.c_str(), what);
        callObjNative(std::string("Java_com_ea_nimble_bridge_NimbleCppComponentRegistrar_00024NimbleCppComponent_") + what,
                      std::dynamic_pointer_cast<JObject>(shared_from_this()), nullptr, false);
    }
    void setup() override { call("setup"); }
    void restore() override { call("restore"); }
    void resume() override { call("resume"); }
    void suspend() override { call("suspend"); }
    void cleanup() override { call("cleanup"); }
    void teardown() override { call("teardown"); }
};

std::mutex g_registrarMutex;
bool g_registrarReady = false;
std::vector<std::pair<std::string, std::shared_ptr<NimbleCppComponent>>> g_pendingCpp;

class NimbleCppComponentRegistrar : public NimbleComponent {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/bridge/NimbleCppComponentRegistrar", NimbleComponent)
    std::string componentId() override { return "com.ea.nimble.bridge.NimbleCppComponentRegistrar"; }
    static void registerNative(JStr idStr) {
        std::string id = str(idStr);
        Log::info(TAG, "engine component %s", id.c_str());
        auto c = std::make_shared<NimbleCppComponent>(id);
        {
            std::lock_guard<std::mutex> l(g_registrarMutex);
            if(!g_registrarReady) {
                g_pendingCpp.emplace_back(id, c);
                return;
            }
        }
        g_components.registerComponent(c, id);
    }
    static JStr getComponentIdOf(std::shared_ptr<NimbleComponent> c) { return c ? c->getComponentId() : nullptr; }
};
std::shared_ptr<NimbleCppComponentRegistrar> g_registrar = std::make_shared<NimbleCppComponentRegistrar>();

class NimbleCppApplicationLifeCycle : public NimbleComponent {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/bridge/NimbleCppApplicationLifeCycle", NimbleComponent)
    std::string componentId() override { return "com.ea.nimble.bridge.NimbleCppApplicationLifeCycle"; }
    void call(const char* what, bool withMap) {
        Log::debug(TAG, "application lifecycle: %s", what);
        callObjNative(std::string("Java_com_ea_nimble_bridge_NimbleCppApplicationLifeCycle_") + what,
                      std::dynamic_pointer_cast<JObject>(shared_from_this()), withMap ? std::make_shared<JavaHashMap>() : nullptr,
                      withMap);
    }
    JBoolean onBackPressed() { return JNI_TRUE; }
};
std::shared_ptr<NimbleCppApplicationLifeCycle> g_cppLifecycle = std::make_shared<NimbleCppApplicationLifeCycle>();

#define NIMBLE_GLOBALS(X) \
    X(NIMBLE_AUTHENTICATOR_ANONYMOUS, "anonymous") \
    X(NIMBLE_AUTHENTICATOR_FACEBOOK, "facebook") \
    X(NIMBLE_AUTHENTICATOR_ORIGIN, "origin") \
    X(NIMBLE_DOMAIN, "com.ea.nimble") \
    X(NIMBLE_ID, "Nimble") \
    X(NIMBLE_IDENTITY_DICTIONARY_KEY_AUTHENTICATOR_ID, "authenticatorId") \
    X(NIMBLE_IDENTITY_DICTIONARY_KEY_PIDMAP_ID, "pidMapId") \
    X(NIMBLE_NOTIFICATION_AGE_COMPLIANCE_DOB_UPDATE, "nimble.notification.ageCompliance.dobUpdate") \
    X(NIMBLE_NOTIFICATION_ATTRIBUTION_DATA_AVAILABLE, "nimble.notification.attributionDataAvailable") \
    X(NIMBLE_NOTIFICATION_IDENTITY_AUTHENTICATION_UPDATE, "nimble.notification.identity.authentication.update") \
    X(NIMBLE_NOTIFICATION_IDENTITY_MAIN_AUTHENTICATOR_CHANGE, "nimble.notification.identity.main.authenticator.change") \
    X(NIMBLE_NOTIFICATION_IDENTITY_PERSONA_INFO_UPDATE, "nimble.notification.identity.authenticator.persona.info.update") \
    X(NIMBLE_NOTIFICATION_IDENTITY_PID_INFO_UPDATE, "nimble.notification.identity.authenticator.pid.info.update") \
    X(NIMBLE_NOTIFICATION_IDENTITY_STOP_PROCESS_STATUS_UPDATE, "nimble.notification.identity.stopProcessStatusUpdate") \
    X(NIMBLE_NOTIFICATION_IDENTITY_USER_INFO_UPDATE, "nimble.notification.identity.authenticator.user.info.update") \
    X(NIMBLE_NOTIFICATION_PLAYERIDMAP_CHANGE, "nimble.notification.playerIdMapChange") \
    X(NIMBLE_RELEASE_VERSION, "1.57.0.16") \
    X(NIMBLE_SDK_VERSION, "1.57.0.16.1213") \
    X(NOTIFICATION_CHANNEL_DEFAULT_DESCRIPTION_KEY, "com.ea.nimble.pushtng.channel.description") \
    X(NOTIFICATION_CHANNEL_DEFAULT_ID, "nimble_default") \
    X(NOTIFICATION_CHANNEL_DEFAULT_NAME_KEY, "com.ea.nimble.pushtng.channel.name") \
    X(NOTIFICATION_CHANNEL_DEFAULT_NAME_VALUE, "Default") \
    X(NOTIFICATION_CHANNEL_LOCAL_NOTIFICATION_ID_KEY, "com.ea.nimble.NimbleLocalNotifications.channel.id") \
    X(NOTIFICATION_CHANNEL_PUSHTNG_ID_KEY, "com.ea.nimble.pushtng.channel.id") \
    X(NOTIFICATION_COMPONENT_INDEPENDENT_SETUP_FINISHED, "nimble.notification.componentIndependentSetupFinished") \
    X(NOTIFICATION_DICTIONARY_KEY_DETAIL_ERROR, "detailError") \
    X(NOTIFICATION_DICTIONARY_KEY_ERROR, "error") \
    X(NOTIFICATION_DICTIONARY_KEY_RESULT, "result") \
    X(NOTIFICATION_DICTIONARY_RESULT_FAIL, "0") \
    X(NOTIFICATION_DICTIONARY_RESULT_SUCCESS, "1") \
    X(NOTIFICATION_LANGUAGE_CHANGE, "nimble.notification.languageChange") \
    X(NOTIFICATION_LOGIN_STATUS_CHANGE, "nimble.notification.loginStatusChange") \
    X(NOTIFICATION_NETWORK_STATUS_CHANGE, "nimble.notification.networkStatusChange") \

// com.ea.nimble.Global: SDK-wide constants (notification names, dictionary keys, versions).
class NimbleGlobal : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/Global")
#define X(n, v) static JStr n;
    NIMBLE_GLOBALS(X)
#undef X
};
#define X(n, v) JStr NimbleGlobal::n = std::make_shared<JString>(v);
NIMBLE_GLOBALS(X)
#undef X

// com.ea.nimble.NimbleApplicationConfiguration: the manifest's <meta-data>, i.e. the same key=value list the
// engine receives as its plist. aapt stores literal values typed (boolean, int, float, string) and the Bundle
// getters only return a value of their own type, so e.g. getConfigValueAsString() of an int key is null.
struct ConfigValue {
    enum Type { STRING, BOOLEAN, INT, FLOAT } type = STRING;
    std::string text;
};
const std::map<std::string, ConfigValue>& appConfig() {
    static std::map<std::string, ConfigValue> cfg;
    static std::once_flag once;
    std::call_once(once, [] {
        std::ifstream f(HostPaths::root() + "game/plist.txt");
        std::string line;
        while(std::getline(f, line)) {
            if(!line.empty() && line.back() == '\r')
                line.pop_back();
            auto eq = line.find('=');
            if(eq == std::string::npos || eq == 0)
                continue;
            ConfigValue v;
            v.text = line.substr(eq + 1);
            const std::string& t = v.text;
            bool digits = !t.empty() && t.find_first_not_of("0123456789", t[0] == '-' ? 1 : 0) == std::string::npos &&
                          t != "-";
            bool number = !t.empty() && t.find_first_not_of("0123456789.-+eE") == std::string::npos &&
                          t.find_first_of("0123456789") != std::string::npos;
            if(t == "true" || t == "false")
                v.type = ConfigValue::BOOLEAN;
            else if(digits)
                v.type = ConfigValue::INT;
            else if(number)
                v.type = ConfigValue::FLOAT;
            cfg[line.substr(0, eq)] = v;
        }
        Log::debug(TAG, "application configuration: %zu values", cfg.size());
    });
    return cfg;
}
const ConfigValue* configValue(const JStr& key) {
    auto& cfg = appConfig();
    auto it = cfg.find(str(key));
    return it == cfg.end() ? nullptr : &it->second;
}

class NimbleApplicationConfiguration : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/NimbleApplicationConfiguration")
    static JBoolean configValueExists(JStr key) { return configValue(key) != nullptr; }
    static JStr getString(JStr key) {
        auto v = configValue(key);
        return v && v->type == ConfigValue::STRING ? str(v->text) : nullptr;
    }
    static JStr getStringDefault(JStr key, JStr) { return getString(key); }
    static JInt getInt(JStr key) {
        auto v = configValue(key);
        return v && v->type == ConfigValue::INT ? (JInt)std::strtol(v->text.c_str(), nullptr, 10) : 0;
    }
    static JInt getIntDefault(JStr key, JInt) { return getInt(key); }
    // Bundle.getDouble() doesn't return Float values, and the manifest only holds floats: 0 like on a phone.
    static JDouble getDouble(JStr) { return 0; }
    static JDouble getDoubleDefault(JStr, JDouble) { return 0; }
    static JBoolean getBoolean(JStr key) {
        auto v = configValue(key);
        return v && v->type == ConfigValue::BOOLEAN && v->text == "true";
    }
    static JBoolean getBooleanDefault(JStr key, JBoolean) { return getBoolean(key); }
};

// =============================================================================================================
// Base / BaseCore / Utility
std::once_flag g_coreOnce;
void ensureCore() {
    std::call_once(g_coreOnce, [] {
        // BaseCore.initialize(): core components, then the optional ones that exist in this build.
        g_components.registerComponent(g_appEnv, g_appEnv->componentId());
        g_components.registerComponent(g_log, g_log->componentId());
        g_components.registerComponent(g_persistence, g_persistence->componentId());
        g_components.registerComponent(g_network, g_network->componentId());
        g_components.registerComponent(g_synergyIds, g_synergyIds->componentId());
        g_components.registerComponent(g_synergyEnv, g_synergyEnv->componentId());
        g_components.registerComponent(g_synergyNetwork, g_synergyNetwork->componentId());
        g_components.registerComponent(g_telemetry, g_telemetry->componentId());
        g_components.registerComponent(g_localNotifications, g_localNotifications->componentId());
        g_components.registerComponent(g_tracking, g_tracking->componentId());
        g_components.registerComponent(g_cppLifecycle, g_cppLifecycle->componentId());
        // NimbleCppComponentRegistrar.initialize(): itself, then the engine components queued by register().
        g_components.registerComponent(g_registrar, g_registrar->componentId());
        std::vector<std::pair<std::string, std::shared_ptr<NimbleCppComponent>>> pending;
        {
            std::lock_guard<std::mutex> l(g_registrarMutex);
            g_registrarReady = true;
            pending.swap(g_pendingCpp);
        }
        for(auto& p : pending)
            g_components.registerComponent(p.second, p.first);
    });
}

class BaseStatics : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/Base")
    static std::shared_ptr<NimbleComponent> getComponent(JStr id) {
        ensureCore();
        return g_components.get(str(id));
    }
    static std::shared_ptr<JArray<JObject>> getComponentList(JStr prefix) {
        ensureCore();
        auto list = g_components.withPrefix(str(prefix));
        auto a = std::make_shared<JArray<JObject>>((JInt)list.size());
        for(size_t i = 0; i < list.size(); i++)
            (*a)[(JInt)i] = list[i];
        return a;
    }
    static std::shared_ptr<NimbleConfiguration> getConfiguration() { return NimbleConfiguration::LIVE; }
    static void registerComponent(std::shared_ptr<NimbleComponent> c, JStr id) {
        ensureCore();
        g_components.registerComponent(c, str(id));
    }
    static void restartWithConfiguration(std::shared_ptr<NimbleConfiguration>) {}
    static void setupNimble() { ensureCore(); }
    static void teardownNimble() {}
};

class UtilityStatics : public JObject {
public:
    DEFINE_CLASS_NAME("com/ea/nimble/Utility")
    static void registerReceiver(JStr action, std::shared_ptr<BroadcastReceiver> r) { nimble::registerReceiver(str(action), r); }
    static void unregisterReceiver(std::shared_ptr<BroadcastReceiver> r) { nimble::unregisterReceiver(r); }
    static void sendBroadcast0(JStr action) { nimble::sendBroadcast(str(action)); }
    static void sendBroadcastMap(JStr action, std::shared_ptr<JavaMap> m) {
        std::vector<std::pair<std::string, JObj>> v;
        if(m)
            for(auto& e : m->entries)
                v.emplace_back(JavaStd::toString(e.first), e.second);
        sendBroadcastValues(str(action), std::move(v));
    }
    static JStr convertObjectToJSONString(JObj o) { return str(javaToJson(o).dump()); }
    static std::shared_ptr<JavaMap> convertJSONObjectStringToMap(JStr s) {
        try {
            json j = json::parse(str(s));
            return std::dynamic_pointer_cast<JavaMap>(jsonToJava(j));
        } catch(std::exception&) {
            return nullptr;
        }
    }
    static JStr getUTCDateStringFormat(std::shared_ptr<JavaDate> d) {
        if(!d)
            return str("");
        time_t t = (time_t)(d->ms / 1000);
        struct tm tm;
        gmtime_r(&t, &tm);
        char buf[32];
        strftime(buf, sizeof(buf), "%Y%m%d_%H%M%S", &tm);
        return str(buf);
    }
    static JStr bytesToHexString(std::shared_ptr<JByteArray> b) {
        if(!b)
            return nullptr;
        std::string r;
        static const char* h = "0123456789abcdef";
        auto p = (const unsigned char*)b->getArray();
        for(JInt i = 0; i < b->getSize(); i++) {
            r += h[p[i] >> 4];
            r += h[p[i] & 15];
        }
        return str(r);
    }
    static JBoolean validString(JStr s) { return s && !s->asStdString().empty(); }
    static JStr safeString(JStr s) { return s ? s : str(""); }
    static JBoolean stringsAreEquivalent(JStr a, JStr b) {
        if(!a || !b)
            return a == b;
        return a->asStdString() == b->asStdString();
    }
    // Utility.readFile(): an asset of the APK as text, or null if it doesn't exist.
    static JStr readFile(JStr name) {
        std::string out;
        if(!GameJava::readApkAsset(str(name), out))
            return nullptr;
        return str(out);
    }
    static JStr readStringFromStream(std::shared_ptr<JavaInputStream> in) {
        if(!in)
            return nullptr;
        std::string s(in->data.begin() + (long)std::min(in->pos, in->data.size()), in->data.end());
        in->pos = in->data.size();
        return str(s);
    }
};

}  // namespace nimble

// =============================================================================================================
// Descriptors
namespace nimble {
using namespace FakeJni;

#define ENUM_DESC(Cls, ...) BEGIN_NATIVE_DESCRIPTOR(Cls) __VA_ARGS__ END_NATIVE_DESCRIPTOR
#define SF(Cls, n) {Field<&Cls::n>{}, #n, JFieldID::PUBLIC | JFieldID::STATIC},
ENUM_DESC(HttpMethod, SF(HttpMethod, GET) SF(HttpMethod, HEAD) SF(HttpMethod, POST) SF(HttpMethod, PUT) SF(HttpMethod, DELETE))
ENUM_DESC(NetworkStatus, SF(NetworkStatus, UNKNOWN) SF(NetworkStatus, NONE) SF(NetworkStatus, DEAD) SF(NetworkStatus, OK))
ENUM_DESC(PersistenceStorage, SF(PersistenceStorage, DOCUMENT) SF(PersistenceStorage, CACHE) SF(PersistenceStorage, TEMP))
ENUM_DESC(MergePolicy, SF(MergePolicy, OVERWRITE) SF(MergePolicy, SOURCE_FIRST) SF(MergePolicy, TARGET_FIRST))
ENUM_DESC(NimbleConfiguration,
          SF(NimbleConfiguration, UNKNOWN) SF(NimbleConfiguration, INTEGRATION) SF(NimbleConfiguration, STAGE)
              SF(NimbleConfiguration, LIVE) SF(NimbleConfiguration, CUSTOMIZED) SF(NimbleConfiguration, MANUAL)
                  {Function<&NimbleConfiguration::fromName>{}, "fromName"},
          {Function<&NimbleConfiguration::configToString>{}, "toString"}, )
ENUM_DESC(ErrorCode,
          SF(ErrorCode, UNKNOWN) SF(ErrorCode, SYSTEM_UNEXPECTED) SF(ErrorCode, NOT_READY) SF(ErrorCode, UNSUPPORTED)
              SF(ErrorCode, NOT_AVAILABLE) SF(ErrorCode, NOT_IMPLEMENTED) SF(ErrorCode, MISSING_CALLBACK)
                  SF(ErrorCode, INVALID_ARGUMENT) SF(ErrorCode, NETWORK_UNSUPPORTED_CONNECTION_TYPE)
                      SF(ErrorCode, NETWORK_NO_CONNECTION) SF(ErrorCode, NETWORK_UNREACHABLE)
                          SF(ErrorCode, NETWORK_OVERSIZE_DATA) SF(ErrorCode, NETWORK_OPERATION_CANCELLED)
                              SF(ErrorCode, NETWORK_INVALID_SERVER_RESPONSE) SF(ErrorCode, NETWORK_TIMEOUT)
                                  SF(ErrorCode, NETWORK_CONNECTION_ERROR) SF(ErrorCode, SYNERGY_SERVER_FULL)
                                      SF(ErrorCode, SYNERGY_GET_DIRECTION_TIMEOUT)
                                          SF(ErrorCode, SYNERGY_GET_EA_DEVICE_ID_FAILURE)
                                              SF(ErrorCode, SYNERGY_VALIDATE_EA_DEVICE_ID_FAILURE)
                                                  SF(ErrorCode, SYNERGY_GET_ANONYMOUS_ID_FAILURE)
                                                      SF(ErrorCode, SYNERGY_ENVIRONMENT_UPDATE_FAILURE)
                                                          SF(ErrorCode, SYNERGY_PURCHASE_VERIFICATION_FAILURE)
                                                              SF(ErrorCode, SYNERGY_GET_NONCE_FAILURE)
                                                                  SF(ErrorCode, SYNERGY_GET_AGE_COMPLIANCE_FAILURE)
                                                                      {Function<&ErrorCode::intValue>{}, "intValue"}, )
#undef SF
#undef ENUM_DESC

BEGIN_NATIVE_DESCRIPTOR(NimbleError){Field<&NimbleError::ERROR_DOMAIN>{}, "ERROR_DOMAIN", JFieldID::PUBLIC | JFieldID::STATIC},
    {Constructor<NimbleError>{}},
    {Constructor<NimbleError, JStr, JInt, JStr>{}},
    {Constructor<NimbleError, JStr, JInt, JStr, std::shared_ptr<JavaThrowable>>{}},
    {Constructor<NimbleError, std::shared_ptr<ErrorCode>, JStr>{}},
    {Constructor<NimbleError, std::shared_ptr<ErrorCode>, JStr, std::shared_ptr<JavaThrowable>>{}},
    {Function<&NimbleError::getDomain>{}, "getDomain"},
    {Function<&NimbleError::getCode>{}, "getCode"},
    {Function<&NimbleError::isError>{}, "isError"},
    {Function<&NimbleError::getCause>{}, "getCause"},
    {Function<&NimbleError::errorToString>{}, "toString"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(SynergyServerError){Field<&SynergyServerError::ERROR_DOMAIN>{}, "ERROR_DOMAIN", JFieldID::PUBLIC | JFieldID::STATIC},
    {Constructor<SynergyServerError>{}},
    {Constructor<SynergyServerError, JInt, JStr>{}},
    {Constructor<SynergyServerError, JInt, JStr, std::shared_ptr<JavaThrowable>>{}},
    {Function<&SynergyServerError::isServerError>{}, "isError"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(HttpError){Field<&HttpError::ERROR_DOMAIN>{}, "ERROR_DOMAIN", JFieldID::PUBLIC | JFieldID::STATIC},
    {Constructor<HttpError, JInt, JStr>{}},
    {Constructor<HttpError, JInt, JStr, std::shared_ptr<JavaThrowable>>{}},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(SynergyIdManagerError){Field<&SynergyIdManagerError::ERROR_DOMAIN>{}, "ERROR_DOMAIN", JFieldID::PUBLIC | JFieldID::STATIC},
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(NimbleGlobal)
#define X(n, v) {Field<&NimbleGlobal::n>{}, #n, JFieldID::PUBLIC | JFieldID::STATIC},
NIMBLE_GLOBALS(X)
#undef X
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(NimbleApplicationConfiguration){Function<&NimbleApplicationConfiguration::configValueExists>{}, "configValueExists"},
    {Function<&NimbleApplicationConfiguration::getString>{}, "getConfigValueAsString"},
    {Function<&NimbleApplicationConfiguration::getStringDefault>{}, "getConfigValueAsString"},
    {Function<&NimbleApplicationConfiguration::getInt>{}, "getConfigValueAsInt"},
    {Function<&NimbleApplicationConfiguration::getIntDefault>{}, "getConfigValueAsInt"},
    {Function<&NimbleApplicationConfiguration::getDouble>{}, "getConfigValueAsDouble"},
    {Function<&NimbleApplicationConfiguration::getDoubleDefault>{}, "getConfigValueAsDouble"},
    {Function<&NimbleApplicationConfiguration::getBoolean>{}, "getConfigValueAsBoolean"},
    {Function<&NimbleApplicationConfiguration::getBooleanDefault>{}, "getConfigValueAsBoolean"},
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(BroadcastReceiver)
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(NetworkConnectionCallback)
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(SynergyNetworkConnectionCallback)
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(SynergyRequestPreparingCallback)
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(SafetyNetAttestationCallback)
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(BaseNativeCallback){Constructor<BaseNativeCallback, JInt>{}},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(LambdaNetworkCallback)
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(LogCallback)
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(LogNativeCallback){Constructor<LogNativeCallback, JInt>{}},
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(NimbleComponent){Function<&NimbleComponent::getComponentId>{}, "getComponentId"},
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(Persistence){Function<&Persistence::getValue>{}, "getValue"},
    {Function<&Persistence::setValue>{}, "setValue"},
    {Function<&Persistence::getStringValue>{}, "getStringValue"},
    {Function<&Persistence::getBoolValue>{}, "getBoolValue"},
    {Function<&Persistence::hasKey>{}, "hasKey"},
    {Function<&Persistence::addEntries>{}, "addEntries"},
    {Function<&Persistence::addEntriesFromMap>{}, "addEntriesFromMap"},
    {Function<&Persistence::clean>{}, "clean"},
    {Function<&Persistence::synchronize>{}, "synchronize"},
    {Function<&Persistence::getIdentifier>{}, "getIdentifier"},
    {Function<&Persistence::getStorage>{}, "getStorage"},
    {Function<&Persistence::setBackUp>{}, "setBackUp"},
    {Function<&Persistence::getBackUp>{}, "getBackUp"},
    {Function<&Persistence::setEncryption>{}, "setEncryption"},
    {Function<&Persistence::getEncryption>{}, "getEncryption"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(IPersistenceService){Function<&IPersistenceService::getPersistence>{}, "getPersistence"},
    {Function<&IPersistenceService::cleanPersistenceReference>{}, "cleanPersistenceReference"},
    {Function<&IPersistenceService::removePersistence>{}, "removePersistence"},
    {Function<&IPersistenceService::migratePersistence>{}, "migratePersistence"},
    {Function<&IPersistenceService::wipeAllDataAndForceTerminate>{}, "wipeAllDataAndForceTerminate"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(PersistenceServiceImpl)
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(PersistenceServiceStatics){Function<&PersistenceServiceStatics::getComponent>{}, "getComponent"},
    {Function<&PersistenceServiceStatics::getAppPersistence>{}, "getAppPersistence"},
    {Function<&PersistenceServiceStatics::getPersistenceForNimbleComponent>{}, "getPersistenceForNimbleComponent"},
    {Function<&PersistenceServiceStatics::removePersistenceForNimbleComponent>{}, "removePersistenceForNimbleComponent"},
    {Function<&PersistenceServiceStatics::cleanReferenceToPersistence>{}, "cleanReferenceToPersistence"},
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(ILog){Function<&ILog::getThresholdLevel>{}, "getThresholdLevel"},
    {Function<&ILog::setThresholdLevel>{}, "setThresholdLevel"},
    {Function<&ILog::getLogFilePath>{}, "getLogFilePath"},
    {Function<&ILog::setLogCallback>{}, "setLogCallback"},
    {Function<&ILog::writeWithTitle>{}, "writeWithTitle"},
    {Function<&ILog::writeWithSource>{}, "writeWithSource"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(LogImpl)
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(LogStatics){Function<&LogStatics::getComponent>{}, "getComponent"},
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(IHttpRequest){Function<&IHttpRequest::getUrl>{}, "getUrl"},
    {Function<&IHttpRequest::getMethod>{}, "getMethod"},
    {Function<&IHttpRequest::getData>{}, "getData"},
    {Function<&IHttpRequest::getHeaders>{}, "getHeaders"},
    {Function<&IHttpRequest::getTimeout>{}, "getTimeout"},
    {Function<&IHttpRequest::getTargetFilePath>{}, "getTargetFilePath"},
    {Function<&IHttpRequest::getRunInBackground>{}, "getRunInBackground"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(HttpRequest){Constructor<HttpRequest>{}},
    {Constructor<HttpRequest, std::shared_ptr<JavaURL>>{}},
    {Field<&IHttpRequest::url>{}, "url"},
    {Field<&IHttpRequest::method>{}, "method"},
    {Field<&IHttpRequest::data>{}, "data"},
    {Field<&IHttpRequest::headers>{}, "headers"},
    {Field<&IHttpRequest::timeout>{}, "timeout"},
    {Field<&IHttpRequest::targetFilePath>{}, "targetFilePath"},
    {Field<&IHttpRequest::runInBackground>{}, "runInBackground"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(IHttpResponse){Function<&IHttpResponse::getDataStream>{}, "getDataStream"},
    {Function<&IHttpResponse::getDownloadedContentLength>{}, "getDownloadedContentLength"},
    {Function<&IHttpResponse::getError>{}, "getError"},
    {Function<&IHttpResponse::getExpectedContentLength>{}, "getExpectedContentLength"},
    {Function<&IHttpResponse::getHeaders>{}, "getHeaders"},
    {Function<&IHttpResponse::getLastModified>{}, "getLastModified"},
    {Function<&IHttpResponse::getStatusCode>{}, "getStatusCode"},
    {Function<&IHttpResponse::getUrl>{}, "getUrl"},
    {Function<&IHttpResponse::isCompleted>{}, "isCompleted"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(HttpResponse){Field<&IHttpResponse::statusCode>{}, "statusCode"},
    {Field<&IHttpResponse::expectedContentLength>{}, "expectedContentLength"},
    {Field<&IHttpResponse::downloadedContentLength>{}, "downloadedContentLength"},
    {Field<&IHttpResponse::lastModified>{}, "lastModified"},
    {Field<&IHttpResponse::isCompleted_>{}, "isCompleted"},
    {Field<&IHttpResponse::url>{}, "url"},
    {Field<&IHttpResponse::headers>{}, "headers"},
    {Field<&IHttpResponse::error>{}, "error"},
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(NetworkConnectionHandle){Function<&NetworkConnectionHandle::cancel>{}, "cancel"},
    {Function<&NetworkConnectionHandle::waitOn>{}, "waitOn"},
    {Function<&NetworkConnectionHandle::getCompletionCallback>{}, "getCompletionCallback"},
    {Function<&NetworkConnectionHandle::getHeaderCallback>{}, "getHeaderCallback"},
    {Function<&NetworkConnectionHandle::getProgressCallback>{}, "getProgressCallback"},
    {Function<&NetworkConnectionHandle::setCompletionCallback>{}, "setCompletionCallback"},
    {Function<&NetworkConnectionHandle::setHeaderCallback>{}, "setHeaderCallback"},
    {Function<&NetworkConnectionHandle::setProgressCallback>{}, "setProgressCallback"},
    {Function<&NetworkConnectionHandle::getRequest>{}, "getRequest"},
    {Function<&NetworkConnectionHandle::getResponse>{}, "getResponse"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(NetworkConnection)
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(IOperationalTelemetryDispatch){Function<&IOperationalTelemetryDispatch::getEvents>{}, "getEvents"},
    {Function<&IOperationalTelemetryDispatch::getMaxEventCount>{}, "getMaxEventCount"},
    {Function<&IOperationalTelemetryDispatch::logEvent>{}, "logEvent"},
    {Function<&IOperationalTelemetryDispatch::setMaxEventCount>{}, "setMaxEventCount"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(OperationalTelemetryDispatchImpl)
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(INetwork){Function<&INetwork::forceRedetectNetworkStatus>{}, "forceRedetectNetworkStatus"},
    {Function<&INetwork::getStatus>{}, "getStatus"},
    {Function<&INetwork::isNetworkWifi>{}, "isNetworkWifi"},
    {Function<&INetwork::sendDeleteRequest>{}, "sendDeleteRequest"},
    {Function<&INetwork::sendGetRequest>{}, "sendGetRequest"},
    {Function<&INetwork::sendPostRequest>{}, "sendPostRequest"},
    {Function<&INetwork::sendRequest>{}, "sendRequest"},
    {Function<&INetwork::sendRequestOT>{}, "sendRequest"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(NetworkImpl)
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(NetworkStatics){Function<&NetworkStatics::getComponent>{}, "getComponent"},
    {Function<&NetworkStatics::generateParameterString>{}, "generateParameterString"},
    {Function<&NetworkStatics::generateURL>{}, "generateURL"},
    {Function<&NetworkStatics::getHttpProxy>{}, "getHttpProxy"},
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(IApplicationEnvironment){Function<&IApplicationEnvironment::getAdvertisingId>{}, "getAdvertisingId"},
    {Function<&IApplicationEnvironment::getAgeCompliance>{}, "getAgeCompliance"},
    {Function<&IApplicationEnvironment::getAndroidId>{}, "getAndroidId"},
    {Function<&IApplicationEnvironment::getApplicationBundleId>{}, "getApplicationBundleId"},
    {Function<&IApplicationEnvironment::getApplicationLanguageCode>{}, "getApplicationLanguageCode"},
    {Function<&IApplicationEnvironment::getApplicationName>{}, "getApplicationName"},
    {Function<&IApplicationEnvironment::getApplicationVersion>{}, "getApplicationVersion"},
    {Function<&IApplicationEnvironment::getCachePath>{}, "getCachePath"},
    {Function<&IApplicationEnvironment::getCarrier>{}, "getCarrier"},
    {Function<&IApplicationEnvironment::getCurrencyCode>{}, "getCurrencyCode"},
    {Function<&IApplicationEnvironment::getDeviceBrand>{}, "getDeviceBrand"},
    {Function<&IApplicationEnvironment::getDeviceCodename>{}, "getDeviceCodename"},
    {Function<&IApplicationEnvironment::getDeviceFingerprint>{}, "getDeviceFingerprint"},
    {Function<&IApplicationEnvironment::getDeviceManufacturer>{}, "getDeviceManufacturer"},
    {Function<&IApplicationEnvironment::getDeviceModel>{}, "getDeviceModel"},
    {Function<&IApplicationEnvironment::getDeviceString>{}, "getDeviceString"},
    {Function<&IApplicationEnvironment::getDocumentPath>{}, "getDocumentPath"},
    {Function<&IApplicationEnvironment::getGameSpecifiedPlayerId>{}, "getGameSpecifiedPlayerId"},
    {Function<&IApplicationEnvironment::getGoogleAdvertisingId>{}, "getGoogleAdvertisingId"},
    {Function<&IApplicationEnvironment::getIadAttribution>{}, "getIadAttribution"},
    {Function<&IApplicationEnvironment::getOsVersion>{}, "getOsVersion"},
    {Function<&IApplicationEnvironment::getParameter>{}, "getParameter"},
    {Function<&IApplicationEnvironment::getPlayerIdMap>{}, "getPlayerIdMap"},
    {Function<&IApplicationEnvironment::getShortApplicationLanguageCode>{}, "getShortApplicationLanguageCode"},
    {Function<&IApplicationEnvironment::getTempPath>{}, "getTempPath"},
    {Function<&IApplicationEnvironment::isAppCracked>{}, "isAppCracked"},
    {Function<&IApplicationEnvironment::isDeviceRooted>{}, "isDeviceRooted"},
    {Function<&IApplicationEnvironment::isLimitAdTrackingEnabled>{}, "isLimitAdTrackingEnabled"},
    {Function<&IApplicationEnvironment::refreshAgeCompliance>{}, "refreshAgeCompliance"},
    {Function<&IApplicationEnvironment::requestSafetyNetAttestation>{}, "requestSafetyNetAttestation"},
    {Function<&IApplicationEnvironment::setApplicationLanguageCode>{}, "setApplicationLanguageCode"},
    {Function<&IApplicationEnvironment::setGameSpecifiedPlayerId>{}, "setGameSpecifiedPlayerId"},
    {Function<&IApplicationEnvironment::setPlayerId>{}, "setPlayerId"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(ApplicationEnvironmentImpl)
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(ApplicationEnvironmentStatics){Function<&ApplicationEnvironmentStatics::getComponent>{}, "getComponent"},
    {Function<&ApplicationEnvironmentStatics::isMainApplicationRunning>{}, "isMainApplicationRunning"},
    {Function<&ApplicationEnvironmentStatics::isMainApplicationActive>{}, "isMainApplicationActive"},
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(IJsonData){Function<&IJsonData::getData>{}, "getData"},
    {Function<&IJsonData::size>{}, "size"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(ISynergyRequest){Function<&ISynergyRequest::getApi>{}, "getApi"},
    {Function<&ISynergyRequest::getBaseUrl>{}, "getBaseUrl"},
    {Function<&ISynergyRequest::getHttpRequest>{}, "getHttpRequest"},
    {Function<&ISynergyRequest::getJsonData>{}, "getJsonData"},
    {Function<&ISynergyRequest::getUrlParameters>{}, "getUrlParameters"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(SynergyRequest){Constructor<SynergyRequest, JStr, std::shared_ptr<HttpMethod>, std::shared_ptr<SynergyRequestPreparingCallback>>{}},
    {Function<&SynergyRequest::getMethod>{}, "getMethod"},
    {Function<&SynergyRequest::setMethod>{}, "setMethod"},
    {Function<&SynergyRequest::send>{}, "send"},
    {Field<&ISynergyRequest::api>{}, "api"},
    {Field<&ISynergyRequest::baseUrl>{}, "baseUrl"},
    {Field<&ISynergyRequest::httpRequest>{}, "httpRequest"},
    {Field<&ISynergyRequest::jsonData>{}, "jsonData"},
    {Field<&ISynergyRequest::prepareRequestCallback>{}, "prepareRequestCallback"},
    {Field<&ISynergyRequest::urlParameters>{}, "urlParameters"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(ISynergyResponse){Function<&ISynergyResponse::getError>{}, "getError"},
    {Function<&ISynergyResponse::getHttpResponse>{}, "getHttpResponse"},
    {Function<&ISynergyResponse::getJsonData>{}, "getJsonData"},
    {Function<&ISynergyResponse::isCompleted>{}, "isCompleted"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(SynergyResponse)
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(SynergyNetworkConnectionHandle){Function<&SynergyNetworkConnectionHandle::cancel>{}, "cancel"},
    {Function<&SynergyNetworkConnectionHandle::waitOn>{}, "waitOn"},
    {Function<&SynergyNetworkConnectionHandle::getCompletionCallback>{}, "getCompletionCallback"},
    {Function<&SynergyNetworkConnectionHandle::getHeaderCallback>{}, "getHeaderCallback"},
    {Function<&SynergyNetworkConnectionHandle::getProgressCallback>{}, "getProgressCallback"},
    {Function<&SynergyNetworkConnectionHandle::setCompletionCallback>{}, "setCompletionCallback"},
    {Function<&SynergyNetworkConnectionHandle::setHeaderCallback>{}, "setHeaderCallback"},
    {Function<&SynergyNetworkConnectionHandle::setProgressCallback>{}, "setProgressCallback"},
    {Function<&SynergyNetworkConnectionHandle::getRequest>{}, "getRequest"},
    {Function<&SynergyNetworkConnectionHandle::getResponse>{}, "getResponse"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(SynergyNetworkConnection)
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(ISynergyEnvironment){Function<&ISynergyEnvironment::checkAndInitiateSynergyEnvironmentUpdate>{}, "checkAndInitiateSynergyEnvironmentUpdate"},
    {Function<&ISynergyEnvironment::getEADeviceId>{}, "getEADeviceId"},
    {Function<&ISynergyEnvironment::getEAHardwareId>{}, "getEAHardwareId"},
    {Function<&ISynergyEnvironment::getGosMdmAppKey>{}, "getGosMdmAppKey"},
    {Function<&ISynergyEnvironment::getLatestAppVersionCheckResult>{}, "getLatestAppVersionCheckResult"},
    {Function<&ISynergyEnvironment::getNexusClientId>{}, "getNexusClientId"},
    {Function<&ISynergyEnvironment::getNexusClientSecret>{}, "getNexusClientSecret"},
    {Function<&ISynergyEnvironment::getProductId>{}, "getProductId"},
    {Function<&ISynergyEnvironment::getSellId>{}, "getSellId"},
    {Function<&ISynergyEnvironment::getServerUrlWithKey>{}, "getServerUrlWithKey"},
    {Function<&ISynergyEnvironment::getSynergyDirectorServerUrl>{}, "getSynergyDirectorServerUrl"},
    {Function<&ISynergyEnvironment::getSynergyId>{}, "getSynergyId"},
    {Function<&ISynergyEnvironment::getTrackingPostInterval>{}, "getTrackingPostInterval"},
    {Function<&ISynergyEnvironment::isDataAvailable>{}, "isDataAvailable"},
    {Function<&ISynergyEnvironment::isFeatureDisabled>{}, "isFeatureDisabled"},
    {Function<&ISynergyEnvironment::isUpdateInProgress>{}, "isUpdateInProgress"},
    {Function<&ISynergyEnvironment::setServerUrl>{}, "setServerUrl"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(SynergyEnvironmentImpl)
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(SynergyEnvironmentStatics){Function<&SynergyEnvironmentStatics::getComponent>{}, "getComponent"},
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(ISynergyIdManager){Function<&ISynergyIdManager::getAnonymousSynergyId>{}, "getAnonymousSynergyId"},
    {Function<&ISynergyIdManager::getSynergyId>{}, "getSynergyId"},
    {Function<&ISynergyIdManager::login>{}, "login"},
    {Function<&ISynergyIdManager::logout>{}, "logout"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(SynergyIdManagerImpl)
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(SynergyIdManagerStatics){Function<&SynergyIdManagerStatics::getComponent>{}, "getComponent"},
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(ISynergyNetwork){Function<&ISynergyNetwork::sendGetRequest>{}, "sendGetRequest"},
    {Function<&ISynergyNetwork::sendPostRequest>{}, "sendPostRequest"},
    {Function<&ISynergyNetwork::sendPostRequestHeaders>{}, "sendPostRequest"},
    {Function<&ISynergyNetwork::sendRequest>{}, "sendRequest"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(SynergyNetworkImpl)
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(SynergyNetworkStatics){Function<&SynergyNetworkStatics::getComponent>{}, "getComponent"},
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(ITracking){Function<&ITracking::addCustomSessionData>{}, "addCustomSessionData"},
    {Function<&ITracking::clearCustomSessionData>{}, "clearCustomSessionData"},
    {Function<&ITracking::getEnable>{}, "getEnable"},
    {Function<&ITracking::getPostEnable>{}, "getPostEnable"},
    {Function<&ITracking::getSessionId>{}, "getSessionId"},
    {Function<&ITracking::logEvent>{}, "logEvent"},
    {Function<&ITracking::removeCustomSessionData>{}, "removeCustomSessionData"},
    {Function<&ITracking::setEnable>{}, "setEnable"},
    {Function<&ITracking::setPostEnable>{}, "setPostEnable"},
    {Function<&ITracking::setTrackingAttribute>{}, "setTrackingAttribute"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(TrackingImpl){Function<&TrackingImpl::getComponent>{}, "getComponent"},
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(INimbleLocalNotifications)
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(NimbleLocalNotificationsImpl)
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(NimbleLocalNotificationsStatics){Function<&NimbleLocalNotificationsStatics::getComponent>{}, "getComponent"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(IApplicationLifecycle)
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(ApplicationLifecycleImpl)
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(ApplicationLifecycleStatics){Function<&ApplicationLifecycleStatics::getComponent>{}, "getComponent"},
    {Function<&ApplicationLifecycleStatics::onBackPressed>{}, "onBackPressed"},
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(NimbleCppComponent)
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(NimbleCppComponentRegistrar){Function<&NimbleCppComponentRegistrar::registerNative>{}, "register"},
    {Function<&NimbleCppComponentRegistrar::getComponentIdOf>{}, "getComponentId"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(NimbleCppApplicationLifeCycle){Function<&NimbleCppApplicationLifeCycle::onBackPressed>{}, "onBackPressed"},
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(BaseStatics){Function<&BaseStatics::getComponent>{}, "getComponent"},
    {Function<&BaseStatics::getComponentList>{}, "getComponentList"},
    {Function<&BaseStatics::getConfiguration>{}, "getConfiguration"},
    {Function<&BaseStatics::registerComponent>{}, "registerComponent"},
    {Function<&BaseStatics::restartWithConfiguration>{}, "restartWithConfiguration"},
    {Function<&BaseStatics::setupNimble>{}, "setupNimble"},
    {Function<&BaseStatics::teardownNimble>{}, "teardownNimble"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(UtilityStatics){Function<&UtilityStatics::registerReceiver>{}, "registerReceiver"},
    {Function<&UtilityStatics::unregisterReceiver>{}, "unregisterReceiver"},
    {Function<&UtilityStatics::sendBroadcast0>{}, "sendBroadcast"},
    {Function<&UtilityStatics::sendBroadcastMap>{}, "sendBroadcast"},
    {Function<&UtilityStatics::sendBroadcastMap>{}, "sendBroadcastSerializable"},
    {Function<&UtilityStatics::convertObjectToJSONString>{}, "convertObjectToJSONString"},
    {Function<&UtilityStatics::convertJSONObjectStringToMap>{}, "convertJSONObjectStringToMap"},
    {Function<&UtilityStatics::getUTCDateStringFormat>{}, "getUTCDateStringFormat"},
    {Function<&UtilityStatics::bytesToHexString>{}, "bytesToHexString"},
    {Function<&UtilityStatics::validString>{}, "validString"},
    {Function<&UtilityStatics::safeString>{}, "safeString"},
    {Function<&UtilityStatics::stringsAreEquivalent>{}, "stringsAreEquivalent"},
    {Function<&UtilityStatics::readStringFromStream>{}, "readStringFromStream"},
    {Function<&UtilityStatics::readFile>{}, "readFile"},
END_NATIVE_DESCRIPTOR

// Java declares some parameters and results with types our C++ signatures can't spell (Serializable, typed
// arrays): register the same implementation under the Java signature too.
void alias(const char* cls, const char* name, const char* fromSig, const char* toSig) {
    auto c = g_vm->findClass(cls);
    if(!c) {
        Log::warn(TAG, "alias: no class %s", cls);
        return;
    }
    std::lock_guard<std::mutex> l(c->mtx);
    for(auto& m : c->methods) {
        if(m->name == name && m->signature == fromSig) {
            auto a = std::make_shared<jnivm::Method>();
            a->name = name;
            a->signature = toSig;
            a->_static = m->_static;
            a->native = m->native;
            a->nativehandle = m->nativehandle;
            c->methods.push_back(a);
            return;
        }
    }
    Log::warn(TAG, "alias: %s.%s%s not found", cls, name, fromSig);
}

}  // namespace nimble

// =============================================================================================================
// Public API
void NimbleJava::registerAll(Baron::Jvm& vm) {
    using namespace nimble;
    g_vm = &vm;
    if(const char* lvl = getenv("THUMBSONS_NIMBLE_LOG"))
        g_logThreshold = atoi(lvl);
    vm.registerClass<HttpMethod>();
    vm.registerClass<NetworkStatus>();
    vm.registerClass<PersistenceStorage>();
    vm.registerClass<MergePolicy>();
    vm.registerClass<NimbleConfiguration>();
    vm.registerClass<ErrorCode>();
    vm.registerClass<NimbleError>();
    vm.registerClass<SynergyServerError>();
    vm.registerClass<HttpError>();
    vm.registerClass<SynergyIdManagerError>();
    vm.registerClass<BroadcastReceiver>();
    vm.registerClass<NetworkConnectionCallback>();
    vm.registerClass<SynergyNetworkConnectionCallback>();
    vm.registerClass<SynergyRequestPreparingCallback>();
    vm.registerClass<SafetyNetAttestationCallback>();
    vm.registerClass<BaseNativeCallback>();
    vm.registerClass<LambdaNetworkCallback>();
    vm.registerClass<LogCallback>();
    vm.registerClass<LogNativeCallback>();
    vm.registerClass<NimbleComponent>();
    vm.registerClass<Persistence>();
    vm.registerClass<IPersistenceService>();
    vm.registerClass<PersistenceServiceImpl>();
    vm.registerClass<PersistenceServiceStatics>();
    vm.registerClass<ILog>();
    vm.registerClass<LogImpl>();
    vm.registerClass<LogStatics>();
    vm.registerClass<IHttpRequest>();
    vm.registerClass<HttpRequest>();
    vm.registerClass<IHttpResponse>();
    vm.registerClass<HttpResponse>();
    vm.registerClass<NetworkConnectionHandle>();
    vm.registerClass<NetworkConnection>();
    vm.registerClass<IOperationalTelemetryDispatch>();
    vm.registerClass<OperationalTelemetryDispatchImpl>();
    vm.registerClass<INetwork>();
    vm.registerClass<NetworkImpl>();
    vm.registerClass<NetworkStatics>();
    vm.registerClass<IApplicationEnvironment>();
    vm.registerClass<ApplicationEnvironmentImpl>();
    vm.registerClass<ApplicationEnvironmentStatics>();
    vm.registerClass<IJsonData>();
    vm.registerClass<ISynergyRequest>();
    vm.registerClass<SynergyRequest>();
    vm.registerClass<ISynergyResponse>();
    vm.registerClass<SynergyResponse>();
    vm.registerClass<SynergyNetworkConnectionHandle>();
    vm.registerClass<SynergyNetworkConnection>();
    vm.registerClass<ISynergyEnvironment>();
    vm.registerClass<SynergyEnvironmentImpl>();
    vm.registerClass<SynergyEnvironmentStatics>();
    vm.registerClass<ISynergyIdManager>();
    vm.registerClass<SynergyIdManagerImpl>();
    vm.registerClass<SynergyIdManagerStatics>();
    vm.registerClass<ISynergyNetwork>();
    vm.registerClass<SynergyNetworkImpl>();
    vm.registerClass<SynergyNetworkStatics>();
    vm.registerClass<ITracking>();
    vm.registerClass<TrackingImpl>();
    vm.registerClass<INimbleLocalNotifications>();
    vm.registerClass<NimbleLocalNotificationsImpl>();
    vm.registerClass<NimbleLocalNotificationsStatics>();
    vm.registerClass<IApplicationLifecycle>();
    vm.registerClass<ApplicationLifecycleImpl>();
    vm.registerClass<ApplicationLifecycleStatics>();
    vm.registerClass<NimbleCppComponent>();
    vm.registerClass<NimbleCppComponentRegistrar>();
    vm.registerClass<NimbleCppApplicationLifeCycle>();
    vm.registerClass<NimbleGlobal>();
    vm.registerClass<NimbleApplicationConfiguration>();
    vm.registerClass<BaseStatics>();
    vm.registerClass<UtilityStatics>();

    alias("com/ea/nimble/Persistence", "getValue", "(Ljava/lang/String;)Ljava/lang/Object;", "(Ljava/lang/String;)Ljava/io/Serializable;");
    alias("com/ea/nimble/Persistence", "setValue", "(Ljava/lang/String;Ljava/lang/Object;)V", "(Ljava/lang/String;Ljava/io/Serializable;)V");
    alias("com/ea/nimble/Base", "getComponentList", "(Ljava/lang/String;)[Ljava/lang/Object;", "(Ljava/lang/String;)[Lcom/ea/nimble/Component;");
    alias("com/ea/nimble/Utility", "sendBroadcastSerializable", "(Ljava/lang/String;Ljava/util/Map;)V", "(Ljava/lang/String;Ljava/util/Map;)V");
}

void NimbleJava::setServerBase(const std::string& base) {
    std::lock_guard<std::mutex> l(nimble::g_configMutex);
    nimble::g_serverBase = base;
}

void NimbleJava::setSymbolResolver(std::function<void*(const char*)> resolve) {
    nimble::g_resolve = std::move(resolve);
}

void NimbleJava::applicationLaunch() {
    using namespace nimble;
    ensureCore();
    // BaseCore.onApplicationLaunch(): setup, "component independent setup finished", restore.
    g_components.setupAll();
    sendBroadcast("nimble.notification.componentIndependentSetupFinished");
    g_components.restoreAll();
    // ApplicationLifecycle.notifyApplicationLaunch() -> NimbleCppApplicationLifeCycle.onApplicationLaunch(Map)
    g_cppLifecycle->call("onApplicationLaunch", true);
}

void NimbleJava::applicationSuspend() {
    using namespace nimble;
    if(g_components.stage() != Stage::READY)
        return;
    g_components.suspendAll();
    g_cppLifecycle->call("onApplicationSuspend", false);
}

void NimbleJava::applicationResume() {
    using namespace nimble;
    if(g_components.stage() != Stage::SUSPEND)
        return;
    g_components.resumeAll();
    g_cppLifecycle->call("onApplicationResume", true);
}

void NimbleJava::applicationQuit() {
    using namespace nimble;
    if(g_components.stage() == Stage::READY)
        g_components.suspendAll();
    g_cppLifecycle->call("onApplicationQuit", false);
}

bool NimbleJava::waitForNetworkIdle(int quietMs, int maxMs) {
    using namespace nimble;
    long long start = steadyMs();
    for(;;) {
        long long now = steadyMs();
        if(g_httpInFlight.load() == 0 && now - g_httpLastDoneMs.load() >= quietMs)
            return true;
        if(now - start >= maxMs)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}
