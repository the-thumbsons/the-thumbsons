#include "java_std.h"
#include <jnivm.h>
#include <cstdio>
#include <chrono>
#include <cstring>

using namespace FakeJni;

namespace JavaStd {

JStr str(const std::string& s) {
    return std::make_shared<JString>(s);
}
std::string str(const JStr& s) {
    return s ? s->asStdString() : std::string();
}

bool equals(const JObj& a, const JObj& b) {
    if(a == b)
        return true;
    if(!a || !b)
        return false;
    if(auto sa = std::dynamic_pointer_cast<JString>(a)) {
        auto sb = std::dynamic_pointer_cast<JString>(b);
        return sb && sa->asStdString() == sb->asStdString();
    }
    if(auto na = std::dynamic_pointer_cast<JavaNumber>(a)) {
        auto nb = std::dynamic_pointer_cast<JavaNumber>(b);
        return nb && na->value() == nb->value();
    }
    if(auto ba = std::dynamic_pointer_cast<JavaBoolean>(a)) {
        auto bb = std::dynamic_pointer_cast<JavaBoolean>(b);
        return bb && ba->v == bb->v;
    }
    if(auto ea = std::dynamic_pointer_cast<JavaEnum>(a)) {
        auto eb = std::dynamic_pointer_cast<JavaEnum>(b);
        return eb && ea->enumName == eb->enumName;
    }
    return false;
}

std::string toString(const JObj& o) {
    if(!o)
        return "null";
    if(auto s = std::dynamic_pointer_cast<JString>(o))
        return s->asStdString();
    if(auto n = std::dynamic_pointer_cast<JavaNumber>(o))
        return n->text();
    if(auto b = std::dynamic_pointer_cast<JavaBoolean>(o))
        return b->v ? "true" : "false";
    if(auto e = std::dynamic_pointer_cast<JavaEnum>(o))
        return e->enumName;
    if(auto u = std::dynamic_pointer_cast<JavaURL>(o))
        return u->url;
    return "<object>";
}

}  // namespace JavaStd

// ---- Map ------------------------------------------------------------------------------------------------
JavaStd::JObj JavaMap::get(JavaStd::JObj k) {
    for(auto& e : entries)
        if(JavaStd::equals(e.first, k))
            return e.second;
    return nullptr;
}
JavaStd::JObj JavaMap::put(JavaStd::JObj k, JavaStd::JObj v) {
    for(auto& e : entries) {
        if(JavaStd::equals(e.first, k)) {
            auto old = e.second;
            e.second = v;
            return old;
        }
    }
    entries.emplace_back(k, v);
    return nullptr;
}
JavaStd::JObj JavaMap::remove(JavaStd::JObj k) {
    for(auto it = entries.begin(); it != entries.end(); ++it) {
        if(JavaStd::equals(it->first, k)) {
            auto old = it->second;
            entries.erase(it);
            return old;
        }
    }
    return nullptr;
}
FakeJni::JBoolean JavaMap::containsKey(JavaStd::JObj k) {
    for(auto& e : entries)
        if(JavaStd::equals(e.first, k))
            return true;
    return false;
}
std::shared_ptr<JavaSet> JavaMap::keySet() {
    auto s = std::make_shared<JavaHashSet>();
    for(auto& e : entries)
        s->items.push_back(e.first);
    return s;
}
std::shared_ptr<JavaSet> JavaMap::entrySet() {
    auto s = std::make_shared<JavaHashSet>();
    for(auto& e : entries) {
        auto me = std::make_shared<JavaMapEntry>();
        me->key = e.first;
        me->value = e.second;
        s->items.push_back(me);
    }
    return s;
}
std::shared_ptr<JavaCollection> JavaMap::values() {
    auto c = std::make_shared<JavaArrayList>();
    for(auto& e : entries)
        c->items.push_back(e.second);
    return c;
}
void JavaMap::putAll(std::shared_ptr<JavaMap> other) {
    if(other)
        for(auto& e : other->entries)
            put(e.first, e.second);
}
std::string JavaMap::getString(const std::string& k) {
    auto v = get(JavaStd::str(k));
    return v ? JavaStd::toString(v) : std::string();
}
void JavaMap::putString(const std::string& k, const std::string& v) {
    put(JavaStd::str(k), JavaStd::str(v));
}

