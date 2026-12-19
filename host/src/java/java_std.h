#pragma once
// The parts of the Java standard library the engine and EA Nimble pass data through: boxed numbers,
// collections (HashMap, ArrayList, sets, iterators), Date, URL, enums, exceptions and byte streams.
#include <baron/baron.h>
#include <fake-jni/fake-jni.h>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace JavaStd {
using JObj = std::shared_ptr<FakeJni::JObject>;
using JStr = std::shared_ptr<FakeJni::JString>;
JStr str(const std::string& s);
std::string str(const JStr& s);
// Java equals()/toString() semantics for the value types we know (String, boxed numbers, Boolean).
bool equals(const JObj& a, const JObj& b);
std::string toString(const JObj& o);
void registerAll(Baron::Jvm& vm);
// Object.toString() for any object: the Java text of value types, else "<class name>@<hex>".
std::string describe(const JObj& o);
// Adds an instance method implemented in C++ to a built-in class that has no C++ descriptor
// (java/lang/Object, java/lang/Class). Calls still dispatch virtually to subclasses' own overrides.
void addObjectMethod(Baron::Jvm& vm, const char* cls, const char* name, const char* sig, std::function<JObj(const JObj& self)> fn);
}  // namespace JavaStd

// ---- java.lang ------------------------------------------------------------------------------------------
class JavaNumber : public FakeJni::JObject {
public:
    DEFINE_CLASS_NAME("java/lang/Number")
    virtual double value() const { return 0; }
    FakeJni::JInt intValue() { return (FakeJni::JInt)(long long)value(); }
    FakeJni::JLong longValue() { return (FakeJni::JLong)value(); }
    FakeJni::JFloat floatValue() { return (FakeJni::JFloat)value(); }
    FakeJni::JDouble doubleValue() { return value(); }
    FakeJni::JShort shortValue() { return (FakeJni::JShort)(long long)value(); }
    FakeJni::JByte byteValue() { return (FakeJni::JByte)(long long)value(); }
    virtual std::shared_ptr<FakeJni::JString> toString() { return JavaStd::str(text()); }
    virtual std::string text() const { return std::to_string(value()); }
};

#define THUMBSONS_BOXED(Name, jname, Prim, fmt)                                                         \
    class Name : public JavaNumber {                                                                       \
    public:                                                                                                \
        DEFINE_CLASS_NAME(jname, JavaNumber)                                                               \
        Prim v = 0;                                                                                        \
        Name() = default;                                                                                  \
        explicit Name(Prim x) : v(x) {}                                                                    \
        double value() const override { return (double)v; }                                                \
        std::string text() const override { return fmt; }                                                  \
        static std::shared_ptr<Name> valueOf(Prim x) { return std::make_shared<Name>(x); }                \
    };
THUMBSONS_BOXED(JavaInteger, "java/lang/Integer", FakeJni::JInt, std::to_string(v))
THUMBSONS_BOXED(JavaLong, "java/lang/Long", FakeJni::JLong, std::to_string(v))
THUMBSONS_BOXED(JavaShort, "java/lang/Short", FakeJni::JShort, std::to_string(v))
THUMBSONS_BOXED(JavaByte, "java/lang/Byte", FakeJni::JByte, std::to_string(v))
THUMBSONS_BOXED(JavaFloat, "java/lang/Float", FakeJni::JFloat, std::to_string(v))
THUMBSONS_BOXED(JavaDouble, "java/lang/Double", FakeJni::JDouble, std::to_string(v))
#undef THUMBSONS_BOXED

class JavaBoolean : public FakeJni::JObject {
public:
    DEFINE_CLASS_NAME("java/lang/Boolean")
    FakeJni::JBoolean v = false;
    JavaBoolean() = default;
    explicit JavaBoolean(FakeJni::JBoolean x) : v(x) {}
    FakeJni::JBoolean booleanValue() { return v; }
    static std::shared_ptr<JavaBoolean> valueOf(FakeJni::JBoolean x) { return std::make_shared<JavaBoolean>(x); }
    std::shared_ptr<FakeJni::JString> toString() { return JavaStd::str(v ? "true" : "false"); }
};

