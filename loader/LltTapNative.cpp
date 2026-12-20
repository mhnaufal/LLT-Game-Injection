// RX-5: the injected loader. Finds the game's own Mono, attaches, and starts our managed tap. No BepInEx, no Harmony,
// no MinHook, no code patching of the game.
//
// Threading: DllMain only starts a worker, because everything below calls into the runtime and DllMain must not block
// under the loader lock. The managed side then hops onto Unity's main thread through a callback Unity already publishes
// (PlayerLoop, or Camera.onPreCull as a fallback) — that hop is what makes this comparable to what BepInEx provides,
// without the doorstop.
//
// Research only. Single-player games the owner owns; never an online title or anything with anti-cheat (D-07).

#include <windows.h>
#include <share.h>
#include <stdio.h>
#include <string>

typedef void* MonoDomain;
typedef void* MonoAssembly;
typedef void* MonoImage;
typedef void* MonoClass;
typedef void* MonoMethod;
typedef void* MonoObject;
typedef void* MonoThread;

typedef MonoDomain (*MonoGetRootDomain)(void);
typedef MonoThread (*MonoThreadAttach)(MonoDomain);
typedef MonoAssembly* (*MonoDomainAssemblyOpen)(MonoDomain, const char*);
typedef MonoImage* (*MonoAssemblyGetImage)(MonoAssembly*);
typedef MonoClass* (*MonoClassFromName)(MonoImage*, const char*, const char*);
typedef MonoMethod* (*MonoClassGetMethodFromName)(MonoClass*, const char*, int);
typedef MonoObject* (*MonoRuntimeInvoke)(MonoMethod*, void*, void**, MonoObject**);

static HMODULE g_self;
static FILE* g_log;
static char g_moduleDir[MAX_PATH];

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

static DWORD WINAPI Worker(void*)
{
    // Same file the managed half appends to, so there is one log to read instead of two. _SH_DENYNO matters: with a
    // plain fopen the log is locked for the whole run and cannot be read while the game is up (hit 2026-11-03).
    char logPath[MAX_PATH];
    sprintf_s(logPath, MAX_PATH, "%s\\Documents\\llt-tap-injected-log.txt", getenv("USERPROFILE"));
    g_log = _fsopen(logPath, "wt", _SH_DENYNO);
    Log("llt-tap native loader, module dir %s", g_moduleDir);

    // The Mono the game is actually using, not "some mono": derived from the game's own folder layout.
    char gameDir[MAX_PATH];
    GetModuleFileNameA(nullptr, gameDir, MAX_PATH);
    char* slash = strrchr(gameDir, '\\');
    if (slash != nullptr) { *slash = '\0'; }

    char monoPath[MAX_PATH];
    sprintf_s(monoPath, MAX_PATH, "%s\\MonoBleedingEdge\\EmbedRuntime\\mono-2.0-bdwgc.dll", gameDir);
    HMODULE mono = LoadLibraryA(monoPath);
    if (mono == nullptr)
    {
        Log("FAILED to load %s (error %lu). Mono games look like this; IL2CPP ones have GameAssembly.dll instead.", monoPath, GetLastError());
        return 0;
    }
    Log("loaded %s", monoPath);

    MonoGetRootDomain getRootDomain = (MonoGetRootDomain)GetProcAddress(mono, "mono_get_root_domain");
    MonoThreadAttach threadAttach = (MonoThreadAttach)GetProcAddress(mono, "mono_thread_attach");
    MonoDomainAssemblyOpen assemblyOpen = (MonoDomainAssemblyOpen)GetProcAddress(mono, "mono_domain_assembly_open");
    MonoAssemblyGetImage getImage = (MonoAssemblyGetImage)GetProcAddress(mono, "mono_assembly_get_image");
    MonoClassFromName classFromName = (MonoClassFromName)GetProcAddress(mono, "mono_class_from_name");
    MonoClassGetMethodFromName methodFromName = (MonoClassGetMethodFromName)GetProcAddress(mono, "mono_class_get_method_from_name");
    MonoRuntimeInvoke runtimeInvoke = (MonoRuntimeInvoke)GetProcAddress(mono, "mono_runtime_invoke");

    if (!getRootDomain || !threadAttach || !assemblyOpen || !getImage || !classFromName || !methodFromName || !runtimeInvoke)
    {
        Log("FAILED: this mono does not export the embedding API we need");
        return 0;
    }

    MonoDomain domain = getRootDomain();
    threadAttach(domain);
    Log("attached to mono domain %p", domain);

    char managedPath[MAX_PATH];
    sprintf_s(managedPath, MAX_PATH, "%s\\LltTap.Managed.dll", g_moduleDir);
    if (GetFileAttributesA(managedPath) == INVALID_FILE_ATTRIBUTES)
    {
        Log("FAILED: %s is missing", managedPath);
        return 0;
    }

    MonoAssembly* assembly = assemblyOpen(domain, managedPath);
    if (assembly == nullptr)
    {
        Log("FAILED: mono_domain_assembly_open(%s) returned null", managedPath);
        return 0;
    }

    MonoImage* image = getImage(assembly);
    // Namespace and type are the managed ones: Llt.Bootstrap (root namespace Llt, not LltTap).
    MonoClass* bootstrap = classFromName(image, "Llt", "Bootstrap");
    if (bootstrap == nullptr)
    {
        Log("FAILED: LltTap.Bootstrap not found in %s", managedPath);
        return 0;
    }

    MonoMethod* start = methodFromName(bootstrap, "Start", 0);
    if (start == nullptr)
    {
        Log("FAILED: LltTap.Bootstrap.Start() not found");
        return 0;
    }

    // Start() takes no arguments and derives its paths from Assembly.Location, so nothing has to cross this boundary.
    MonoObject* exception = nullptr;
    Log("invoking LltTap.Bootstrap.Start()");
    runtimeInvoke(start, nullptr, nullptr, &exception);
    if (exception != nullptr)
    {
        Log("FAILED: managed Start threw (exception object %p)", exception);
        return 0;
    }

    Log("managed tap started");
    return 0;
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, void*)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        g_self = module;
        DisableThreadLibraryCalls(module);
        GetModuleFileNameA(module, g_moduleDir, MAX_PATH);
        char* slash = strrchr(g_moduleDir, '\\');
        if (slash != nullptr) { *slash = '\0'; }
        HANDLE thread = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
        if (thread != nullptr) { CloseHandle(thread); }
    }
    return TRUE;
}
