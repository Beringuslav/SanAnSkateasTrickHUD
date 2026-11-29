
#include <Windows.h>
#include <Xinput.h>
#include <d3d9.h>
#include <MinHook.h>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <vector>
#include <cmath>
#include <cstdio>
#include <algorithm>
#include <cstring>
#include <cwchar>
#include <string>

#pragma comment(lib, "d3d9.lib")

static_assert(sizeof(void*) == 4,
    "SanAnSkateasTrickHUD must be compiled as a 32-bit plugin.");

namespace TrickHUD
{
    void UpdateSkateSession();

    using EndSceneFunction = HRESULT(WINAPI*)(IDirect3DDevice9*);
    using DrawPrimitiveUPFunction =
        HRESULT(WINAPI*)(IDirect3DDevice9*, D3DPRIMITIVETYPE,
            UINT, const void*, UINT);

    using DrawFontsFunction = void(__cdecl*)();
    using ProcessCurrentStringFunction =
        short(__cdecl*)(bool, float, float, const char*);

    EndSceneFunction OriginalEndScene = nullptr;
    DrawPrimitiveUPFunction OriginalDrawPrimitiveUP = nullptr;
    DrawFontsFunction OriginalDrawFonts = nullptr;
    ProcessCurrentStringFunction OriginalProcessCurrentString = nullptr;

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
    constexpr DWORD ADDRESS_CFONT_PROCESS_CURRENT_STRING = 0x71A220;
    constexpr DWORD ADDRESS_CFONT_PRINT_STRING = 0x71A700;

    struct CRGBA
    {
        unsigned char r, g, b, a;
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

    constexpr unsigned char FONT_ALIGN_LEFT = 1;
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
    // Colors
    // --------------------------------------------------------

    constexpr CRGBA COLOR_GROVE = { 64, 196, 84, 255 };
    constexpr CRGBA COLOR_BAIL = { 214, 64, 52, 255 };
    constexpr CRGBA COLOR_WHITE = { 255, 255, 255, 255 };

    constexpr D3DCOLOR D3D_COLOR_GROVE =
        D3DCOLOR_ARGB(255, 64, 196, 84);

    constexpr D3DCOLOR D3D_COLOR_GROVE_DARK =
        D3DCOLOR_ARGB(255, 18, 82, 34);

    constexpr D3DCOLOR D3D_COLOR_BAIL =
        D3DCOLOR_ARGB(255, 214, 64, 52);

    constexpr D3DCOLOR D3D_COLOR_NEON =
        D3DCOLOR_ARGB(170, 110, 255, 135);

    // --------------------------------------------------------
    // Session state
    // --------------------------------------------------------

    // Controller activation (L3 + R3) and keyboard fallback (K) are independent.
    bool SkateSessionVisible = false;
    bool KeyboardHudOverride = false;

    bool IsHudRequested()
    {
        return SkateSessionVisible || KeyboardHudOverride;
    }

    ULONGLONG LastSkateHudActivity = 0;
    constexpr ULONGLONG SKATEBOARD_ACTIVITY_TIMEOUT_MS = 1800;

    void MarkSkateboardHudActivity()
    {
        LastSkateHudActivity = GetTickCount64();
    }

    bool IsSkateboardDetected()
    {
        return LastSkateHudActivity != 0 &&
            GetTickCount64() - LastSkateHudActivity <=
            SKATEBOARD_ACTIVITY_TIMEOUT_MS;
    }

    thread_local bool DrawingOwnHUD = false;
    thread_local bool WritingOwnText = false;

    D3DVIEWPORT9 LastViewport{};
    bool HasLastViewport = false;

    // --------------------------------------------------------
    // Original timer bar capture
    // --------------------------------------------------------

    std::atomic<float> OriginalLineProgress{ 0.0f };
    std::atomic<ULONGLONG> OriginalLineLastSeen{ 0 };

    constexpr ULONGLONG ORIGINAL_BAR_TIMEOUT_MS = 500;

    constexpr float ORIGINAL_BAR_REFERENCE_HEIGHT = 448.0f;
    constexpr float ORIGINAL_BAR_HALF_WIDTH = 70.0f;
    constexpr float ORIGINAL_BAR_HEIGHT = 3.0f;
    constexpr float ORIGINAL_BAR_BOTTOM_OFFSET = 46.0f;

    constexpr float ORIGINAL_BAR_POSITION_TOLERANCE = 6.0f;
    constexpr float ORIGINAL_BAR_SIZE_TOLERANCE = 6.0f;

    bool IsOriginalBarColor(DWORD color)
    {
        unsigned char bytes[4]{};
        memcpy(bytes, &color, sizeof(bytes));

        const auto isGreen = [](int r, int g, int b, int a)
        {
            // Accept a wider range of green shades while still requiring
            // green to dominate the red and blue channels clearly.
            return a >= 128 &&
                g >= 120 &&
                g > r * 1.40 &&
                g > b * 1.20;
        };

        const bool rgba =
            isGreen(bytes[0], bytes[1], bytes[2], bytes[3]);

        const bool bgra =
            isGreen(bytes[2], bytes[1], bytes[0], bytes[3]);

        return rgba || bgra;
    }

    // --------------------------------------------------------
    // GTA SA 1.0 US pause and frontend-menu state
    // --------------------------------------------------------

    constexpr DWORD ADDRESS_TIMER_CODE_PAUSE = 0xB7CB48;
    constexpr DWORD ADDRESS_TIMER_USER_PAUSE = 0xB7CB49;
    constexpr DWORD ADDRESS_FRONTEND_MENU_ACTIVE = 0xBA67A4;

    bool IsGamePaused()
    {
        const BYTE codePause =
            *reinterpret_cast<volatile BYTE*>(ADDRESS_TIMER_CODE_PAUSE);

        const BYTE userPause =
            *reinterpret_cast<volatile BYTE*>(ADDRESS_TIMER_USER_PAUSE);

        const BYTE menuActive =
            *reinterpret_cast<volatile BYTE*>(ADDRESS_FRONTEND_MENU_ACTIVE);

        return codePause != 0 || userPause != 0 || menuActive != 0;
    }

    bool IsFiniteCoordinate(float value)
    {
        return std::isfinite(value) &&
            std::fabs(value) < 100000.0f;
    }

