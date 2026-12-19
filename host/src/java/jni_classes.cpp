#include "jni_classes.h"
#include "android_info.h"
#include "game_java.h"
#include "java_std.h"
#include "nimble_java.h"

namespace JniClasses {

void registerAll(Baron::Jvm& vm) {
    vm.registerClass<BGAndroidInfo>();
    JavaStd::registerAll(vm);
    NimbleJava::registerAll(vm);
    GameJava::registerAll(vm);
    // java.lang.Object.toString() and Class.getClassLoader(): jnivm's built-in classes have no C++ descriptor.
    JavaStd::addObjectMethod(vm, "java/lang/Object", "toString", "()Ljava/lang/String;",
                             [](const JavaStd::JObj& self) -> JavaStd::JObj { return JavaStd::str(JavaStd::describe(self)); });
    JavaStd::addObjectMethod(vm, "java/lang/Class", "getClassLoader", "()Ljava/lang/ClassLoader;",
                             [](const JavaStd::JObj&) -> JavaStd::JObj { return GameJava::classLoader(); });
}

}  // namespace JniClasses
