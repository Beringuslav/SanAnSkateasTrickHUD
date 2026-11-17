
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <Windows.h>
#include <Xinput.h>
#include <d3d9.h>
#include <MinHook.h>

#include <array>
#include <cstdint>
#include <vector>
#include <cmath>
#include <cstdio>
#include <algorithm>
#include <cstring>
#include <cwchar>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#pragma comment(lib, "d3d9.lib")

// ============================================================
// SanAnSkateasTrickHUD
// Independent ASI plugin for GTA San Andreas 1.0 US (32-bit).
// Original implementation. No SanAnSkateas source code used.
// ============================================================

static_assert(sizeof(void*) == 4,
    "SanAnSkateasTrickHUD must be compiled as a 32-bit plugin.");

namespace TrickHUD
{
    constexpr unsigned int VERSION_MAJOR = 1;
    constexpr unsigned int VERSION_MINOR = 0;
    constexpr unsigned int VERSION_PATCH = 0;

    using EndSceneFunction = HRESULT(WINAPI*)(IDirect3DDevice9*);
    using DrawFontsFunction = void(__cdecl*)();

    EndSceneFunction OriginalEndScene = nullptr;
    DrawFontsFunction OriginalDrawFonts = nullptr;

    // GTA SA 1.0 US CFont addresses.
    constexpr DWORD ADDRESS_CFONT_SET_SCALE = 0x719380;
    constexpr DWORD ADDRESS_CFONT_SET_COLOR = 0x719430;
    constexpr DWORD ADDRESS_CFONT_SET_STYLE = 0x719490;
    constexpr DWORD ADDRESS_CFONT_SET_ALPHA = 0x719500;
    constexpr DWORD ADDRESS_CFONT_SET_DROP_COLOR = 0x719510;
    constexpr DWORD ADDRESS_CFONT_SET_SHADOW = 0x719570;
    constexpr DWORD ADDRESS_CFONT_SET_EDGE = 0x719590;
    constexpr DWORD ADDRESS_CFONT_SET_PROPORTIONAL = 0x7195B0;
    constexpr DWORD ADDRESS_CFONT_SET_BACKGROUND = 0x7195C0;
    constexpr DWORD ADDRESS_CFONT_SET_JUSTIFY = 0x719600;
    constexpr DWORD ADDRESS_CFONT_SET_ORIENTATION = 0x719610;
    constexpr DWORD ADDRESS_CFONT_GET_STRING_WIDTH = 0x71A0E0;
    constexpr DWORD ADDRESS_CFONT_DRAW_FONTS = 0x71A210;
    constexpr DWORD ADDRESS_CFONT_PRINT_STRING = 0x71A700;

    struct CRGBA
    {
        unsigned char r;
        unsigned char g;
        unsigned char b;
        unsigned char a;
    };

    using SetScaleFunction = void(__cdecl*)(float, float);
    using SetColorFunction = void(__cdecl*)(CRGBA);
    using SetFontStyleFunction = void(__cdecl*)(short);
    using SetAlphaFadeFunction = void(__cdecl*)(float);
    using SetDropColorFunction = void(__cdecl*)(CRGBA);
    using SetDropShadowPositionFunction = void(__cdecl*)(short);
    using SetEdgeFunction = void(__cdecl*)(short);
    using SetProportionalFunction = void(__cdecl*)(bool);
    using SetBackgroundFunction = void(__cdecl*)(bool, bool);
    using SetJustifyFunction = void(__cdecl*)(bool);
    using SetOrientationFunction = void(__cdecl*)(unsigned char);
    using GetStringWidthFunction = float(__cdecl*)(const char*, bool, bool);
    using PrintStringFunction = void(__cdecl*)(float, float, const char*);

    constexpr unsigned char FONT_ALIGN_CENTER = 0;
    constexpr unsigned char FONT_ALIGN_LEFT = 1;
    constexpr unsigned char FONT_ALIGN_RIGHT = 2;

    constexpr short FONT_GOTHIC = 0;

    SetScaleFunction CFontSetScale =
        reinterpret_cast<SetScaleFunction>(ADDRESS_CFONT_SET_SCALE);

    SetColorFunction CFontSetColor =
        reinterpret_cast<SetColorFunction>(ADDRESS_CFONT_SET_COLOR);

    SetFontStyleFunction CFontSetFontStyle =
        reinterpret_cast<SetFontStyleFunction>(ADDRESS_CFONT_SET_STYLE);

    SetAlphaFadeFunction CFontSetAlphaFade =
        reinterpret_cast<SetAlphaFadeFunction>(ADDRESS_CFONT_SET_ALPHA);

    SetDropColorFunction CFontSetDropColor =
        reinterpret_cast<SetDropColorFunction>(ADDRESS_CFONT_SET_DROP_COLOR);

    SetDropShadowPositionFunction CFontSetDropShadow =
        reinterpret_cast<SetDropShadowPositionFunction>(ADDRESS_CFONT_SET_SHADOW);

    SetEdgeFunction CFontSetEdge =
        reinterpret_cast<SetEdgeFunction>(ADDRESS_CFONT_SET_EDGE);

