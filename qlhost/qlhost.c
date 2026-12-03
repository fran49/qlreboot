/* qlhost.dll - injected into the HOST copy of the game only (never the EAC client).
 *
 * Delayed match start for the local lobby. patch_host.py makes the lobby call
 * StartQuickMatch the moment the 2nd player joins, but at that point the joining
 * client hasn't finished entering the lobby, so it sometimes crashes or stalls
 * right after the seamless travel. This DLL instead:
 *   1. redirects that call (in AServerLobbyGameMode::ControllerEnteredLobby) to
 *      OnEnoughPlayers(), which only remembers the game mode and the time;
 *   2. reuses 21 bytes of dead code in the game mode's Tick (a server-build-only
 *      auto-close check compiled to a no-op in client builds) to call OnTick(),
 *      which calls StartQuickMatch on the game thread START_DELAY_MS later.
 * The exe has no code caves, so the new code lives here and is reached through
 * small jump stubs allocated within +-2GB of the module.
 *
 * Custom match: the joining client tells the lobby what it came for via
 * ALobbyPlayerController::ServerSendMatchInfo(IsCustomMatch, ...). The game's own
 * implementation then shows a custom client the match settings screen, and the client
 * answers with ServerStartCustomMatch(descriptor). Both implementations are hooked
 * through the controller's vtable: a casual client gets the quick match START_DELAY_MS
 * after its match info arrives, a custom client gets no quick match at all.
 */
#define COBJMACROS
#include <initguid.h>
#include <windows.h>
#include <tlhelp32.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <stdio.h>
#include <share.h>
#include <string.h>
#include <wctype.h>

/* Core Audio GUIDs (only declared by the C headers) */
DEFINE_GUID(QL_CLSID_MMDeviceEnumerator, 0xBCDE0395, 0xE52F, 0x467C, 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E);
DEFINE_GUID(QL_IID_IMMDeviceEnumerator, 0xA95664D2, 0x9614, 0x4F35, 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6);
DEFINE_GUID(QL_IID_IAudioSessionManager2, 0x77AA99A0, 0x1BD6, 0x484F, 0x8B, 0xC7, 0x2C, 0x65, 0x4C, 0x9A, 0x9B, 0x6F);
DEFINE_GUID(QL_IID_IAudioSessionControl2, 0xBFB7FF88, 0x7239, 0x4FC9, 0x8F, 0xA2, 0x07, 0xC9, 0x50, 0xBE, 0x9C, 0x6D);
DEFINE_GUID(QL_IID_ISimpleAudioVolume, 0x87CE5498, 0x68D6, 0x44E5, 0x92, 0x15, 0x6D, 0xA4, 0x7E, 0xF8, 0x83, 0xD8);

#define START_DELAY_MS 3000

#define VA(x) ((ULONG_PTR)(x) - 0x140000000ULL)
static const ULONG_PTR RVA_ENOUGH_CALL = VA(0x14075C98F); /* call <cancel autoclose | StartQuickMatch> */
static const ULONG_PTR RVA_TICK_SITE   = VA(0x14071180A); /* 21 bytes of dead code in GameMode tick */
static const ULONG_PTR RVA_START_QUICK = VA(0x14078C9D0); /* AServerLobbyGameMode::StartQuickMatch(this, bool bRandom) */
static const ULONG_PTR RVA_CANCEL_AC   = VA(0x14070EB70); /* cancel auto-close timer (original callee) */

/* ALobbyPlayerController vtable slots (vtable 0x142D24870) */
static const ULONG_PTR RVA_VT_SEND_INFO   = VA(0x142D25620); /* +0xDB0 ServerSendMatchInfo_Implementation */
static const ULONG_PTR RVA_SEND_INFO      = VA(0x140784D10);
static const ULONG_PTR RVA_VT_START_CUSTOM = VA(0x142D25610); /* +0xDA0 ServerStartCustomMatch_Implementation */
static const ULONG_PTR RVA_START_CUSTOM   = VA(0x140785780);
/* match setup (match.ini + chosen queue): helpers used by StartQuickMatch itself */
static const ULONG_PTR RVA_FREE        = VA(0x14094E660); /* FMemory::Free */
static const ULONG_PTR RVA_ENV         = VA(0x1409C1D10);
static const ULONG_PTR RVA_ENV_IS      = VA(0x1409F1DC0); /* (env, L"production") -> bool */
static const ULONG_PTR RVA_GLOBALS     = VA(0x1407B2720); /* (globals CDO) -> UTWGlobals data */
static const ULONG_PTR RVA_LEVELS      = VA(0x1407B0FD0); /* (globals, TArray<UTWLevelEntry*>*, matchType, bDev) */
static const ULONG_PTR RVA_FNAME_STR   = VA(0x140A3C030); /* FName::ToString(const FName*, FString* out) */
static const ULONG_PTR RVA_MALLOC      = VA(0x14095E560); /* FMemory::Malloc(size, alignment) */
static const ULONG_PTR RVA_PS_ONREP_CUSTOMIZATION = VA(0x140778490); /* AFluxPlayerState::OnRep_Customization */
/* Customization validation (sub_140793FC0, r13 = requesting PlayerState, r9 = entry) applies
 * the entry to every PlayerState with the same UniqueNetId (sub_140773380). The host and the
 * user share one Steam account, so each got the other's pick. Apply it to the requester only. */
static const ULONG_PTR RVA_VALIDATED_CALL = VA(0x14079458C);
/* AFluxPlayerState::ServerValidateCustomization_Implementation only validates on a dedicated
 * server (`GetNetMode() == 1; jnz skip`); on our listen server every player kept the host's
 * default character. nop the jnz. */
static const ULONG_PTR RVA_VALIDATE_DEDICATED_ONLY = VA(0x140785998);
static const ULONG_PTR RVA_APPLY_ALL_SAME_ID = VA(0x140773380);
static const ULONG_PTR RVA_PS_SET_CUSTOMIZATION = VA(0x140787120); /* (ps, entry, bOnRep) copy, ++count, OnRep */
typedef void (__fastcall *PSSetCustomization_t)(void *ps, void *entry, char bOnRep);
/* sub_140768DA0(ps, out): on the server it builds a player's customization from the HOST's
 * local preferences (GameInstance+1136): every player got the host's character. Hooked. */
static const ULONG_PTR RVA_PREFS_CUSTOMIZATION = VA(0x140768DA0);
typedef void *(__fastcall *PrefsCustomization_t)(BYTE *ps, BYTE *out, void *a3, void *a4);
static PrefsCustomization_t g_origPrefsCustomization;   /* trampoline */
#define GI_EXPO_MODE      0x3C0
#define GI_EXPO_LOOP      0x3CC
#define GI_EXPO_DBL_LOOP  0x3D0
#define GI_EXPO_LEVEL_IDX 0x3DC
#define GI_EXPO_SCORE     0x3E0
#define GI_EXPO_DOUBLES   0x3F8
#define GI_EXPO_DBL_LEVEL 0x410 /* FString */
#define GI_GLOBALS_CLASS  0x428
#define LE_NAME     0x28 /* UTWLevelEntry::LevelIdentifierName (FString) */
#define LE_SETTINGS 0xD0 /* UTWLevelEntry::DefaultSettings (FMatchSettings) */
#define MS_PER_TEAM 0x20
#define MS_CLONES   0x24
#define MS_GOAL     0x28
#define MS_LOOP     0x2C
#define MS_USE_AI   0x32
/* ATimeWatchGameMode::SpawnAICharacters: AI count = bUseAICharacters ? bIsSinglePlayer : 0.
 * `cmp [rax+31h],r12b; setnz r12b` -> `mov r12d, N; nop; nop` so it spawns N AI players. */
static const ULONG_PTR RVA_AI_COUNT = VA(0x14088113D);
static const ULONG_PTR RVA_AI_USE_JZ = VA(0x14088113B);   /* jz past the count if !bUseAICharacters -> nop */
static const ULONG_PTR RVA_SPAWN_AI  = VA(0x140881110);   /* ATimeWatchGameMode::SpawnAICharacters(this) */
typedef void (__fastcall *SpawnAI_t)(void *gm);
#define AI_SPAWN_DELAY_MS 500
static const BYTE AI_COUNT_ORIG[8] = { 0x44, 0x38, 0x60, 0x31, 0x41, 0x0F, 0x95, 0xC4 };
static BYTE g_aiUseJzOriginal[2];
static int g_aiUseJzSaved;
static int g_humans2v2 = 2;  /* two humans plus two AI by default; full LAN 2v2 sets this to 4 */
/* "all players ready" check before AI players are spawned (sub_1407A2C20). The immediate is
 * changed per match to the number of human players participating in the 2v2. */
