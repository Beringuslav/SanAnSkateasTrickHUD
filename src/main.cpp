
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <Windows.h>

// ============================================================
// SanAnSkateasTrickHUD
// Standalone ASI plugin for GTA San Andreas 1.0 US (32-bit).
//
// This plugin is an independent implementation.
// It does not modify or reuse the original SanAnSkateas code.
// ============================================================

static_assert(sizeof(void*) == 4,
    "SanAnSkateasTrickHUD must be compiled as a 32-bit plugin.");

// Plugin version
namespace TrickHUD
{
    constexpr unsigned int VERSION_MAJOR = 1;
    constexpr unsigned int VERSION_MINOR = 0;
    constexpr unsigned int VERSION_PATCH = 0;
}

// Minimal DLL entry point.
// Heavy initialization will be performed later,
// outside DllMain, to avoid loader-lock problems.

BOOL APIENTRY DllMain(
    HMODULE hModule,
    DWORD reason,
    LPVOID reserved)
{
    UNREFERENCED_PARAMETER(reserved);

    switch (reason)
    {
    case DLL_PROCESS_ATTACH:
        DisableThreadLibraryCalls(hModule);
        break;

    case DLL_PROCESS_DETACH:
        break;

    default:
        break;
    }

    return TRUE;
}
