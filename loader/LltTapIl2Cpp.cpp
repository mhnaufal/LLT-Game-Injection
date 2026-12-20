// RX-4: the IL2CPP tap. Same idea as the Mono one, but with no managed runtime to load into, so this is native C++.
//
// Design history, because both halves matter:
//
// 1. Polling (first attempt) hooked Time.get_deltaTime for a main-thread frame, then called Object.FindObjectsOfType to
//    get the TMP components. That call worked — it returned 40 objects — but reading them out of the returned il2cpp
//    array needs the array-data offset, and 0 of 40 elements passed the class-pointer sanity check with +32. Rather
//    than guess another offset for each IL2CPP version, the array was dropped entirely.
//
// 2. Setters (this version), the same shape as RX-2 on Mono: hook TMP_Text's set_text on the concrete classes. A hook
//    receives the instance AND the new string as arguments, so nothing has to be enumerated, no array is read, and the
//    text cannot be stale by the time we look at it. IL2CPP property setters are virtual, so the compiled body is not
//    inlined at call sites the way a getter can be.
//
// Everything is read-only: the detour calls the original and copies the string. No game state is written, nothing is
// re-set, and no translation is involved. Research only, single-player games the owner owns (D-07).
//
// Output: `WIRE.md` section 1 on `\\.\pipe\llt-game-tap` while a receiver listens (RX-13), else to
// `%USERPROFILE%\Documents\llt-tap-il2cpp.jsonl`. The tap's own `t/hook/type/path/text` schema is gone: two schemas in one
// branch is exactly what the contract forbids, and the Mono tap was aligned the same way by RX-12.

#include <windows.h>
#include <psapi.h>
#include <share.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdint.h>
#include <string>
#include <unordered_map>
#include <vector>

#include "MinHook.h"
#include "../core/WirePipe.h"

// --- il2cpp API -------------------------------------------------------------------------------------------------------
typedef void* Il2CppDomain;
typedef void* Il2CppAssembly;
typedef void* Il2CppImage;
typedef void* Il2CppClass;
typedef void* Il2CppMethodInfo;
typedef void* Il2CppObject;
typedef void* Il2CppString;
typedef void* Il2CppType;
typedef void* Il2CppException;

typedef Il2CppDomain (*t_domain_get)(void);
typedef void* (*t_thread_attach)(Il2CppDomain);
typedef Il2CppAssembly** (*t_domain_get_assemblies)(const Il2CppDomain*, size_t*);
typedef Il2CppImage* (*t_assembly_get_image)(const Il2CppAssembly*);
typedef const char* (*t_image_get_name)(const Il2CppImage*);
typedef Il2CppClass* (*t_class_from_name)(const Il2CppImage*, const char*, const char*);
typedef Il2CppMethodInfo* (*t_class_get_method_from_name)(Il2CppClass*, const char*, int);
typedef const char* (*t_class_get_name)(Il2CppClass*);
typedef Il2CppClass* (*t_object_get_class)(void*);
typedef uint16_t* (*t_string_chars)(Il2CppString*);
typedef int32_t (*t_string_length)(Il2CppString*);
typedef Il2CppObject* (*t_runtime_invoke)(const Il2CppMethodInfo*, void*, void**, Il2CppException**);

static t_domain_get p_domain_get;
static t_thread_attach p_thread_attach;
static t_domain_get_assemblies p_domain_get_assemblies;
static t_assembly_get_image p_assembly_get_image;
static t_image_get_name p_image_get_name;
static t_class_from_name p_class_from_name;
static t_class_get_method_from_name p_class_get_method_from_name;
static t_class_get_name p_class_get_name;
static t_object_get_class p_object_get_class;
static t_string_chars p_string_chars;
static t_string_length p_string_length;
static t_runtime_invoke p_runtime_invoke;

// --- state ------------------------------------------------------------------------------------------------------------
static FILE* g_log;
static FILE* g_out;
static std::string g_logPath;
static std::string g_outPath;
static uintptr_t g_gameAssemblyBase;
static size_t g_gameAssemblySize;