    bool TryCaptureOriginalBar(
        D3DPRIMITIVETYPE primitiveType,
        UINT primitiveCount,
        const void* data,
        UINT stride)
    {
        if (!IsHudRequested() ||
            IsGamePaused() ||
            DrawingOwnHUD ||
            !data ||
            !HasLastViewport)
        {
            return false;
        }

        if (primitiveCount == 0 ||
            primitiveCount > 8 ||
            stride < 20 ||
            stride > 128)
        {
            return false;
        }

        UINT vertexCount = 0;

        if (primitiveType == D3DPT_TRIANGLELIST)
            vertexCount = primitiveCount * 3;
        else if (primitiveType == D3DPT_TRIANGLESTRIP ||
            primitiveType == D3DPT_TRIANGLEFAN)
            vertexCount = primitiveCount + 2;
        else
            return false;

        if (vertexCount < 3 || vertexCount > 32)
            return false;

        const float viewportHeight =
            static_cast<float>(LastViewport.Height);

        const float viewportWidth =
            static_cast<float>(LastViewport.Width);

        if (viewportHeight <= 0.0f || viewportWidth <= 0.0f)
            return false;

        const float scale = viewportHeight / 448.0f;

        const float expectedCenterX =
            static_cast<float>(LastViewport.X) +
            viewportWidth * 0.5f;

        const float expectedCenterY =
            static_cast<float>(LastViewport.Y) +
            viewportHeight -
            46.0f * scale;

        const unsigned char* bytes =
            static_cast<const unsigned char*>(data);

        bool matchingColorFound = false;

        // The diffuse color can appear at different offsets depending on
        // the vertex format used by the caller.
        for (UINT colorOffset = 12;
            colorOffset + sizeof(DWORD) <= stride;
            colorOffset += 4)
        {
            UINT matchingVertices = 0;

            for (UINT i = 0; i < vertexCount; ++i)
            {
                DWORD color = 0;

                memcpy(
                    &color,
                    bytes + i * stride + colorOffset,
                    sizeof(DWORD)
                );

                if (IsOriginalBarColor(color))
                    ++matchingVertices;
            }

            const UINT requiredMatches =
                (vertexCount * 3 + 3) / 4;

            if (matchingVertices >= requiredMatches)
            {
                matchingColorFound = true;
                break;
            }
        }

        if (!matchingColorFound)
            return false;

        float minX = 100000.0f;
        float minY = 100000.0f;
        float maxX = -100000.0f;
        float maxY = -100000.0f;

        for (UINT i = 0; i < vertexCount; ++i)
        {
            float x = 0.0f;
            float y = 0.0f;

            memcpy(&x, bytes + i * stride, sizeof(float));
            memcpy(&y, bytes + i * stride + sizeof(float), sizeof(float));

            if (!IsFiniteCoordinate(x) ||
                !IsFiniteCoordinate(y))
            {
                return false;
            }

            minX = (std::min)(minX, x);
            minY = (std::min)(minY, y);
            maxX = (std::max)(maxX, x);
            maxY = (std::max)(maxY, y);
        }

        const float width = maxX - minX;
        const float height = maxY - minY;

        if (width < 1.0f || height <= 0.0f)
            return false;

        // SanAnSkateas may submit the bar with slightly different geometry
        // depending on resolution and progress. Identify a small green,
        // horizontal primitive in the lower central HUD area instead of
        // requiring one exact pixel position.
        const float centerX = (minX + maxX) * 0.5f;
        const float centerY = (minY + maxY) * 0.5f;
        const float viewportBottom =
            static_cast<float>(LastViewport.Y + LastViewport.Height);

        const float maxWidth = 300.0f * scale;
        const float maxHeight = 24.0f * scale;
        const float centerXTolerance = 280.0f * scale;
        const float lowerAreaTop = viewportBottom - 190.0f * scale;
        const float lowerAreaBottom = viewportBottom - 8.0f * scale;

        if (width > maxWidth || height > maxHeight)
            return false;

        if (std::fabs(centerX - expectedCenterX) > centerXTolerance)
            return false;

        if (centerY < lowerAreaTop || centerY > lowerAreaBottom)
            return false;

        // Full original width at the reference resolution is about 140 px.
        const float expectedFullWidth = 140.0f * scale;

        const float progress = (std::clamp)(
            width / expectedFullWidth,
            0.0f,
            1.0f
        );

        OriginalLineProgress.store(progress, std::memory_order_relaxed);
        OriginalLineLastSeen.store(GetTickCount64(), std::memory_order_relaxed);

        return true;
    }

    bool HasRecentOriginalLineProgress()
    {
        const ULONGLONG lastSeen =
            OriginalLineLastSeen.load(std::memory_order_relaxed);

        return lastSeen != 0 &&
            GetTickCount64() - lastSeen <= ORIGINAL_BAR_TIMEOUT_MS;
    }

    float GetOriginalLineProgress()
    {
        const ULONGLONG lastSeen =
            OriginalLineLastSeen.load(std::memory_order_relaxed);

        if (lastSeen == 0)
            return 0.0f;

        if (GetTickCount64() - lastSeen > ORIGINAL_BAR_TIMEOUT_MS)
        {
            OriginalLineProgress.store(0.0f, std::memory_order_relaxed);
            return 0.0f;
        }

        return (std::clamp)(
            OriginalLineProgress.load(std::memory_order_relaxed),
            0.0f,
            1.0f
        );
    }

    void ResetOriginalLineProgress()
    {
        OriginalLineProgress.store(0.0f, std::memory_order_relaxed);
        OriginalLineLastSeen.store(0, std::memory_order_relaxed);
    }

    // --------------------------------------------------------
    // Diagnostic log
    // --------------------------------------------------------

    FILE* DebugLogFile = nullptr;

    constexpr LONG DEBUG_MAX_UNIQUE_CALLS = 1000;
    constexpr size_t DEBUG_TEXT_SIZE = 257;

    struct DebugEntry
    {
        bool print = false;
        float x = 0.0f;
        float y = 0.0f;
        char text[DEBUG_TEXT_SIZE]{};
        unsigned int repetitions = 1;
    };

    std::vector<DebugEntry> DebugEntries;
    LONG DebugUniqueCallCount = 0;
    bool DebugSessionActive = false;

    void InitializeDebugLog()
    {
        wchar_t path[MAX_PATH]{};

        DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);

        if (length == 0 || length >= MAX_PATH)
            return;

        wchar_t* slash = wcsrchr(path, L'\\');

        if (!slash)
            return;

        *(slash + 1) = L'\0';

        if (wcscat_s(path, MAX_PATH,
            L"SanAnSkateasTrickHUD_debug.log") != 0)
            return;

        if (_wfopen_s(&DebugLogFile, path, L"w") != 0)
            DebugLogFile = nullptr;

        if (DebugLogFile)
        {
            fprintf(
                DebugLogFile,
                "SanAnSkateasTrickHUD - ProcessCurrentString diagnostics\n"
                "Target: GTA San Andreas 1.0 US\n"
                "Hook address: 0x%08X\n\n",
                ADDRESS_CFONT_PROCESS_CURRENT_STRING
            );

            fflush(DebugLogFile);
        }
    }

    bool IsSameDebugEntry(
        const DebugEntry& entry,
        bool print,
        float x,
        float y,
        const char* text)
    {
        if (entry.print != print || entry.x != x || entry.y != y)
            return false;

        return strcmp(entry.text, text ? text : "<null>") == 0;
    }

    void BeginDebugSession()
    {
        DebugEntries.clear();
        DebugUniqueCallCount = 0;
        DebugSessionActive = true;
        ResetOriginalLineProgress();

        if (DebugLogFile)
        {
            fprintf(DebugLogFile,
                "\n========== SKATE SESSION ON ==========\n");
            fflush(DebugLogFile);
        }
    }

    void EndDebugSession()
    {
        if (!DebugSessionActive)
            return;

        if (DebugLogFile)
        {
            fprintf(DebugLogFile,
                "\n---------- REPEATED CALL SUMMARY ----------\n");

            for (const DebugEntry& entry : DebugEntries)
            {
                if (entry.repetitions <= 1)
                    continue;

                fprintf(
                    DebugLogFile,
                    "repetitions=%u | print=%d | x=%.3f | y=%.3f | text=\"%s\"\n",
                    entry.repetitions,
                    entry.print ? 1 : 0,
                    entry.x,
                    entry.y,
                    entry.text
                );
            }

            fprintf(
                DebugLogFile,
                "Unique entries recorded: %ld\n"
                "========== SKATE SESSION OFF ==========\n\n",
                DebugUniqueCallCount
            );

            fflush(DebugLogFile);
        }

        DebugSessionActive = false;
        ResetOriginalLineProgress();
    }

    void LogProcessCurrentString(
        bool print,
        float x,
        float y,
        const char* text)
    {
        if (!DebugSessionActive || !DebugLogFile)
            return;

        const char* safeText = text ? text : "<null>";

        for (DebugEntry& entry : DebugEntries)
        {
            if (IsSameDebugEntry(entry, print, x, y, safeText))
            {
                ++entry.repetitions;
                return;
            }
        }

        if (DebugUniqueCallCount >= DEBUG_MAX_UNIQUE_CALLS)
            return;

        DebugEntry entry{};
        entry.print = print;
        entry.x = x;
        entry.y = y;

        strncpy_s(
            entry.text,
            sizeof(entry.text),
            safeText,
            _TRUNCATE
        );

        entry.repetitions = 1;
        DebugEntries.push_back(entry);
        ++DebugUniqueCallCount;

        fprintf(
            DebugLogFile,
            "[%04ld] print=%d | x=%.3f | y=%.3f | text=\"%s\"\n",
            DebugUniqueCallCount,
            print ? 1 : 0,
            x,
            y,
            entry.text
        );

        fflush(DebugLogFile);
    }