static const ULONG_PTR RVA_READY_CMP = VA(0x1407A2E74);
/* SpawnAICharacters: `call SetAIIds(ai, ids)`; ids = {PlayerID, Team, TeamPlayer} */
static const ULONG_PTR RVA_AI_IDS_CALL = VA(0x14088141B);
static const ULONG_PTR RVA_AI_IDS      = VA(0x140788310);
typedef void (__fastcall *SetAIIds_t)(void *ai, int *ids);
#define CTRL_PLAYER_STATE 0x220        /* AController::PlayerState */
#define PS_CHAR_ENTRY     0x3A0        /* AFluxPlayerState::CustomizationProperties.CharacterEntry */
#define CE_INTRO_POSE     0x20         /* FCharacterSelectionEntry::IntroPosesIndex */
/* ATimeWatchGameState: flux state (EFluxCapacitorStates, 0 WAITING_DATA, 1 CHAR_SELECTION,
 * 2 PRE_MATCH, ...) and the number of players that confirmed the current state; the tick
 * moves on when it reaches 2 * PlayerCountPerTeam. */
#define GS_FLUX_STATE 1660
#define GS_CONFIRMED  1104
#define GM_READY_CONTROLLERS 1124  /* ATimeWatchGameMode ready-controller count */
#define GS_PER_TEAM   (1248 + 40)
#define FIX_PER_TEAM  1   /* GameState MatchDescriptor.MatchSettings.PlayerCountPerTeam */
static void *g_aiMatchGm;        /* arena game mode with AI players */
static int g_aiLastState = -1;
static ULONGLONG g_aiStateSince;
static int g_aiConfirmed;
static int g_aiEntryCount;
/* Wait before confirming WAITING_DATA for the AI players: QLBot first has to dress them
 * and hide them from the intro screens, and that has to reach the client. */
#define AI_CONFIRM_DELAY_MS 3000
/* diagnostics for CHAR_SELECTION */
static const ULONG_PTR RVA_FIRST_LOCAL_PC = VA(0x141F91C90);  /* (world) -> first local player controller */
static const ULONG_PTR RVA_PC_CHARS_READY = VA(0x140754EC0);  /* (pc) -> all characters ready for the intro */
typedef void *(__fastcall *FirstLocalPC_t)(void *world);
typedef char (__fastcall *CharsReady_t)(void *pc);
static ULONGLONG g_aiDiagAt;
static void *g_aiCtrl[4];
static int g_aiCtrlN;
#define PC_PLAYER_COUNT 0x568  /* ALobbyPlayerController::PlayerCount */
/* a casual client never sends match info; only a custom one does (right after joining) */
#define NO_INFO_FALLBACK_MS START_DELAY_MS

typedef void (__fastcall *StartQuickMatch_t)(void *gm, char bRandom);
typedef void (__fastcall *SendMatchInfo_t)(void *pc, char isCustom, int expoTeam, char isSpectator);
typedef void (__fastcall *StartCustomMatch_t)(void *pc, BYTE *descriptor);
typedef void (__fastcall *CancelAutoClose_t)(void *gm);

typedef struct { void *data; int num, max; } TArrayRaw;   /* TArray / FString layout */
typedef void *(__fastcall *GetWorld_t)(void *obj);
typedef void *(__fastcall *Env_t)(void);
typedef char (__fastcall *EnvIs_t)(void *env, const wchar_t *name);
typedef void *(__fastcall *Globals_t)(void *cdo);
typedef void (__fastcall *Levels_t)(void *globals, TArrayRaw *out, char matchType, char bDev);
typedef void *(__fastcall *GetCDO_t)(void *cls);
typedef void (__fastcall *Free_t)(void *p);
typedef void *(__fastcall *Malloc_t)(size_t size, unsigned alignment);
typedef void (__fastcall *PSOnRep_t)(void *ps);
typedef void *(__fastcall *FNameToString_t)(const void *name, TArrayRaw *out);

static BYTE *g_base;
/* own RNG: the CRT's rand() state is per thread, and srand() ran on the loader thread,
 * so the game thread always got the same "random" maps/characters after a host start */
static unsigned g_rng = 0x12345678u;
static unsigned QlRand(void)
{
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5;   /* xorshift32 */
    return g_rng >> 1;
}
static void WriteCode(BYTE *dst, const BYTE *src, size_t n);
static void SetBotCharacter(BYTE *ps, const wchar_t *name, const char *who);
static const wchar_t *RandomBotChar(void);
static void PickBotCharacters(void);
static wchar_t g_projectDir[MAX_PATH];
static int g_interactiveHost;
static void *volatile g_pendingGm;
static int g_pendingRequiredPlayers = 2;
static int g_pendingLastPlayerCount = -1;
static ULONGLONG g_pendingFullSince;
static void *g_aiFromLobby;      /* 2v2: lobby game mode the match was started from */
static BYTE *g_restoreMs; static BYTE g_restoreBytes[0x20];   /* level DefaultSettings to restore */
static void *g_restoreFromLobby, *g_restoreGm; static ULONGLONG g_restoreSince;
static void *g_dressFromLobby, *g_dressGm;   /* 1v1: dress the host bot once the arena ticks */
static ULONGLONG g_dressSince;
static void *g_aiGm;             /* arena game mode waiting for its AI players */
static ULONGLONG g_aiSince;
static ULONGLONG g_pendingSince;
static volatile LONG g_matchInfo;      /* 0 none yet, 1 casual, 2 custom */
static ULONGLONG g_matchInfoAt;
static SendMatchInfo_t g_origSendInfo;
static StartCustomMatch_t g_origStartCustom;

static void qlog(const char *fmt, ...)
{
    char path[MAX_PATH];
    DWORD n = GetEnvironmentVariableA("LOCALAPPDATA", path, sizeof path);
    if (!n || n > sizeof path - 32) return;
    strcat_s(path, sizeof path, "\\TimeWatchHost\\qlhost.log");
    FILE *f = _fsopen(path, "a", _SH_DENYNO);   /* shared: never lose lines to a locked file */
    if (!f) return;
    SYSTEMTIME t; GetLocalTime(&t);
    fprintf(f, "%02d:%02d:%02d.%03d [%lu] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, GetCurrentProcessId());
    va_list ap; va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap);
    fputc('\n', f);
    fclose(f);
}

/* Host LAN mode can request a four-human 2v2 in match.ini. Keep ordinary/local 2v2
 * behavior (two humans plus two AI) unless that explicit flag and Party2v2 queue are set. */
static int WaitForFull2v2(void)
{
    wchar_t ini[MAX_PATH], qpath[MAX_PATH], queue[64] = L"";
    swprintf_s(ini, MAX_PATH, L"%lsmatch.ini", g_projectDir);
    swprintf_s(qpath, MAX_PATH, L"%lsql_queue.txt", g_projectDir);
    if (!GetPrivateProfileIntW(L"match", L"wait_for_full_2v2", 0, ini)) return 0;
    FILE *f;
    if (_wfopen_s(&f, qpath, L"r") || !f) return 0;
    if (!fgetws(queue, 64, f)) queue[0] = 0;
    fclose(f);
    _wcslwr_s(queue, 64);
    return wcsstr(queue, L"2v2") != NULL || wcsstr(queue, L"double") != NULL;
}

/* rcx = AServerLobbyGameMode*, called from ControllerEnteredLobby once 2 players are in. */
static void __fastcall OnEnoughPlayers(void *gm)
{
    ((CancelAutoClose_t)(g_base + RVA_CANCEL_AC))(gm);
    if (!g_pendingGm) {
        g_pendingSince = GetTickCount64();
        g_pendingGm = gm;
        g_pendingRequiredPlayers = WaitForFull2v2() ? 4 : 2;
        g_pendingLastPlayerCount = -1;
        g_pendingFullSince = 0;
        qlog("lobby start queued (gm=%p), waiting for %d human players", gm, g_pendingRequiredPlayers);
    }
}

static const wchar_t *LevelName(BYTE *entry)
{
    TArrayRaw *n = (TArrayRaw *)(entry + LE_NAME);
    return n->num ? (const wchar_t *)n->data : L"";
}

/* The level's class name without "_C" (e.g. Level_MuseumArenaDay): what the 2v2 expo
 * lookup (GetLevelEntryByClassName) compares against. */
static void ObjName(BYTE *obj, wchar_t *out, int cap)
{
    TArrayRaw str = { 0 };
    out[0] = 0;
    ((FNameToString_t)(g_base + RVA_FNAME_STR))(obj + 0x18, &str);   /* UObject::NamePrivate */
    if (str.num) wcsncpy_s(out, cap, (const wchar_t *)str.data, _TRUNCATE);
    if (str.data) ((Free_t)(g_base + RVA_FREE))(str.data);
}

