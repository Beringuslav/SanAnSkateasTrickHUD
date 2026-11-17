
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <Windows.h>
#include <d3d9.h>
#include <MinHook.h>

#include <array>
#include <cstdint>
#include <cstddef>
#include <vector>
#include <cmath>
#include <cstdio>
#include <algorithm>
#include <cctype>
#include <cstring>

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

    EndSceneFunction OriginalEndScene = nullptr;

    // --------------------------------------------------------
    // HUD configuration
    // --------------------------------------------------------

    constexpr float TEST_PROGRESS = 0.68f;

    constexpr float RING_SIZE = 112.0f;
    constexpr float RING_MARGIN_RIGHT = 28.0f;
    constexpr float RING_MARGIN_BOTTOM = 65.0f;

    constexpr int RING_SEGMENTS = 128;

    constexpr D3DCOLOR COLOR_RING_FILL =
        D3DCOLOR_ARGB(255, 53, 173, 77);

    constexpr D3DCOLOR COLOR_RING_EMPTY =
        D3DCOLOR_ARGB(150, 13, 47, 25);

    // --------------------------------------------------------
    // Texture resources
    // --------------------------------------------------------

    IDirect3DTexture9* RingTexture = nullptr;
    IDirect3DDevice9* TextureDevice = nullptr;

    bool TextureLoadAttempted = false;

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

    constexpr DWORD MAX_VERTICES = 64 * 5 * 7 * 6;

    // --------------------------------------------------------
    // Original compact 5x7 bitmap font for HUD labels and values
    // --------------------------------------------------------

    const std::uint8_t* GetGlyph(char character)
    {
        static constexpr std::uint8_t glyphs[][7] =
        {
            // A-Z
            { 14,17,17,31,17,17,17 }, // A
            { 30,17,17,30,17,17,30 }, // B
            { 14,17,16,16,16,17,14 }, // C
            { 30,17,17,17,17,17,30 }, // D
            { 31,16,16,30,16,16,31 }, // E
            { 31,16,16,30,16,16,16 }, // F
            { 14,17,16,23,17,17,15 }, // G
            { 17,17,17,31,17,17,17 }, // H
            { 31,4,4,4,4,4,31 },       // I
            { 7,2,2,2,18,18,12 },      // J
            { 17,18,20,24,20,18,17 }, // K
            { 16,16,16,16,16,16,31 }, // L
            { 17,27,21,21,17,17,17 }, // M
            { 17,25,21,19,17,17,17 }, // N
            { 14,17,17,17,17,17,14 }, // O
            { 30,17,17,30,16,16,16 }, // P
            { 14,17,17,17,21,18,13 }, // Q
            { 30,17,17,30,20,18,17 }, // R
            { 15,16,16,14,1,1,30 },   // S
            { 31,4,4,4,4,4,4 },       // T
            { 17,17,17,17,17,17,14 }, // U
            { 17,17,17,17,17,10,4 },  // V
            { 17,17,17,21,21,21,10 }, // W
            { 17,17,10,4,10,17,17 },  // X
            { 17,17,10,4,4,4,4 },     // Y
            { 31,1,2,4,8,16,31 },     // Z

            // 0-9
            { 14,17,19,21,25,17,14 }, // 0
            { 4,12,4,4,4,4,14 },      // 1
            { 14,17,1,2,4,8,31 },     // 2
            { 30,1,1,14,1,1,30 },     // 3
            { 2,6,10,18,31,2,2 },     // 4
            { 31,16,16,30,1,1,30 },   // 5
            { 14,16,16,30,17,17,14 }, // 6
            { 31,1,2,4,8,8,8 },       // 7
            { 14,17,17,14,17,17,14 }, // 8
            { 14,17,17,15,1,1,14 },   // 9

            // Punctuation: colon, comma, period, hyphen
            { 0,4,4,0,4,4,0 },        // :
            { 0,0,0,0,4,4,8 },        // ,
            { 0,0,0,0,0,6,6 },        // .
            { 0,0,0,31,0,0,0 }        // -
        };

        static constexpr char characters[] =
            "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789:,.-";

        character = static_cast<char>(
            std::toupper(static_cast<unsigned char>(character))
        );

        const char* found = std::strchr(characters, character);

        if (!found)
            return nullptr;

        const std::size_t index =
            static_cast<std::size_t>(found - characters);

        return glyphs[index];
    }

    // --------------------------------------------------------
    // Bitmap text geometry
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
                            { left,  top,    0.0f, 1.0f, color, 0.0f, 0.0f },
                            { right, top,    0.0f, 1.0f, color, 0.0f, 0.0f },
                            { left,  bottom, 0.0f, 1.0f, color, 0.0f, 0.0f },

                            { left,  bottom, 0.0f, 1.0f, color, 0.0f, 0.0f },
                            { right, top,    0.0f, 1.0f, color, 0.0f, 0.0f },
                            { right, bottom, 0.0f, 1.0f, color, 0.0f, 0.0f }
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

    float GetBitmapTextWidth(const char* text, float scale)
    {
        if (!text || !*text)
            return 0.0f;

        return static_cast<float>(std::strlen(text)) * 6.0f * scale;
    }

    void DrawStyledText(
        IDirect3DDevice9* device,
        const char* text,
        float x,
        float y,
        float scale,
        D3DCOLOR color)
    {
        if (!device || !text)
            return;

        const D3DCOLOR shadow = D3DCOLOR_ARGB(175, 0, 0, 0);
        const D3DCOLOR outline = D3DCOLOR_ARGB(255, 0, 0, 0);

        DrawBitmapText(device, text, x, y, scale, shadow, 1.5f, 1.5f);

        DrawBitmapText(device, text, x, y, scale, outline, -1.0f, 0.0f);
        DrawBitmapText(device, text, x, y, scale, outline, 1.0f, 0.0f);
        DrawBitmapText(device, text, x, y, scale, outline, 0.0f, -1.0f);
        DrawBitmapText(device, text, x, y, scale, outline, 0.0f, 1.0f);

        DrawBitmapText(device, text, x, y, scale, color);
    }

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
    //
    // Supports:
    // - Bright ring on dark background.
    // - Dark ring on bright background.
    // - Ring with transparent background.
    //
    // RGB color is supplied later by Direct3D vertex tint.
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

        // Inspect image corners to determine mask polarity.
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
    // Load texture once for the current D3D device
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

        TextureLoadAttempted = true;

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
        device->SetTextureStageState(
            0,
            D3DTSS_COLOROP,
            D3DTOP_MODULATE
        );

        device->SetTextureStageState(
            0,
            D3DTSS_COLORARG1,
            D3DTA_TEXTURE
        );

        device->SetTextureStageState(
            0,
            D3DTSS_COLORARG2,
            D3DTA_DIFFUSE
        );

        device->SetTextureStageState(
            0,
            D3DTSS_ALPHAOP,
            D3DTOP_MODULATE
        );

        device->SetTextureStageState(
            0,
            D3DTSS_ALPHAARG1,
            D3DTA_TEXTURE
        );

        device->SetTextureStageState(
            0,
            D3DTSS_ALPHAARG2,
            D3DTA_DIFFUSE
        );

        device->SetSamplerState(
            0,
            D3DSAMP_MINFILTER,
            D3DTEXF_LINEAR
        );

        device->SetSamplerState(
            0,
            D3DSAMP_MAGFILTER,
            D3DTEXF_LINEAR
        );

        device->SetSamplerState(
            0,
            D3DSAMP_MIPFILTER,
            D3DTEXF_NONE
        );

        device->SetSamplerState(
            0,
            D3DSAMP_ADDRESSU,
            D3DTADDRESS_CLAMP
        );

        device->SetSamplerState(
            0,
            D3DSAMP_ADDRESSV,
            D3DTADDRESS_CLAMP
        );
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
    //
    // Progress starts at the top and moves clockwise.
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
            DrawRingQuad(
                device,
                x,
                y,
                size,
                color
            );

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

        // Semi-transparent empty ring.
        DrawRingQuad(
            device,
            x,
            y,
            size,
            COLOR_RING_EMPTY
        );

        // Green progress.
        DrawProgressWedge(
            device,
            x,
            y,
            size,
            TEST_PROGRESS,
            COLOR_RING_FILL
        );

        // Small ripple at the end of the progress.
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

        // Draw ring first.
        DrawTestRing(device, viewport);

        // ----------------------------------------------------
        // Temporary layout preview.
        // These values are visual placeholders, not live game data.
        // ----------------------------------------------------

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

        const float ringX =
            static_cast<float>(viewport.X + viewport.Width)
            - RING_MARGIN_RIGHT - RING_SIZE;

        const float ringY =
            static_cast<float>(viewport.Y + viewport.Height)
            - RING_MARGIN_BOTTOM - RING_SIZE;

        const float ringCenterX = ringX + RING_SIZE * 0.5f;
        const float ringCenterY = ringY + RING_SIZE * 0.5f;

        // Multiplier inside the transparent center of radardisc.
        constexpr char MULTIPLIER_TEXT[] = "X1.5";
        constexpr float MULTIPLIER_SCALE = 1.35f;

        const float multiplierX =
            ringCenterX -
            GetBitmapTextWidth(MULTIPLIER_TEXT, MULTIPLIER_SCALE) * 0.5f;

        const float multiplierY =
            ringCenterY - (7.0f * MULTIPLIER_SCALE) * 0.5f;

        DrawStyledText(
            device,
            MULTIPLIER_TEXT,
            multiplierX,
            multiplierY,
            MULTIPLIER_SCALE,
            D3DCOLOR_ARGB(255, 53, 173, 77)
        );

        // Current combo points below the ring.
        constexpr char COMBO_POINTS_TEXT[] = "1,250";
        constexpr float COMBO_POINTS_SCALE = 1.65f;

        const float comboPointsX =
            ringCenterX -
            GetBitmapTextWidth(COMBO_POINTS_TEXT, COMBO_POINTS_SCALE) * 0.5f;

        const float comboPointsY =
            ringY + RING_SIZE + 5.0f;

        DrawStyledText(
            device,
            COMBO_POINTS_TEXT,
            comboPointsX,
            comboPointsY,
            COMBO_POINTS_SCALE,
            D3DCOLOR_ARGB(255, 255, 255, 255)
        );

        // Total player score above the ring.
        constexpr char TOTAL_SCORE_TEXT[] = "SCORE: 12,450";
        constexpr float TOTAL_SCORE_SCALE = 1.15f;

        const float totalScoreX =
            ringCenterX -
            GetBitmapTextWidth(TOTAL_SCORE_TEXT, TOTAL_SCORE_SCALE) * 0.5f;

        const float totalScoreY =
            ringY - (7.0f * TOTAL_SCORE_SCALE) - 5.0f;

        DrawStyledText(
            device,
            TOTAL_SCORE_TEXT,
            totalScoreX,
            totalScoreY,
            TOTAL_SCORE_SCALE,
            D3DCOLOR_ARGB(255, 255, 255, 255)
        );

        // Current combo trick names, left-aligned as a right-anchored list.
        // The compact font is intentionally smaller than SanAnSkateas text.
        constexpr float TRICK_TEXT_SCALE = 1.15f;
        constexpr float TRICK_LINE_GAP = 3.0f;
        constexpr float TRICK_LIST_GAP = 10.0f;

        constexpr const char* TRICK_NAMES[] =
        {
            "KICKFLIP",
            "POP SHOVE-IT",
            "MANUAL"
        };

        constexpr int TRICK_COUNT =
            static_cast<int>(sizeof(TRICK_NAMES) / sizeof(TRICK_NAMES[0]));

        const float trickLineHeight =
            7.0f * TRICK_TEXT_SCALE + TRICK_LINE_GAP;

        const float trickListHeight =
            TRICK_COUNT * trickLineHeight - TRICK_LINE_GAP;

        const float trickRight =
            ringX - TRICK_LIST_GAP;

        const float trickStartY =
            ringCenterY - trickListHeight * 0.5f;

        for (int i = 0; i < TRICK_COUNT; ++i)
        {
            const float textWidth =
                GetBitmapTextWidth(TRICK_NAMES[i], TRICK_TEXT_SCALE);

            DrawStyledText(
                device,
                TRICK_NAMES[i],
                trickRight - textWidth,
                trickStartY + i * trickLineHeight,
                TRICK_TEXT_SCALE,
                D3DCOLOR_ARGB(255, 255, 255, 255)
            );
        }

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