JavaDate::JavaDate() {
    using namespace std::chrono;
    ms = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

// ---- URL ------------------------------------------------------------------------------------------------
namespace {
struct UrlParts {
    std::string protocol, host, path, query;
};
UrlParts splitUrl(const std::string& u) {
    UrlParts p;
    auto s = u.find("://");
    size_t hostStart = 0;
    if(s != std::string::npos) {
        p.protocol = u.substr(0, s);
        hostStart = s + 3;
    }
    auto pathStart = u.find('/', hostStart);
    std::string hostport = u.substr(hostStart, pathStart == std::string::npos ? std::string::npos : pathStart - hostStart);
    p.host = hostport.substr(0, hostport.find(':'));
    if(pathStart != std::string::npos) {
        std::string rest = u.substr(pathStart);
        auto q = rest.find('?');
        p.path = rest.substr(0, q);
        if(q != std::string::npos)
            p.query = rest.substr(q + 1);
    }
    return p;
}
}  // namespace
std::shared_ptr<FakeJni::JString> JavaURL::getHost() { return JavaStd::str(splitUrl(url).host); }
std::shared_ptr<FakeJni::JString> JavaURL::getPath() { return JavaStd::str(splitUrl(url).path); }
std::shared_ptr<FakeJni::JString> JavaURL::getQuery() { return JavaStd::str(splitUrl(url).query); }
std::shared_ptr<FakeJni::JString> JavaURL::getProtocol() { return JavaStd::str(splitUrl(url).protocol); }

// ---- streams --------------------------------------------------------------------------------------------
FakeJni::JInt JavaInputStream::read(std::shared_ptr<FakeJni::JByteArray> b, FakeJni::JInt off, FakeJni::JInt len) {
    if(!b || off < 0 || len <= 0)
        return 0;
    if(pos >= data.size())
        return -1;
    size_t n = std::min<size_t>((size_t)len, data.size() - pos);
    n = std::min<size_t>(n, (size_t)(b->getSize() - off));
    memcpy((uint8_t*)b->getArray() + off, data.data() + pos, n);
    pos += n;
    return (FakeJni::JInt)n;
}
void JavaByteArrayOutputStream::write(std::shared_ptr<FakeJni::JByteArray> b, FakeJni::JInt off, FakeJni::JInt len) {
    if(!b || off < 0 || len <= 0 || off + len > b->getSize())
        return;
    auto p = (const uint8_t*)b->getArray() + off;
    data.insert(data.end(), p, p + len);
}
std::shared_ptr<FakeJni::JByteArray> JavaByteArrayOutputStream::toByteArray() {
    auto a = std::make_shared<FakeJni::JByteArray>((FakeJni::JInt)data.size());
    if(!data.empty())
        memcpy(a->getArray(), data.data(), data.size());
    return a;
}

// ---- descriptors ----------------------------------------------------------------------------------------
BEGIN_NATIVE_DESCRIPTOR(JavaNumber){Function<&JavaNumber::intValue>{}, "intValue"},
    {Function<&JavaNumber::longValue>{}, "longValue"},
    {Function<&JavaNumber::floatValue>{}, "floatValue"},
    {Function<&JavaNumber::doubleValue>{}, "doubleValue"},
    {Function<&JavaNumber::shortValue>{}, "shortValue"},
    {Function<&JavaNumber::byteValue>{}, "byteValue"},
    {Function<&JavaNumber::toString>{}, "toString"},
END_NATIVE_DESCRIPTOR

#define THUMBSONS_BOXED_DESC(Name, Prim)                                                                 \
    BEGIN_NATIVE_DESCRIPTOR(Name){Constructor<Name, Prim>{}},                                              \
        {Function<&Name::valueOf>{}, "valueOf"},                                                           \
    END_NATIVE_DESCRIPTOR
THUMBSONS_BOXED_DESC(JavaInteger, FakeJni::JInt)
THUMBSONS_BOXED_DESC(JavaLong, FakeJni::JLong)
THUMBSONS_BOXED_DESC(JavaShort, FakeJni::JShort)
THUMBSONS_BOXED_DESC(JavaByte, FakeJni::JByte)
THUMBSONS_BOXED_DESC(JavaFloat, FakeJni::JFloat)
THUMBSONS_BOXED_DESC(JavaDouble, FakeJni::JDouble)
#undef THUMBSONS_BOXED_DESC

BEGIN_NATIVE_DESCRIPTOR(JavaBoolean){Constructor<JavaBoolean, FakeJni::JBoolean>{}},
    {Function<&JavaBoolean::valueOf>{}, "valueOf"},
    {Function<&JavaBoolean::booleanValue>{}, "booleanValue"},
    {Function<&JavaBoolean::toString>{}, "toString"},
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(JavaEnum){Function<&JavaEnum::name>{}, "name"},
    {Function<&JavaEnum::ordinal>{}, "ordinal"},
    {Function<&JavaEnum::toString>{}, "toString"},
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(JavaThrowable){Function<&JavaThrowable::getMessage>{}, "getMessage"},
    {Function<&JavaThrowable::getLocalizedMessage>{}, "getLocalizedMessage"},
    {Function<&JavaThrowable::toString>{}, "toString"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(JavaException){Constructor<JavaException>{}},
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(JavaIterator){Function<&JavaIterator::hasNext>{}, "hasNext"},
    {Function<&JavaIterator::next>{}, "next"},
    {Function<&JavaIterator::remove>{}, "remove"},
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(JavaCollection){Function<&JavaCollection::iterator>{}, "iterator"},
    {Function<&JavaCollection::size>{}, "size"},
    {Function<&JavaCollection::isEmpty>{}, "isEmpty"},
    {Function<&JavaCollection::contains>{}, "contains"},
    {Function<&JavaCollection::add>{}, "add"},
    {Function<&JavaCollection::clear>{}, "clear"},
    {Function<&JavaCollection::toArray>{}, "toArray"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(JavaList){Function<&JavaList::get>{}, "get"},
    {Function<&JavaList::set>{}, "set"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(JavaArrayList){Constructor<JavaArrayList>{}},
    {Constructor<JavaArrayList, FakeJni::JInt>{}},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(JavaSet)
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(JavaHashSet){Constructor<JavaHashSet>{}},
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(JavaMapEntry){Function<&JavaMapEntry::getKey>{}, "getKey"},
    {Function<&JavaMapEntry::getValue>{}, "getValue"},
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(JavaMap){Function<&JavaMap::get>{}, "get"},
    {Function<&JavaMap::put>{}, "put"},
    {Function<&JavaMap::remove>{}, "remove"},
    {Function<&JavaMap::containsKey>{}, "containsKey"},
    {Function<&JavaMap::size>{}, "size"},
    {Function<&JavaMap::isEmpty>{}, "isEmpty"},
    {Function<&JavaMap::clear>{}, "clear"},
    {Function<&JavaMap::keySet>{}, "keySet"},
    {Function<&JavaMap::entrySet>{}, "entrySet"},
    {Function<&JavaMap::values>{}, "values"},
    {Function<&JavaMap::putAll>{}, "putAll"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(JavaHashMap){Constructor<JavaHashMap>{}},
    {Constructor<JavaHashMap, FakeJni::JInt>{}},
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(JavaDate){Constructor<JavaDate>{}},
    {Constructor<JavaDate, FakeJni::JLong>{}},
    {Function<&JavaDate::getTime>{}, "getTime"},
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(JavaURL){Constructor<JavaURL, std::shared_ptr<FakeJni::JString>>{}},
    {Function<&JavaURL::toString>{}, "toString"},
    {Function<&JavaURL::toExternalForm>{}, "toExternalForm"},
    {Function<&JavaURL::getHost>{}, "getHost"},
    {Function<&JavaURL::getPath>{}, "getPath"},
    {Function<&JavaURL::getQuery>{}, "getQuery"},
    {Function<&JavaURL::getProtocol>{}, "getProtocol"},
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(JavaInputStream){Function<&JavaInputStream::read>{}, "read"},
    {Function<&JavaInputStream::readAll>{}, "read"},
    {Function<&JavaInputStream::readByte>{}, "read"},
    {Function<&JavaInputStream::available>{}, "available"},
    {Function<&JavaInputStream::close>{}, "close"},
END_NATIVE_DESCRIPTOR
BEGIN_NATIVE_DESCRIPTOR(JavaByteArrayInputStream)
END_NATIVE_DESCRIPTOR

BEGIN_NATIVE_DESCRIPTOR(JavaByteArrayOutputStream){Constructor<JavaByteArrayOutputStream>{}},
    {Function<&JavaByteArrayOutputStream::write>{}, "write"},
    {Function<&JavaByteArrayOutputStream::writeAll>{}, "write"},
    {Function<&JavaByteArrayOutputStream::writeByte>{}, "write"},
    {Function<&JavaByteArrayOutputStream::toByteArray>{}, "toByteArray"},
    {Function<&JavaByteArrayOutputStream::size>{}, "size"},
    {Function<&JavaByteArrayOutputStream::close>{}, "close"},
END_NATIVE_DESCRIPTOR

void JavaStd::registerAll(Baron::Jvm& vm) {
    vm.registerClass<JavaNumber>();
    vm.registerClass<JavaInteger>();
    vm.registerClass<JavaLong>();
    vm.registerClass<JavaShort>();
    vm.registerClass<JavaByte>();
    vm.registerClass<JavaFloat>();
    vm.registerClass<JavaDouble>();
    vm.registerClass<JavaBoolean>();
    vm.registerClass<JavaEnum>();
    vm.registerClass<JavaThrowable>();
    vm.registerClass<JavaException>();
    vm.registerClass<JavaIterator>();
    vm.registerClass<JavaCollection>();
    vm.registerClass<JavaList>();
    vm.registerClass<JavaArrayList>();
    vm.registerClass<JavaSet>();
    vm.registerClass<JavaHashSet>();
    vm.registerClass<JavaMapEntry>();
    vm.registerClass<JavaMap>();
    vm.registerClass<JavaHashMap>();
    vm.registerClass<JavaDate>();
    vm.registerClass<JavaURL>();
    vm.registerClass<JavaInputStream>();
    vm.registerClass<JavaByteArrayInputStream>();
    vm.registerClass<JavaByteArrayOutputStream>();
}

// ---- Methods on jnivm's built-in classes ------------------------------------------------------------
namespace {
class ObjectFnHandle : public jnivm::MethodHandle {
public:
    std::function<JavaStd::JObj(const JavaStd::JObj&)> fn;
    jobject InstanceInvoke(jnivm::ENV* env, jobject obj, const jvalue*, jnivm::impl::MethodHandleBase<jobject>) override {
        auto self = jnivm::JNITypes<std::shared_ptr<jnivm::Object>>::JNICast(env, obj);
        return jnivm::JNITypes<std::shared_ptr<jnivm::Object>>::ToJNIType(env, fn(self));
    }
    jobject NonVirtualInstanceInvoke(jnivm::ENV* env, jobject obj, const jvalue* v, jnivm::impl::MethodHandleBase<jobject> t) override {
        return InstanceInvoke(env, obj, v, t);
    }
};
}  // namespace

std::string JavaStd::describe(const JObj& o) {
    std::string s = toString(o);
    if(!o || s != "<object>")
        return s;
    auto c = o->getClassInternal(nullptr);
    std::string n = c ? c->nativeprefix : "java/lang/Object";
    for(auto& ch : n)
        if(ch == '/')
            ch = '.';
    char buf[24];
    snprintf(buf, sizeof(buf), "@%llx", (unsigned long long)(uintptr_t)o.get());
    return n + buf;
}

void JavaStd::addObjectMethod(Baron::Jvm& vm, const char* cls, const char* name, const char* sig, std::function<JObj(const JObj&)> fn) {
    auto c = vm.findClass(cls);
    if(!c)
        return;
    auto h = std::make_shared<ObjectFnHandle>();
    h->fn = std::move(fn);
    auto m = std::make_shared<jnivm::Method>();
    m->name = name;
    m->signature = sig;
    m->_static = false;
    m->nativehandle = h;
    std::lock_guard<std::mutex> l(c->mtx);
    c->methods.push_back(m);
}