/* true if the object's class is `name` or derives from it (UStruct::SuperStruct @0x40) */
static int IsA(BYTE *obj, const wchar_t *name)
{
    BYTE *c = *(BYTE **)(obj + 0x10);
    for (int d = 0; c && d < 32; d++, c = *(BYTE **)(c + 0x40)) {
        wchar_t n[96];
        ObjName(c, n, 96);
        if (!wcscmp(n, name)) return 1;
    }
    return 0;
}

static void ClassName(BYTE *entry, wchar_t *out, int cap)
{
    ObjName(*(BYTE **)(entry + 0x10), out, cap);    /* UObject::ClassPrivate */
    size_t n = wcslen(out);
    if (n > 2 && !wcscmp(out + n - 2, L"_C")) out[n - 2] = 0;
}

static BYTE *GameInstanceOf(void *gm)
{
    BYTE *world = ((GetWorld_t)(*(void ***)gm)[336 / 8])(gm);
    return world ? *(BYTE **)(world + 368) : NULL;
}

/* Playable levels for a match type (1 = 1v1, 2 = 2v2), built the way StartQuickMatch does. */
static int GetLevels(BYTE *gi, char matchType, TArrayRaw *out)
{
    memset(out, 0, sizeof *out);
    BYTE *cls = *(BYTE **)(gi + GI_GLOBALS_CLASS);
    if (!cls) return 0;
    if (!*(void **)(cls + 0xF8)) ((GetCDO_t)(*(void ***)cls)[872 / 8])(cls);
    void *globals = ((Globals_t)(g_base + RVA_GLOBALS))(*(void **)(cls + 0xF8));
    char bDev = ((EnvIs_t)(g_base + RVA_ENV_IS))(((Env_t)(g_base + RVA_ENV))(), L"production") == 0;
    ((Levels_t)(g_base + RVA_LEVELS))(globals, out, matchType, bDev);
    return out->num;
}

static void FreeArray(TArrayRaw *a)
{
    if (a->data) ((Free_t)(g_base + RVA_FREE))(a->data);
    a->data = NULL;
}

/* diagnostics: keys of UTWGlobals::CharacterPassiveAbilitiesData (TMap<FString, ...> @0x1C8;
 * elements of 40 bytes: FString key, 16-byte value, hash links; allocation bits inline) */
static void LogPassiveKeys(BYTE *gi)
{
    BYTE *cls = *(BYTE **)(gi + GI_GLOBALS_CLASS);
    if (!cls || !*(void **)(cls + 0xF8)) return;
    BYTE *globals = ((Globals_t)(g_base + RVA_GLOBALS))(*(void **)(cls + 0xF8));
    BYTE *map = globals + 0x1C8;
    BYTE *data = *(BYTE **)map;
    int num = *(int *)(map + 8);
    DWORD *bits = (DWORD *)(map + 0x10);
    char line[2048]; int len = 0; line[0] = 0;
    for (int i = 0; i < num && i < 128 && len < (int)sizeof line - 120; i++) {
        if (!(bits[i / 32] & (1u << (i % 32)))) continue;
        TArrayRaw *k = (TArrayRaw *)(data + 40 * i);
        len += sprintf_s(line + len, sizeof line - len, "%s%ls", len ? ", " : "", k->num ? (wchar_t *)k->data : L"");
    }
    qlog("passive abilities keys (%d): %s", num, line);
}

static void LogLevels(BYTE *gi)
{
    LogPassiveKeys(gi);
    for (char t = 1; t <= 2; t++) {
        TArrayRaw l;
        int n = GetLevels(gi, t, &l);
        char line[2048]; int len = 0;
        line[0] = 0;
        for (int i = 0; i < n && len < (int)sizeof line - 120; i++) {
            wchar_t cn[96];
            ClassName(((BYTE **)l.data)[i], cn, 96);
            len += sprintf_s(line + len, sizeof line - len, "%s%ls (%ls)", i ? ", " : "",
                             LevelName(((BYTE **)l.data)[i]), cn);
        }
        qlog("maps for %s: %s", t == 1 ? "1v1" : "2v2", n ? line : "(none)");
        FreeArray(&l);
    }
}

/* lower-case letters and digits only: "Quantum Arena" == "quantumarena" == "Quantum_Arena" */
static void Norm(const wchar_t *in, wchar_t *out, int cap)
{
    int n = 0;
    for (; *in && n < cap - 1; in++)
        if (iswalnum(*in)) out[n++] = towlower(*in);
    out[n] = 0;
}

static int PickLevel(TArrayRaw *l, const wchar_t *want)
{
    if (!l->num) return -1;
    if (!*want || !_wcsicmp(want, L"random")) {   /* random, but not the previous map again */
        static wchar_t last[128];
        int k = QlRand() % l->num;
        for (int tries = 0; tries < 8 && l->num > 1 && !wcscmp(LevelName(((BYTE **)l->data)[k]), last); tries++)
            k = QlRand() % l->num;
        wcsncpy_s(last, 128, LevelName(((BYTE **)l->data)[k]), _TRUNCATE);
        return k;
    }
    wchar_t a[128], c[128], b[128], cn[96];
    Norm(want, b, 128);
    for (int pass = 0; pass < 2; pass++)        /* exact name first, then the first containing it */
        for (int i = 0; i < l->num; i++) {
            BYTE *e = ((BYTE **)l->data)[i];
            Norm(LevelName(e), a, 128);
            ClassName(e, cn, 96);
            Norm(cn, c, 128);
            if (pass == 0 ? (!wcscmp(a, b) || !wcscmp(c, b)) : (wcsstr(a, b) || wcsstr(c, b))) return i;
        }
    qlog("map \"%ls\" not found for this mode -> random", want);
    return QlRand() % l->num;
}

/* StartQuickMatch with the settings from match.ini and the queue the client chose.
 * For expo builds StartQuickMatch already takes a fixed level / doubles from
 * GameInstance fields, and the match settings from the level's DefaultSettings; set
 * those just for the duration of the call and restore them afterwards. */