// RX-12/RX-13: the wire. The pipe is the live sink (WIRE.md section 7); the capture file is what a session with no
// receiver writes, so a session without the driver still produces something to score.
static llt::tap::PipeSink g_wireSink;
static ULONGLONG g_wireStarted;
static uint64_t g_wireSeq;

// A push tap has no poll pass, so `tick` cannot be a scan counter. One frame's setter calls arrive microseconds apart,
// and two texts in one frame are the pair the ladder pairs on, so the tick is a 50 ms window: the smallest bucket that
// keeps one frame together and still separates one caption from the next.
constexpr uint64_t kTickWindowMillis = 50;

static Il2CppClass* g_objectClass;
static Il2CppClass* g_componentClass;
static Il2CppClass* g_transformClass;
static Il2CppMethodInfo* g_getName;
static Il2CppMethodInfo* g_getTransform;
static Il2CppMethodInfo* g_getParent;

static std::unordered_map<void*, std::string> g_last;
static long g_written;
static long g_errors;
static long g_calls;
static long g_empty;
static long g_settersInstalled;
static long g_unnamed;

static void Log(const char* format, ...)
{
    if (g_log == nullptr) { return; }
    va_list args;
    va_start(args, format);
    vfprintf(g_log, format, args);
    va_end(args);
    fputc('\n', g_log);
    fflush(g_log);
}

static bool InsideGameAssembly(const void* pointer)
{
    uintptr_t value = reinterpret_cast<uintptr_t>(pointer);
    return value >= g_gameAssemblyBase && value < g_gameAssemblyBase + g_gameAssemblySize;
}

// --- strings and json -------------------------------------------------------------------------------------------------
static std::string ToUtf8(Il2CppString* managed)
{
    if (managed == nullptr || p_string_chars == nullptr || p_string_length == nullptr) { return std::string(); }
    int32_t length = p_string_length(managed);
    if (length <= 0) { return std::string(); }
    const uint16_t* chars = p_string_chars(managed);
    if (chars == nullptr) { return std::string(); }

    int needed = WideCharToMultiByte(CP_UTF8, 0, reinterpret_cast<const wchar_t*>(chars), length, nullptr, 0, nullptr, nullptr);
    if (needed <= 0) { return std::string(); }
    std::string result(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, reinterpret_cast<const wchar_t*>(chars), length, &result[0], needed, nullptr, nullptr);
    return result;
}

static void AppendJson(std::string& target, const std::string& value)
{
    target += '"';
    for (size_t i = 0; i < value.size(); i++)
    {
        unsigned char c = static_cast<unsigned char>(value[i]);
        switch (c)
        {
            case '"': target += "\\\""; break;
            case '\\': target += "\\\\"; break;
            case '\n': target += "\\n"; break;
            case '\r': target += "\\r"; break;
            case '\t': target += "\\t"; break;
            default:
                if (c < 0x20) { char buffer[8]; sprintf_s(buffer, "\\u%04x", c); target += buffer; }
                else { target += static_cast<char>(c); }
                break;
        }
    }
    target += '"';
}

// --- il2cpp helpers ---------------------------------------------------------------------------------------------------
static Il2CppObject* Invoke(Il2CppMethodInfo* method, void* instance, void** args)
{
    if (method == nullptr) { return nullptr; }
    Il2CppException* exception = nullptr;
    Il2CppObject* result = p_runtime_invoke(method, instance, args, &exception);
    if (exception != nullptr)
    {
        g_errors++;
        if (g_errors <= 5) { Log("invoke threw (exception object %p)", exception); }
        return nullptr;
    }
    return result;
}

// Every assembly in the domain, first match wins: no hard-coded idea of which dll holds TMPro or UnityEngine.
static Il2CppClass* FindClass(const char* namespaze, const char* name)
{
    size_t count = 0;
    Il2CppAssembly** assemblies = p_domain_get_assemblies(nullptr, &count);
    if (assemblies == nullptr) { return nullptr; }

    for (size_t i = 0; i < count; i++)
    {
        Il2CppImage* image = p_assembly_get_image(assemblies[i]);
        if (image == nullptr) { continue; }
        Il2CppClass* klass = p_class_from_name(image, namespaze, name);
        if (klass != nullptr)
        {
            Log("found %s.%s in %s", namespaze, name, p_image_get_name(image));
            return klass;
        }
    }
    return nullptr;
}