class JavaEnum : public FakeJni::JObject {
public:
    DEFINE_CLASS_NAME("java/lang/Enum")
    std::string enumName;
    int enumOrdinal = 0;
    JavaEnum() = default;
    JavaEnum(std::string n, int o) : enumName(std::move(n)), enumOrdinal(o) {}
    std::shared_ptr<FakeJni::JString> name() { return JavaStd::str(enumName); }
    FakeJni::JInt ordinal() { return enumOrdinal; }
    std::shared_ptr<FakeJni::JString> toString() { return JavaStd::str(enumName); }
};

class JavaThrowable : public FakeJni::JObject {
public:
    DEFINE_CLASS_NAME("java/lang/Throwable")
    std::string message;
    JavaThrowable() = default;
    explicit JavaThrowable(std::string m) : message(std::move(m)) {}
    std::shared_ptr<FakeJni::JString> getMessage() { return JavaStd::str(message); }
    std::shared_ptr<FakeJni::JString> getLocalizedMessage() { return JavaStd::str(message); }
    std::shared_ptr<FakeJni::JString> toString() { return JavaStd::str("java.lang.Exception: " + message); }
};
class JavaException : public JavaThrowable {
public:
    DEFINE_CLASS_NAME("java/lang/Exception", JavaThrowable)
    using JavaThrowable::JavaThrowable;
};

// ---- java.util ------------------------------------------------------------------------------------------
class JavaIterator : public FakeJni::JObject {
public:
    DEFINE_CLASS_NAME("java/util/Iterator")
    std::vector<JavaStd::JObj> items;
    size_t pos = 0;
    FakeJni::JBoolean hasNext() { return pos < items.size(); }
    JavaStd::JObj next() { return pos < items.size() ? items[pos++] : nullptr; }
    void remove() {}
};

class JavaCollection : public FakeJni::JObject {
public:
    DEFINE_CLASS_NAME("java/util/Collection")
    std::vector<JavaStd::JObj> items;
    std::shared_ptr<JavaIterator> iterator() {
        auto it = std::make_shared<JavaIterator>();
        it->items = items;
        return it;
    }
    FakeJni::JInt size() { return (FakeJni::JInt)items.size(); }
    FakeJni::JBoolean isEmpty() { return items.empty(); }
    FakeJni::JBoolean contains(JavaStd::JObj o) {
        for(auto& i : items)
            if(JavaStd::equals(i, o))
                return true;
        return false;
    }
    virtual FakeJni::JBoolean add(JavaStd::JObj o) {
        items.push_back(o);
        return true;
    }
    void clear() { items.clear(); }
    std::shared_ptr<FakeJni::JArray<FakeJni::JObject>> toArray() {
        auto a = std::make_shared<FakeJni::JArray<FakeJni::JObject>>((FakeJni::JInt)items.size());
        for(size_t i = 0; i < items.size(); i++)
            (*a)[(FakeJni::JInt)i] = items[i];
        return a;
    }
};

class JavaList : public JavaCollection {
public:
    DEFINE_CLASS_NAME("java/util/List", JavaCollection)
    JavaStd::JObj get(FakeJni::JInt i) { return i >= 0 && (size_t)i < items.size() ? items[i] : nullptr; }
    JavaStd::JObj set(FakeJni::JInt i, JavaStd::JObj o) {
        if(i < 0 || (size_t)i >= items.size())
            return nullptr;
        auto old = items[i];
        items[i] = o;
        return old;
    }
};
class JavaArrayList : public JavaList {
public:
    DEFINE_CLASS_NAME("java/util/ArrayList", JavaList)
    JavaArrayList() = default;
    explicit JavaArrayList(FakeJni::JInt) {}
};

class JavaSet : public JavaCollection {
public:
    DEFINE_CLASS_NAME("java/util/Set", JavaCollection)
    FakeJni::JBoolean add(JavaStd::JObj o) override {
        if(contains(o))
            return false;
        items.push_back(o);
        return true;
    }
};
class JavaHashSet : public JavaSet {
public:
    DEFINE_CLASS_NAME("java/util/HashSet", JavaSet)
};