static void StartConfiguredMatch(void *gm)
{
    StartQuickMatch_t startQuick = (StartQuickMatch_t)(g_base + RVA_START_QUICK);
    BYTE *gi = GameInstanceOf(gm);
    if (!gi) { qlog("no game instance -> random quick match"); startQuick(gm, 1); return; }

    wchar_t ini[MAX_PATH], qpath[MAX_PATH], map[64], queue[64] = L"", ql[64];
    swprintf_s(ini, MAX_PATH, L"%lsmatch.ini", g_projectDir);
    swprintf_s(qpath, MAX_PATH, L"%lsql_queue.txt", g_projectDir);
    GetPrivateProfileStringW(L"match", L"map", L"random", map, 64, ini);
    int points = GetPrivateProfileIntW(L"match", L"points", 0, ini);
    int loop = GetPrivateProfileIntW(L"match", L"loop", 0, ini);
    int clones = GetPrivateProfileIntW(L"match", L"clones", 0, ini);
    FILE *qf;
    if (!_wfopen_s(&qf, qpath, L"r") && qf) { if (!fgetws(queue, 64, qf)) queue[0] = 0; fclose(qf); }
    wcsncpy_s(ql, 64, queue, _TRUNCATE); _wcslwr_s(ql, 64);
    int doubles = wcsstr(ql, L"2v2") != NULL || wcsstr(ql, L"double") != NULL;

    TArrayRaw levels;
    GetLevels(gi, doubles ? 2 : 1, &levels);
    int idx = PickLevel(&levels, map);
    if (idx < 0) {
        qlog("no levels for %s -> random quick match", doubles ? "2v2" : "1v1");
        FreeArray(&levels);
        startQuick(gm, 1);
        return;
    }
    BYTE *entry = ((BYTE **)levels.data)[idx];
    BYTE *ms = entry + LE_SETTINGS;
    qlog("match: queue=\"%ls\" mode=%s map=%ls points=%d loop=%d clones=%d (map defaults: %d/%.0f/%d)",
         queue, doubles ? "2v2" : "1v1", LevelName(entry), points, loop, clones,
         *(int *)(ms + MS_GOAL), *(float *)(ms + MS_LOOP), *(int *)(ms + MS_CLONES));

    BYTE saveGi[0x60], saveMs[0x20];
    memcpy(saveGi, gi + GI_EXPO_MODE, sizeof saveGi);   /* 0x3C0..0x41F */
    memcpy(saveMs, ms + MS_PER_TEAM, sizeof saveMs);    /* 0x20..0x3F */
    int fullTwoVTwo = doubles && GetPrivateProfileIntW(L"match", L"wait_for_full_2v2", 0, ini);
    g_humans2v2 = fullTwoVTwo ? 4 : 2;
    /* Keep 1v1 and bot-assisted doubles' known-safe travel layout. In full LAN doubles,
     * all four human controllers are present, so initialize both team slots per side. */
    int perTeamForTravel = fullTwoVTwo ? 2 : 1;
    if (*(int *)(ms + MS_PER_TEAM) != perTeamForTravel) {
        qlog("level PlayerCountPerTeam %d -> %d for the travel", *(int *)(ms + MS_PER_TEAM), perTeamForTravel);
        *(int *)(ms + MS_PER_TEAM) = perTeamForTravel;
    }
    { BYTE readyCmp[3] = { 0x83, 0xFE, (BYTE)g_humans2v2 }; WriteCode(g_base + RVA_READY_CMP, readyCmp, sizeof readyCmp); }
    if (points > 0) *(int *)(ms + MS_GOAL) = points;
    if (loop > 0) *(float *)(ms + MS_LOOP) = (float)loop;
    if (clones > 0) *(int *)(ms + MS_CLONES) = clones;
    if (doubles) {
        BYTE *site = g_base + RVA_AI_COUNT;
        if (!memcmp(site, AI_COUNT_ORIG, 8) || (site[0] == 0x41 && site[1] == 0xBC)) {
            if (g_humans2v2 < 4) {
                BYTE code[8] = { 0x41, 0xBC, (BYTE)(4 - g_humans2v2), 0, 0, 0, 0x90, 0x90 };
                WriteCode(site, code, 8);
                if (!g_aiUseJzSaved) { memcpy(g_aiUseJzOriginal, g_base + RVA_AI_USE_JZ, 2); g_aiUseJzSaved = 1; }
                static const BYTE nop2[2] = { 0x90, 0x90 };
                WriteCode(g_base + RVA_AI_USE_JZ, nop2, 2);
                /* Spawn remaining AI 0.5 s later so ids stay within the game's expected slots. */
                g_aiFromLobby = gm; g_aiCtrlN = 0; g_aiGm = NULL; g_aiSince = GetTickCount64();
                qlog("2v2: %d AI players will join after the travel", 4 - g_humans2v2);
            } else {
                /* Four human players fill both teams; restore native AI logic and do not add bots. */
                if (g_aiUseJzSaved) WriteCode(g_base + RVA_AI_USE_JZ, g_aiUseJzOriginal, 2);
                WriteCode(site, AI_COUNT_ORIG, sizeof AI_COUNT_ORIG);
                g_aiFromLobby = NULL; g_aiCtrlN = 0; g_aiGm = NULL;
                qlog("2v2: waiting for four human players; AI fill disabled");
            }
        } else {
            qlog("AI count site: unexpected bytes - no AI players");
        }
    }
    PickBotCharacters();
    gi[GI_EXPO_MODE] = 1;
    gi[GI_EXPO_DOUBLES] = (BYTE)doubles;
    *(int *)(gi + GI_EXPO_LOOP) = 0;      /* 0 = keep the level's (possibly overridden) loop */
    *(int *)(gi + GI_EXPO_DBL_LOOP) = 0;
    *(int *)(gi + GI_EXPO_SCORE) = 0;
    *(int *)(gi + GI_EXPO_LEVEL_IDX) = idx;                                    /* 1v1: by index */
    static wchar_t dblName[96];                                                /* 2v2: by class name */
    ClassName(entry, dblName, 96);
    TArrayRaw dbl = { dblName, (int)wcslen(dblName) + 1, (int)wcslen(dblName) + 1 };
    *(TArrayRaw *)(gi + GI_EXPO_DBL_LEVEL) = dbl;   /* restored with saveGi below; never freed by the game */

    startQuick(gm, 0);

    memcpy(gi + GI_EXPO_MODE, saveGi, sizeof saveGi);
    /* The arena reads the level's DefaultSettings when it initializes (after the travel),
     * so keep the overrides until it has (OnTick restores them). */
    if (g_restoreMs) memcpy(g_restoreMs, g_restoreBytes, sizeof g_restoreBytes);
    g_restoreMs = ms + MS_PER_TEAM;
    memcpy(g_restoreBytes, saveMs, sizeof g_restoreBytes);
    g_restoreFromLobby = gm; g_restoreGm = NULL;
    /* Bot-assisted doubles set GameState per-team to 2 when AI join; full-human doubles
     * already travels with two slots per team. */
    FreeArray(&levels);
}

/* The game numbers AI players after the humans (PlayerID 2, 3) and derives
 * Team = id / perTeam, which puts both on team 1 and on the user's slot. Humans are
 * 0/0/0 (host) and 1/1/0 (user): give one AI to each team as its second player. */
static void __fastcall OnAIIds(void *ai, int *ids)
{
    int k = g_aiCtrlN;                 /* 0, 1: the order of creation */
    int team = k & 1, tp = 1 + k / 2;
    qlog("AI player %d: team %d/%d -> %d/%d", ids[0], ids[1], ids[2], team, tp);
    ids[1] = team;
    ids[2] = tp;
    if (g_aiCtrlN < 4) g_aiCtrl[g_aiCtrlN++] = ai;
    ((SetAIIds_t)(g_base + RVA_AI_IDS))(ai, ids);
}

/* Bots' characters: one of the characters that have an entry in the game's passive
 * abilities table (Hel and Axel don't, and the 2v2 select screen crashes on a teammate
 * without one), picked at random for every match. */
static const wchar_t *BOT_CHARS[] = { L"bjarne", L"toure", L"violet", L"levka", L"jackie", L"justin" };
#define N_BOT_CHARS (int)(sizeof BOT_CHARS / sizeof BOT_CHARS[0])
#define PS_CUSTOMIZATION 0x3A0       /* FCustomizationEntry: CharacterSKU, StyleSKU, ..., +0x60 InternalChangeCount */

static void SetFString(TArrayRaw *str, const wchar_t *value)
{
    int n = (int)wcslen(value) + 1;
    wchar_t *buf = ((Malloc_t)(g_base + RVA_MALLOC))(n * sizeof(wchar_t), 0);
    if (!buf) return;
    memcpy(buf, value, n * sizeof(wchar_t));
    if (str->data) ((Free_t)(g_base + RVA_FREE))(str->data);
    str->data = buf; str->num = n; str->max = n;
}

/* What ServerRequestCustomiztionUpdate does on the server: new entry, bump the change
 * count (so it replicates), OnRep (re-dresses the characters on the host). */
static void SetBotCharacter(BYTE *ps, const wchar_t *name, const char *who)
{
    wchar_t sku[96], style[128];
    swprintf_s(sku, 96, L"timewatch.items.char.%ls", name);
    swprintf_s(style, 128, L"timewatch.items.style.%ls.default.default", name);
    BYTE *ce = ps + PS_CUSTOMIZATION;
    SetFString((TArrayRaw *)ce, sku);
    SetFString((TArrayRaw *)(ce + 0x10), style);
    (*(int *)(ce + 0x24))++;
    (*(int *)(ce + 0x60))++;
    ((PSOnRep_t)(g_base + RVA_PS_ONREP_CUSTOMIZATION))(ps);
    qlog("  %s plays %ls", who, name);
}

static int g_botsDressed;
static int g_hostChar = -1, g_aiChar[2] = { -1, -1 };   /* per match, indexes into BOT_CHARS */
static void *g_hostPs[8]; static int g_hostPsN;          /* PlayerStates of the host's own player */

static void PickBotCharacters(void)
{
    int used = 0, *slots[3] = { &g_hostChar, &g_aiChar[0], &g_aiChar[1] };
    g_hostPsN = 0;   /* a new match: the last match's PlayerStates are gone */
    for (int i = 0; i < 3; i++) {
        int k;
        do k = QlRand() % N_BOT_CHARS; while (used & (1 << k));
        used |= 1 << k;
        *slots[i] = k;
    }
    qlog("bot characters this match: host %ls, AI %ls / %ls",
         BOT_CHARS[g_hostChar], BOT_CHARS[g_aiChar[0]], BOT_CHARS[g_aiChar[1]]);
}

static int IsLocalPlayerState(BYTE *ps);
static int IsHostPs(void *ps)
{
    /* APlayerState::PlayerName: the host is "Player". Another name is never the host, even
     * at the address of an older host PlayerState (seamless travel frees and reallocates
     * them: the user's new PlayerState got the host bot's character in the next match). */
    TArrayRaw *name = (TArrayRaw *)((BYTE *)ps + 0x220);
    int named = name->num > 1 && name->data;
    if (named && _wcsicmp((wchar_t *)name->data, L"Player")) return 0;
    if (named || IsLocalPlayerState((BYTE *)ps)) return 1;
    for (int i = 0; i < g_hostPsN && i < 8; i++) if (g_hostPs[i] == ps) return 1;
    return 0;
}

static void WriteCharacter(BYTE *entry, const wchar_t *name)
{
    wchar_t sku[96], style[128];
    swprintf_s(sku, 96, L"timewatch.items.char.%ls", name);
    swprintf_s(style, 128, L"timewatch.items.style.%ls.default.default", name);
    SetFString((TArrayRaw *)entry, sku);
    SetFString((TArrayRaw *)(entry + 0x10), style);
}

