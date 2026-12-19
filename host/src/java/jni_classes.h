#pragma once
#include <baron/baron.h>

// Registers the Java classes the app implements. Anything not registered here is auto-created by
// Baron as a logging stub, and those stubs become the to-do list (see --dump-classes).
namespace JniClasses {
    void registerAll(Baron::Jvm& vm);
}