    // --------------------------------------------------------
    // Captured SanAnSkateas HUD text
    // --------------------------------------------------------

    constexpr size_t CAPTURED_TEXT_SIZE = 128;
    constexpr size_t TRICK_HISTORY_COUNT = 3;

    char CapturedTotalScore[CAPTURED_TEXT_SIZE]{};
    char CapturedComboPoints[CAPTURED_TEXT_SIZE]{};
    char CapturedMultiplier[32]{};

    ULONGLONG CapturedMultiplierLastSeen = 0;
    constexpr ULONGLONG MULTIPLIER_TIMEOUT_MS = 1500;

    std::array<std::array<char, CAPTURED_TEXT_SIZE>,
        TRICK_HISTORY_COUNT> CapturedTricks{};

    char CapturedTrickPopup[CAPTURED_TEXT_SIZE]{};
    char CapturedTrickQuality[32]{};

    ULONGLONG TrickPopupTime = 0;
    ULONGLONG TrickQualityTime = 0;

    constexpr ULONGLONG TRICK_POPUP_DURATION_MS = 1200;
    constexpr ULONGLONG TRICK_QUALITY_DURATION_MS = 2000;

    bool IsNear(float value, float target, float tolerance)
    {
        return std::fabs(value - target) <= tolerance;
    }

    void CopyCapturedText(
        char* destination,
        size_t destinationSize,
        const char* source)
    {
        if (!destination || destinationSize == 0)
            return;

        destination[0] = '\0';

        if (!source || !*source)
            return;

        strncpy_s(destination, destinationSize, source, _TRUNCATE);
    }

    void GetReferenceCoordinates(
        float x,
        float y,
        float& referenceX,
        float& referenceY)
    {
        referenceX = x;
        referenceY = y;

        if (!HasLastViewport ||
            LastViewport.Width == 0 ||
            LastViewport.Height == 0)
            return;

        referenceX =
            x * 1920.0f / static_cast<float>(LastViewport.Width);

        referenceY =
            y * 1080.0f / static_cast<float>(LastViewport.Height);
    }

    bool IsNumericText(const char* text)
    {
        if (!text || !*text)
            return false;

        bool foundDigit = false;

        for (const char* p = text; *p; ++p)
        {
            if (*p >= '0' && *p <= '9')
            {
                foundDigit = true;
                continue;
            }

            if (*p == ',' || *p == '.' || *p == ' ')
                continue;

            return false;
        }

        return foundDigit;
    }

    bool IsPointsPopup(const char* text)
    {
        return text && text[0] == '+' && IsNumericText(text + 1);
    }

    void ResetCapturedHudText()
    {
        CapturedTotalScore[0] = '\0';
        CapturedComboPoints[0] = '\0';
        CapturedMultiplier[0] = '\0';

        CapturedMultiplierLastSeen = 0;
        LastSkateHudActivity = 0;

        CapturedTrickPopup[0] = '\0';
        CapturedTrickQuality[0] = '\0';

        TrickPopupTime = 0;
        TrickQualityTime = 0;

        for (auto& trick : CapturedTricks)
            trick[0] = '\0';
    }

    void AddCapturedTrick(const char* text)
    {
        if (!text || !*text)
            return;

        if (CapturedTricks[0][0] != '\0' &&
            strcmp(CapturedTricks[0].data(), text) == 0)
            return;

        for (size_t i = TRICK_HISTORY_COUNT - 1; i > 0; --i)
        {
            CopyCapturedText(
                CapturedTricks[i].data(),
                CapturedTricks[i].size(),
                CapturedTricks[i - 1].data()
            );
        }

        CopyCapturedText(
            CapturedTricks[0].data(),
            CapturedTricks[0].size(),
            text
        );
    }

    void CaptureComboText(const char* text)
    {
        if (!text || !*text)
            return;

        char buffer[CAPTURED_TEXT_SIZE]{};
        CopyCapturedText(buffer, sizeof(buffer), text);

        char* multiplierPosition = nullptr;
        char* multiplierEnd = nullptr;

        const size_t textLength = strlen(buffer);

        for (size_t i = 0; i < textLength; ++i)
        {
            if (buffer[i] != 'x' && buffer[i] != 'X')
                continue;

            size_t numberStart = i + 1;
            size_t numberEnd = numberStart;

            bool foundDigit = false;
            bool foundDecimal = false;
            bool decimalHasFollowingDigit = false;

            while (numberEnd < textLength)
            {
                const char character = buffer[numberEnd];

                if (character >= '0' && character <= '9')
                {
                    foundDigit = true;

                    if (foundDecimal)
                        decimalHasFollowingDigit = true;

                    ++numberEnd;
                    continue;
                }

                if ((character == '.' || character == ',') &&
                    !foundDecimal)
                {
                    foundDecimal = true;
                    ++numberEnd;
                    continue;
                }

                break;
            }

            if (!foundDigit)
                continue;

            if (foundDecimal && !decimalHasFollowingDigit)
                continue;

            size_t trailingPosition = numberEnd;

            while (trailingPosition < textLength &&
                (buffer[trailingPosition] == ' ' ||
                    buffer[trailingPosition] == '\t'))
            {
                ++trailingPosition;
            }

            if (trailingPosition != textLength)
                continue;

            multiplierPosition = &buffer[i];

            if (i > 0 &&
                buffer[i - 1] >= '0' &&
                buffer[i - 1] <= '9')
            {
                size_t prefixStart = i;

                while (prefixStart > 0)
                {
                    const char previous = buffer[prefixStart - 1];

                    if ((previous >= '0' && previous <= '9') ||
                        previous == '.' ||
                        previous == ',')
                    {
                        --prefixStart;
                    }
                    else
                    {
                        break;
                    }
                }

                multiplierPosition = &buffer[prefixStart];
            }

            multiplierEnd = &buffer[numberEnd];
            break;
        }

        if (multiplierPosition && multiplierEnd)
        {
            const size_t multiplierLength =
                static_cast<size_t>(multiplierEnd - multiplierPosition);

            const size_t copyLength =
                (std::min)(multiplierLength, sizeof(CapturedMultiplier) - 1);

            memcpy(
                CapturedMultiplier,
                multiplierPosition,
                copyLength
            );

            CapturedMultiplier[copyLength] = '\0';
            CapturedMultiplierLastSeen = GetTickCount64();

            *multiplierPosition = '\0';
        }

        size_t length = strlen(buffer);

        while (length > 0 &&
            (buffer[length - 1] == ' ' ||
                buffer[length - 1] == '\t'))
        {
            buffer[--length] = '\0';
        }

        CopyCapturedText(
            CapturedComboPoints,
            sizeof(CapturedComboPoints),
            buffer
        );
    }

    void CaptureQuality(const char* quality)
    {
        if (!quality || !*quality)
            return;

        const ULONGLONG now = GetTickCount64();

        if (_stricmp(CapturedTrickQuality, "BAIL") == 0 &&
            _stricmp(quality, "BAIL") != 0 &&
            TrickQualityTime != 0 &&
            now - TrickQualityTime <= TRICK_QUALITY_DURATION_MS)
        {
            return;
        }

        CopyCapturedText(
            CapturedTrickQuality,
            sizeof(CapturedTrickQuality),
            quality
        );

        TrickQualityTime = now;
    }