    SetProportionalFunction CFontSetProportional =
        reinterpret_cast<SetProportionalFunction>(ADDRESS_CFONT_SET_PROPORTIONAL);

    SetBackgroundFunction CFontSetBackground =
        reinterpret_cast<SetBackgroundFunction>(ADDRESS_CFONT_SET_BACKGROUND);

    SetJustifyFunction CFontSetJustify =
        reinterpret_cast<SetJustifyFunction>(ADDRESS_CFONT_SET_JUSTIFY);

    SetOrientationFunction CFontSetOrientation =
        reinterpret_cast<SetOrientationFunction>(ADDRESS_CFONT_SET_ORIENTATION);

    GetStringWidthFunction CFontGetStringWidth =
        reinterpret_cast<GetStringWidthFunction>(ADDRESS_CFONT_GET_STRING_WIDTH);

    PrintStringFunction CFontPrintString =
        reinterpret_cast<PrintStringFunction>(ADDRESS_CFONT_PRINT_STRING);

    // --------------------------------------------------------
    // HUD configuration
    // --------------------------------------------------------

    constexpr float TEST_PROGRESS = 0.68f;

    constexpr float RING_SIZE = 128.0f;
    constexpr float RING_MARGIN_RIGHT = 28.0f;
    constexpr float RING_MARGIN_BOTTOM = 65.0f;

    constexpr int RING_SEGMENTS = 128;

    constexpr D3DCOLOR COLOR_RING_FILL =
        D3DCOLOR_ARGB(255, 53, 173, 77);

    constexpr D3DCOLOR COLOR_RING_EMPTY =
        D3DCOLOR_ARGB(150, 13, 47, 25);

    // --------------------------------------------------------
    // Skate session input detection
    // --------------------------------------------------------
    //
    // This plugin mirrors the original toggle inputs:
    // J or L3 + R3.
    //
    // It does not directly access the original mod's
    // internal g_skate.active variable.
    // --------------------------------------------------------

    using XInputGetStateFunction =
        DWORD(WINAPI*)(DWORD, XINPUT_STATE*);

    HMODULE XInputModule = nullptr;
    XInputGetStateFunction XInputGetStateProc = nullptr;

    bool SkateSessionVisible = false;

    bool PreviousJState = false;

    // Tracks whether input was being sampled while GTA
    // was the foreground process.
    bool InputWasForeground = false;

    constexpr ULONGLONG STICK_COMBO_WINDOW_MS = 100;

    struct ControllerInputState
    {
        bool leftStickHeld = false;
        bool rightStickHeld = false;

        ULONGLONG leftStickPressedAt = 0;
        ULONGLONG rightStickPressedAt = 0;
    };

    std::array<ControllerInputState, 4> ControllerStates{};

    bool IsGameForeground()
    {
        HWND foreground = GetForegroundWindow();

        if (!foreground)
            return false;

        DWORD processId = 0;

        GetWindowThreadProcessId(
            foreground,
            &processId
        );

        return processId == GetCurrentProcessId();
    }

    void InitializeXInput()
    {
        if (XInputGetStateProc)
            return;

        const wchar_t* dllNames[] =
        {
            L"xinput1_4.dll",
            L"xinput1_3.dll",
            L"xinput9_1_0.dll"
        };

        for (const wchar_t* dllName : dllNames)
        {
            HMODULE module = LoadLibraryW(dllName);

            if (!module)
                continue;

            auto getState =
                reinterpret_cast<XInputGetStateFunction>(
                    GetProcAddress(module, "XInputGetState")
                );

            if (getState)
            {
                XInputModule = module;
                XInputGetStateProc = getState;

                OutputDebugStringW(
                    L"[SanAnSkateasTrickHUD] XInput initialized.\n"
                );

                return;
            }

            FreeLibrary(module);
        }

        OutputDebugStringW(
            L"[SanAnSkateasTrickHUD] XInput unavailable.\n"
        );
    }

    // --------------------------------------------------------
    // Synchronize input states without generating a toggle.
    //
    // Called when GTA regains foreground focus. This prevents
    // a button that was already held during the focus change
    // from being interpreted as a fresh press.
    // --------------------------------------------------------

    void SynchronizeInputStates()
    {
        PreviousJState =
            (GetAsyncKeyState('J') & 0x8000) != 0;

        for (DWORD i = 0; i < ControllerStates.size(); ++i)
        {
            ControllerInputState& controller =
                ControllerStates[i];

            controller = {};

            if (!XInputGetStateProc)
                continue;

            XINPUT_STATE state{};

            const DWORD result =
                XInputGetStateProc(i, &state);

            if (result != ERROR_SUCCESS)
                continue;

            const WORD buttons =
                state.Gamepad.wButtons;

            controller.leftStickHeld =
                (buttons & XINPUT_GAMEPAD_LEFT_THUMB) != 0;

            controller.rightStickHeld =
                (buttons & XINPUT_GAMEPAD_RIGHT_THUMB) != 0;
        }
    }