static void *__fastcall HookPrefsCustomization(BYTE *ps, BYTE *out, void *a3, void *a4)
{
    /* The original (authority branch) WRITES the host's preferred character into the
     * PlayerState (+0x3A0) and returns a copy: save the player's own pick first. */
    wchar_t ownChar[96] = L"", ownStyle[128] = L"";
    if (ps) {
        TArrayRaw *c = (TArrayRaw *)(ps + PS_CUSTOMIZATION), *st = (TArrayRaw *)(ps + PS_CUSTOMIZATION + 0x10);
        if (c->num > 1) wcsncpy_s(ownChar, 96, (wchar_t *)c->data, _TRUNCATE);
        if (st->num > 1) wcsncpy_s(ownStyle, 128, (wchar_t *)st->data, _TRUNCATE);
    }
    void *r = g_origPrefsCustomization(ps, out, a3, a4);
    if (!ps || ps[240] != 3) return r;                 /* not the authority: unchanged */
    if (g_hostChar < 0) PickBotCharacters();
    const wchar_t *bot = NULL;
    if (ps[856]) bot = BOT_CHARS[g_aiChar[(*(int *)(ps + 0x380) - g_humans2v2) & 1]];   /* AI, by PlayerInfo.ID */
    else if (IsHostPs(ps)) bot = BOT_CHARS[g_hostChar];
    {
        static int nlog;
        if (nlog++ < 40) {
            TArrayRaw *nm = (TArrayRaw *)(ps + 0x220);
            int listed = 0;
            for (int i = 0; i < g_hostPsN && i < 8; i++) if (g_hostPs[i] == ps) listed = 1;
            qlog("prefs customization: ps=%p name=%ls ai=%d listed=%d local=%d own=%ls -> %ls", ps,
                 nm->num > 1 ? (wchar_t *)nm->data : L"", ps[856], listed, IsLocalPlayerState(ps),
                 ownChar, bot ? bot : (ownChar[0] ? ownChar : L"(prefs)"));
        }
    }
    if (bot) {
        WriteCharacter(ps + PS_CUSTOMIZATION, bot);
        WriteCharacter(out, bot);
    } else if (ownChar[0]) {                           /* a human: keep their own (validated) pick */
        SetFString((TArrayRaw *)(ps + PS_CUSTOMIZATION), ownChar);
        SetFString((TArrayRaw *)out, ownChar);
        if (ownStyle[0]) {
            SetFString((TArrayRaw *)(ps + PS_CUSTOMIZATION + 0x10), ownStyle);
            SetFString((TArrayRaw *)(out + 0x10), ownStyle);
        }
    }
    return r;
}
static int g_botCharUsed;   /* bit mask of BOT_CHARS already given in this match */

static const wchar_t *RandomBotChar(void)
{
    if ((g_botCharUsed & ((1 << N_BOT_CHARS) - 1)) == (1 << N_BOT_CHARS) - 1) g_botCharUsed = 0;
    int k;
    do k = QlRand() % N_BOT_CHARS; while (g_botCharUsed & (1 << k));
    g_botCharUsed |= 1 << k;
    return BOT_CHARS[k];
}

static int IsLocalPlayerState(BYTE *ps)
{
    BYTE *world = ((GetWorld_t)(*(void ***)ps)[336 / 8])(ps);
    BYTE *pc = world ? ((FirstLocalPC_t)(g_base + RVA_FIRST_LOCAL_PC))(world) : NULL;
    return pc && *(BYTE **)(pc + CTRL_PLAYER_STATE) == ps;
}

/* stub: mov rdx, r13 ; jmp here  (rcx = game mode, rdx = requesting PlayerState, r9 = entry) */
static void __fastcall OnValidatedCustomization(void *gm, BYTE *ps, void *idStruct, void *entry)
{
    (void)gm; (void)idStruct;
    ((PSSetCustomization_t)(g_base + RVA_PS_SET_CUSTOMIZATION))(ps, entry, 1);
    TArrayRaw *sku = (TArrayRaw *)(ps + PS_CUSTOMIZATION);
    if (IsLocalPlayerState(ps)) {
        if (!IsHostPs(ps)) g_hostPs[g_hostPsN++ % 8] = ps;
        if (g_hostChar < 0) PickBotCharacters();
        SetBotCharacter(ps, BOT_CHARS[g_hostChar], "host bot");
    } else {
        qlog("customization validated for the remote player: %ls", sku->num ? (wchar_t *)sku->data : L"?");
    }
}