class JavaMapEntry : public FakeJni::JObject {
public:
    DEFINE_CLASS_NAME("java/util/Map$Entry")
    JavaStd::JObj key, value;
    JavaStd::JObj getKey() { return key; }
    JavaStd::JObj getValue() { return value; }
};

class JavaMap : public FakeJni::JObject {
public:
    DEFINE_CLASS_NAME("java/util/Map")
    std::vector<std::pair<JavaStd::JObj, JavaStd::JObj>> entries;  // insertion order
    JavaStd::JObj get(JavaStd::JObj k);
    JavaStd::JObj put(JavaStd::JObj k, JavaStd::JObj v);
    JavaStd::JObj remove(JavaStd::JObj k);
    FakeJni::JBoolean containsKey(JavaStd::JObj k);
    FakeJni::JInt size() { return (FakeJni::JInt)entries.size(); }
    FakeJni::JBoolean isEmpty() { return entries.empty(); }
    void clear() { entries.clear(); }
    std::shared_ptr<JavaSet> keySet();
    std::shared_ptr<JavaSet> entrySet();
    std::shared_ptr<JavaCollection> values();
    void putAll(std::shared_ptr<JavaMap> other);
    // C++ helpers
    std::string getString(const std::string& k);
    void putString(const std::string& k, const std::string& v);
};
class JavaHashMap : public JavaMap {
public:
    DEFINE_CLASS_NAME("java/util/HashMap", JavaMap)
    JavaHashMap() = default;
    explicit JavaHashMap(FakeJni::JInt) {}
};

class JavaDate : public FakeJni::JObject {
public:
    DEFINE_CLASS_NAME("java/util/Date")
    FakeJni::JLong ms = 0;
    JavaDate();
    explicit JavaDate(FakeJni::JLong t) : ms(t) {}
    FakeJni::JLong getTime() { return ms; }
};

// ---- java.net / java.io ---------------------------------------------------------------------------------
class JavaURL : public FakeJni::JObject {
public:
    DEFINE_CLASS_NAME("java/net/URL")
    std::string url;
    JavaURL() = default;
    explicit JavaURL(std::shared_ptr<FakeJni::JString> s) : url(JavaStd::str(s)) {}
    std::shared_ptr<FakeJni::JString> toString() { return JavaStd::str(url); }
    std::shared_ptr<FakeJni::JString> toExternalForm() { return JavaStd::str(url); }
    std::shared_ptr<FakeJni::JString> getHost();
    std::shared_ptr<FakeJni::JString> getPath();
    std::shared_ptr<FakeJni::JString> getQuery();
    std::shared_ptr<FakeJni::JString> getProtocol();
};

class JavaInputStream : public FakeJni::JObject {
public:
    DEFINE_CLASS_NAME("java/io/InputStream")
    std::vector<uint8_t> data;
    size_t pos = 0;
    FakeJni::JInt read(std::shared_ptr<FakeJni::JByteArray> b, FakeJni::JInt off, FakeJni::JInt len);
    FakeJni::JInt readAll(std::shared_ptr<FakeJni::JByteArray> b) { return read(b, 0, b ? b->getSize() : 0); }
    FakeJni::JInt readByte() { return pos < data.size() ? data[pos++] : -1; }
    FakeJni::JInt available() { return (FakeJni::JInt)(data.size() - pos); }
    void close() {}
};
class JavaByteArrayInputStream : public JavaInputStream {
public:
    DEFINE_CLASS_NAME("java/io/ByteArrayInputStream", JavaInputStream)
};

class JavaByteArrayOutputStream : public FakeJni::JObject {
public:
    DEFINE_CLASS_NAME("java/io/ByteArrayOutputStream")
    std::vector<uint8_t> data;
    void write(std::shared_ptr<FakeJni::JByteArray> b, FakeJni::JInt off, FakeJni::JInt len);
    void writeAll(std::shared_ptr<FakeJni::JByteArray> b) { write(b, 0, b ? b->getSize() : 0); }
    void writeByte(FakeJni::JInt v) { data.push_back((uint8_t)v); }
    std::shared_ptr<FakeJni::JByteArray> toByteArray();
    FakeJni::JInt size() { return (FakeJni::JInt)data.size(); }
    void close() {}
};