static std::string PathOf(void* component)
{
    std::vector<std::string> names;
    Il2CppObject* transform = Invoke(g_getTransform, component, nullptr);

    for (int depth = 0; transform != nullptr && depth < 64; depth++)
    {
        names.push_back(ToUtf8(Invoke(g_getName, transform, nullptr)));
        transform = Invoke(g_getParent, transform, nullptr);
    }

    std::string path;
    for (size_t i = names.size(); i > 0; i--) { path += '/'; path += names[i - 1]; }
    return path;
}

// The same division the Mono tap reports: `panel` is the parent path, `widget` the leaf name.
static void SplitPath(const std::string& path, std::string& panel, std::string& widget)
{
    const size_t split = path.find_last_of('/');
    panel = (split != std::string::npos && split > 0) ? path.substr(0, split) : std::string("/");
    widget = split != std::string::npos ? path.substr(split + 1) : path;
}

// One sink per line: the pipe while a receiver is listening, the capture file when none is (WIRE.md section 7).
static void WriteLine(const std::string& line)
{
    std::string payload = line;
    payload += '\n';
    if (g_wireSink.Write(payload.data(), payload.size())) { return; }

    if (g_out != nullptr)
    {
        fputs(line.c_str(), g_out);
        fputc('\n', g_out);
        fflush(g_out);
    }
}

// One place that turns (component, text) into a `WIRE.md` section 1 line. Called from inside each set_text detour, which
// Unity invokes on the main thread, so the transform walk below is allowed.
static void HandleText(void* instance, Il2CppString* value, const char* source)
{
    g_calls++;

    std::string text = ToUtf8(value);
    if (text.empty()) { g_empty++; return; }
    if (text.size() > 4000) { text.resize(4000); }

    auto previous = g_last.find(instance);
    if (previous != g_last.end() && previous->second == text) { return; }
    g_last[instance] = text;

    std::string panel;
    std::string widget;
    SplitPath(PathOf(instance), panel, widget);

    // WIRE.md section 1 asks for the widget's own name as its identity, and an object that answers none has none: a
    // destroyed component still reaches the setter. Measured on the Unreal side, 2026-11-20: 70 of 612 verdicts were
    // unattributable text read out of dead widgets.
    if (widget.empty() || widget == "None") { g_unnamed++; return; }

    if (g_wireStarted == 0) { g_wireStarted = GetTickCount64(); }
    const uint64_t elapsed = GetTickCount64() - g_wireStarted;

    std::string line = "{\"v\":1,\"kind\":\"raw\",\"seq\":";
    line += std::to_string(++g_wireSeq);
    line += ",\"tick\":";
    line += std::to_string(elapsed / kTickWindowMillis);
    line += ",\"t\":";
    line += std::to_string(elapsed);
    line += ",\"engine\":\"unity.il2cpp\",\"panel\":";
    AppendJson(line, panel);
    line += ",\"widget\":";
    AppendJson(line, widget);
    line += ",\"text\":";
    AppendJson(line, text);
    line += '}';

    WriteLine(line);
    g_written++;

    if (g_written % 200 == 0) { Log("%ld line(s) written, last via %s", g_written, source); }
}

// --- set_text detours -------------------------------------------------------------------------------------------------
typedef void (*t_set_text)(void*, Il2CppString*);

static t_set_text g_originalTmpUgui;
static t_set_text g_originalTmpMesh;
static t_set_text g_originalTmpBase;

static void SetTextTmpUgui(void* instance, Il2CppString* value)
{
    if (g_originalTmpUgui != nullptr) { g_originalTmpUgui(instance, value); }
    HandleText(instance, value, "set_text(TextMeshProUGUI)");
}

static void SetTextTmpMesh(void* instance, Il2CppString* value)
{
    if (g_originalTmpMesh != nullptr) { g_originalTmpMesh(instance, value); }
    HandleText(instance, value, "set_text(TextMeshPro)");
}

static void SetTextTmpBase(void* instance, Il2CppString* value)
{
    if (g_originalTmpBase != nullptr) { g_originalTmpBase(instance, value); }
    HandleText(instance, value, "set_text(TMP_Text)");
}

