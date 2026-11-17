
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <Windows.h>
#include <d3d9.h>
#include <MinHook.h>

#include <array>
#include <cstdint>
#include <cstddef>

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

    EndSceneFunction OriginalEndScene = nullptr;

    // --------------------------------------------------------
    // Simple original 5x7 bitmap font
    // --------------------------------------------------------

    const std::uint8_t* GetGlyph(char character)
    {
        static constexpr std::uint8_t T[7] =
        {
            31, 4, 4, 4, 4, 4, 4
        };

        static constexpr std::uint8_t R[7] =
        {
            30, 17, 17, 30, 20, 18, 17
        };

        static constexpr std::uint8_t I[7] =
        {
            31, 4, 4, 4, 4, 4, 31
        };

        static constexpr std::uint8_t C[7] =
        {
            14, 17, 16, 16, 16, 17, 14
        };

        static constexpr std::uint8_t K[7] =
        {
            17, 18, 20, 24, 20, 18, 17
        };

        static constexpr std::uint8_t H[7] =
        {
            17, 17, 17, 31, 17, 17, 17
        };

        static constexpr std::uint8_t U[7] =
        {
            17, 17, 17, 17, 17, 17, 14
        };

        static constexpr std::uint8_t D[7] =
        {
            30, 17, 17, 17, 17, 17, 30
        };

        switch (character)
        {
        case 'T': return T;
        case 'R': return R;
        case 'I': return I;
        case 'C': return C;
        case 'K': return K;
        case 'H': return H;
        case 'U': return U;
        case 'D': return D;
        default:  return nullptr;
        }
    }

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
    };

    constexpr DWORD MAX_VERTICES = 8 * 5 * 7 * 6;

    // --------------------------------------------------------
    // Build bitmap text geometry
    // --------------------------------------------------------

    void DrawBitmapText(
        IDirect3DDevice9* device,
        const char* text,
        float x,
        float y,
        float scale,
        D3DCOLOR color,
        float offsetX = 0.0f,
        float offsetY = 0.0f)
    {
        if (!device || !text)
            return;

        std::array<Vertex, MAX_VERTICES> vertices{};
        DWORD vertexCount = 0;

        float cursorX = x + offsetX;

        for (const char* character = text; *character; ++character)
        {
            const std::uint8_t* glyph = GetGlyph(*character);

            if (glyph)
            {
                for (int row = 0; row < 7; ++row)
                {
                    for (int column = 0; column < 5; ++column)
                    {
                        const std::uint8_t mask =
                            static_cast<std::uint8_t>(1 << (4 - column));

                        if ((glyph[row] & mask) == 0)
                            continue;

                        const float left =
                            cursorX + column * scale;

                        const float top =
                            y + offsetY + row * scale;

                        const float right = left + scale;
                        const float bottom = top + scale;

                        const Vertex quad[6] =
                        {
                            { left,  top,    0.0f, 1.0f, color },
                            { right, top,    0.0f, 1.0f, color },
                            { left,  bottom, 0.0f, 1.0f, color },

                            { left,  bottom, 0.0f, 1.0f, color },
                            { right, top,    0.0f, 1.0f, color },
                            { right, bottom, 0.0f, 1.0f, color }
                        };

                        for (int i = 0; i < 6; ++i)
                        {
                            if (vertexCount >= MAX_VERTICES)
                                break;

                            vertices[vertexCount++] = quad[i];
                        }
                    }
                }
            }

            cursorX += 6.0f * scale;
        }

        if (vertexCount == 0)
            return;

        device->DrawPrimitiveUP(
            D3DPT_TRIANGLELIST,
            vertexCount / 3,
            vertices.data(),
            sizeof(Vertex)
        );
    }

    // --------------------------------------------------------
    // Draw test HUD
    // --------------------------------------------------------

    void DrawTestHUD(IDirect3DDevice9* device)
    {
        if (!device)
            return;

        D3DVIEWPORT9 viewport{};

        if (FAILED(device->GetViewport(&viewport)))
            return;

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
            D3DFVF_XYZRHW | D3DFVF_DIFFUSE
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

        constexpr float SCALE = 2.5f;

        constexpr float TEXT_WIDTH = 47.0f * SCALE;
        constexpr float TEXT_HEIGHT = 7.0f * SCALE;

        constexpr float MARGIN_RIGHT = 28.0f;
        constexpr float MARGIN_BOTTOM = 38.0f;

        const float x =
            static_cast<float>(viewport.X + viewport.Width)
            - MARGIN_RIGHT - TEXT_WIDTH;

        const float y =
            static_cast<float>(viewport.Y + viewport.Height)
            - MARGIN_BOTTOM - TEXT_HEIGHT;

        // Shadow
        DrawBitmapText(
            device, "TRICK HUD",
            x, y, SCALE,
            D3DCOLOR_ARGB(180, 0, 0, 0),
            2.0f, 2.0f
        );

        // Black outline
        const D3DCOLOR outline =
            D3DCOLOR_ARGB(255, 0, 0, 0);

        DrawBitmapText(device, "TRICK HUD",
            x, y, SCALE, outline, -1.0f, 0.0f);

        DrawBitmapText(device, "TRICK HUD",
            x, y, SCALE, outline, 1.0f, 0.0f);

        DrawBitmapText(device, "TRICK HUD",
            x, y, SCALE, outline, 0.0f, -1.0f);

        DrawBitmapText(device, "TRICK HUD",
            x, y, SCALE, outline, 0.0f, 1.0f);

        // Main text
        DrawBitmapText(
            device, "TRICK HUD",
            x, y, SCALE,
            D3DCOLOR_ARGB(255, 255, 255, 255)
        );

        stateBlock->Apply();
        stateBlock->Release();
    }

    // --------------------------------------------------------
    // Direct3D 9 EndScene hook
    // --------------------------------------------------------

    HRESULT WINAPI HookEndScene(IDirect3DDevice9* device)
    {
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
            window, message, wParam, lParam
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

        // IDirect3DDevice9::EndScene vtable index: 42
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
    // Plugin initialization
    // --------------------------------------------------------

    DWORD WINAPI InitializeThread(LPVOID)
    {
        if (MH_Initialize() != MH_OK)
        {
            OutputDebugStringW(
                L"[SanAnSkateasTrickHUD] MinHook initialization failed.\n"
            );

            return 1;
        }

        if (!InstallEndSceneHook())
        {
            OutputDebugStringW(
                L"[SanAnSkateasTrickHUD] EndScene hook installation failed.\n"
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