/* rcx = game mode, called every tick for every game mode (lobby and match). */
static void __fastcall OnTick(void *gm)
{
    static int listed;
    if (!listed) {
        listed = 1;
        BYTE *gi = GameInstanceOf(gm);
        if (gi) LogLevels(gi);
    }
    ULONGLONG now = GetTickCount64();
    /* 2v2: once the arena's game mode ticks (the humans' characters are spawned on
     * entry), add the AI players the way the single-player mode does. */
    if (g_aiFromLobby && gm != g_aiFromLobby) {
        if (now - g_aiSince > 120000) { g_aiFromLobby = NULL; qlog("2v2: no arena within 120 s, AI cancelled"); }
        else if (!g_aiGm && IsA((BYTE *)gm, L"TimeWatchGameMode")) { g_aiGm = gm; g_aiSince = now; }
        else if (g_aiGm == gm && now - g_aiSince >= AI_SPAWN_DELAY_MS) {
            g_aiFromLobby = NULL; g_aiGm = NULL;
            qlog("2v2: spawning AI players (gm=%p)", gm);
            /* The arena's game state comes up with PlayerCountPerTeam = 1, so its checks
             * expect 2 players (e.g. "all 2 x 3 clone characters loaded" before the
             * character select can end) while 4 are playing. Make it a real 2v2. */
            {
                BYTE *world = ((GetWorld_t)(*(void ***)gm)[336 / 8])(gm);
                BYTE *gs = world ? *(BYTE **)(world + 304) : NULL;
                /* disabled for now: with 2 per team the host crashes in the 2v2 character
                 * select HUD (teammate passive lookup), see notes */
                if (gs && FIX_PER_TEAM) {
                    qlog("  game state PlayerCountPerTeam %d -> 2", *(int *)(gs + GS_PER_TEAM));
                    *(int *)(gs + GS_PER_TEAM) = 2;
                }
            }
            /* ATimeWatchGameMode::OnPlayerControllerReady counts ready controllers
             * (+1124) up to 2 * PlayerCountPerTeam; AI players never report: count them. */
            *(int *)((BYTE *)gm + GM_READY_CONTROLLERS) += 4 - g_humans2v2;
            qlog("  ready controllers += %d (AI)", 4 - g_humans2v2);
            /* With the match settings applied (bUseAICharacters, 2 per team) the game spawns
             * the AI players itself on arena entry; only spawn them when it didn't. */
            if (g_aiCtrlN < 4 - g_humans2v2) {
                g_aiCtrlN = 0;
                ((SpawnAI_t)(g_base + RVA_SPAWN_AI))(gm);
            } else {
                qlog("  the game already spawned %d AI players", g_aiCtrlN);
            }
            /* The clients' character-select screen spawns each player's intro pose by
             * CharacterEntry.IntroPosesIndex; an AI's index has no pose class there and the
             * client crashes on the failed spawn. Use the first pose. */
            for (int i = 0; i < g_aiCtrlN; i++) {
                BYTE *ps = *(BYTE **)((BYTE *)g_aiCtrl[i] + CTRL_PLAYER_STATE);
                if (!ps) { qlog("  AI %d: no PlayerState", i); continue; }
                int *pose = (int *)(ps + PS_CHAR_ENTRY + CE_INTRO_POSE);
                TArrayRaw *sku = (TArrayRaw *)(ps + PS_CHAR_ENTRY);
                qlog("  AI %d: character %ls, intro pose %d -> 0", i, sku->num ? (wchar_t *)sku->data : L"?", *pose);
                *pose = 0;
            }
            qlog("2v2: AI players spawned");
            /* bots got their characters before their pawns were spawned (OnAIIds,
             * OnValidatedCustomization) */
            g_aiMatchGm = gm;
            g_aiLastState = -1;
        }
    }
    /* AI players never confirm a state: confirm WAITING_DATA and CHAR_SELECTION for them */
    if (g_aiMatchGm == gm) {
        BYTE *world = ((GetWorld_t)(*(void ***)gm)[336 / 8])(gm);
        BYTE *gs = world ? *(BYTE **)(world + 304) : NULL;
        if (gs) {
            int state = gs[GS_FLUX_STATE];
            if (state != g_aiLastState) {
                qlog("flux state %d -> %d (confirmed %d)", g_aiLastState, state, *(int *)(gs + GS_CONFIRMED));
                g_aiLastState = state;
                g_aiStateSince = now;
                g_aiConfirmed = 0;
                g_aiEntryCount = *(int *)(gs + GS_CONFIRMED);
            }
            if (state == 2 && now - g_aiDiagAt >= 3000) {
                g_aiDiagAt = now;
                BYTE *pc = ((FirstLocalPC_t)(g_base + RVA_FIRST_LOCAL_PC))(world);
                if (pc) {
                    char ready = ((CharsReady_t)(g_base + RVA_PC_CHARS_READY))(pc);
                    BYTE *d = gs + 1256 - 8;   /* MatchDescriptor in the game state (settings at +8) */
                    qlog("char select: host pc ready=%d loaded=%d perTeam=%d clones=%d confirmed=%d gs1108=%d",
                         ready, *(int *)(pc + 2544), *(int *)(d + 40), *(int *)(d + 44),
                         *(int *)(gs + GS_CONFIRMED), gs[1108]);
                }
            }
            if (state == 0 && !g_aiConfirmed && now - g_aiStateSince >= AI_CONFIRM_DELAY_MS) {
                g_aiConfirmed = 1;
                *(int *)(gs + GS_CONFIRMED) += 4 - g_humans2v2;
                qlog("  WAITING_DATA confirmed for the AI players -> %d", *(int *)(gs + GS_CONFIRMED));
            }
            /* CHAR_SELECTION (2) ends when the confirmation count == 4 (checked with == in
             * several places). The two player controllers confirm after the VS intro; once
             * both did (count grew by 2 since entering the state), make it exactly 4.
             * CURLING (6, the rewind before an overtime loop after a tie) waits for the same
             * count before AFTER_CURL: without this the match hung there. */
            if ((state == 2 || state == 6) && !g_aiConfirmed) {
                int c = *(int *)(gs + GS_CONFIRMED);
                int late = now - g_aiStateSince > 40000;
                if (c >= g_aiEntryCount + g_humans2v2 || late) {
                    g_aiConfirmed = 1;
                    *(int *)(gs + GS_CONFIRMED) = 4;
                    qlog("  %s: confirmations %d (entry %d) -> 4%s", state == 2 ? "CHAR_SELECTION" : "CURLING",
                         c, g_aiEntryCount, late ? " (timeout)" : "");
                }
            }
        }
    } else if (g_aiMatchGm && !g_aiFromLobby && IsA((BYTE *)gm, L"ServerLobbyGameMode")) {
        g_aiMatchGm = NULL;   /* back in the lobby */
    }
    /* Back in the lobby after a match (seamless travel): if both players are here but no
     * start was scheduled by ControllerEnteredLobby within 5 s, schedule it ourselves. */
    {
        static void *lobbyGm, *startedGm;
        static ULONGLONG lobbySince;
        if (gm != lobbyGm && gm != startedGm && IsA((BYTE *)gm, L"ServerLobbyGameMode")) { lobbyGm = gm; lobbySince = now; }
        if (gm == lobbyGm) {
            if (g_pendingGm == gm) { startedGm = gm; lobbyGm = NULL; }
            else if (now - lobbySince > 5000) {
                BYTE *world = ((GetWorld_t)(*(void ***)gm)[336 / 8])(gm);
                BYTE *gs = world ? *(BYTE **)(world + 304) : NULL;
                int players = gs ? *(int *)(gs + 568) : 0;          /* AGameStateBase::PlayerArray.Num */
                int conns = *(int *)((BYTE *)gm + 0x2C8);
                if (players < 2 && conns < 2) goto lobby_done;
                qlog("lobby has %d players / %d connections and no start scheduled -> scheduling one", players, conns);
                startedGm = gm; lobbyGm = NULL;
                OnEnoughPlayers(gm);
            }
        }
    }
lobby_done:
    /* restore the level's DefaultSettings 2 s after the arena started ticking */
    if (g_restoreMs && gm != g_restoreFromLobby) {
        if (!g_restoreGm && IsA((BYTE *)gm, L"TimeWatchGameMode")) { g_restoreGm = gm; g_restoreSince = now; }
        else if (g_restoreGm == gm && now - g_restoreSince > 2000) {
            memcpy(g_restoreMs, g_restoreBytes, sizeof g_restoreBytes);
            g_restoreMs = NULL; g_restoreGm = NULL;
            qlog("level default settings restored");
        }
    }
    if (g_pendingGm != gm) return;
    if (g_matchInfo == 2) {
        g_pendingGm = NULL;
        g_matchInfo = 0;
        qlog("custom match client: no quick match, waiting for its settings");
        return;
    }
    if (g_pendingRequiredPlayers >= 4) {
        BYTE *world = ((GetWorld_t)(*(void ***)gm)[336 / 8])(gm);
        BYTE *gs = world ? *(BYTE **)(world + 304) : NULL;
        int players = gs ? *(int *)(gs + 568) : 0;
        if (players != g_pendingLastPlayerCount) {
            qlog("full 2v2 lobby: %d/4 human players", players);
            g_pendingLastPlayerCount = players;
        }
        if (players < 4) { g_pendingFullSince = 0; return; }
        if (!g_pendingFullSince) {
            g_pendingFullSince = now;
            g_pendingSince = now;
            qlog("all four 2v2 players joined; preparing match");
        }
    }
    int ready = g_matchInfo == 1 && now - g_matchInfoAt >= START_DELAY_MS
                && now - g_pendingSince >= START_DELAY_MS;
    int fallback = g_matchInfo == 0 && now - g_pendingSince >= NO_INFO_FALLBACK_MS;
    if (ready || fallback) {
        g_pendingGm = NULL;
        g_matchInfo = 0;
        qlog("starting match (gm=%p)%s", gm, fallback ? " (no match info from client)" : "");
        StartConfiguredMatch(gm);
    }
}

/* Runs on the game thread when the client's ServerSendMatchInfo RPC arrives. */
static void __fastcall HookSendMatchInfo(void *pc, char isCustom, int expoTeam, char isSpectator)
{
    qlog("ServerSendMatchInfo(pc=%p, custom=%d, expoTeam=%d, spectator=%d) PlayerCount=%d",
         pc, isCustom, expoTeam, isSpectator, *(int *)((BYTE *)pc + PC_PLAYER_COUNT));
    g_matchInfoAt = GetTickCount64();
    g_matchInfo = isCustom ? 2 : 1;
    g_origSendInfo(pc, isCustom, expoTeam, isSpectator);
}

/* FMatchDescriptor: +0 UTWLevelEntry*, +8 FMatchSettings (0x40), +0x48 ETWMatchType */
static void __fastcall HookStartCustomMatch(void *pc, BYTE *d)
{
    BYTE *ms = d + 8;
    qlog("ServerStartCustomMatch(pc=%p) level=%p teams=%d perTeam=%d clones=%d goal=%d loop=%.1f "
         "single=%d ai=%d type=%d PlayerCount=%d",
         pc, *(void **)d, *(int *)(ms + 0x08), *(int *)(ms + 0x20), *(int *)(ms + 0x24),
         *(int *)(ms + 0x28), *(float *)(ms + 0x2C), ms[0x31], ms[0x32], d[0x48],
         *(int *)((BYTE *)pc + PC_PLAYER_COUNT));
    g_origStartCustom(pc, d);
}

static int HookVtable(ULONG_PTR slotRva, ULONG_PTR origRva, void *fn, void **orig, const char *name)
{
    void **slot = (void **)(g_base + slotRva);
    if (*slot != g_base + origRva) {
        qlog("%s: unexpected vtable entry %p - skipped", name, *slot);
        return 0;
    }
    *orig = *slot;
    DWORD old;
    VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old);
    *slot = fn;
    VirtualProtect(slot, sizeof *slot, old, &old);
    qlog("hooked %s", name);
    return 1;
}