static std::vector<void*> g_hookedTargets;

static bool HookMethod(Il2CppClass* klass, const char* methodName, int parameters, void* detour, void** trampoline, const char* label)
{
    if (klass == nullptr) { Log("skip %s: class not found", label); return false; }

    Il2CppMethodInfo* method = p_class_get_method_from_name(klass, methodName, parameters);
    if (method == nullptr) { Log("skip %s: method not found", label); return false; }

    // MethodInfo's first field is the compiled method pointer, and the range check is the verification: if this build
    // lays MethodInfo out differently, the pointer is outside GameAssembly.dll and nothing gets patched.
    void* target = *reinterpret_cast<void**>(method);
    if (!InsideGameAssembly(target))
    {
        Log("skip %s: pointer %p is outside GameAssembly.dll - MethodInfo layout differs", label, target);
        return false;
    }

    // TextMeshPro and TMP_Text inherit TextMeshProUGUI's setter, so all three names resolve to one address. Saying so
    // beats reporting MinHook's "already hooked" error as if something went wrong.
    for (size_t i = 0; i < g_hookedTargets.size(); i++)
    {
        if (g_hookedTargets[i] == target)
        {
            Log("skip %s: same compiled method as an earlier hook (%p) - inherited setter, not a separate one", label, target);
            return false;
        }
    }

    if (MH_CreateHook(target, detour, trampoline) != MH_OK) { Log("skip %s: MH_CreateHook failed at %p", label, target); return false; }
    if (MH_EnableHook(target) != MH_OK) { Log("skip %s: MH_EnableHook failed at %p", label, target); return false; }

    g_hookedTargets.push_back(target);
    Log("hooked %s at %p", label, target);
    return true;
}

static void InstallSetterHooks()
{
    // TextMeshProUGUI first: a game with UI dialogue uses it, and hooking the base class too would double-report every
    // line through the virtual call chain unless the addresses differ, which HookMethod checks.
    Il2CppClass* ugui = FindClass("TMPro", "TextMeshProUGUI");
    Il2CppClass* mesh = FindClass("TMPro", "TextMeshPro");
    Il2CppClass* base = FindClass("TMPro", "TMP_Text");

    if (HookMethod(ugui, "set_text", 1, reinterpret_cast<void*>(&SetTextTmpUgui), reinterpret_cast<void**>(&g_originalTmpUgui), "TextMeshProUGUI.set_text")) { g_settersInstalled++; }
    if (HookMethod(mesh, "set_text", 1, reinterpret_cast<void*>(&SetTextTmpMesh), reinterpret_cast<void**>(&g_originalTmpMesh), "TextMeshPro.set_text")) { g_settersInstalled++; }
    if (HookMethod(base, "set_text", 1, reinterpret_cast<void*>(&SetTextTmpBase), reinterpret_cast<void**>(&g_originalTmpBase), "TMP_Text.set_text")) { g_settersInstalled++; }

    Log("%ld setter hook(s) installed", g_settersInstalled);
}

// --- entry ------------------------------------------------------------------------------------------------------------
static bool ResolveApi(HMODULE gameAssembly)
{
    struct Entry { const char* name; void** slot; };
    Entry entries[] = {
        { "il2cpp_domain_get", (void**)&p_domain_get },
        { "il2cpp_thread_attach", (void**)&p_thread_attach },
        { "il2cpp_domain_get_assemblies", (void**)&p_domain_get_assemblies },
        { "il2cpp_assembly_get_image", (void**)&p_assembly_get_image },
        { "il2cpp_image_get_name", (void**)&p_image_get_name },
        { "il2cpp_class_from_name", (void**)&p_class_from_name },
        { "il2cpp_class_get_method_from_name", (void**)&p_class_get_method_from_name },
        { "il2cpp_class_get_name", (void**)&p_class_get_name },
        { "il2cpp_object_get_class", (void**)&p_object_get_class },
        { "il2cpp_string_chars", (void**)&p_string_chars },
        { "il2cpp_string_length", (void**)&p_string_length },
        { "il2cpp_runtime_invoke", (void**)&p_runtime_invoke },
    };

    for (size_t i = 0; i < sizeof(entries) / sizeof(entries[0]); i++)
    {
        *entries[i].slot = GetProcAddress(gameAssembly, entries[i].name);
        if (*entries[i].slot == nullptr)
        {
            Log("FAILED: %s is not exported by GameAssembly.dll", entries[i].name);
            return false;
        }
    }
    return true;
}