    bool PollKeyboardToggle()
    {
        const bool held =
            (GetAsyncKeyState('J') & 0x8000) != 0;

        const bool pressed =
            held && !PreviousJState;

        PreviousJState = held;

        return pressed;
    }

    bool PollControllerToggle()
    {
        if (!XInputGetStateProc)
            return false;

        const ULONGLONG now = GetTickCount64();

        for (DWORD i = 0; i < ControllerStates.size(); ++i)
        {
            XINPUT_STATE state{};

            const DWORD result =
                XInputGetStateProc(i, &state);

            ControllerInputState& controller =
                ControllerStates[i];

            if (result != ERROR_SUCCESS)
            {
                controller = {};
                continue;
            }

            const WORD buttons =
                state.Gamepad.wButtons;

            const bool leftHeld =
                (buttons & XINPUT_GAMEPAD_LEFT_THUMB) != 0;

            const bool rightHeld =
                (buttons & XINPUT_GAMEPAD_RIGHT_THUMB) != 0;

            const bool leftPressed =
                leftHeld && !controller.leftStickHeld;

            const bool rightPressed =
                rightHeld && !controller.rightStickHeld;

            controller.leftStickHeld = leftHeld;
            controller.rightStickHeld = rightHeld;

            if (leftPressed)
            {
                controller.leftStickPressedAt = now;

                if (controller.rightStickPressedAt != 0 &&
                    now - controller.rightStickPressedAt <=
                    STICK_COMBO_WINDOW_MS)
                {
                    controller.leftStickPressedAt = 0;
                    controller.rightStickPressedAt = 0;

                    return true;
                }
            }

            if (rightPressed)
            {
                controller.rightStickPressedAt = now;

                if (controller.leftStickPressedAt != 0 &&
                    now - controller.leftStickPressedAt <=
                    STICK_COMBO_WINDOW_MS)
                {
                    controller.leftStickPressedAt = 0;
                    controller.rightStickPressedAt = 0;

                    return true;
                }
            }

            if (controller.leftStickPressedAt != 0 &&
                now - controller.leftStickPressedAt >
                STICK_COMBO_WINDOW_MS)
            {
                controller.leftStickPressedAt = 0;
            }

            if (controller.rightStickPressedAt != 0 &&
                now - controller.rightStickPressedAt >
                STICK_COMBO_WINDOW_MS)
            {
                controller.rightStickPressedAt = 0;
            }
        }

        return false;
    }

    void ResetInputStates()
    {
        PreviousJState = false;
        ControllerStates = {};
    }

    void ToggleSkateSession()
    {
        SkateSessionVisible = !SkateSessionVisible;

        if (SkateSessionVisible)
        {
            OutputDebugStringW(
                L"[SanAnSkateasTrickHUD] Skate session ON.\n"
            );
        }
        else
        {
            OutputDebugStringW(
                L"[SanAnSkateasTrickHUD] Skate session OFF.\n"
            );
        }
    }

    void UpdateSkateSession()
    {
        const bool foreground = IsGameForeground();

        // GTA has lost foreground focus.
        // Clear all input history so stale button states
        // cannot create a delayed or accidental toggle.
        if (!foreground)
        {
            if (InputWasForeground)
            {
                OutputDebugStringW(
                    L"[SanAnSkateasTrickHUD] Game focus lost; input states reset.\n"
                );
            }

            ResetInputStates();
            InputWasForeground = false;

            return;
        }

        // First frame after GTA regains focus:
        // synchronize the current physical button states.
        // Do not interpret already-held buttons as new presses.
        if (!InputWasForeground)
        {
            SynchronizeInputStates();
            InputWasForeground = true;

            OutputDebugStringW(
                L"[SanAnSkateasTrickHUD] Game focus regained; input states synchronized.\n"
            );

            return;
        }

        const bool keyboardToggle =
            PollKeyboardToggle();

        const bool controllerToggle =
            PollControllerToggle();

        if (keyboardToggle || controllerToggle)
            ToggleSkateSession();
    }

    // --------------------------------------------------------
    // Texture resources
    // --------------------------------------------------------

    IDirect3DTexture9* RingTexture = nullptr;
    IDirect3DDevice9* TextureDevice = nullptr;

    D3DVIEWPORT9 LastViewport{};
    bool HasLastViewport = false;

    // --------------------------------------------------------
    // 2D vertex format
    // --------------------------------------------------------

    struct Vertex
    {
        float x;
        float y;
        float z;
        float rhw;
        D3DCOLOR color;
        float u;
        float v;
    };

    // --------------------------------------------------------
    // Find game directory and external texture
    // --------------------------------------------------------

    bool GetTexturePath(wchar_t* output, DWORD outputSize)
    {
        if (!output || outputSize == 0)
            return false;

        DWORD length = GetModuleFileNameW(
            nullptr,
            output,
            outputSize
        );

        if (length == 0 || length >= outputSize)
            return false;

        wchar_t* lastSlash = wcsrchr(output, L'\\');

        if (!lastSlash)
            return false;

        *(lastSlash + 1) = L'\0';

        if (wcscat_s(
            output,
            outputSize,
            L"SanAnskateas\\TrickHUD\\radardisc.png") != 0)
        {
            return false;
        }

        return true;
    }