static BYTE *AllocNear(BYTE *target)
{
    SYSTEM_INFO si; GetSystemInfo(&si);
    ULONG_PTR gran = si.dwAllocationGranularity;
    for (ULONG_PTR off = gran * 16; off < 0x70000000ULL; off += gran) {
        BYTE *p = (BYTE *)(((ULONG_PTR)target - off) & ~(gran - 1));
        void *m = VirtualAlloc(p, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (m) return (BYTE *)m;
    }
    return NULL;
}

static BYTE *MakeStub(BYTE **cursor, void *fn)
{
    BYTE *s = *cursor;
    s[0] = 0x48; s[1] = 0xB8; memcpy(s + 2, &fn, 8);   /* mov rax, imm64 */
    s[10] = 0xFF; s[11] = 0xE0;                         /* jmp rax */
    *cursor += 16;
    return s;
}

static void WriteCode(BYTE *dst, const BYTE *src, size_t n)
{
    DWORD old;
    VirtualProtect(dst, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy(dst, src, n);
    VirtualProtect(dst, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), dst, n);
}

static void PutCall(BYTE *buf, BYTE *at, BYTE *to)
{
    INT32 rel = (INT32)((INT64)to - (INT64)(at + 5));
    buf[0] = 0xE8; memcpy(buf + 1, &rel, 4);
}

/* The host runs without EAC on purpose; its EAC plugin then shows an "Error" message
 * box that blocks the game thread. The host is a background process, so make every
 * message box in it return IDOK immediately (mov eax, IDOK; ret). */
static void SilenceMessageBoxes(void)
{
    static const char *names[] = { "MessageBoxW", "MessageBoxA", "MessageBoxExW", "MessageBoxExA",
                                   "MessageBoxIndirectW", "MessageBoxIndirectA",
                                   "MessageBoxTimeoutW", "MessageBoxTimeoutA" };
    static const BYTE retOk[6] = { 0xB8, IDOK, 0x00, 0x00, 0x00, 0xC3 };
    HMODULE u32 = LoadLibraryW(L"user32.dll");
    int n = 0;
    for (int i = 0; i < (int)(sizeof names / sizeof names[0]); i++) {
        BYTE *f = (BYTE *)GetProcAddress(u32, names[i]);
        if (f) { WriteCode(f, retOk, sizeof retOk); n++; }
    }
    qlog("silenced %d MessageBox functions", n);
}

/* The host must never take the foreground: if its window is shown/activated even for a
 * moment (UE re-shows it on map loads, before HideWindows gets to it), the user's game
 * loses its mouse capture and the mouse then only turns while a button is held. Make
 * the window-activation functions no-ops in the host (its windows simply stay hidden). */
static void NeverActivate(void)
{
    static const char *names[] = { "ShowWindow", "ShowWindowAsync", "SetForegroundWindow",
                                   "BringWindowToTop", "SwitchToThisWindow" };
    static const BYTE retTrue[6] = { 0xB8, 0x01, 0x00, 0x00, 0x00, 0xC3 };   /* mov eax,1; ret */
    HMODULE u32 = LoadLibraryW(L"user32.dll");
    int n = 0;
    for (int i = 0; i < (int)(sizeof names / sizeof names[0]); i++) {
        BYTE *f = (BYTE *)GetProcAddress(u32, names[i]);
        if (f) { WriteCode(f, retTrue, sizeof retTrue); n++; }
    }
    qlog("disabled %d window activation functions", n);
}

static DWORD WINAPI Install(LPVOID unused)
{
    (void)unused;
    SilenceMessageBoxes();
    /* NeverActivate(); -- suspected of breaking the client's mouse capture (2026-10-19), off */
    g_base = (BYTE *)GetModuleHandleW(NULL);
    BYTE *stubs = AllocNear(g_base);
    if (!stubs) { qlog("AllocNear failed"); return 1; }
    BYTE *cur = stubs;
    BYTE *stubEnough = MakeStub(&cur, (void *)OnEnoughPlayers);
    BYTE *stubTick = MakeStub(&cur, (void *)OnTick);
    BYTE *stubAIIds = MakeStub(&cur, (void *)OnAIIds);
    BYTE *stubValidated = cur;                       /* mov rdx, r13 ; mov rax, fn ; jmp rax */
    {
        void *fn = (void *)OnValidatedCustomization;
        cur[0] = 0x4C; cur[1] = 0x89; cur[2] = 0xEA;  /* mov rdx, r13 */
        cur[3] = 0x48; cur[4] = 0xB8; memcpy(cur + 5, &fn, 8);
        cur[13] = 0xFF; cur[14] = 0xE0;
        cur += 16;
    }

    /* 1. ControllerEnteredLobby: `call <x>` -> `call stubEnough` */
    BYTE *site = g_base + RVA_ENOUGH_CALL;
    static const BYTE origCancel[5] = { 0xE8, 0xDC, 0x21, 0xFB, 0xFF };
    static const BYTE origStart[5]  = { 0xE8, 0x3C, 0x00, 0x03, 0x00 };
    if (!memcmp(site, origCancel, 5) || !memcmp(site, origStart, 5)) {
        BYTE call[5]; PutCall(call, site, stubEnough);
        WriteCode(site, call, 5);
        qlog("patched lobby start call");
    } else {
        qlog("lobby call site: unexpected bytes %02X %02X %02X %02X %02X - skipped",
             site[0], site[1], site[2], site[3], site[4]);
    }

    /* 2. GameMode tick: 21 dead bytes -> mov rcx,rbx; call stubTick; nop x13 */
    BYTE *tick = g_base + RVA_TICK_SITE;
    static const BYTE origTick[21] = { 0x0F, 0x2F, 0xB3, 0x88, 0x03, 0x00, 0x00, 0x73, 0x0C,
                                       0x48, 0x8B, 0x03, 0x48, 0x8B, 0xCB,
                                       0xFF, 0x90, 0x50, 0x01, 0x00, 0x00 };
    if (!memcmp(tick, origTick, 21)) {
        BYTE code[21];
        memset(code, 0x90, sizeof code);
        code[0] = 0x48; code[1] = 0x8B; code[2] = 0xCB;   /* mov rcx, rbx */
        PutCall(code + 3, tick + 3, stubTick);
        WriteCode(tick, code, 21);
        qlog("patched game mode tick");
    } else {
        qlog("tick site: unexpected bytes - skipped");
    }

    /* 3. 2v2 with AI players: ready check + team assignment */
    BYTE *ready = g_base + RVA_READY_CMP;
    static const BYTE origReady[3] = { 0x44, 0x3B, 0xFE }, newReady[3] = { 0x83, 0xFE, 0x02 };
    if (!memcmp(ready, origReady, 3)) { WriteCode(ready, newReady, 3); qlog("patched ready check"); }
    else qlog("ready check: unexpected bytes - skipped");
    BYTE *ids = g_base + RVA_AI_IDS_CALL;
    BYTE origIds[5]; PutCall(origIds, ids, g_base + RVA_AI_IDS);
    if (!memcmp(ids, origIds, 5)) {
        BYTE call[5]; PutCall(call, ids, stubAIIds);
        WriteCode(ids, call, 5);
        qlog("patched AI team assignment");
    } else qlog("AI ids call: unexpected bytes - skipped");

    /* bots' / players' characters: hook sub_140768DA0 (20-byte prologue of 4 movs to rsp) */
    {
        BYTE *f = g_base + RVA_PREFS_CUSTOMIZATION;
        static const BYTE pro[20] = { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10,
                                      0x48, 0x89, 0x7C, 0x24, 0x18, 0x4C, 0x89, 0x64, 0x24, 0x20 };
        if (!memcmp(f, pro, 20)) {
            BYTE *tramp = cur; cur += 48;
            memcpy(tramp, pro, 20);
            BYTE *back = f + 20;
            tramp[20] = 0x48; tramp[21] = 0xB8; memcpy(tramp + 22, &back, 8);   /* mov rax, f+20 */
            tramp[30] = 0xFF; tramp[31] = 0xE0;                                  /* jmp rax */
            g_origPrefsCustomization = (PrefsCustomization_t)tramp;
            BYTE code[20];
            void *fn = (void *)HookPrefsCustomization;
            memset(code, 0x90, sizeof code);
            code[0] = 0x48; code[1] = 0xB8; memcpy(code + 2, &fn, 8); code[10] = 0xFF; code[11] = 0xE0;
            WriteCode(f, code, 20);
            qlog("hooked player customization from preferences");
        } else qlog("prefs customization: unexpected prologue - skipped");
    }

    /* End of the match: ATimeWatchGameMode's end-game handler (sub_1408752B0) asks the
     * backend to update the match result from the server (sub_14087B710), which needs the
     * server backend that this build doesn't have -> null access, host crash. Skip it. */
    {
        BYTE *mr = g_base + VA(0x1408752D6);
        BYTE orig[5]; PutCall(orig, mr, g_base + VA(0x14087B710));
        static const BYTE nop5[5] = { 0x90, 0x90, 0x90, 0x90, 0x90 };
        if (!memcmp(mr, orig, 5)) { WriteCode(mr, nop5, 5); qlog("patched match result update (skipped)"); }
        else qlog("match result call: unexpected bytes - skipped");
    }

    /* Missions telemetry: a global TMap<FluxPlayerState*, stats> (0x143A9B6C0) that only a
     * real server's end-of-match report empties. With seamless travel to the next match it
     * keeps the freed PlayerStates of earlier matches -> host crash when a clone event walks
     * it (sub_14077FF20, 4th match). sub_140751230 is its only "add": make it return, so
     * the map stays empty and every user of it skips. */
    {
        BYTE *add = g_base + VA(0x140751230);
        static const BYTE pro[7] = { 0x40, 0x55, 0x53, 0x57, 0x48, 0x8B, 0xEC };
        static const BYTE ret1[1] = { 0xC3 };
        if (!memcmp(add, pro, 7)) { WriteCode(add, ret1, 1); qlog("patched missions telemetry (off)"); }
        else if (add[0] != 0xC3) qlog("missions telemetry: unexpected bytes - skipped");
    }

    /* customization validation also on the listen server */
    BYTE *ded = g_base + RVA_VALIDATE_DEDICATED_ONLY;
    static const BYTE origDed[6] = { 0x0F, 0x85, 0x72, 0x01, 0x00, 0x00 }, nop6[6] = { 0x90, 0x90, 0x90, 0x90, 0x90, 0x90 };
    if (!memcmp(ded, origDed, 6)) { WriteCode(ded, nop6, 6); qlog("patched customization validation (listen server)"); }
    else qlog("validation dedicated-only check: unexpected bytes - skipped");

    /* customization validation: apply to the requester only */
    BYTE *vsite = g_base + RVA_VALIDATED_CALL;
    BYTE origV[5]; PutCall(origV, vsite, g_base + RVA_APPLY_ALL_SAME_ID);
    if (!memcmp(vsite, origV, 5)) {
        BYTE call[5]; PutCall(call, vsite, stubValidated);
        WriteCode(vsite, call, 5);
        qlog("patched customization validation (per player)");
    } else qlog("validation call: unexpected bytes - skipped");

    /* 4. custom match RPCs */
    HookVtable(RVA_VT_SEND_INFO, RVA_SEND_INFO, (void *)HookSendMatchInfo, (void **)&g_origSendInfo,
               "ServerSendMatchInfo");
    HookVtable(RVA_VT_START_CUSTOM, RVA_START_CUSTOM, (void *)HookStartCustomMatch, (void **)&g_origStartCustom,
               "ServerStartCustomMatch");
    return 0;
}

/* Keep every top-level window of the host hidden: a hidden window can never become
 * the foreground window, so the host can't steal focus/mouse capture from the client
 * (UE re-shows/activates its window on map loads, hence the loop). */
static BOOL CALLBACK HideIfOurs(HWND w, LPARAM pid)
{
    DWORD owner = 0;
    GetWindowThreadProcessId(w, &owner);
    if (owner != (DWORD)pid || !IsWindowVisible(w)) return TRUE;
    char cls[64] = { 0 };
    GetClassNameA(w, cls, sizeof cls);
    if (!strcmp(cls, "#32770")) {
        /* A message box (e.g. EAC "failed to initialize" - the host runs without EAC
         * on purpose). It is modal on the game thread, so hiding it would freeze the
         * host: confirm it instead, like the user used to do by hand. */
        char title[256] = { 0 };
        GetWindowTextA(w, title, sizeof title);
        qlog("auto-confirming dialog: \"%s\"", title);
        PostMessageA(w, WM_COMMAND, IDOK, 0);
        return TRUE;
    }
    if (g_interactiveHost) return TRUE; /* keep the listen-server window playable */
    ShowWindow(w, SW_HIDE);
    return TRUE;
}

static DWORD WINAPI HideWindows(LPVOID unused)
{
    (void)unused;
    qlog("hiding host windows");
    for (;;) {
        EnumWindows(HideIfOurs, (LPARAM)GetCurrentProcessId());
        Sleep(200);
    }
}

/* Mute the host's own audio session (like the per-app mute in the Windows volume
 * mixer), so its music/sounds don't double up with the client's. Re-checked every
 * second because the engine may (re)create its session at any time. */
static int MuteOurSessions(void)
{
    int muted = 0;
    IMMDeviceEnumerator *en = NULL;
    IMMDevice *dev = NULL;
    IAudioSessionManager2 *mgr = NULL;
    IAudioSessionEnumerator *list = NULL;
    if (FAILED(CoCreateInstance(&QL_CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &QL_IID_IMMDeviceEnumerator, (void **)&en)))
        goto done;
    if (FAILED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(en, eRender, eConsole, &dev))) goto done;
    if (FAILED(IMMDevice_Activate(dev, &QL_IID_IAudioSessionManager2, CLSCTX_ALL, NULL, (void **)&mgr))) goto done;
    if (FAILED(IAudioSessionManager2_GetSessionEnumerator(mgr, &list))) goto done;
    int n = 0;
    IAudioSessionEnumerator_GetCount(list, &n);
    for (int i = 0; i < n; i++) {
        IAudioSessionControl *ctl = NULL;
        IAudioSessionControl2 *ctl2 = NULL;
        ISimpleAudioVolume *vol = NULL;
        DWORD pid = 0;
        if (FAILED(IAudioSessionEnumerator_GetSession(list, i, &ctl))) continue;
        if (SUCCEEDED(IAudioSessionControl_QueryInterface(ctl, &QL_IID_IAudioSessionControl2, (void **)&ctl2)) &&
            SUCCEEDED(IAudioSessionControl2_GetProcessId(ctl2, &pid)) && pid == GetCurrentProcessId() &&
            SUCCEEDED(IAudioSessionControl_QueryInterface(ctl, &QL_IID_ISimpleAudioVolume, (void **)&vol))) {
            BOOL m = FALSE;
            ISimpleAudioVolume_GetMute(vol, &m);
            if (!m) { ISimpleAudioVolume_SetMute(vol, TRUE, NULL); muted++; }
        }
        if (vol) ISimpleAudioVolume_Release(vol);
        if (ctl2) IAudioSessionControl2_Release(ctl2);
        IAudioSessionControl_Release(ctl);
    }
done:
    if (list) IAudioSessionEnumerator_Release(list);
    if (mgr) IAudioSessionManager2_Release(mgr);
    if (dev) IMMDevice_Release(dev);
    if (en) IMMDeviceEnumerator_Release(en);
    return muted;
}