static DWORD WINAPI Worker(void*)
{
    g_log = _fsopen(g_logPath.c_str(), "wt", _SH_DENYNO);
    Log("llt-tap il2cpp loader starting (setter build)");

    char gameDir[MAX_PATH];
    GetModuleFileNameA(nullptr, gameDir, MAX_PATH);
    char* slash = strrchr(gameDir, '\\');
    if (slash != nullptr) { *slash = '\0'; }

    char assemblyPath[MAX_PATH];
    sprintf_s(assemblyPath, "%s\\GameAssembly.dll", gameDir);
    HMODULE gameAssembly = LoadLibraryA(assemblyPath);
    if (gameAssembly == nullptr)
    {
        Log("FAILED to load %s (error %lu). This loader is for IL2CPP games.", assemblyPath, GetLastError());
        return 0;
    }

    MODULEINFO info = {};
    if (GetModuleInformation(GetCurrentProcess(), gameAssembly, &info, sizeof(info)))
    {
        g_gameAssemblyBase = reinterpret_cast<uintptr_t>(info.lpBaseOfDll);
        g_gameAssemblySize = info.SizeOfImage;
    }
    Log("GameAssembly.dll at %p, size %zu", reinterpret_cast<void*>(g_gameAssemblyBase), g_gameAssemblySize);

    if (!ResolveApi(gameAssembly)) { return 0; }

    Il2CppDomain domain = p_domain_get();
    p_thread_attach(domain);
    Log("attached to il2cpp domain %p", domain);

    g_objectClass = FindClass("UnityEngine", "Object");
    g_componentClass = FindClass("UnityEngine", "Component");
    g_transformClass = FindClass("UnityEngine", "Transform");
    if (g_objectClass == nullptr || g_componentClass == nullptr || g_transformClass == nullptr)
    {
        Log("FAILED: a core UnityEngine type was not found");
        return 0;
    }

    g_getName = p_class_get_method_from_name(g_objectClass, "get_name", 0);
    g_getTransform = p_class_get_method_from_name(g_componentClass, "get_transform", 0);
    g_getParent = p_class_get_method_from_name(g_transformClass, "get_parent", 0);
    if (g_getName == nullptr || g_getTransform == nullptr || g_getParent == nullptr)
    {
        Log("FAILED: a path method was not found (get_name %p, get_transform %p, get_parent %p)", g_getName, g_getTransform, g_getParent);
        return 0;
    }
    Log("path methods resolved");

    g_out = _fsopen(g_outPath.c_str(), "wt", _SH_DENYNO);
    if (g_out == nullptr) { Log("WARNING: cannot write %s", g_outPath.c_str()); }

    g_wireStarted = GetTickCount64();
    Log("wire: WIRE.md section 7 -- \\\\.\\pipe\\llt-game-tap while a receiver listens, else %s", g_outPath.c_str());

    if (MH_Initialize() != MH_OK) { Log("FAILED: MH_Initialize"); return 0; }
    InstallSetterHooks();

    if (g_settersInstalled == 0)
    {
        Log("FAILED: no set_text hook could be installed");
        return 0;
    }

    Log("ready; every text a TMP component is set to will be written (%ld unnamed widget(s) refused)", g_unnamed);
    return 0;
}

static std::string DocumentsFile(const char* name)
{
    char path[MAX_PATH];
    sprintf_s(path, "%s\\Documents\\%s", getenv("USERPROFILE"), name);
    return std::string(path);
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, void*)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(module);
        g_logPath = DocumentsFile("llt-tap-il2cpp-log.txt");
        g_outPath = DocumentsFile("llt-tap-il2cpp.jsonl");
        HANDLE thread = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
        if (thread != nullptr) { CloseHandle(thread); }
    }
    return TRUE;
}
