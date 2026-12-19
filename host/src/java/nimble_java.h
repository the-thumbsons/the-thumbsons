#pragma once
#include <baron/baron.h>
#include <functional>
#include <string>

// EA Nimble's Java side (com.ea.nimble.*), reimplemented in C++: the component manager and its lifecycle,
// native callbacks, local broadcasts, persistence, application/synergy environment, identity ids, logging and
// networking. The engine's own C++ half of Nimble (identity, nexus, tracking) talks to these through JNI.
// All network traffic is restricted to the built-in local server (loopback addresses only).
namespace NimbleJava {

void registerAll(Baron::Jvm& vm);

// Base URL of the built-in server, e.g. http://127.0.0.1:4242
void setServerBase(const std::string& base);
// Resolves exported JNI functions of the loaded game libraries (Java_com_ea_nimble_bridge_*).
void setSymbolResolver(std::function<void*(const char*)> resolve);

// Lifecycle, in Android order. applicationLaunch() is SimpsonsActivity.onCreate's
// ApplicationLifecycle.onActivityCreate: call it after the game libraries are loaded, before the engine starts.
void applicationLaunch();
void applicationSuspend();
void applicationResume();
void applicationQuit();
// Waits until no Nimble HTTP request is running and none has ended for quietMs (true), or maxMs passed (false).
bool waitForNetworkIdle(int quietMs, int maxMs);

}  // namespace NimbleJava