    bool CaptureSanAnSkateasText(
        float x,
        float y,
        const char* text)
    {
        if (!text || !*text)
            return false;

        float referenceX = 0.0f;
        float referenceY = 0.0f;

        GetReferenceCoordinates(x, y, referenceX, referenceY);

        if (_stricmp(text, "BAIL") == 0 &&
            referenceX >= 800.0f &&
            referenceX <= 1120.0f &&
            referenceY >= 650.0f &&
            referenceY <= 1000.0f)
        {
            CaptureQuality("BAIL");
            MarkSkateboardHudActivity();
            return true;
        }

        if (IsNear(referenceX, 1847.679f, 12.0f))
        {
            if (IsNear(referenceY, 231.429f, 10.0f) &&
                _stricmp(text, "SCORE") == 0)
            {
                MarkSkateboardHudActivity();
                return true;
            }

            if (IsNear(referenceY, 258.911f, 10.0f))
            {
                if (IsNumericText(text))
                {
                    CopyCapturedText(
                        CapturedTotalScore,
                        sizeof(CapturedTotalScore),
                        text
                    );
                }

                MarkSkateboardHudActivity();
                return true;
            }
        }

        if (IsNear(referenceX, 960.0f, 12.0f) &&
            IsNear(referenceY, 858.214f, 12.0f))
        {
            AddCapturedTrick(text);
            MarkSkateboardHudActivity();
            return true;
        }

        if (IsNear(referenceX, 960.0f, 12.0f) &&
            IsNear(referenceY, 906.429f, 12.0f))
        {
            CaptureComboText(text);
            MarkSkateboardHudActivity();
            return true;
        }

        if (IsNear(referenceX, 960.0f, 35.0f) &&
            referenceY >= 550.0f &&
            referenceY <= 900.0f &&
            IsPointsPopup(text))
        {
            CopyCapturedText(
                CapturedTrickPopup,
                sizeof(CapturedTrickPopup),
                text
            );

            TrickPopupTime = GetTickCount64();
            MarkSkateboardHudActivity();
            return true;
        }

        if (IsNear(referenceX, 1021.0f, 35.0f) &&
            referenceY >= 550.0f &&
            referenceY <= 900.0f)
        {
            if (_stricmp(text, "Clean") == 0)
            {
                CaptureQuality("Clean");
                MarkSkateboardHudActivity();
                return true;
            }

            if (_stricmp(text, "Okay") == 0)
            {
                CaptureQuality("Okay");
                MarkSkateboardHudActivity();
                return true;
            }

            if (_stricmp(text, "Sketchy") == 0)
            {
                CaptureQuality("Sketchy");
                MarkSkateboardHudActivity();
                return true;
            }
        }

        return false;
    }

    // --------------------------------------------------------
    // HUD configuration
    // --------------------------------------------------------

    constexpr float RING_SIZE = 256.0f;
    constexpr float RING_MARGIN_RIGHT = 28.0f;
    constexpr float RING_MARGIN_BOTTOM = 65.0f;

    constexpr float TRICK_LINE_GAP = 29.0f;
    constexpr float TRICK_LIST_GAP = 18.0f;

    constexpr float TRICK_SCALE_X = 0.54f;
    constexpr float TRICK_SCALE_Y = 1.125f;

    // --------------------------------------------------------
    // Ring texture: radardisc.png
    // --------------------------------------------------------

    IDirect3DTexture9* RingTexture = nullptr;
    IDirect3DDevice9* TextureDevice = nullptr;

    ULONGLONG NextRingTextureRetryAt = 0;
    constexpr ULONGLONG RING_TEXTURE_RETRY_INTERVAL_MS = 1500;

    std::wstring GetTexturePath()
    {
        wchar_t path[MAX_PATH]{};

        DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);

        if (length == 0 || length >= MAX_PATH)
            return L"";

        wchar_t* slash = wcsrchr(path, L'\\');

        if (!slash)
            return L"";

        *(slash + 1) = L'\0';

        if (wcscat_s(
            path,
            MAX_PATH,
            L"SanAnSkateas\\TrickHUD\\radardisc.png") != 0)
        {
            return L"";
        }

