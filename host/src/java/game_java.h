#pragma once
#include <baron/baron.h>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

// C++ replacements for the game's own Java classes (com.ea.simpsons.*, com.bight.android.*): the parts of the
// Android app that the native engine calls back into.
namespace GameJava {

void registerAll(Baron::Jvm& vm);

// Folder the engine treats as its writable app folder (BGAndroidInfo.writablePath).
std::string writablePath();

// What the Android splash screen does before the engine starts: copy the APK's bundled core assets into the
// writable folder. Done once per game version.
void prepareCoreAssets();

// libjnigraphics.so (AndroidBitmap_*) backed by our android.graphics.Bitmap.
std::unordered_map<std::string, void*> jnigraphicsSymbols();

// A dialog the engine asked for, shown by the host between frames:
//  ALERT    ScorpioJavaUtils.showDialog*: buttons in Android order -> ScorpioJNI.alertButtonPressed(index)
//  KEYBOARD ScorpioJNI.showKeyboard: text entry -> ScorpioJNI.setText(text)
//  PICKER   ScorpioJNI.showPicker: one of `choices` -> ScorpioJNI.updatePickerSelection(index)
//  VIDEO    ScorpioJavaUtils.displayVideo: message is the video file, flags bit 0 = the player may skip it. Played
//           over the game; when it ends, is skipped or can't be played -> ScorpioJNI.videoCompleteCallback(true)
//  LINK     ScorpioJavaUtils.triggerBrowserWithURL / displayWebviewURI / displayPostWebviewURI: a page on the web
//           (message is its address). Nothing is reported back to the game.
//  PAGE     ScorpioJavaUtils.displayWebviewSrc / displayWebviewURIFromLocal: a page that ships with the game
//           (message is its HTML, buttons[0] the close button's label). Nothing is reported back either.
struct Dialog {
    enum Kind { ALERT, KEYBOARD, PICKER, VIDEO, LINK, PAGE } kind = ALERT;
    int flags = 0;  // VIDEO: ScorpioJavaUtils' video flags (bit 0: skippable)
    std::string title, message;
    std::vector<std::string> buttons;
    std::string text, hint;  // KEYBOARD: initial text, placeholder
    int maxChars = 0;
    int keyboardType = 0;
    std::vector<std::string> choices;  // PICKER
    int selected = 0;
};
// Dialogs requested since the last call (they are shown by the host between frames).
std::vector<Dialog> takeDialogs();

bool quitRequested();
// SimpsonsActivity.pressBackButton (the game's own "Quit Game?" answered Yes) since the last call. Android then
// closes the game, or sends it to the background while it is still downloading content.
bool takeLeaveRequest();
// ScorpioJavaUtils.stopVideoIfPlaying(report) since the last call: -1 if none, else what to report back (0/1).
// Android stops the video if one is up and always reports it finished with that value.
int takeVideoStopRequest();
// A video request, as ScorpioJavaUtils.displayVideo makes one (the game's, or a test script's).
void queueVideo(const std::string& file, int flags);
// ScorpioJavaUtils.suspendVideo / resumeVideo since the last call: -1 if none, 1 = pause, 0 = carry on.
int takeVideoPauseRequest();
// Reads one file from the APK (an entry path such as "res/xy.html"). False if there is no such file.
bool readApkEntry(const std::string& entry, std::string& out);
// A raw resource (res/raw/<name> in the game's sources) for a language such as "en" or "pt_PT", falling back to
// the default one as Android does. The build renamed these files, so the APK's resource table says which is which.
bool readRawResource(const std::string& name, const std::string& locale, std::string& out);
// A random per-install ID stored under `key` (created on first use), e.g. "android_id" or "ea_device_id".
std::string installId(const char* key, int bytes);
// The application ClassLoader object (what Class.getClassLoader() returns for game classes).
std::shared_ptr<FakeJni::JObject> classLoader();
// Reads assets/<name> from the APK. False if there is no such asset (AssetManager.open would throw).
bool readApkAsset(const std::string& name, std::string& out);
// ScorpioJavaUtils.mbDisplayThrottle: the engine asks the renderer to slow down (menus, loading).
bool displayThrottle();

}  // namespace GameJava
