
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <Windows.h>
#include <Xinput.h>
#include <d3d9.h>
#include <MinHook.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <vector>
#include <cmath>
#include <cstdio>
#include <algorithm>
#include <cstring>
#include <cwchar>
#include <cstdlib>

#pragma comment(lib, "d3d9.lib")

static_assert(sizeof(void*) == 4,
    "SanAnSkateasTrickHUD must be compiled as a 32-bit plugin.");

namespace TrickHUD
{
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

    // GTA SA 1.0 US addresses.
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
    // Skate session state
    // --------------------------------------------------------

    // Deklaracja znajduje się przed wszystkimi funkcjami,
    // które korzystają z tej zmiennej.
    bool SkateSessionVisible = false;

    // Zapobiega przechwytywaniu własnego renderowania HUD-u.
    thread_local bool DrawingOwnHUD = false;

    // --------------------------------------------------------
    // Viewport
    // --------------------------------------------------------

    D3DVIEWPORT9 LastViewport{};
    bool HasLastViewport = false;

    // --------------------------------------------------------
    // Original timer bar capture
    // --------------------------------------------------------

    std::atomic<float> OriginalLineProgress{ 0.0f };
    std::atomic<ULONGLONG> OriginalLineLastSeen{ 0 };

    constexpr ULONGLONG ORIGINAL_BAR_TIMEOUT_MS = 120;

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

        // CRGBA(64, 196, 84, 255) - możliwe układy pamięci
        // zależne od sposobu pakowania koloru przez renderer.
        const bool rgba =
            bytes[0] == 64 &&
            bytes[1] == 196 &&
            bytes[2] == 84 &&
            bytes[3] >= 200;

        const bool bgra =
            bytes[0] == 84 &&
            bytes[1] == 196 &&
            bytes[2] == 64 &&
            bytes[3] >= 200;

        return rgba || bgra;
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
        if (!SkateSessionVisible ||
            DrawingOwnHUD ||
            !data ||
            !HasLastViewport)
        {
            return false;
        }

        if (primitiveCount == 0 || stride < 20 || stride > 128)
            return false;

        UINT vertexCount = 0;

        if (primitiveType == D3DPT_TRIANGLELIST)
        {
            if (primitiveCount != 2)
                return false;

            vertexCount = 6;
        }
        else if (primitiveType == D3DPT_TRIANGLESTRIP)
        {
            if (primitiveCount != 2)
                return false;

            vertexCount = 4;
        }
        else
        {
            return false;
        }

        const float viewportHeight =
            static_cast<float>(LastViewport.Height);

        const float viewportWidth =
            static_cast<float>(LastViewport.Width);

        if (viewportHeight <= 0.0f || viewportWidth <= 0.0f)
            return false;

        const float scale =
            viewportHeight / ORIGINAL_BAR_REFERENCE_HEIGHT;

        const float expectedLeft =
            static_cast<float>(LastViewport.X) +
            viewportWidth * 0.5f -
            ORIGINAL_BAR_HALF_WIDTH * scale;

        const float expectedY =
            static_cast<float>(LastViewport.Y) +
            viewportHeight -
            ORIGINAL_BAR_BOTTOM_OFFSET * scale;

        const float expectedFullWidth =
            ORIGINAL_BAR_HALF_WIDTH * 2.0f * scale;

        const float expectedHeight =
            ORIGINAL_BAR_HEIGHT * scale;

        const unsigned char* bytes =
            static_cast<const unsigned char*>(data);

        float minX = 100000.0f;
        float minY = 100000.0f;
        float maxX = -100000.0f;
        float maxY = -100000.0f;

        // Wierzchołki prostokąta powinny mieć wspólny kolor.
        // Szukamy pola koloru bez zakładania jednego konkretnego
        // offsetu w strukturze wierzchołka RenderWare.
        bool matchingColorFound = false;

