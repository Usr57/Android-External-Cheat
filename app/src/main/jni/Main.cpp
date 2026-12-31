#include "Scarecrow/Executable.h"

std::string packageName = "com.mayoninjagames.zombiecubes2";
std::string appUrl = "https://t.me/User5577akaVlad";

extern "C"
JNIEXPORT void JNICALL
Java_video_like_Ui_Views(JNIEnv *env, jobject thiz, jobject ctx, jobject title, jobject subtitle) {
    env->GetJavaVM(&globalVm); if (globalUiObj == nullptr) { globalUiObj = env->NewGlobalRef(ctx);  std::thread(LogReceiverThread).detach();}
    pmtSockets();
    ui::Reset();
    
    Title(env, title, "By User5577");

    Category(env, ctx, "Full external:");

    NewWindow(env, ctx, "Values");
    Button(env, ctx, "Edit values", [](bool on) {
        Command(on ? "ExampleOn" : "ExampleOff");
    });
	
    Button(env, ctx, "Freeze values", [](bool on) {
        Command(on ? "ExampleFreeze" : "ExampleFreezeOff");
    });
	
    ButtonOnce(env, ctx, "Add values", [] {
        Command("ExampleAdd");
    });
	
    CloseNewWindow(env, ctx, "Values");

    Button(env, ctx, "Hex patch", [](bool on) {
        Command(on ? "HexPatchOn" : "HexPatchOff");
    });
	
    Button(env, ctx, "Hook method", [](bool on) {
        Command(on ? "HookMethodOn" : "HookMethodOff");
    });
	
    Button(env, ctx, "Hook field", [](bool on) {
        Command(on ? "HookFieldOn" : "HookFieldOff");
    });
	
	Button(env, ctx, "Assembly chams", [](bool on) {
        Command(on ? "ChamsExtOn" : "ChamsExtOff");
    });

    Category(env, ctx, "Internal chams:");
    ButtonOnce(env, ctx, "Inject Internal lib", [] {
        injectSO(packageName, "libmain.so");
    });

    const char *chamsModes[] = {
        "Off",
        "Default",
        "Shading",
        "Wireframe",
        "Outline",
        "Vis Check Outline",
        "Vis Check Shading",
        "Vis Check Shading Outline"
    };
    ModeSelector(env, ctx, "Chams Mode", chamsModes, 8, [](int mode) {
        chamsWrite(std::to_string(mode) + "\n");
    });

    auto pts = std::make_shared<std::pair<int, int>>(10, 10);
    Seekbar(env, ctx, "Max Points", 10, 100000, [pts](int v) {
        pts->first = v;
        pointsWrite(pts->first, pts->second);
    });
	
    Seekbar(env, ctx, "Min Points", 10, 100000, [pts](int v) {
        pts->second = v;
        pointsWrite(pts->first, pts->second);
    });

    ShaderSelector(env, ctx, "Shader name", [](int) {});
}

extern "C"
JNIEXPORT void JNICALL
Java_video_like_Ui_Cases(JNIEnv *env, jobject thiz, jint feature, jint value, jobject ctx) {
    std::thread([feature, value] { ui::Dispatch(feature, value); }).detach();
}