    // --------------------------------------------------------
    // Convert PNG luminance into a texture alpha mask
    // --------------------------------------------------------

    bool CreateRingTexture(
        IDirect3DDevice9* device,
        const wchar_t* path)
    {
        if (!device || !path)
            return false;

        FILE* file = nullptr;

        if (_wfopen_s(&file, path, L"rb") != 0 || !file)
            return false;

        int width = 0;
        int height = 0;
        int sourceChannels = 0;

        unsigned char* pixels = stbi_load_from_file(
            file,
            &width,
            &height,
            &sourceChannels,
            4
        );

        fclose(file);

        if (!pixels || width <= 0 || height <= 0)
        {
            if (pixels)
                stbi_image_free(pixels);

            return false;
        }

        unsigned int cornerLuminance = 0;
        unsigned int validCorners = 0;

        const int cornerCoordinates[4][2] =
        {
            { 0, 0 },
            { width - 1, 0 },
            { 0, height - 1 },
            { width - 1, height - 1 }
        };

        for (int i = 0; i < 4; ++i)
        {
            const int x = cornerCoordinates[i][0];
            const int y = cornerCoordinates[i][1];

            const unsigned char* pixel =
                pixels + (y * width + x) * 4;

            if (pixel[3] == 0)
                continue;

            const unsigned int luminance =
                (pixel[0] * 299u +
                    pixel[1] * 587u +
                    pixel[2] * 114u) / 1000u;

            cornerLuminance += luminance;
            ++validCorners;
        }

        bool invertMask = false;

        if (validCorners > 0)
        {
            const unsigned int average =
                cornerLuminance / validCorners;

            invertMask = average > 127;
        }

        IDirect3DTexture9* texture = nullptr;

        HRESULT result = device->CreateTexture(
            static_cast<UINT>(width),
            static_cast<UINT>(height),
            1,
            0,
            D3DFMT_A8R8G8B8,
            D3DPOOL_MANAGED,
            &texture,
            nullptr
        );

        if (FAILED(result) || !texture)
        {
            stbi_image_free(pixels);
            return false;
        }

        D3DLOCKED_RECT locked{};

        result = texture->LockRect(
            0,
            &locked,
            nullptr,
            0
        );

        if (FAILED(result))
        {
            texture->Release();
            stbi_image_free(pixels);
            return false;
        }

        for (int y = 0; y < height; ++y)
        {
            DWORD* destination =
                reinterpret_cast<DWORD*>(
                    static_cast<unsigned char*>(locked.pBits)
                    + y * locked.Pitch
                );

            for (int x = 0; x < width; ++x)
            {
                const unsigned char* source =
                    pixels + (y * width + x) * 4;

                const unsigned int luminance =
                    (source[0] * 299u +
                        source[1] * 587u +
                        source[2] * 114u) / 1000u;

                const unsigned int mask =
                    invertMask
                    ? 255u - luminance
                    : luminance;

                const unsigned int alpha =
                    (mask * source[3]) / 255u;

                destination[x] = D3DCOLOR_ARGB(
                    alpha,
                    255,
                    255,
                    255
                );
            }
        }

        texture->UnlockRect(0);
        stbi_image_free(pixels);

        RingTexture = texture;

        if (TextureDevice)
            TextureDevice->Release();

        TextureDevice = device;
        TextureDevice->AddRef();

        return true;
    }

    // --------------------------------------------------------
    // Load texture for the current D3D device
    // --------------------------------------------------------

    bool EnsureRingTexture(IDirect3DDevice9* device)
    {
        if (!device)
            return false;

        if (RingTexture && TextureDevice == device)
            return true;

        if (RingTexture)
        {
            RingTexture->Release();
            RingTexture = nullptr;
        }

        if (TextureDevice)
        {
            TextureDevice->Release();
            TextureDevice = nullptr;
        }

        wchar_t path[MAX_PATH]{};

        if (!GetTexturePath(path, MAX_PATH))
            return false;

        if (!CreateRingTexture(device, path))
        {
            OutputDebugStringW(
                L"[SanAnSkateasTrickHUD] radardisc.png loading failed.\n"
            );

            return false;
        }

        OutputDebugStringW(
            L"[SanAnSkateasTrickHUD] radardisc.png loaded successfully.\n"
        );

        return true;
    }

    // --------------------------------------------------------
    // Set fixed-function texture rendering states
    // --------------------------------------------------------

    void ConfigureTextureRendering(IDirect3DDevice9* device)
    {
        device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
        device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        device->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);