        for (UINT colorOffset = 12;
            colorOffset + sizeof(DWORD) <= stride;
            colorOffset += 4)
        {
            bool allVerticesMatch = true;

            for (UINT i = 0; i < vertexCount; ++i)
            {
                DWORD color = 0;

                memcpy(
                    &color,
                    bytes + i * stride + colorOffset,
                    sizeof(DWORD)
                );

                if (!IsOriginalBarColor(color))
                {
                    allVerticesMatch = false;
                    break;
                }
            }

            if (allVerticesMatch)
            {
                matchingColorFound = true;
                break;
            }
        }

        if (!matchingColorFound)
            return false;

        // Pozycja ekranowa: pierwsze dwa pola float.
        for (UINT i = 0; i < vertexCount; ++i)
        {
            float x = 0.0f;
            float y = 0.0f;

            memcpy(&x, bytes + i * stride, sizeof(float));
            memcpy(&y, bytes + i * stride + sizeof(float),
                sizeof(float));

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

        if (width <= 0.0f || height <= 0.0f)
            return false;

        if (std::fabs(minX - expectedLeft) >
            ORIGINAL_BAR_POSITION_TOLERANCE)
        {
            return false;
        }

        if (std::fabs(minY - expectedY) >
            ORIGINAL_BAR_POSITION_TOLERANCE)
        {
            return false;
        }

        if (std::fabs(height - expectedHeight) >
            ORIGINAL_BAR_SIZE_TOLERANCE)
        {
            return false;
        }

        if (width > expectedFullWidth +
            ORIGINAL_BAR_SIZE_TOLERANCE)
        {
            return false;
        }

        if (width > expectedFullWidth)
            return false;

        float progress = width / expectedFullWidth;

        progress = (std::clamp)(progress, 0.0f, 1.0f);

        OriginalLineProgress.store(
            progress,
            std::memory_order_relaxed
        );

        OriginalLineLastSeen.store(
            GetTickCount64(),
            std::memory_order_relaxed
        );

        return true;
    }

