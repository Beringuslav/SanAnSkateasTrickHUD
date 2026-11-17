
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
#include <cstdlib>
#include <initializer_list>
#include <string>
#include <unordered_map>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#pragma comment(lib, "d3d9.lib")

// ============================================================
// SanAnSkateasTrickHUD
// Independent ASI plugin for GTA San Andreas 1.0 US (32-bit).
// Independent HUD plugin. Reads live values through skate_ffi.dll exports.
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
    // SanAnSkateas runtime API
    //
    // The structures below mirror skate_ffi.h. We only observe the
    // original DLL's exported calls; the original ASI and DLL are not
    // patched or rebuilt by this plugin.
    // --------------------------------------------------------

    struct SkSession;

    struct SkControls
    {
        std::uint16_t buttons;
        std::uint8_t triggers[2];
        std::int16_t left[2];
        std::int16_t right[2];
    };

    static_assert(sizeof(SkControls) == 12, "SkControls layout mismatch");

    struct SkFeedback
    {
        std::uint32_t state;
        std::uint32_t wheels;
        float board_velocity[3];
        float board_spin[3];
        float rider_velocity[3];
        std::uint32_t pops, landings, grinds, bails;
        float pop_speed;
        float landing_speed;
        float bail_speed;
        std::uint32_t landing_grade;
        float brake;
        std::uint32_t dismounts;
        std::uint32_t bail_checks[2];
        std::uint32_t bail_first_check;
    };

    struct SkScore
    {
        char trick[64];
        std::uint32_t tricks;
        std::uint32_t converts;
        std::uint32_t sequences;
        std::uint32_t bails;
        std::uint32_t banks;
        std::uint32_t stance;
        std::int32_t sequence_active;
        float sequence;
        float line;
        float total;
        float multiplier;
        float line_time;
        float last_reward;
        float banked;
    };

    static_assert(sizeof(SkFeedback) == 96, "SkFeedback layout mismatch");
    static_assert(sizeof(SkScore) == 120, "SkScore layout mismatch");

    using SkateActivateFn = int(__cdecl*)(SkSession*, const float*, float);
    using SkateSessionFreeFn = void(__cdecl*)(SkSession*);
    using SkateUpdateFn = int(__cdecl*)(SkSession*, float);
    using SkateStepFn = int(__cdecl*)(SkSession*, const SkControls*);
    using SkateSuspendInputFn = int(__cdecl*)(SkSession*);
    using SkateScoreFn = int(__cdecl*)(SkSession*, SkScore*);
    using SkateFeedbackFn = int(__cdecl*)(SkSession*, SkFeedback*);

    SkateActivateFn OriginalSkActivate = nullptr;
    SkateSessionFreeFn OriginalSkSessionFree = nullptr;
    SkateUpdateFn OriginalSkUpdate = nullptr;
    SkateUpdateFn OriginalSkUpdateAsync = nullptr;
    SkateStepFn OriginalSkStep = nullptr;
    SkateSuspendInputFn OriginalSkSuspendInput = nullptr;
    SkateScoreFn OriginalSkScore = nullptr;
    SkateFeedbackFn OriginalSkFeedback = nullptr;

    HMODULE SkateApiModule = nullptr;
    SkSession* TrackedSession = nullptr;
    SRWLOCK SkateDataLock = SRWLOCK_INIT;
    SkScore LiveScore{};
    SkFeedback LiveFeedback{};
    bool HaveLiveScore = false;
    bool HaveLiveFeedback = false;
    bool SkateSessionActive = false;
    bool SkateSuspendPending = false;
    ULONGLONG SkateSuspendTick = 0;

    // --------------------------------------------------------
    // HUD configuration
    // --------------------------------------------------------

    constexpr float RING_SIZE = 112.0f;
    constexpr float RING_MARGIN_RIGHT = 28.0f;
    constexpr float RING_MARGIN_BOTTOM = 65.0f;

    constexpr int RING_SEGMENTS = 128;

    constexpr D3DCOLOR COLOR_RING_FILL =
        D3DCOLOR_ARGB(255, 53, 173, 77);

    constexpr D3DCOLOR COLOR_RING_EMPTY =
        D3DCOLOR_ARGB(150, 13, 47, 25);

    // --------------------------------------------------------
    // Runtime API hook callbacks
    // --------------------------------------------------------

    int __cdecl HookSkActivate(SkSession* session, const float* position, float yaw)
    {
        const int result = OriginalSkActivate
            ? OriginalSkActivate(session, position, yaw)
            : -1;

        if (result >= 0)
        {
            AcquireSRWLockExclusive(&SkateDataLock);
            TrackedSession = session;
            LiveScore = SkScore{};
            LiveFeedback = SkFeedback{};
            HaveLiveScore = false;
            HaveLiveFeedback = false;
            SkateSessionActive = true;
            SkateSuspendPending = false;
            SkateSuspendTick = 0;
            ReleaseSRWLockExclusive(&SkateDataLock);
        }
        return result;
    }

    void __cdecl HookSkSessionFree(SkSession* session)
    {
        if (OriginalSkSessionFree)
            OriginalSkSessionFree(session);

        AcquireSRWLockExclusive(&SkateDataLock);
        if (TrackedSession == session)
        {
            TrackedSession = nullptr;
            LiveScore = SkScore{};
            LiveFeedback = SkFeedback{};
            HaveLiveScore = false;
            HaveLiveFeedback = false;
            SkateSessionActive = false;
            SkateSuspendPending = false;
            SkateSuspendTick = 0;
        }
        ReleaseSRWLockExclusive(&SkateDataLock);
    }

    void MarkSkateUpdate(SkSession* session, int result)
    {
        if (result < 0)
            return;

        AcquireSRWLockExclusive(&SkateDataLock);
        if (TrackedSession == session)
        {
            // A successful update after suspend means the session resumed.
            SkateSessionActive = true;
            SkateSuspendPending = false;
            SkateSuspendTick = 0;
        }
        ReleaseSRWLockExclusive(&SkateDataLock);
    }

    int __cdecl HookSkUpdate(SkSession* session, float dt)
    {
        const int result = OriginalSkUpdate ? OriginalSkUpdate(session, dt) : -1;
        MarkSkateUpdate(session, result);
        return result;
    }

    int __cdecl HookSkUpdateAsync(SkSession* session, float dt)
    {
        const int result = OriginalSkUpdateAsync
            ? OriginalSkUpdateAsync(session, dt)
            : -1;
        MarkSkateUpdate(session, result);
        return result;
    }

    int __cdecl HookSkStep(SkSession* session, const SkControls* controls)
    {
        const int result = OriginalSkStep
            ? OriginalSkStep(session, controls)
            : -1;
        MarkSkateUpdate(session, result);
        return result;
    }

    int __cdecl HookSkSuspendInput(SkSession* session)
    {
        const int result = OriginalSkSuspendInput
            ? OriginalSkSuspendInput(session)
            : -1;

        if (result >= 0)
        {
            AcquireSRWLockExclusive(&SkateDataLock);
            if (TrackedSession == session)
            {
                // suspend_input is also used temporarily by SanAnSkateas
                // for its object/dropper menu. Do not end the session here.
                SkateSuspendPending = true;
                SkateSuspendTick = GetTickCount64();
            }
            ReleaseSRWLockExclusive(&SkateDataLock);
        }
        return result;
    }

    int __cdecl HookSkScore(SkSession* session, SkScore* out)
    {
        const int result = OriginalSkScore ? OriginalSkScore(session, out) : -1;
        if (result >= 0 && out)
        {
            AcquireSRWLockExclusive(&SkateDataLock);
            if (TrackedSession == session)
            {
                LiveScore = *out;
                HaveLiveScore = true;
            }
            ReleaseSRWLockExclusive(&SkateDataLock);
        }
        return result;
    }

    int __cdecl HookSkFeedback(SkSession* session, SkFeedback* out)
    {
        const int result = OriginalSkFeedback
            ? OriginalSkFeedback(session, out)
            : -1;
        if (result >= 0 && out)
        {
            AcquireSRWLockExclusive(&SkateDataLock);
            if (TrackedSession == session)
            {
                LiveFeedback = *out;
                HaveLiveFeedback = true;
            }
            ReleaseSRWLockExclusive(&SkateDataLock);
        }
        return result;
    }

    bool BuildSkateApiPath(wchar_t* output, DWORD outputSize)
    {
        if (!output || outputSize == 0)
            return false;

        DWORD length = GetModuleFileNameW(nullptr, output, outputSize);
        if (length == 0 || length >= outputSize)
            return false;

        wchar_t* slash = wcsrchr(output, L'\\');
        if (!slash)
            return false;

        *(slash + 1) = L'\0';
        return wcscat_s(output, outputSize, L"SanAnskateas\\skate_ffi.dll") == 0;
    }

    bool CreateApiHook(HMODULE module, const char* name, void* detour, void** original)
    {
        FARPROC address = GetProcAddress(module, name);
        if (!address)
        {
            char message[256]{};
            sprintf_s(message, "[SanAnSkateasTrickHUD] Missing API export: %s\n", name);
            OutputDebugStringA(message);
            return false;
        }

        MH_STATUS status = MH_CreateHook(
            reinterpret_cast<void*>(address),
            detour,
            original
        );

        // Do not treat an existing MinHook entry as ours: in that case
        // MinHook does not give us a valid original trampoline pointer.
        if (status != MH_OK)
            return false;

        status = MH_EnableHook(reinterpret_cast<void*>(address));
        return status == MH_OK;
    }

    bool InstallSkateApiHooks()
    {
        wchar_t path[MAX_PATH]{};
        if (!BuildSkateApiPath(path, MAX_PATH))
            return false;

        SkateApiModule = LoadLibraryExW(path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!SkateApiModule)
        {
            OutputDebugStringW(L"[SanAnSkateasTrickHUD] skate_ffi.dll not found; live HUD data unavailable.\n");
            return false;
        }

        bool ok = true;
        ok = CreateApiHook(SkateApiModule, "sk_activate", reinterpret_cast<void*>(&HookSkActivate), reinterpret_cast<void**>(&OriginalSkActivate)) && ok;
        ok = CreateApiHook(SkateApiModule, "sk_session_free", reinterpret_cast<void*>(&HookSkSessionFree), reinterpret_cast<void**>(&OriginalSkSessionFree)) && ok;
        ok = CreateApiHook(SkateApiModule, "sk_update", reinterpret_cast<void*>(&HookSkUpdate), reinterpret_cast<void**>(&OriginalSkUpdate)) && ok;
        ok = CreateApiHook(SkateApiModule, "sk_update_async", reinterpret_cast<void*>(&HookSkUpdateAsync), reinterpret_cast<void**>(&OriginalSkUpdateAsync)) && ok;
        ok = CreateApiHook(SkateApiModule, "sk_step", reinterpret_cast<void*>(&HookSkStep), reinterpret_cast<void**>(&OriginalSkStep)) && ok;
        ok = CreateApiHook(SkateApiModule, "sk_suspend_input", reinterpret_cast<void*>(&HookSkSuspendInput), reinterpret_cast<void**>(&OriginalSkSuspendInput)) && ok;
        ok = CreateApiHook(SkateApiModule, "sk_score", reinterpret_cast<void*>(&HookSkScore), reinterpret_cast<void**>(&OriginalSkScore)) && ok;
        ok = CreateApiHook(SkateApiModule, "sk_feedback", reinterpret_cast<void*>(&HookSkFeedback), reinterpret_cast<void**>(&OriginalSkFeedback)) && ok;

        if (!ok)
        {
            OutputDebugStringW(L"[SanAnSkateasTrickHUD] One or more SanAnSkateas API hooks failed.\n");
            return false;
        }

        OutputDebugStringW(L"[SanAnSkateasTrickHUD] SanAnSkateas API hooks installed.\n");
        return true;
    }

    struct LiveHudData
    {
        SkScore score{};
        SkFeedback feedback{};
        bool active = false;
        bool valid = false;
    };

    bool GetLiveHudData(LiveHudData& data)
    {
        AcquireSRWLockExclusive(&SkateDataLock);

        if (SkateSuspendPending &&
            SkateSuspendTick != 0 &&
            GetTickCount64() - SkateSuspendTick > 900)
        {
            // Stop() suspends input and then stops updating. A temporary
            // dropper menu resumes on the next update and clears this flag.
            SkateSessionActive = false;
        }

        data.active = SkateSessionActive;
        data.valid = HaveLiveScore && HaveLiveFeedback;
        data.score = LiveScore;
        data.feedback = LiveFeedback;

        ReleaseSRWLockExclusive(&SkateDataLock);
        return data.active && data.valid;
    }

    // --------------------------------------------------------
    // Live HUD display data
    // --------------------------------------------------------

    std::vector<std::string> TrickFeed;
    std::unordered_map<std::uint32_t, std::string> TrickNameTable;
    SkScore PreviousDisplayScore{};
    bool HavePreviousDisplayScore = false;
    ULONGLONG TrickFeedExpireAt = 0;

    std::string FormatPoints(float value)
    {
        long long points = static_cast<long long>(std::llround(std::max(0.0f, value)));
        std::string digits = std::to_string(points);
        std::string formatted;
        formatted.reserve(digits.size() + digits.size() / 3);
        for (size_t i = 0; i < digits.size(); ++i)
        {
            if (i > 0 && (digits.size() - i) % 3 == 0)
                formatted.push_back(',');
            formatted.push_back(digits[i]);
        }
        return formatted;
    }

    std::uint32_t EaHash(const char* text)
    {
        std::uint32_t hash = 0xFFFFFFFFu;
        if (text)
        {
            for (; *text; ++text)
                hash = hash * 33u + static_cast<std::uint8_t>(*text);
        }
        return hash;
    }

    void LoadTrickNames()
    {
        wchar_t gamePath[MAX_PATH]{};
        DWORD length = GetModuleFileNameW(nullptr, gamePath, MAX_PATH);
        if (length == 0 || length >= MAX_PATH)
            return;

        wchar_t* slash = wcsrchr(gamePath, L'\\');
        if (!slash)
            return;
        *(slash + 1) = L'\0';

        wchar_t audioDir[MAX_PATH]{};
        wchar_t iniPath[MAX_PATH]{};
        wcscpy_s(iniPath, gamePath);
        if (wcscat_s(iniPath, L"SanAnskateas.ini") != 0)
            return;

        GetPrivateProfileStringW(
            L"Skate", L"AudioDir", L"SanAnskateas\\skate-audio",
            audioDir, MAX_PATH, iniPath);

        wchar_t fullPath[MAX_PATH]{};
        if (audioDir[0] && audioDir[1] == L':')
        {
            wcscpy_s(fullPath, audioDir);
        }
        else
        {
            wcscpy_s(fullPath, gamePath);
            if (wcscat_s(fullPath, audioDir) != 0)
                return;
        }
        if (wcscat_s(fullPath, L"\\trick-names.txt") != 0)
            return;

        FILE* file = nullptr;
        if (_wfopen_s(&file, fullPath, L"rb") != 0 || !file)
            return;

        char line[1024]{};
        while (fgets(line, sizeof(line), file))
        {
            size_t length = std::strlen(line);
            while (length && (line[length - 1] == '\r' || line[length - 1] == '\n'))
                line[--length] = '\0';

            char* tab = std::strchr(line, '\t');
            if (tab == line + 8)
            {
                *tab = '\0';
                const std::uint32_t hash = static_cast<std::uint32_t>(
                    std::strtoul(line, nullptr, 16));
                TrickNameTable[hash] = tab + 1;
            }
        }
        fclose(file);

        OutputDebugStringW(
            TrickNameTable.empty()
                ? L"[SanAnSkateasTrickHUD] Trick-name table not found; using readable key names.\n"
                : L"[SanAnSkateasTrickHUD] Skate 3 trick-name table loaded.\n");
    }

    std::string MakeTrickName(const char* key, std::uint32_t stance)
    {
        std::string name;
        if (key && key[0])
        {
            const auto found = TrickNameTable.find(EaHash(key));
            if (found != TrickNameTable.end())
                name = found->second;

            if (name.empty())
                name = key;
            for (const char* prefix : { "ID_TRICK_", "ID_", "TRICK_" })
            {
                const size_t prefixLength = std::strlen(prefix);
                if (name.compare(0, prefixLength, prefix) == 0)
                {
                    name.erase(0, prefixLength);
                    break;
                }
            }

            bool wordStart = true;
            std::string readable;
            readable.reserve(name.size() + 8);
            for (char c : name)
            {
                if (c == '_')
                {
                    readable.push_back(' ');
                    wordStart = true;
                }
                else
                {
                    readable.push_back(wordStart
                        ? static_cast<char>(std::toupper(static_cast<unsigned char>(c)))
                        : static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
                    wordStart = false;
                }
            }
            name.swap(readable);
        }

        if (name.empty())
            name = "Trick";

        if ((stance & 2) && name.compare(0, 5, "Fakie") != 0)
            name = "Fakie " + name;
        else if ((stance & 1) && name.compare(0, 6, "Switch") != 0)
            name = "Switch " + name;

        return name;
    }

    void UpdateTrickFeed(const LiveHudData& live)
    {
        const SkScore& score = live.score;
        const ULONGLONG now = GetTickCount64();

        if (!HavePreviousDisplayScore || score.total + 0.5f < PreviousDisplayScore.total ||
            score.tricks < PreviousDisplayScore.tricks)
        {
            TrickFeed.clear();
            TrickFeedExpireAt = 0;
            PreviousDisplayScore = score;
            HavePreviousDisplayScore = true;
            return;
        }

        const bool converted = score.converts != PreviousDisplayScore.converts;
        const bool newTrick = score.tricks != PreviousDisplayScore.tricks;
        const std::string currentName = MakeTrickName(score.trick, score.stance);

        if (converted && !TrickFeed.empty())
            TrickFeed.back() = currentName;

        if (newTrick)
        {
            if (!(converted && !TrickFeed.empty() && TrickFeed.back() == currentName))
                TrickFeed.push_back(currentName);
            while (TrickFeed.size() > 8)
                TrickFeed.erase(TrickFeed.begin());
        }

        const bool running = score.sequence_active != 0 || score.line_time > 0.0f;
        if (running)
            TrickFeedExpireAt = 0;
        else if (PreviousDisplayScore.line_time > 0.0f && score.line_time <= 0.0f)
            TrickFeedExpireAt = now + 2500;

        if (live.feedback.state == 300 || score.bails != PreviousDisplayScore.bails)
        {
            TrickFeed.clear();
            TrickFeedExpireAt = now + 900;
        }

        if (!running && TrickFeedExpireAt != 0 && now > TrickFeedExpireAt)
        {
            TrickFeed.clear();
            TrickFeedExpireAt = 0;
        }

        PreviousDisplayScore = score;
    }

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

    // --------------------------------------------------------
    // Native GTA San Andreas font interface (GTA SA 1.0 US)
    //
    // These wrappers call the game's own CFont routines. No
    // third-party font renderer or copied mod implementation.
    // --------------------------------------------------------

    struct GameRGBA
    {
        unsigned char r;
        unsigned char g;
        unsigned char b;
        unsigned char a;
    };

    using FontSetScaleFn = void(__cdecl*)(float, float);
    using FontSetColorFn = void(__cdecl*)(GameRGBA);
    using FontSetStyleFn = void(__cdecl*)(short);
    using FontSetAlphaFadeFn = void(__cdecl*)(float);
    using FontSetDropColorFn = void(__cdecl*)(GameRGBA);
    using FontSetDropShadowFn = void(__cdecl*)(short);
    using FontSetEdgeFn = void(__cdecl*)(short);
    using FontSetProportionalFn = void(__cdecl*)(bool);
    using FontSetBackgroundFn = void(__cdecl*)(bool, bool);
    using FontSetJustifyFn = void(__cdecl*)(bool);
    using FontSetOrientationFn = void(__cdecl*)(unsigned char);
    using FontSetWrapXFn = void(__cdecl*)(float);
    using FontGetStringWidthFn = float(__cdecl*)(const char*, bool, bool);
    using FontPrintStringFn = void(__cdecl*)(float, float, const char*);
    using FontDrawFontsFn = void(__cdecl*)();

    constexpr DWORD ADDRESS_FONT_SET_SCALE = 0x719380;
    constexpr DWORD ADDRESS_FONT_SET_COLOR = 0x719430;
    constexpr DWORD ADDRESS_FONT_SET_STYLE = 0x719490;
    constexpr DWORD ADDRESS_FONT_SET_ALPHA_FADE = 0x719500;
    constexpr DWORD ADDRESS_FONT_SET_DROP_COLOR = 0x719510;
    constexpr DWORD ADDRESS_FONT_SET_DROP_SHADOW = 0x719570;
    constexpr DWORD ADDRESS_FONT_SET_EDGE = 0x719590;
    constexpr DWORD ADDRESS_FONT_SET_PROPORTIONAL = 0x7195B0;
    constexpr DWORD ADDRESS_FONT_SET_BACKGROUND = 0x7195C0;
    constexpr DWORD ADDRESS_FONT_SET_JUSTIFY = 0x719600;
    constexpr DWORD ADDRESS_FONT_SET_ORIENTATION = 0x719610;
    constexpr DWORD ADDRESS_FONT_SET_WRAP_X = 0x7194D0;
    constexpr DWORD ADDRESS_FONT_GET_STRING_WIDTH = 0x71A0E0;
    constexpr DWORD ADDRESS_FONT_PRINT_STRING = 0x71A700;
    constexpr DWORD ADDRESS_FONT_DRAW_FONTS = 0x71A210;

    constexpr short GTA_FONT_GOTHIC = 0;
    constexpr unsigned char GTA_FONT_ALIGN_LEFT = 1;

    // GTA's 2D font coordinate space is 640x448. The ring is drawn
    // in the D3D viewport, so positions are converted before printing.
    constexpr float GTA_FONT_SCREEN_WIDTH = 640.0f;
    constexpr float GTA_FONT_SCREEN_HEIGHT = 448.0f;

    template <typename Function>
    Function GetGameFunction(DWORD address)
    {
        return reinterpret_cast<Function>(address);
    }

    float MeasureGameText(const char* text, float scaleX, float scaleY)
    {
        if (!text || !*text)
            return 0.0f;

        const auto setStyle =
            GetGameFunction<FontSetStyleFn>(ADDRESS_FONT_SET_STYLE);
        const auto setScale =
            GetGameFunction<FontSetScaleFn>(ADDRESS_FONT_SET_SCALE);
        const auto setProportional =
            GetGameFunction<FontSetProportionalFn>(ADDRESS_FONT_SET_PROPORTIONAL);
        const auto getWidth =
            GetGameFunction<FontGetStringWidthFn>(ADDRESS_FONT_GET_STRING_WIDTH);

        setStyle(GTA_FONT_GOTHIC);
        setScale(scaleX, scaleY);
        setProportional(true);

        return getWidth(text, true, false);
    }

    void QueueGameText(
        const char* text,
        float x,
        float y,
        float scaleX,
        float scaleY,
        GameRGBA color)
    {
        if (!text || !*text)
            return;

        GetGameFunction<FontSetStyleFn>(
            ADDRESS_FONT_SET_STYLE)(GTA_FONT_GOTHIC);

        GetGameFunction<FontSetScaleFn>(
            ADDRESS_FONT_SET_SCALE)(scaleX, scaleY);

        GetGameFunction<FontSetColorFn>(
            ADDRESS_FONT_SET_COLOR)(color);

        GetGameFunction<FontSetAlphaFadeFn>(
            ADDRESS_FONT_SET_ALPHA_FADE)(255.0f);

        GetGameFunction<FontSetDropColorFn>(
            ADDRESS_FONT_SET_DROP_COLOR)(
                GameRGBA{ 0, 0, 0, 255 });

        GetGameFunction<FontSetDropShadowFn>(
            ADDRESS_FONT_SET_DROP_SHADOW)(1);

        GetGameFunction<FontSetEdgeFn>(
            ADDRESS_FONT_SET_EDGE)(1);

        GetGameFunction<FontSetProportionalFn>(
            ADDRESS_FONT_SET_PROPORTIONAL)(true);

        GetGameFunction<FontSetBackgroundFn>(
            ADDRESS_FONT_SET_BACKGROUND)(false, false);

        GetGameFunction<FontSetJustifyFn>(
            ADDRESS_FONT_SET_JUSTIFY)(false);

        GetGameFunction<FontSetOrientationFn>(
            ADDRESS_FONT_SET_ORIENTATION)(GTA_FONT_ALIGN_LEFT);

        GetGameFunction<FontSetWrapXFn>(
            ADDRESS_FONT_SET_WRAP_X)(GTA_FONT_SCREEN_WIDTH);

        GetGameFunction<FontPrintStringFn>(
            ADDRESS_FONT_PRINT_STRING)(x, y, text);
    }

    void DrawQueuedGameText()
    {
        // Flush the GTA CFont queue after the ring has been drawn.
        GetGameFunction<FontDrawFontsFn>(
            ADDRESS_FONT_DRAW_FONTS)();

        // Leave predictable font state for the game's next frame.
        GetGameFunction<FontSetEdgeFn>(
            ADDRESS_FONT_SET_EDGE)(0);

        GetGameFunction<FontSetDropShadowFn>(
            ADDRESS_FONT_SET_DROP_SHADOW)(0);

        GetGameFunction<FontSetBackgroundFn>(
            ADDRESS_FONT_SET_BACKGROUND)(false, false);

        GetGameFunction<FontSetJustifyFn>(
            ADDRESS_FONT_SET_JUSTIFY)(false);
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
    // Draw live score timer ring
    // --------------------------------------------------------

    void DrawLiveRing(
        IDirect3DDevice9* device,
        const D3DVIEWPORT9& viewport,
        float progress)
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
            progress,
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
            progress
        );
    }

    // --------------------------------------------------------
    // Draw live SanAnSkateas HUD
    // --------------------------------------------------------

    void DrawLiveHUD(IDirect3DDevice9* device)
    {
        if (!device)
            return;

        LiveHudData live{};
        if (!GetLiveHudData(live))
            return;

        UpdateTrickFeed(live);

        D3DVIEWPORT9 viewport{};
        if (FAILED(device->GetViewport(&viewport)) || viewport.Width == 0 || viewport.Height == 0)
            return;

        IDirect3DStateBlock9* stateBlock = nullptr;
        if (FAILED(device->CreateStateBlock(D3DSBT_ALL, &stateBlock)) || !stateBlock)
            return;

        stateBlock->Capture();

        device->SetTexture(0, nullptr);
        device->SetPixelShader(nullptr);
        device->SetVertexShader(nullptr);
        device->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
        device->SetRenderState(D3DRS_LIGHTING, FALSE);
        device->SetRenderState(D3DRS_ZENABLE, FALSE);
        device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);

        const SkScore& score = live.score;
        const float ringProgress = std::clamp(score.line_time, 0.0f, 1.0f);
        DrawLiveRing(device, viewport, ringProgress);

        const float ringX = static_cast<float>(viewport.X + viewport.Width)
            - RING_MARGIN_RIGHT - RING_SIZE;
        const float ringY = static_cast<float>(viewport.Y + viewport.Height)
            - RING_MARGIN_BOTTOM - RING_SIZE;
        const float ringCenterX = ringX + RING_SIZE * 0.5f;
        const float ringCenterY = ringY + RING_SIZE * 0.5f;

        const float pixelToFontX = GTA_FONT_SCREEN_WIDTH / static_cast<float>(viewport.Width);
        const float pixelToFontY = GTA_FONT_SCREEN_HEIGHT / static_cast<float>(viewport.Height);
        const float ringLeftFont = ringX * pixelToFontX;
        const float ringTopFont = ringY * pixelToFontY;
        const float ringCenterXFont = ringCenterX * pixelToFontX;
        const float ringCenterYFont = ringCenterY * pixelToFontY;

        const GameRGBA white = { 255, 255, 255, 255 };
        const GameRGBA green = { 53, 173, 77, 255 };

        constexpr float SCORE_VALUE_SCALE_X = 0.42f;
        constexpr float SCORE_VALUE_SCALE_Y = 0.84f;
        constexpr float SCORE_LABEL_SCALE_X = 0.36f;
        constexpr float SCORE_LABEL_SCALE_Y = 0.72f;
        constexpr float MULTIPLIER_SCALE_X = 0.40f;
        constexpr float MULTIPLIER_SCALE_Y = 0.80f;
        constexpr float COMBO_POINTS_SCALE_X = 0.43f;
        constexpr float COMBO_POINTS_SCALE_Y = 0.86f;
        constexpr float TRICK_SCALE_X = 0.31f;
        constexpr float TRICK_SCALE_Y = 0.62f;
        constexpr float TOP_LINE_GAP = 2.0f;
        constexpr float TOP_STACK_GAP = 3.0f;
        constexpr float TRICK_LIST_GAP = 8.0f;
        constexpr float TRICK_LINE_GAP = 2.0f;

        const std::string totalScoreText = FormatPoints(score.total);
        const float totalScoreWidth = MeasureGameText(
            totalScoreText.c_str(), SCORE_VALUE_SCALE_X, SCORE_VALUE_SCALE_Y);
        const float totalScoreY = ringTopFont - (SCORE_VALUE_SCALE_Y * 12.0f)
            - TOP_LINE_GAP - (SCORE_LABEL_SCALE_Y * 12.0f) - TOP_STACK_GAP;
        QueueGameText(totalScoreText.c_str(), ringCenterXFont - totalScoreWidth * 0.5f,
            totalScoreY, SCORE_VALUE_SCALE_X, SCORE_VALUE_SCALE_Y, white);

        constexpr char SCORE_LABEL_TEXT[] = "SCORE";
        const float scoreLabelWidth = MeasureGameText(
            SCORE_LABEL_TEXT, SCORE_LABEL_SCALE_X, SCORE_LABEL_SCALE_Y);
        const float scoreLabelY = ringTopFont - (SCORE_LABEL_SCALE_Y * 12.0f) - TOP_STACK_GAP;
        QueueGameText(SCORE_LABEL_TEXT, ringCenterXFont - scoreLabelWidth * 0.5f,
            scoreLabelY, SCORE_LABEL_SCALE_X, SCORE_LABEL_SCALE_Y, white);

        char multiplierText[24]{};
        sprintf_s(multiplierText, "x%.1f", std::max(1.0f, score.multiplier));
        const float multiplierWidth = MeasureGameText(
            multiplierText, MULTIPLIER_SCALE_X, MULTIPLIER_SCALE_Y);
        QueueGameText(multiplierText, ringCenterXFont - multiplierWidth * 0.5f,
            ringCenterYFont - (MULTIPLIER_SCALE_Y * 6.0f),
            MULTIPLIER_SCALE_X, MULTIPLIER_SCALE_Y, green);

        // Landed line points plus the currently running sequence.
        const float comboValue = std::max(0.0f, score.line +
            (score.sequence_active ? score.sequence : 0.0f));
        const std::string comboPointsText = FormatPoints(comboValue);
        const float comboPointsWidth = MeasureGameText(
            comboPointsText.c_str(), COMBO_POINTS_SCALE_X, COMBO_POINTS_SCALE_Y);
        QueueGameText(comboPointsText.c_str(), ringCenterXFont - comboPointsWidth * 0.5f,
            (ringY + RING_SIZE + 5.0f) * pixelToFontY,
            COMBO_POINTS_SCALE_X, COMBO_POINTS_SCALE_Y, white);

        const size_t visibleTricks = std::min<size_t>(3, TrickFeed.size());
        if (visibleTricks > 0)
        {
            const float lineHeight = (TRICK_SCALE_Y * 12.0f) + TRICK_LINE_GAP;
            const float listHeight = visibleTricks * lineHeight - TRICK_LINE_GAP;
            const float trickRightFont = ringLeftFont - TRICK_LIST_GAP;
            const float trickStartY = ringCenterYFont - listHeight * 0.5f;
            const size_t first = TrickFeed.size() - visibleTricks;

            for (size_t i = 0; i < visibleTricks; ++i)
            {
                const std::string& trick = TrickFeed[first + i];
                const float trickWidth = MeasureGameText(
                    trick.c_str(), TRICK_SCALE_X, TRICK_SCALE_Y);
                QueueGameText(trick.c_str(), trickRightFont - trickWidth,
                    trickStartY + static_cast<float>(i) * lineHeight,
                    TRICK_SCALE_X, TRICK_SCALE_Y, white);
            }
        }

        DrawQueuedGameText();
        stateBlock->Apply();
        stateBlock->Release();
    }

    // --------------------------------------------------------
    // Direct3D 9 EndScene hook
    // --------------------------------------------------------

    HRESULT WINAPI HookEndScene(IDirect3DDevice9* device)
    {
        DrawLiveHUD(device);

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

        LoadTrickNames();

        if (!InstallSkateApiHooks())
        {
            OutputDebugStringW(
                L"[SanAnSkateasTrickHUD] Continuing without live SanAnSkateas API hooks.\n"
            );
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