        return path;
    }

    void LogTextureMessage(const char* message)
    {
        OutputDebugStringA("[SanAnSkateasTrickHUD] ");
        OutputDebugStringA(message);
        OutputDebugStringA("\n");

        if (DebugLogFile)
        {
            fprintf(DebugLogFile, "[Texture] %s\n", message);
            fflush(DebugLogFile);
        }
    }

    bool CreateRingTexture(IDirect3DDevice9* device)
    {
        if (!device)
            return false;

        const std::wstring texturePath = GetTexturePath();

        if (texturePath.empty())
        {
            LogTextureMessage("Could not construct radardisc.png path.");
            return false;
        }

        FILE* file = nullptr;

        if (_wfopen_s(&file, texturePath.c_str(), L"rb") != 0 ||
            !file)
        {
            LogTextureMessage(
                "Could not open SanAnSkateas\\TrickHUD\\radardisc.png."
            );
            return false;
        }

        int width = 0;
        int height = 0;
        int sourceChannels = 0;

        unsigned char* image = stbi_load_from_file(
            file,
            &width,
            &height,
            &sourceChannels,
            4
        );

        fclose(file);

        if (!image || width <= 0 || height <= 0)
        {
            if (image)
                stbi_image_free(image);

            LogTextureMessage("stb_image could not decode radardisc.png.");
            return false;
        }

        unsigned long long cornerLuminance = 0;

        const int cornerX[4] =
        {
            0,
            width - 1,
            0,
            width - 1
        };

        const int cornerY[4] =
        {
            0,
            0,
            height - 1,
            height - 1
        };

        for (int i = 0; i < 4; ++i)
        {
            const size_t offset =
                (static_cast<size_t>(cornerY[i]) * width +
                    cornerX[i]) * 4;

            const unsigned char r = image[offset + 0];
            const unsigned char g = image[offset + 1];
            const unsigned char b = image[offset + 2];

            cornerLuminance +=
                (static_cast<unsigned int>(r) +
                    static_cast<unsigned int>(g) +
                    static_cast<unsigned int>(b)) / 3;
        }

        const unsigned int averageCornerLuminance =
            static_cast<unsigned int>(cornerLuminance / 4);

        const bool invertMask =
            averageCornerLuminance > 127;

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
            stbi_image_free(image);
            LogTextureMessage("Direct3D could not create ring texture.");
            return false;
        }

        D3DLOCKED_RECT locked{};

        result = texture->LockRect(0, &locked, nullptr, 0);

        if (FAILED(result))
        {
            texture->Release();
            stbi_image_free(image);
            LogTextureMessage("Could not lock ring texture.");
            return false;
        }

        for (int y = 0; y < height; ++y)
        {
            unsigned char* destination =
                static_cast<unsigned char*>(locked.pBits) +
                static_cast<size_t>(y) * locked.Pitch;

            for (int x = 0; x < width; ++x)
            {
                const size_t sourceOffset =
                    (static_cast<size_t>(y) * width + x) * 4;

                const unsigned char r = image[sourceOffset + 0];
                const unsigned char g = image[sourceOffset + 1];
                const unsigned char b = image[sourceOffset + 2];
                const unsigned char sourceAlpha = image[sourceOffset + 3];

                unsigned int luminance =
                    (static_cast<unsigned int>(r) +
                        static_cast<unsigned int>(g) +
                        static_cast<unsigned int>(b)) / 3;

                if (invertMask)
                    luminance = 255 - luminance;

                const unsigned int alpha =
                    (luminance * sourceAlpha) / 255;

                const size_t destinationOffset =
                    static_cast<size_t>(x) * 4;

                destination[destinationOffset + 0] = 255;
                destination[destinationOffset + 1] = 255;
                destination[destinationOffset + 2] = 255;
                destination[destinationOffset + 3] =
                    static_cast<unsigned char>(alpha);
            }
        }

        texture->UnlockRect(0);
        stbi_image_free(image);

        RingTexture = texture;
        TextureDevice = device;
        NextRingTextureRetryAt = 0;

        char message[256]{};

        sprintf_s(
            message,
            sizeof(message),
            "Loaded radardisc.png (%d x %d), inverted mask: %s.",
            width,
            height,
            invertMask ? "yes" : "no"
        );

        LogTextureMessage(message);

        return true;
    }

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
            TextureDevice = nullptr;
        }

        const ULONGLONG now = GetTickCount64();

        if (NextRingTextureRetryAt != 0 &&
            now < NextRingTextureRetryAt)
        {
            return false;
        }

        // Set the next retry time before attempting the load. A successful
        // load clears it in CreateRingTexture(); failures are retried later.
        NextRingTextureRetryAt =
            now + RING_TEXTURE_RETRY_INTERVAL_MS;

        return CreateRingTexture(device);
    }

    void ConfigureTextureRendering(IDirect3DDevice9* device)
    {
        if (!device)
            return;

        device->SetTextureStageState(
            0, D3DTSS_COLOROP, D3DTOP_MODULATE
        );

        device->SetTextureStageState(
            0, D3DTSS_COLORARG1, D3DTA_TEXTURE
        );

        device->SetTextureStageState(
            0, D3DTSS_COLORARG2, D3DTA_DIFFUSE
        );

        device->SetTextureStageState(
            0, D3DTSS_ALPHAOP, D3DTOP_MODULATE
        );

        device->SetTextureStageState(
            0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE
        );

        device->SetTextureStageState(
            0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE
        );

        device->SetSamplerState(
            0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR
        );

        device->SetSamplerState(
            0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR
        );

        device->SetSamplerState(
            0, D3DSAMP_MIPFILTER, D3DTEXF_NONE
        );

        device->SetSamplerState(
            0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP
        );

        device->SetSamplerState(
            0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP
        );
    }

    struct Vertex
    {
        float x, y, z, rhw;
        D3DCOLOR color;
        float u, v;
    };

    void DrawRingQuad(
        IDirect3DDevice9* device,
        float x,
        float y,
        float size,
        D3DCOLOR color)
    {
        if (!device || !RingTexture)
            return;

        const Vertex vertices[4] =
        {
            { x,         y,         0.0f, 1.0f, color, 0.0f, 0.0f },
            { x + size,  y,         0.0f, 1.0f, color, 1.0f, 0.0f },
            { x,         y + size,  0.0f, 1.0f, color, 0.0f, 1.0f },
            { x + size,  y + size,  0.0f, 1.0f, color, 1.0f, 1.0f }
        };

        device->SetTexture(0, RingTexture);

        device->DrawPrimitiveUP(
            D3DPT_TRIANGLESTRIP,
            2,
            vertices,
            sizeof(Vertex)
        );
    }

    void DrawProgressWedge(
        IDirect3DDevice9* device,
        float x,
        float y,
        float size,
        float progress,
        D3DCOLOR color)
    {
        if (!device || !RingTexture || progress <= 0.0f)
            return;

        progress = (std::clamp)(progress, 0.0f, 1.0f);

        if (progress >= 1.0f)
        {
            DrawRingQuad(device, x, y, size, color);
            return;
        }

        constexpr float PI = 3.14159265359f;
        constexpr float TWO_PI = 6.28318530718f;

        const float centerX = x + size * 0.5f;
        const float centerY = y + size * 0.5f;

        const float endAngle =
            -PI * 0.5f + TWO_PI * progress;

        const int segments = (std::max)(
            1,
            static_cast<int>(std::ceil(128.0f * progress))
        );

        std::vector<Vertex> vertices;
        vertices.reserve(static_cast<size_t>(segments + 2));

        vertices.push_back(
            {
                centerX,
                centerY,
                0.0f,
                1.0f,
                color,
                0.5f,
                0.5f
            }
        );

        for (int i = 0; i <= segments; ++i)
        {
            const float angle =
                -PI * 0.5f +
                (endAngle + PI * 0.5f) *
                static_cast<float>(i) /
                static_cast<float>(segments);

            const float cosine = std::cos(angle);
            const float sine = std::sin(angle);

            vertices.push_back(
                {
                    centerX + cosine * size * 0.5f,
                    centerY + sine * size * 0.5f,
                    0.0f,
                    1.0f,
                    color,
                    0.5f + cosine * 0.5f,
                    0.5f + sine * 0.5f
                }
            );
        }

        device->SetTexture(0, RingTexture);

        device->DrawPrimitiveUP(
            D3DPT_TRIANGLEFAN,
            static_cast<UINT>(vertices.size() - 2),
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
        if (!device || progress <= 0.0f || progress >= 1.0f)
            return;

        float angle =
            -1.57079632679f + progress * 6.28318530718f;

        float centerX =
            x + size * 0.5f +
            std::cos(angle) * size * 0.42f;

        float centerY =
            y + size * 0.5f +
            std::sin(angle) * size * 0.42f;

        constexpr int SEGMENTS = 24;

        std::array<Vertex, SEGMENTS + 1> vertices{};

        for (int i = 0; i <= SEGMENTS; ++i)
        {
            float pointAngle =
                static_cast<float>(i) *
                6.28318530718f / SEGMENTS;

            vertices[i] =
            {
                centerX + std::cos(pointAngle) * 6.0f,
                centerY + std::sin(pointAngle) * 6.0f,
                0.0f, 1.0f,
                D3D_COLOR_NEON,
                0.0f, 0.0f
            };
        }

        device->SetTexture(0, nullptr);

        device->DrawPrimitiveUP(
            D3DPT_LINESTRIP,
            SEGMENTS,
            vertices.data(),
            sizeof(Vertex)
        );
    }

    void DrawSolidQuad(
        IDirect3DDevice9* device,
        float x,
        float y,
        float width,
        float height,
        D3DCOLOR color)
    {
        if (!device || width <= 0.0f || height <= 0.0f)
            return;

        const Vertex vertices[4] =
        {
            { x,          y,           0.0f, 1.0f, color, 0.0f, 0.0f },
            { x + width,  y,           0.0f, 1.0f, color, 0.0f, 0.0f },
            { x,          y + height,  0.0f, 1.0f, color, 0.0f, 0.0f },
            { x + width,  y + height,  0.0f, 1.0f, color, 0.0f, 0.0f }
        };

        device->SetTexture(0, nullptr);
        device->DrawPrimitiveUP(
            D3DPT_TRIANGLESTRIP,
            2,
            vertices,
            sizeof(Vertex)
        );
    }

    void DrawMultiplierProgressBar(
        IDirect3DDevice9* device,
        float ringX,
        float ringY,
        float ringSize,
        float progress)
    {
        if (!device)
            return;

        // A compact horizontal bar, centered inside the ring.
        const float barWidth = ringSize * 0.52f;
        const float barHeight = (std::max)(3.0f, ringSize * 0.026f);
        const float barX = ringX + (ringSize - barWidth) * 0.5f;
        const float barY = ringY + ringSize * 0.61f;

        DrawSolidQuad(
            device,
            barX,
            barY,
            barWidth,
            barHeight,
            D3DCOLOR_ARGB(210, 12, 35, 18)
        );

        progress = (std::clamp)(progress, 0.0f, 1.0f);

        if (progress > 0.0f)
        {
            DrawSolidQuad(
                device,
                barX,
                barY,
                barWidth * progress,
                barHeight,
                D3D_COLOR_GROVE
            );
        }
    }

    void DrawTestRing(
        IDirect3DDevice9* device,
        const D3DVIEWPORT9& viewport)
    {
        if (!device)
            return;

        if (!EnsureRingTexture(device))
            return;

        const bool hasLiveProgress = HasRecentOriginalLineProgress();
        const float progress = GetOriginalLineProgress();

        const float size = RING_SIZE;

        const float x =
            static_cast<float>(viewport.X + viewport.Width)
            - RING_MARGIN_RIGHT - size;

        const float y =
            static_cast<float>(viewport.Y + viewport.Height)
            - RING_MARGIN_BOTTOM - size;

        ConfigureTextureRendering(device);

        DrawRingQuad(
            device,
            x,
            y,
            size,
            D3DCOLOR_ARGB(210, 18, 82, 34)
        );

        device->SetTexture(0, nullptr);

        device->SetTextureStageState(
            0, D3DTSS_COLOROP, D3DTOP_SELECTARG1
        );

        device->SetTextureStageState(
            0, D3DTSS_COLORARG1, D3DTA_DIFFUSE
        );

        device->SetTextureStageState(
            0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1
        );

        device->SetTextureStageState(
            0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE
        );

        if (hasLiveProgress)
            DrawMultiplierProgressBar(device, x, y, size, progress);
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
        return CFontGetStringWidth(text, true, false);
    }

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
        if (!text || !*text ||
            viewportWidth <= 0.0f ||
            viewportHeight <= 0.0f)
            return;

        ConfigureNativeFont(scaleX, scaleY, color);

        float finalX = pixelX;

        if (center)
        {
            float textWidth =
                CFontGetStringWidth(text, true, false);

            finalX -= textWidth * 0.5f;
        }

        bool previousWritingState = WritingOwnText;
        WritingOwnText = true;

        CFontPrintString(finalX, pixelY, text);

        WritingOwnText = previousWritingState;
    }

    CRGBA GetCapturedQualityColor()
    {
        if (_stricmp(CapturedTrickQuality, "Clean") == 0)
            return COLOR_GROVE;

        if (_stricmp(CapturedTrickQuality, "Sketchy") == 0 ||
            _stricmp(CapturedTrickQuality, "BAIL") == 0)
            return COLOR_BAIL;

        return COLOR_WHITE;
    }

    // --------------------------------------------------------
    // Draw HUD text
    // --------------------------------------------------------

    void QueueTestHUDText()
    {
        if (!IsHudRequested() || !IsSkateboardDetected() ||
            !HasLastViewport)
            return;

        const float viewportWidth =
            static_cast<float>(LastViewport.Width);

        const float viewportHeight =
            static_cast<float>(LastViewport.Height);

        if (viewportWidth <= 0.0f || viewportHeight <= 0.0f)
            return;

        const ULONGLONG now = GetTickCount64();

        if (CapturedMultiplier[0] != '\0' &&
            CapturedMultiplierLastSeen != 0 &&
            now - CapturedMultiplierLastSeen > MULTIPLIER_TIMEOUT_MS)
        {
            CapturedMultiplier[0] = '\0';
            CapturedMultiplierLastSeen = 0;
        }

        const float ringX =
            static_cast<float>(
                LastViewport.X + LastViewport.Width
            ) - RING_MARGIN_RIGHT - RING_SIZE;

        const float ringY =
            static_cast<float>(
                LastViewport.Y + LastViewport.Height
            ) - RING_MARGIN_BOTTOM - RING_SIZE;

        const float ringCenterX = ringX + RING_SIZE * 0.5f;
        const float ringCenterY = ringY + RING_SIZE * 0.5f;

        const float hudScaleY = viewportHeight / 1080.0f;
        const float ringBottomY = ringY + RING_SIZE;

        // Multiplier inside the ring.
        if (CapturedMultiplier[0] != '\0')
        {
            QueueNativeText(
                CapturedMultiplier,
                ringCenterX,
                ringCenterY - 16.0f,
                viewportWidth,
                viewportHeight,
                0.84f,
                1.65f,
                COLOR_GROVE,
                true
            );
        }

        // Total score above the ring.
        if (CapturedTotalScore[0] != '\0')
        {
            QueueNativeText(
                CapturedTotalScore,
                ringCenterX,
                ringY - 65.0f,
                viewportWidth,
                viewportHeight,
                0.75f,
                1.47f,
                COLOR_GROVE,
                true
            );

            QueueNativeText(
                "SCORE",
                ringCenterX,
                ringY - 32.0f,
                viewportWidth,
                viewportHeight,
                0.54f,
                1.125f,
                COLOR_WHITE,
                true
            );
        }

        // Trick history.
        float trickRight = ringX - TRICK_LIST_GAP;

        int visibleTricks = 0;

        for (const auto& trick : CapturedTricks)
        {
            if (trick[0] != '\0')
                ++visibleTricks;
        }

        if (visibleTricks > 0)
        {
            float trickListHeight =
                (visibleTricks - 1) * TRICK_LINE_GAP;

            float trickStartY =
                ringCenterY - trickListHeight * 0.5f;

            int visibleIndex = 0;

            for (int i = visibleTricks - 1; i >= 0; --i)
            {
                const char* trick = CapturedTricks[i].data();

                if (!trick || !*trick)
                    continue;

                float textWidth = GetNativeTextWidth(
                    trick,
                    TRICK_SCALE_X,
                    TRICK_SCALE_Y
                );

                float textPixelX = trickRight - textWidth;

                QueueNativeText(
                    trick,
                    textPixelX,
                    trickStartY + visibleIndex * TRICK_LINE_GAP,
                    viewportWidth,
                    viewportHeight,
                    TRICK_SCALE_X,
                    TRICK_SCALE_Y,
                    COLOR_WHITE,
                    false
                );

                ++visibleIndex;
            }
        }

        // Trick quality: CLEAN / OKAY / SKETCHY / BAIL.
        if (CapturedTrickQuality[0] != '\0' &&
            TrickQualityTime != 0 &&
            now - TrickQualityTime <= TRICK_QUALITY_DURATION_MS)
        {
            QueueNativeText(
                CapturedTrickQuality,
                ringCenterX,
                ringBottomY - 20.0f * hudScaleY,
                viewportWidth,
                viewportHeight,
                0.57f,
                1.17f,
                GetCapturedQualityColor(),
                true
            );
        }

        // Trick points below CLEAN / OKAY / SKETCHY / BAIL.
        // Their alpha fades smoothly instead of leaving the number visible.
        if (CapturedTrickPopup[0] != '\0' && TrickPopupTime != 0)
        {
            const ULONGLONG popupAge = now - TrickPopupTime;

            if (popupAge <= TRICK_POPUP_DURATION_MS)
            {
                const float fade =
                    1.0f - static_cast<float>(popupAge) /
                    static_cast<float>(TRICK_POPUP_DURATION_MS);

                CRGBA popupColor = COLOR_WHITE;
                popupColor.a = static_cast<unsigned char>(
                    (std::clamp)(fade, 0.0f, 1.0f) * 255.0f
                );

                QueueNativeText(
                    CapturedTrickPopup,
                    ringCenterX,
                    ringBottomY + 2.0f * hudScaleY,
                    viewportWidth,
                    viewportHeight,
                    0.62f,
                    1.25f,
                    popupColor,
                    true
                );
            }
            else
            {
                CapturedTrickPopup[0] = '\0';
                TrickPopupTime = 0;
            }
        }

        // Combo points: displayed only once, below the quality text.
        if (CapturedComboPoints[0] != '\0')
        {
            QueueNativeText(
                CapturedComboPoints,
                ringCenterX,
                ringBottomY + 27.0f * hudScaleY,
                viewportWidth,
                viewportHeight,
                0.84f,
                1.65f,
                COLOR_GROVE,
                true
            );
        }
    }

    // --------------------------------------------------------
    // Hook: CFont::ProcessCurrentString
    // --------------------------------------------------------

    short __cdecl HookProcessCurrentString(
        bool print,
        float x,
        float y,
        const char* text)
    {
        if (!WritingOwnText && IsHudRequested() && !IsGamePaused())
        {
            LogProcessCurrentString(print, x, y, text);

            if (print && CaptureSanAnSkateasText(x, y, text))
            {
                // The recognized SanAnSkateas text is redrawn by our HUD.
                // Do not let the original label or its score/popup remain.
                return 0;
            }
        }

        if (OriginalProcessCurrentString)
        {
            return OriginalProcessCurrentString(
                print, x, y, text
            );
        }

        return 0;
    }

    // --------------------------------------------------------
    // Hook: CFont::DrawFonts
    // --------------------------------------------------------

    void __cdecl HookDrawFonts()
    {
        if (!IsGamePaused())
            QueueTestHUDText();

        if (OriginalDrawFonts)
            OriginalDrawFonts();
    }

    // --------------------------------------------------------
    // Hook: IDirect3DDevice9::DrawPrimitiveUP
    // --------------------------------------------------------

    HRESULT WINAPI HookDrawPrimitiveUP(
        IDirect3DDevice9* device,
        D3DPRIMITIVETYPE primitiveType,
        UINT primitiveCount,
        const void* data,
        UINT stride)
    {
        if (!DrawingOwnHUD &&
            TryCaptureOriginalBar(
                primitiveType,
                primitiveCount,
                data,
                stride
            ))
        {
            // This draw call is the recognized original green progress fill.
            // Its progress is now represented by our ring, so do not draw it
            // again in the original position.
            return D3D_OK;
        }

        if (OriginalDrawPrimitiveUP)
        {
            return OriginalDrawPrimitiveUP(
                device,
                primitiveType,
                primitiveCount,
                data,
                stride
            );
        }

        return D3D_OK;
    }

    // --------------------------------------------------------
    // Draw ring HUD
    // --------------------------------------------------------

    void DrawTestHUD(IDirect3DDevice9* device)
    {
        if (!device || !IsHudRequested() ||
            !IsSkateboardDetected() || IsGamePaused())
            return;

        D3DVIEWPORT9 viewport{};

        if (FAILED(device->GetViewport(&viewport)))
            return;

        LastViewport = viewport;
        HasLastViewport = true;

        IDirect3DStateBlock9* stateBlock = nullptr;

        if (FAILED(device->CreateStateBlock(
            D3DSBT_ALL,
            &stateBlock
        )) || !stateBlock)
            return;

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
        device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);

        bool previousDrawingState = DrawingOwnHUD;
        DrawingOwnHUD = true;

        DrawTestRing(device, viewport);

        DrawingOwnHUD = previousDrawingState;

        stateBlock->Apply();
        stateBlock->Release();
    }

    // --------------------------------------------------------
    // Direct3D 9 EndScene hook
    // --------------------------------------------------------

    HRESULT WINAPI HookEndScene(IDirect3DDevice9* device)
    {
        UpdateSkateSession();
        DrawTestHUD(device);

        if (OriginalEndScene)
            return OriginalEndScene(device);

        return D3D_OK;
    }

    // --------------------------------------------------------
    // Input detection
    // --------------------------------------------------------

    using XInputGetStateFunction =
        DWORD(WINAPI*)(DWORD, XINPUT_STATE*);

    HMODULE XInputModule = nullptr;
    XInputGetStateFunction XInputGetStateProc = nullptr;

    bool InputWasForeground = false;
    bool KeyboardToggleWasDown = false;

    constexpr int HUD_TOGGLE_VIRTUAL_KEY = 'K';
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
        GetWindowThreadProcessId(foreground, &processId);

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

    void SynchronizeInputStates()
    {
        KeyboardToggleWasDown =
            (GetAsyncKeyState(HUD_TOGGLE_VIRTUAL_KEY) & 0x8000) != 0;

        for (DWORD i = 0; i < ControllerStates.size(); ++i)
        {
            ControllerInputState& controller = ControllerStates[i];
            controller = {};

            if (!XInputGetStateProc)
                continue;

            XINPUT_STATE state{};

            if (XInputGetStateProc(i, &state) != ERROR_SUCCESS)
                continue;

            WORD buttons = state.Gamepad.wButtons;

            controller.leftStickHeld =
                (buttons & XINPUT_GAMEPAD_LEFT_THUMB) != 0;

            controller.rightStickHeld =
                (buttons & XINPUT_GAMEPAD_RIGHT_THUMB) != 0;
        }
    }

    bool PollControllerToggle()
    {
        if (!XInputGetStateProc)
            return false;

        ULONGLONG now = GetTickCount64();

        for (DWORD i = 0; i < ControllerStates.size(); ++i)
        {
            XINPUT_STATE state{};

            DWORD result = XInputGetStateProc(i, &state);
            ControllerInputState& controller = ControllerStates[i];

            if (result != ERROR_SUCCESS)
            {
                controller = {};
                continue;
            }

            WORD buttons = state.Gamepad.wButtons;

            bool leftHeld =
                (buttons & XINPUT_GAMEPAD_LEFT_THUMB) != 0;

            bool rightHeld =
                (buttons & XINPUT_GAMEPAD_RIGHT_THUMB) != 0;

            bool leftPressed =
                leftHeld && !controller.leftStickHeld;

            bool rightPressed =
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
                controller.leftStickPressedAt = 0;

            if (controller.rightStickPressedAt != 0 &&
                now - controller.rightStickPressedAt >
                STICK_COMBO_WINDOW_MS)
                controller.rightStickPressedAt = 0;
        }

        return false;
    }

    void ResetInputStates()
    {
        ControllerStates = {};
        KeyboardToggleWasDown = false;
    }

    void HandleHudActivationTransition(bool wasEnabled)
    {
        const bool enabledNow = IsHudRequested();

        if (wasEnabled == enabledNow)
            return;

        if (enabledNow)
        {
            ResetCapturedHudText();
            LastSkateHudActivity = 0;
            BeginDebugSession();

            OutputDebugStringW(
                L"[SanAnSkateasTrickHUD] Custom HUD enabled.\\n"
            );
        }
        else
        {
            LastSkateHudActivity = 0;
            EndDebugSession();

            OutputDebugStringW(
                L"[SanAnSkateasTrickHUD] Custom HUD disabled.\\n"
            );
        }
    }

    void ToggleSkateSession()
    {
        const bool wasEnabled = IsHudRequested();
        SkateSessionVisible = !SkateSessionVisible;
        HandleHudActivationTransition(wasEnabled);
    }

    void ToggleKeyboardHud()
    {
        const bool wasEnabled = IsHudRequested();
        KeyboardHudOverride = !KeyboardHudOverride;
        HandleHudActivationTransition(wasEnabled);

        OutputDebugStringW(
            KeyboardHudOverride
                ? L"[SanAnSkateasTrickHUD] Keyboard K override ON.\\n"
                : L"[SanAnSkateasTrickHUD] Keyboard K override OFF.\\n"
        );
    }

    bool PollKeyboardToggle()
    {
        const bool keyDown =
            (GetAsyncKeyState(HUD_TOGGLE_VIRTUAL_KEY) & 0x8000) != 0;

        const bool keyPressed = keyDown && !KeyboardToggleWasDown;
        KeyboardToggleWasDown = keyDown;
        return keyPressed;
    }

    void UpdateSkateSession()
    {
        bool foreground = IsGameForeground();

        if (!foreground)
        {
            if (InputWasForeground)
            {
                OutputDebugStringW(
                    L"[SanAnSkateasTrickHUD] Game focus lost.\n"
                );
            }

            ResetInputStates();
            InputWasForeground = false;
            return;
        }

        if (!InputWasForeground)
        {
            SynchronizeInputStates();
            InputWasForeground = true;
            return;
        }

        if (IsGamePaused())
        {
            SynchronizeInputStates();
            return;
        }

        if (PollKeyboardToggle())
            ToggleKeyboardHud();

        if (PollControllerToggle())
            ToggleSkateSession();
    }

    // --------------------------------------------------------
    // Dummy window for obtaining D3D9 method addresses
    // --------------------------------------------------------

    LRESULT CALLBACK DummyWindowProc(
        HWND window,
        UINT message,
        WPARAM wParam,
        LPARAM lParam)
    {
        return DefWindowProcW(window, message, wParam, lParam);
    }

    bool CreateDummyD3DDevice(
        HWND& window,
        IDirect3D9*& d3d,
        IDirect3DDevice9*& device)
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

        window = CreateWindowExW(
            0,
            className,
            L"TrickHUD",
            WS_OVERLAPPEDWINDOW,
            0, 0, 100, 100,
            nullptr, nullptr,
            GetModuleHandleW(nullptr),
            nullptr
        );

        if (!window)
            return false;

        d3d = Direct3DCreate9(D3D_SDK_VERSION);

        if (!d3d)
        {
            DestroyWindow(window);
            window = nullptr;
            return false;
        }

        D3DPRESENT_PARAMETERS parameters{};

        parameters.Windowed = TRUE;
        parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
        parameters.BackBufferFormat = D3DFMT_UNKNOWN;
        parameters.hDeviceWindow = window;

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
            d3d = nullptr;

            DestroyWindow(window);
            window = nullptr;
            return false;
        }

        return true;
    }

    void DestroyDummyD3DDevice(
        HWND window,
        IDirect3D9* d3d,
        IDirect3DDevice9* device)
    {
        if (device)
            device->Release();

        if (d3d)
            d3d->Release();

        if (window)
            DestroyWindow(window);
    }

    // --------------------------------------------------------
    // Install EndScene hook
    // --------------------------------------------------------

    bool InstallEndSceneHook(IDirect3DDevice9* device)
    {
        if (!device)
            return false;

        void** vtable = *reinterpret_cast<void***>(device);
        void* address = vtable[42];

        MH_STATUS status = MH_CreateHook(
            address,
            &HookEndScene,
            reinterpret_cast<void**>(&OriginalEndScene)
        );

        if (status == MH_OK)
            status = MH_EnableHook(address);

        if (status != MH_OK)
        {
            MH_RemoveHook(address);
            return false;
        }

        OutputDebugStringW(
            L"[SanAnSkateasTrickHUD] EndScene hook installed.\n"
        );

        return true;
    }

    // --------------------------------------------------------
    // Install DrawPrimitiveUP hook
    // --------------------------------------------------------

    bool InstallDrawPrimitiveUPHook(IDirect3DDevice9* device)
    {
        if (!device)
            return false;

        void** vtable = *reinterpret_cast<void***>(device);
        void* address = vtable[83];

        MH_STATUS status = MH_CreateHook(
            address,
            &HookDrawPrimitiveUP,
            reinterpret_cast<void**>(&OriginalDrawPrimitiveUP)
        );

        if (status != MH_OK)
        {
            OutputDebugStringW(
                L"[SanAnSkateasTrickHUD] DrawPrimitiveUP hook creation failed.\n"
            );

            return false;
        }

        status = MH_EnableHook(address);

        if (status != MH_OK)
        {
            MH_RemoveHook(address);

            OutputDebugStringW(
                L"[SanAnSkateasTrickHUD] DrawPrimitiveUP hook activation failed.\n"
            );

            return false;
        }

        OutputDebugStringW(
            L"[SanAnSkateasTrickHUD] DrawPrimitiveUP hook installed.\n"
        );

        return true;
    }

    // --------------------------------------------------------
    // Install ProcessCurrentString hook
    // --------------------------------------------------------

    bool InstallProcessCurrentStringHook()
    {
        void* address =
            reinterpret_cast<void*>(
                ADDRESS_CFONT_PROCESS_CURRENT_STRING
            );

        MH_STATUS status = MH_CreateHook(
            address,
            &HookProcessCurrentString,
            reinterpret_cast<void**>(
                &OriginalProcessCurrentString
            )
        );

        if (status != MH_OK)
        {
            OutputDebugStringW(
                L"[SanAnSkateasTrickHUD] ProcessCurrentString hook creation failed.\n"
            );

            return false;
        }

        status = MH_EnableHook(address);

        if (status != MH_OK)
        {
            MH_RemoveHook(address);

            OutputDebugStringW(
                L"[SanAnSkateasTrickHUD] ProcessCurrentString hook activation failed.\n"
            );

            return false;
        }

        OutputDebugStringW(
            L"[SanAnSkateasTrickHUD] ProcessCurrentString hook installed.\n"
        );

        return true;
    }

    // --------------------------------------------------------
    // Install DrawFonts hook
    // --------------------------------------------------------

    bool InstallDrawFontsHook()
    {
        void* address =
            reinterpret_cast<void*>(
                ADDRESS_CFONT_DRAW_FONTS
            );

        MH_STATUS status = MH_CreateHook(
            address,
            &HookDrawFonts,
            reinterpret_cast<void**>(&OriginalDrawFonts)
        );

        if (status != MH_OK)
        {
            OutputDebugStringW(
                L"[SanAnSkateasTrickHUD] CFont::DrawFonts hook creation failed.\n"
            );

            return false;
        }

        status = MH_EnableHook(address);

        if (status != MH_OK)
        {
            MH_RemoveHook(address);

            OutputDebugStringW(
                L"[SanAnSkateasTrickHUD] CFont::DrawFonts hook activation failed.\n"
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
        InitializeDebugLog();
        InitializeXInput();

        if (MH_Initialize() != MH_OK)
        {
            OutputDebugStringW(
                L"[SanAnSkateasTrickHUD] MinHook initialization failed.\n"
            );

            return 1;
        }

        if (!InstallProcessCurrentStringHook())
        {
            MH_Uninitialize();
            return 1;
        }

        if (!InstallDrawFontsHook())
        {
            MH_DisableHook(
                reinterpret_cast<void*>(
                    ADDRESS_CFONT_PROCESS_CURRENT_STRING
                )
            );

            MH_RemoveHook(
                reinterpret_cast<void*>(
                    ADDRESS_CFONT_PROCESS_CURRENT_STRING
                )
            );

            MH_Uninitialize();
            return 1;
        }

        HWND window = nullptr;
        IDirect3D9* d3d = nullptr;
        IDirect3DDevice9* device = nullptr;

        if (!CreateDummyD3DDevice(window, d3d, device))
        {
            OutputDebugStringW(
                L"[SanAnSkateasTrickHUD] Dummy D3D9 device creation failed.\n"
            );

            MH_DisableHook(
                reinterpret_cast<void*>(
                    ADDRESS_CFONT_DRAW_FONTS
                )
            );

            MH_RemoveHook(
                reinterpret_cast<void*>(
                    ADDRESS_CFONT_DRAW_FONTS
                )
            );

            MH_DisableHook(
                reinterpret_cast<void*>(
                    ADDRESS_CFONT_PROCESS_CURRENT_STRING
                )
            );

            MH_RemoveHook(
                reinterpret_cast<void*>(
                    ADDRESS_CFONT_PROCESS_CURRENT_STRING
                )
            );

            MH_Uninitialize();
            return 1;
        }

        bool drawPrimitiveInstalled =
            InstallDrawPrimitiveUPHook(device);

        bool endSceneInstalled =
            InstallEndSceneHook(device);

        DestroyDummyD3DDevice(window, d3d, device);

        if (!drawPrimitiveInstalled || !endSceneInstalled)
        {
            OutputDebugStringW(
                L"[SanAnSkateasTrickHUD] D3D9 hook installation failed.\n"
            );

            MH_DisableHook(
                reinterpret_cast<void*>(
                    ADDRESS_CFONT_DRAW_FONTS
                )
            );

            MH_RemoveHook(
                reinterpret_cast<void*>(
                    ADDRESS_CFONT_DRAW_FONTS
                )
            );

            MH_DisableHook(
                reinterpret_cast<void*>(
                    ADDRESS_CFONT_PROCESS_CURRENT_STRING
                )
            );

            MH_RemoveHook(
                reinterpret_cast<void*>(
                    ADDRESS_CFONT_PROCESS_CURRENT_STRING
                )
            );

            MH_Uninitialize();
            return 1;
        }

        if (DebugLogFile)
        {
            fprintf(
                DebugLogFile,
                "\nInitialization successful.\n"
            );

            fflush(DebugLogFile);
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
        break;

    default:
        break;
    }

    return TRUE;
}