    float GetOriginalLineProgress()
    {
        const ULONGLONG lastSeen =
            OriginalLineLastSeen.load(std::memory_order_relaxed);

        if (lastSeen == 0)
            return 0.0f;

        const ULONGLONG now = GetTickCount64();

        if (now - lastSeen > ORIGINAL_BAR_TIMEOUT_MS)
        {
            OriginalLineProgress.store(
                0.0f,
                std::memory_order_relaxed
            );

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
        OriginalLineProgress.store(
            0.0f,
            std::memory_order_relaxed
        );

        OriginalLineLastSeen.store(
            0,
            std::memory_order_relaxed
        );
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
        {
            return;
        }

        if (_wfopen_s(&DebugLogFile, path, L"w") != 0)
            DebugLogFile = nullptr;

        if (DebugLogFile)
        {
            fprintf(
                DebugLogFile,
                "SanAnSkateasTrickHUD - ProcessCurrentString diagnostics\n"
                "Target: GTA San Andreas 1.0 US\n"
                "Hook address: 0x%08X\n"
                "Logging starts when SkateSessionVisible becomes ON.\n"
                "Maximum unique entries per session: %ld\n\n",
                ADDRESS_CFONT_PROCESS_CURRENT_STRING,
                DEBUG_MAX_UNIQUE_CALLS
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
        if (entry.print != print ||
            entry.x != x ||
            entry.y != y)
        {
            return false;
        }

        const char* safeText = text ? text : "<null>";

        return strcmp(entry.text, safeText) == 0;
    }

    void BeginDebugSession()
    {
        DebugEntries.clear();
        DebugUniqueCallCount = 0;
        DebugSessionActive = true;

        ResetOriginalLineProgress();

        if (DebugLogFile)
        {
            fprintf(
                DebugLogFile,
                "\n========== SKATE SESSION ON ==========\n"
            );

            fflush(DebugLogFile);
        }
    }

    void EndDebugSession()
    {
        if (!DebugSessionActive)
            return;

        if (DebugLogFile)
        {
            fprintf(
                DebugLogFile,
                "\n---------- REPEATED CALL SUMMARY ----------\n"
            );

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
        bool print, float x, float y, const char* text)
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

    std::array<std::array<char, CAPTURED_TEXT_SIZE>,
        TRICK_HISTORY_COUNT> CapturedTricks{};

    char CapturedTrickPopup[CAPTURED_TEXT_SIZE]{};
    char CapturedTrickQuality[32]{};

    ULONGLONG TrickPopupTime = 0;
    ULONGLONG TrickQualityTime = 0;

    constexpr ULONGLONG TRICK_POPUP_DURATION_MS = 1200;
    constexpr ULONGLONG TRICK_QUALITY_DURATION_MS = 1200;

    thread_local bool WritingOwnText = false;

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

        if (!HasLastViewport)
            return;

        if (LastViewport.Width == 0 ||
            LastViewport.Height == 0)
        {
            return;
        }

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
        if (!text || text[0] != '+')
            return false;

        return IsNumericText(text + 1);
    }

    void ResetCapturedHudText()
    {
        CapturedTotalScore[0] = '\0';
        CapturedComboPoints[0] = '\0';
        CapturedMultiplier[0] = '\0';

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
        {
            return;
        }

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

        for (char* current = buffer; *current; ++current)
        {
            if ((*current == 'x' || *current == 'X') &&
                current[1] != '\0')
            {
                multiplierPosition = current;
                break;
            }
        }

        CapturedMultiplier[0] = '\0';

        if (multiplierPosition)
        {
            while (multiplierPosition > buffer &&
                (multiplierPosition[-1] == ' ' ||
                    multiplierPosition[-1] == '\t'))
            {
                --multiplierPosition;
            }

            char* multiplierText = multiplierPosition;

            while (*multiplierText == ' ' ||
                *multiplierText == '\t')
            {
                ++multiplierText;
            }

            char normalizedMultiplier[32]{};

            if (*multiplierText == 'x' ||
                *multiplierText == 'X')
            {
                sprintf_s(
                    normalizedMultiplier,
                    sizeof(normalizedMultiplier),
                    "X%s",
                    multiplierText + 1
                );

                CopyCapturedText(
                    CapturedMultiplier,
                    sizeof(CapturedMultiplier),
                    normalizedMultiplier
                );
            }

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

    void CaptureSanAnSkateasText(
        float x,
        float y,
        const char* text)
    {
        if (!text || !*text)
            return;

        float referenceX = 0.0f;
        float referenceY = 0.0f;

        GetReferenceCoordinates(
            x, y, referenceX, referenceY
        );

        // Total score.
        if (IsNear(referenceX, 1847.679f, 12.0f))
        {
            if (IsNear(referenceY, 231.429f, 10.0f))
            {
                if (_stricmp(text, "SCORE") == 0)
                    return;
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

                return;
            }
        }

        // Trick feed.
        if (IsNear(referenceX, 960.0f, 12.0f) &&
            IsNear(referenceY, 858.214f, 12.0f))
        {
            AddCapturedTrick(text);
            return;
        }

        // Combo points and multiplier.
        if (IsNear(referenceX, 960.0f, 12.0f) &&
            IsNear(referenceY, 906.429f, 12.0f))
        {
            CaptureComboText(text);
            return;
        }

        // Trick points popup.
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
            return;
        }

        // Trick quality.
        if (IsNear(referenceX, 1021.0f, 24.0f) &&
            referenceY >= 550.0f &&
            referenceY <= 900.0f &&
            _stricmp(text, "Clean") == 0)
        {
            CopyCapturedText(
                CapturedTrickQuality,
                sizeof(CapturedTrickQuality),
                text
            );

            TrickQualityTime = GetTickCount64();
            return;
        }
    }

    // --------------------------------------------------------
    // HUD configuration
    // --------------------------------------------------------

    constexpr float RING_SIZE = 256.0f;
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

    using XInputGetStateFunction =
        DWORD(WINAPI*)(DWORD, XINPUT_STATE*);

    HMODULE XInputModule = nullptr;
    XInputGetStateFunction XInputGetStateProc = nullptr;

    bool PreviousJState = false;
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
        PreviousJState =
            (GetAsyncKeyState('J') & 0x8000) != 0;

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

    bool PollKeyboardToggle()
    {
        bool held =
            (GetAsyncKeyState('J') & 0x8000) != 0;

        bool pressed = held && !PreviousJState;

        PreviousJState = held;

        return pressed;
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

            ControllerInputState& controller =
                ControllerStates[i];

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
            ResetCapturedHudText();
            BeginDebugSession();

            OutputDebugStringW(
                L"[SanAnSkateasTrickHUD] Skate session ON.\n"
            );
        }
        else
        {
            EndDebugSession();

            OutputDebugStringW(
                L"[SanAnSkateasTrickHUD] Skate session OFF.\n"
            );
        }
    }

    void UpdateSkateSession()
    {
        bool foreground = IsGameForeground();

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

        if (!InputWasForeground)
        {
            SynchronizeInputStates();
            InputWasForeground = true;

            OutputDebugStringW(
                L"[SanAnSkateasTrickHUD] Game focus regained; input states synchronized.\n"
            );

            return;
        }

        bool keyboardToggle = PollKeyboardToggle();
        bool controllerToggle = PollControllerToggle();

        if (keyboardToggle || controllerToggle)
            ToggleSkateSession();
    }

    // --------------------------------------------------------
    // Texture resources
    // --------------------------------------------------------

    IDirect3DTexture9* RingTexture = nullptr;
    IDirect3DDevice9* TextureDevice = nullptr;

    struct Vertex
    {
        float x, y, z, rhw;
        D3DCOLOR color;
        float u, v;
    };

    bool GetTexturePath(wchar_t* output, DWORD outputSize)
    {
        if (!output || outputSize == 0)
            return false;

        DWORD length =
            GetModuleFileNameW(nullptr, output, outputSize);

        if (length == 0 || length >= outputSize)
            return false;

        wchar_t* lastSlash = wcsrchr(output, L'\\');

        if (!lastSlash)
            return false;

        *(lastSlash + 1) = L'\0';

        return wcscat_s(
            output,
            outputSize,
            L"SanAnskateas\\TrickHUD\\radardisc.png"
        ) == 0;
    }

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
            file, &width, &height, &sourceChannels, 4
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
            int x = cornerCoordinates[i][0];
            int y = cornerCoordinates[i][1];

            const unsigned char* pixel =
                pixels + (y * width + x) * 4;

            if (pixel[3] == 0)
                continue;

            unsigned int luminance =
                (pixel[0] * 299u +
                    pixel[1] * 587u +
                    pixel[2] * 114u) / 1000u;

            cornerLuminance += luminance;
            ++validCorners;
        }

        bool invertMask = false;

        if (validCorners > 0)
        {
            invertMask =
                (cornerLuminance / validCorners) > 127;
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

        result = texture->LockRect(0, &locked, nullptr, 0);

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

                unsigned int luminance =
                    (source[0] * 299u +
                        source[1] * 587u +
                        source[2] * 114u) / 1000u;

                unsigned int mask =
                    invertMask ? 255u - luminance : luminance;

                unsigned int alpha =
                    (mask * source[3]) / 255u;

                destination[x] = D3DCOLOR_ARGB(
                    alpha, 255, 255, 255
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

    void ConfigureTextureRendering(IDirect3DDevice9* device)
    {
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

    void DrawRingQuad(
        IDirect3DDevice9* device,
        float x,
        float y,
        float size,
        D3DCOLOR color)
    {
        float right = x + size;
        float bottom = y + size;

        const Vertex vertices[6] =
        {
            { x, y, 0.0f, 1.0f, color, 0.0f, 0.0f },
            { right, y, 0.0f, 1.0f, color, 1.0f, 0.0f },
            { x, bottom, 0.0f, 1.0f, color, 0.0f, 1.0f },

            { x, bottom, 0.0f, 1.0f, color, 0.0f, 1.0f },
            { right, y, 0.0f, 1.0f, color, 1.0f, 0.0f },
            { right, bottom, 0.0f, 1.0f, color, 1.0f, 1.0f }
        };

        device->DrawPrimitiveUP(
            D3DPT_TRIANGLELIST,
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
        if (!device)
            return;

        progress = (std::clamp)(progress, 0.0f, 1.0f);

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

        int segmentCount = static_cast<int>(
            std::ceil(RING_SEGMENTS * progress)
        );

        vertices.reserve(segmentCount * 3);

        const Vertex center =
        {
            centerX, centerY, 0.0f, 1.0f,
            color, 0.5f, 0.5f
        };

        const float radius = size * 0.5f;

        const float endAngle =
            -1.57079632679f + progress * 6.28318530718f;

        for (int i = 0; i < segmentCount; ++i)
        {
            float angle1 =
                -1.57079632679f +
                (endAngle + 1.57079632679f) *
                static_cast<float>(i) / segmentCount;

            float angle2 =
                -1.57079632679f +
                (endAngle + 1.57079632679f) *
                static_cast<float>(i + 1) / segmentCount;

            float u1 = 0.5f + std::cos(angle1) * 0.5f;
            float v1 = 0.5f + std::sin(angle1) * 0.5f;

            float u2 = 0.5f + std::cos(angle2) * 0.5f;
            float v2 = 0.5f + std::sin(angle2) * 0.5f;

            Vertex first =
            {
                centerX + std::cos(angle1) * radius,
                centerY + std::sin(angle1) * radius,
                0.0f, 1.0f, color, u1, v1
            };

            Vertex second =
            {
                centerX + std::cos(angle2) * radius,
                centerY + std::sin(angle2) * radius,
                0.0f, 1.0f, color, u2, v2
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
            float angle =
                static_cast<float>(i) *
                6.28318530718f / SEGMENTS;

            vertices[i] =
            {
                centerX + std::cos(angle) * radius,
                centerY + std::sin(angle) * radius,
                0.0f, 1.0f, color, 0.0f, 0.0f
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

        float angle =
            -1.57079632679f + progress * 6.28318530718f;

        float centerX =
            x + size * 0.5f + std::cos(angle) * size * 0.39f;

        float centerY =
            y + size * 0.5f + std::sin(angle) * size * 0.39f;

        DrawRippleCircle(
            device,
            centerX,
            centerY,
            6.0f,
            D3DCOLOR_ARGB(125, 100, 230, 130)
        );

        DrawRippleCircle(
            device,
            centerX,
            centerY,
            10.0f,
            D3DCOLOR_ARGB(65, 100, 230, 130)
        );
    }

    void DrawTestRing(
        IDirect3DDevice9* device,
        const D3DVIEWPORT9& viewport)
    {
        if (!device || !EnsureRingTexture(device))
            return;

        const float progress = GetOriginalLineProgress();

        float size = RING_SIZE;

        float x =
            static_cast<float>(viewport.X + viewport.Width)
            - RING_MARGIN_RIGHT - size;

        float y =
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
            progress,
            COLOR_RING_FILL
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

        DrawProgressRipple(
            device,
            x,
            y,
            size,
            progress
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
        if (!text || !*text)
            return;

        if (viewportWidth <= 0.0f ||
            viewportHeight <= 0.0f)
        {
            return;
        }

        ConfigureNativeFont(scaleX, scaleY, color);

        float finalX = pixelX;
        const float finalY = pixelY;

        if (center)
        {
            float textWidth =
                CFontGetStringWidth(text, true, false);

            finalX -= textWidth * 0.5f;
        }

        bool previousWritingState = WritingOwnText;

        WritingOwnText = true;

        CFontPrintString(finalX, finalY, text);

        WritingOwnText = previousWritingState;
    }

    // --------------------------------------------------------
    // Queue captured HUD text before original font renderer
    // --------------------------------------------------------

    void QueueTestHUDText()
    {
        if (!SkateSessionVisible || !HasLastViewport)
            return;

        float viewportWidth =
            static_cast<float>(LastViewport.Width);

        float viewportHeight =
            static_cast<float>(LastViewport.Height);

        if (viewportWidth <= 0.0f ||
            viewportHeight <= 0.0f)
        {
            return;
        }

        float ringX =
            static_cast<float>(
                LastViewport.X + LastViewport.Width
            ) - RING_MARGIN_RIGHT - RING_SIZE;

        float ringY =
            static_cast<float>(
                LastViewport.Y + LastViewport.Height
            ) - RING_MARGIN_BOTTOM - RING_SIZE;

        float ringCenterX = ringX + RING_SIZE * 0.5f;
        float ringCenterY = ringY + RING_SIZE * 0.5f;

        // Multiplier.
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
                { 53, 173, 77, 255 },
                true
            );
        }

        // Total score.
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
                { 255, 255, 255, 255 },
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
                { 255, 255, 255, 255 },
                true
            );
        }

        constexpr float TRICK_LINE_GAP = 29.0f;
        constexpr float TRICK_LIST_GAP = 18.0f;
        constexpr float TRICK_SCALE_X = 0.54f;
        constexpr float TRICK_SCALE_Y = 1.125f;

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
                const char* trick =
                    CapturedTricks[i].data();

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
                    { 255, 255, 255, 255 },
                    false
                );

                ++visibleIndex;
            }
        }

        ULONGLONG now = GetTickCount64();

        // Trick points popup.
        if (CapturedTrickPopup[0] != '\0' &&
            TrickPopupTime != 0 &&
            now - TrickPopupTime <= TRICK_POPUP_DURATION_MS)
        {
            QueueNativeText(
                CapturedTrickPopup,
                ringCenterX,
                ringY + RING_SIZE + 12.0f,
                viewportWidth,
                viewportHeight,
                0.72f,
                1.38f,
                { 255, 255, 255, 255 },
                true
            );
        }

        // Trick quality.
        if (CapturedTrickQuality[0] != '\0' &&
            TrickQualityTime != 0 &&
            now - TrickQualityTime <= TRICK_QUALITY_DURATION_MS)
        {
            QueueNativeText(
                CapturedTrickQuality,
                ringCenterX,
                ringY + RING_SIZE + 45.0f,
                viewportWidth,
                viewportHeight,
                0.57f,
                1.17f,
                { 255, 255, 255, 255 },
                true
            );
        }

        // Combo points.
        if (CapturedComboPoints[0] != '\0')
        {
            QueueNativeText(
                CapturedComboPoints,
                ringCenterX,
                ringY + RING_SIZE + 78.0f,
                viewportWidth,
                viewportHeight,
                0.84f,
                1.65f,
                { 255, 255, 255, 255 },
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
        if (!WritingOwnText && SkateSessionVisible)
        {
            LogProcessCurrentString(print, x, y, text);

            if (print)
                CaptureSanAnSkateasText(x, y, text);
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
        if (!DrawingOwnHUD)
        {
            TryCaptureOriginalBar(
                primitiveType,
                primitiveCount,
                data,
                stride
            );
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
        if (!device || !SkateSessionVisible)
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
    // Dummy window for obtaining D3D9 method addresses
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

        void** vtable =
            *reinterpret_cast<void***>(device);

        // IDirect3DDevice9::EndScene = vtable index 42.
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

        void** vtable =
            *reinterpret_cast<void***>(device);

        // IDirect3DDevice9::DrawPrimitiveUP = vtable index 83.
        void* address = vtable[83];

        MH_STATUS status = MH_CreateHook(
            address,
            &HookDrawPrimitiveUP,
            reinterpret_cast<void**>(
                &OriginalDrawPrimitiveUP
            )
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

            if (OriginalDrawPrimitiveUP)
            {
                MH_DisableHook(
                    reinterpret_cast<void*>(
                        OriginalDrawPrimitiveUP
                    )
                );
            }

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