static DWORD WINAPI MuteAudio(LPVOID unused)
{
    (void)unused;
    /* injected right at process start: let the engine bring up COM/audio first */
    Sleep(8000);
    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    qlog("audio mute thread started (CoInitializeEx=0x%08lX)", (unsigned long)hr);
    for (;;) {
        int m = MuteOurSessions();
        if (m) qlog("muted %d host audio session(s)", m);
        Sleep(1000);
    }
}

/* Exit together with the client: once the user's client (TimeWatch-Win64-Shipping.exe,
 * the original exe; the host is TimeWatchHost-...) has been seen running, terminate the
 * host when it has been gone for ~6 s (3 checks), so closing the game closes everything. */
static int ClientRunning(void)
{
    int found = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return -1;
    PROCESSENTRY32W pe; pe.dwSize = sizeof pe;
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe))
        if (!_wcsicmp(pe.szExeFile, L"TimeWatch-Win64-Shipping.exe")) { found = 1; break; }
    CloseHandle(snap);
    return found;
}

static DWORD WINAPI WatchClient(LPVOID unused)
{
    (void)unused;
    int seen = 0, missing = 0;
    for (;;) {
        Sleep(2000);
        int r = ClientRunning();
        if (r < 0) continue;
        if (r) {
            if (!seen) qlog("client process detected; host will exit when it closes");
            seen = 1; missing = 0;
        } else if (seen && ++missing >= 3) {
            qlog("client closed -> exiting host");
            TerminateProcess(GetCurrentProcess(), 0);
        }
    }
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID r)
{
    (void)r;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(h);
        char interactive[8] = { 0 };
        g_interactiveHost = GetEnvironmentVariableA("QLLOCAL_INTERACTIVE_HOST", interactive, sizeof interactive) > 0 && interactive[0] == '1';
        /* the DLL is <project>\qlhost\qlhost.dll; match.ini and ql_queue.txt are in <project>\ */
        GetModuleFileNameW(h, g_projectDir, MAX_PATH);
        for (int up = 0; up < 2; up++) {
            wchar_t *sl = wcsrchr(g_projectDir, L'\\');
            if (sl) sl[up] = 0;   /* drop "qlhost.dll", then "qlhost" but keep the backslash */
        }
        g_rng = (unsigned)GetTickCount64() ^ (GetCurrentProcessId() << 16) ^ 0x9E3779B9u;
        HANDLE t = CreateThread(NULL, 0, Install, NULL, 0, NULL);
        if (t) CloseHandle(t);
        t = CreateThread(NULL, 0, HideWindows, NULL, 0, NULL);
        if (t) CloseHandle(t);
        if (!g_interactiveHost) {
            t = CreateThread(NULL, 0, MuteAudio, NULL, 0, NULL);
            if (t) CloseHandle(t);
        }
        t = CreateThread(NULL, 0, WatchClient, NULL, 0, NULL);
        if (t) CloseHandle(t);
    }
    return TRUE;
}