        device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
        device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        device->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);

        device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);

        device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    }

    // --------------------------------------------------------
    // Draw complete textured ring
    // --------------------------------------------------------

    void DrawRingQuad(
        IDirect3DDevice9* device,
        float x,
        float y,
        float size,
        D3DCOLOR color)
    {
        const float right = x + size;
        const float bottom = y + size;

        const Vertex vertices[6] =
        {
            { x,     y,      0.0f, 1.0f, color, 0.0f, 0.0f },
            { right, y,      0.0f, 1.0f, color, 1.0f, 0.0f },
            { x,     bottom, 0.0f, 1.0f, color, 0.0f, 1.0f },

            { x,     bottom, 0.0f, 1.0f, color, 0.0f, 1.0f },
            { right, y,      0.0f, 1.0f, color, 1.0f, 0.0f },
            { right, bottom, 0.0f, 1.0f, color, 1.0f, 1.0f }
        };

        device->DrawPrimitiveUP(
            D3DPT_TRIANGLELIST,
            2,
            vertices,
            sizeof(Vertex)
        );
    }

    // --------------------------------------------------------
    // Draw progress using a textured triangle fan
    // --------------------------------------------------------

    void DrawProgressWedge(
        IDirect3DDevice9* device,
        float x,
        float y,
        float size,
        float progress,
        D3DCOLOR color)
    {
        if (!device)
            return;

        progress = std::clamp(progress, 0.0f, 1.0f);

        if (progress <= 0.0f)
            return;

        if (progress >= 1.0f)
        {
            DrawRingQuad(device, x, y, size, color);
            return;
        }

        const float centerX = x + size * 0.5f;
        const float centerY = y + size * 0.5f;

        std::vector<Vertex> vertices;

        const int segmentCount = static_cast<int>(
            std::ceil(RING_SEGMENTS * progress)
        );

        vertices.reserve(segmentCount * 3);

        const Vertex center =
        {
            centerX,
            centerY,
            0.0f,
            1.0f,
            color,
            0.5f,
            0.5f
        };

        const float radius = size * 0.5f;

        const float endAngle =
            -1.57079632679f + progress * 6.28318530718f;

        for (int i = 0; i < segmentCount; ++i)
        {
            const float angle1 =
                -1.57079632679f +
                (endAngle + 1.57079632679f) *
                static_cast<float>(i) / segmentCount;

            const float angle2 =
                -1.57079632679f +
                (endAngle + 1.57079632679f) *
                static_cast<float>(i + 1) / segmentCount;

            const float u1 = 0.5f + std::cos(angle1) * 0.5f;
            const float v1 = 0.5f + std::sin(angle1) * 0.5f;

            const float u2 = 0.5f + std::cos(angle2) * 0.5f;
            const float v2 = 0.5f + std::sin(angle2) * 0.5f;

            const Vertex first =
            {
                centerX + std::cos(angle1) * radius,
                centerY + std::sin(angle1) * radius,
                0.0f,
                1.0f,
                color,
                u1,
                v1
            };

            const Vertex second =
            {
                centerX + std::cos(angle2) * radius,
                centerY + std::sin(angle2) * radius,
                0.0f,
                1.0f,
                color,
                u2,
                v2
            };

            vertices.push_back(center);
            vertices.push_back(first);
            vertices.push_back(second);
        }

        if (!vertices.empty())
        {
            device->DrawPrimitiveUP(
                D3DPT_TRIANGLELIST,
                static_cast<UINT>(vertices.size() / 3),
                vertices.data(),
                sizeof(Vertex)
            );
        }
    }

    // --------------------------------------------------------
    // Small water-like ripple at progress endpoint
    // --------------------------------------------------------

    void DrawRippleCircle(
        IDirect3DDevice9* device,
        float centerX,
        float centerY,
        float radius,
        D3DCOLOR color)
    {
        constexpr int SEGMENTS = 20;

        std::array<Vertex, SEGMENTS + 1> vertices{};

        for (int i = 0; i <= SEGMENTS; ++i)
        {
            const float angle =
                static_cast<float>(i) *
                6.28318530718f / SEGMENTS;

            vertices[i] =
            {
                centerX + std::cos(angle) * radius,
                centerY + std::sin(angle) * radius,
                0.0f,
                1.0f,
                color,
                0.0f,
                0.0f
            };
        }

        device->DrawPrimitiveUP(
            D3DPT_LINESTRIP,
            SEGMENTS,
            vertices.data(),
            sizeof(Vertex)
        );
    }

    void DrawProgressRipple(
        IDirect3DDevice9* device,
        float x,
        float y,
        float size,
        float progress)
    {
        if (progress <= 0.0f || progress >= 1.0f)
            return;

        const float angle =
            -1.57079632679f +
            progress * 6.28318530718f;

        const float centerX =
            x + size * 0.5f +
            std::cos(angle) * size * 0.39f;

        const float centerY =
            y + size * 0.5f +
            std::sin(angle) * size * 0.39f;

        DrawRippleCircle(
            device,
            centerX,
            centerY,
            3.0f,
            D3DCOLOR_ARGB(125, 100, 230, 130)
        );

        DrawRippleCircle(
            device,
            centerX,
            centerY,
            5.0f,
            D3DCOLOR_ARGB(65, 100, 230, 130)
        );
    }

    // --------------------------------------------------------
    // Draw test ring
    // --------------------------------------------------------

    void DrawTestRing(
        IDirect3DDevice9* device,
        const D3DVIEWPORT9& viewport)
    {
        if (!device || !EnsureRingTexture(device))
            return;

        const float size = RING_SIZE;

        const float x =
            static_cast<float>(viewport.X + viewport.Width)
            - RING_MARGIN_RIGHT - size;

        const float y =
            static_cast<float>(viewport.Y + viewport.Height)
            - RING_MARGIN_BOTTOM - size;

        device->SetTexture(0, RingTexture);

        ConfigureTextureRendering(device);

        DrawRingQuad(
            device,
            x,
            y,
            size,
            COLOR_RING_EMPTY
        );

        DrawProgressWedge(
            device,
            x,
            y,
            size,
            TEST_PROGRESS,
            COLOR_RING_FILL
        );

        device->SetTexture(0, nullptr);

        device->SetTextureStageState(
            0,
            D3DTSS_COLOROP,
            D3DTOP_SELECTARG1
        );

        device->SetTextureStageState(
            0,
            D3DTSS_COLORARG1,
            D3DTA_DIFFUSE
        );

        device->SetTextureStageState(
            0,
            D3DTSS_ALPHAOP,
            D3DTOP_SELECTARG1
        );

        device->SetTextureStageState(
            0,
            D3DTSS_ALPHAARG1,
            D3DTA_DIFFUSE
        );

        DrawProgressRipple(
            device,
            x,
            y,
            size,
            TEST_PROGRESS
        );
    }

    // --------------------------------------------------------
    // Native GTA SA font helpers
    // --------------------------------------------------------

    void ConfigureNativeFont(
        float scaleX,
        float scaleY,
        CRGBA color)
    {
        CFontSetFontStyle(FONT_GOTHIC);
        CFontSetScale(scaleX, scaleY);
        CFontSetColor(color);

        CFontSetAlphaFade(255.0f);

        CFontSetDropColor({ 0, 0, 0, 230 });
        CFontSetDropShadow(1);
        CFontSetEdge(1);

        CFontSetProportional(true);
        CFontSetBackground(false, false);
        CFontSetJustify(false);

        CFontSetOrientation(FONT_ALIGN_LEFT);
    }

    float GetNativeTextWidth(
        const char* text,
        float scaleX,
        float scaleY)
    {
        if (!text || !*text)
            return 0.0f;

        CFontSetScale(scaleX, scaleY);

        return CFontGetStringWidth(
            text,
            true,
            false
        );
    }

    // --------------------------------------------------------
    // Queue text using GTA's native screen coordinates.
    //
    // Coordinates are kept in the same space as the D3D
    // viewport. No fixed 640x448 conversion is applied.
    // --------------------------------------------------------

    void QueueNativeText(
        const char* text,
        float pixelX,
        float pixelY,
        float viewportWidth,
        float viewportHeight,
        float scaleX,
        float scaleY,
        CRGBA color,
        bool center)
    {
        if (!text || !*text)
            return;

        if (viewportWidth <= 0.0f || viewportHeight <= 0.0f)
            return;

        ConfigureNativeFont(
            scaleX,
            scaleY,
            color
        );

        float finalX = pixelX;
        const float finalY = pixelY;

        if (center)
        {
            const float textWidth =
                CFontGetStringWidth(
                    text,
                    true,
                    false
                );

            // Keep GTA's returned text width in its native
            // coordinate system, matching the working version.
            finalX -= textWidth * 0.5f;
        }

        CFontPrintString(
            finalX,
            finalY,
            text
        );
    }

    // --------------------------------------------------------
    // Queue HUD text before the original GTA font renderer
    // --------------------------------------------------------

    void QueueTestHUDText()
    {
        if (!SkateSessionVisible)
            return;

        if (!HasLastViewport)
            return;

        const float viewportWidth =
            static_cast<float>(LastViewport.Width);

        const float viewportHeight =
            static_cast<float>(LastViewport.Height);

        if (viewportWidth <= 0.0f || viewportHeight <= 0.0f)
            return;

        const float ringX =
            static_cast<float>(LastViewport.X + LastViewport.Width)
            - RING_MARGIN_RIGHT - RING_SIZE;

        const float ringY =
            static_cast<float>(LastViewport.Y + LastViewport.Height)
            - RING_MARGIN_BOTTOM - RING_SIZE;

        const float ringCenterX =
            ringX + RING_SIZE * 0.5f;

        const float ringCenterY =
            ringY + RING_SIZE * 0.5f;

        // Multiplier inside the transparent center of radardisc.
        QueueNativeText(
            "X1.5",
            ringCenterX,
            ringCenterY - 8.0f,
            viewportWidth,
            viewportHeight,
            0.56f,
            1.10f,
            { 53, 173, 77, 255 },
            true
        );

        // Current combo points below the ring.
        QueueNativeText(
            "1,250",
            ringCenterX,
            ringY + RING_SIZE + 7.0f,
            viewportWidth,
            viewportHeight,
            0.56f,
            1.10f,
            { 255, 255, 255, 255 },
            true
        );

        // Total player score above the ring.
        QueueNativeText(
            "12,450",
            ringCenterX,
            ringY - 43.0f,
            viewportWidth,
            viewportHeight,
            0.50f,
            0.98f,
            { 255, 255, 255, 255 },
            true
        );

        // Score label below the total score.
        QueueNativeText(
            "SCORE",
            ringCenterX,
            ringY - 22.0f,
            viewportWidth,
            viewportHeight,
            0.36f,
            0.75f,
            { 255, 255, 255, 255 },
            true
        );

        // Test trick list on the left side of the ring.
        constexpr const char* TRICK_NAMES[] =
        {
            "KICKFLIP",
            "POP SHOVE-IT",
            "MANUAL"
        };

        constexpr int TRICK_COUNT =
            static_cast<int>(
                sizeof(TRICK_NAMES) / sizeof(TRICK_NAMES[0])
            );

        constexpr float TRICK_LINE_GAP = 19.0f;
        constexpr float TRICK_LIST_GAP = 12.0f;

        constexpr float TRICK_SCALE_X = 0.36f;
        constexpr float TRICK_SCALE_Y = 0.75f;

        const float trickListHeight =
            (TRICK_COUNT - 1) * TRICK_LINE_GAP;

        const float trickStartY =
            ringCenterY - trickListHeight * 0.5f;

        const float trickRight =
            ringX - TRICK_LIST_GAP;

        for (int i = 0; i < TRICK_COUNT; ++i)
        {
            const float textWidth =
                GetNativeTextWidth(
                    TRICK_NAMES[i],
                    TRICK_SCALE_X,
                    TRICK_SCALE_Y
                );

            // Use the width returned by GTA directly.
            // Do not convert it to another coordinate system.
            const float textPixelX =
                trickRight - textWidth;

            QueueNativeText(
                TRICK_NAMES[i],
                textPixelX,
                trickStartY + i * TRICK_LINE_GAP,
                viewportWidth,
                viewportHeight,
                TRICK_SCALE_X,
                TRICK_SCALE_Y,
                { 255, 255, 255, 255 },
                false
            );
        }
    }

    // --------------------------------------------------------
    // Hook for GTA SA CFont::DrawFonts
    // --------------------------------------------------------

    void __cdecl HookDrawFonts()
    {
        QueueTestHUDText();

        if (OriginalDrawFonts)
            OriginalDrawFonts();
    }

    // --------------------------------------------------------
    // Draw ring HUD
    // --------------------------------------------------------

    void DrawTestHUD(IDirect3DDevice9* device)
    {
        if (!device)
            return;

        if (!SkateSessionVisible)
            return;

        D3DVIEWPORT9 viewport{};

        if (FAILED(device->GetViewport(&viewport)))
            return;

        LastViewport = viewport;
        HasLastViewport = true;

        IDirect3DStateBlock9* stateBlock = nullptr;

        if (FAILED(device->CreateStateBlock(
            D3DSBT_ALL,
            &stateBlock)) || !stateBlock)
        {
            return;
        }

        stateBlock->Capture();

        device->SetTexture(0, nullptr);
        device->SetPixelShader(nullptr);
        device->SetVertexShader(nullptr);

        device->SetFVF(
            D3DFVF_XYZRHW |
            D3DFVF_DIFFUSE |
            D3DFVF_TEX1
        );

        device->SetRenderState(D3DRS_LIGHTING, FALSE);
        device->SetRenderState(D3DRS_ZENABLE, FALSE);
        device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);

        device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);

        device->SetRenderState(
            D3DRS_SRCBLEND,
            D3DBLEND_SRCALPHA
        );

        device->SetRenderState(
            D3DRS_DESTBLEND,
            D3DBLEND_INVSRCALPHA
        );

        device->SetRenderState(
            D3DRS_SCISSORTESTENABLE,
            FALSE
        );

        // Native GTA font is rendered separately by HookDrawFonts.
        // This function draws only the ring and its ripple.
        DrawTestRing(device, viewport);

        stateBlock->Apply();
        stateBlock->Release();
    }

    // --------------------------------------------------------
    // Direct3D 9 EndScene hook
    // --------------------------------------------------------

    HRESULT WINAPI HookEndScene(IDirect3DDevice9* device)
    {
        // Update the mirrored session state once per EndScene.
        UpdateSkateSession();

        DrawTestHUD(device);

        if (OriginalEndScene)
            return OriginalEndScene(device);

        return D3D_OK;
    }

    // --------------------------------------------------------
    // Temporary window for obtaining the D3D9 method address
    // --------------------------------------------------------

    LRESULT CALLBACK DummyWindowProc(
        HWND window,
        UINT message,
        WPARAM wParam,
        LPARAM lParam)
    {
        return DefWindowProcW(
            window,
            message,
            wParam,
            lParam
        );
    }

    bool InstallEndSceneHook()
    {
        const wchar_t* className =
            L"SanAnSkateasTrickHUD_DummyWindow";

        WNDCLASSEXW windowClass{};
        windowClass.cbSize = sizeof(WNDCLASSEXW);
        windowClass.lpfnWndProc = DummyWindowProc;
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.lpszClassName = className;

        if (!RegisterClassExW(&windowClass))
        {
            if (GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
                return false;
        }

        HWND window = CreateWindowExW(
            0,
            className,
            L"TrickHUD",
            WS_OVERLAPPEDWINDOW,
            0, 0, 100, 100,
            nullptr,
            nullptr,
            GetModuleHandleW(nullptr),
            nullptr
        );

        if (!window)
            return false;

        IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);

        if (!d3d)
        {
            DestroyWindow(window);
            return false;
        }

        D3DPRESENT_PARAMETERS parameters{};
        parameters.Windowed = TRUE;
        parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
        parameters.BackBufferFormat = D3DFMT_UNKNOWN;
        parameters.hDeviceWindow = window;

        IDirect3DDevice9* device = nullptr;

        HRESULT result = d3d->CreateDevice(
            D3DADAPTER_DEFAULT,
            D3DDEVTYPE_HAL,
            window,
            D3DCREATE_SOFTWARE_VERTEXPROCESSING,
            &parameters,
            &device
        );

        if (FAILED(result) || !device)
        {
            d3d->Release();
            DestroyWindow(window);
            return false;
        }

        // IDirect3DDevice9::EndScene vtable index: 42.
        void** vtable = *reinterpret_cast<void***>(device);
        void* endSceneAddress = vtable[42];

        MH_STATUS status = MH_CreateHook(
            endSceneAddress,
            &HookEndScene,
            reinterpret_cast<void**>(&OriginalEndScene)
        );

        if (status == MH_OK)
            status = MH_EnableHook(endSceneAddress);

        device->Release();
        d3d->Release();
        DestroyWindow(window);

        if (status != MH_OK)
        {
            MH_RemoveHook(endSceneAddress);
            return false;
        }

        OutputDebugStringW(
            L"[SanAnSkateasTrickHUD] EndScene hook installed.\n"
        );

        return true;
    }

    // --------------------------------------------------------
    // Install GTA SA native font hook
    // --------------------------------------------------------

    bool InstallDrawFontsHook()
    {
        void* drawFontsAddress =
            reinterpret_cast<void*>(ADDRESS_CFONT_DRAW_FONTS);

        MH_STATUS status = MH_CreateHook(
            drawFontsAddress,
            &HookDrawFonts,
            reinterpret_cast<void**>(&OriginalDrawFonts)
        );

        if (status != MH_OK)
        {
            OutputDebugStringW(
                L"[SanAnSkateasTrickHUD] CFont hook creation failed.\n"
            );

            return false;
        }

        status = MH_EnableHook(drawFontsAddress);

        if (status != MH_OK)
        {
            MH_RemoveHook(drawFontsAddress);

            OutputDebugStringW(
                L"[SanAnSkateasTrickHUD] CFont hook activation failed.\n"
            );

            return false;
        }

        OutputDebugStringW(
            L"[SanAnSkateasTrickHUD] CFont::DrawFonts hook installed.\n"
        );

        return true;
    }

    // --------------------------------------------------------
    // Plugin initialization
    // --------------------------------------------------------

    DWORD WINAPI InitializeThread(LPVOID)
    {
        // Load XInput before the rendering hooks are installed.
        InitializeXInput();

        if (MH_Initialize() != MH_OK)
        {
            OutputDebugStringW(
                L"[SanAnSkateasTrickHUD] MinHook initialization failed.\n"
            );

            return 1;
        }

        if (!InstallDrawFontsHook())
        {
            OutputDebugStringW(
                L"[SanAnSkateasTrickHUD] CFont hook installation failed.\n"
            );

            MH_Uninitialize();
            return 1;
        }

        if (!InstallEndSceneHook())
        {
            OutputDebugStringW(
                L"[SanAnSkateasTrickHUD] EndScene hook installation failed.\n"
            );

            MH_DisableHook(
                reinterpret_cast<void*>(ADDRESS_CFONT_DRAW_FONTS)
            );

            MH_RemoveHook(
                reinterpret_cast<void*>(ADDRESS_CFONT_DRAW_FONTS)
            );

            MH_Uninitialize();
            return 1;
        }

        OutputDebugStringW(
            L"[SanAnSkateasTrickHUD] Initialization successful.\n"
        );

        return 0;
    }
}

// ============================================================
// DLL entry point
// ============================================================

BOOL APIENTRY DllMain(
    HMODULE hModule,
    DWORD reason,
    LPVOID reserved)
{
    UNREFERENCED_PARAMETER(reserved);

    switch (reason)
    {
    case DLL_PROCESS_ATTACH:
    {
        DisableThreadLibraryCalls(hModule);

        HANDLE thread = CreateThread(
            nullptr,
            0,
            TrickHUD::InitializeThread,
            nullptr,
            0,
            nullptr
        );

        if (thread)
            CloseHandle(thread);

        break;
    }

    case DLL_PROCESS_DETACH:
        // No complex cleanup inside DllMain.
        break;

    default:
        break;
    }

    return TRUE;
}
