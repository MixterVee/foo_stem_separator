#include <foobar2000/SDK/foobar2000.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <thread>

#include "stem_mode.h"
#include "stem_karaoke_bridge.h"

// Melisma Karaoke Control v1: local Windows shared-memory status/commands.
// The owner is foo_stem_separator, not the Windows lyrics program.
// Only explicit requests change the Stem Separator's atomic mode/levels;
// native DSP rendering and Foobar's audio clock remain untouched.
namespace {
constexpr wchar_t kMemoryName[] = L"Local\\MelismaStemKaraoke_v1";
constexpr wchar_t kWriterMutexName[] = L"Local\\MelismaStemKaraokeWriter_v1";
constexpr uint32_t kMagic = 0x4D534B31; // 'MSK1'
constexpr uint32_t kVersion = 1;
constexpr DWORD kRefreshMs = 75;
constexpr uint64_t kDspFreshMs = 2400;

// The C# viewer uses these exact offsets. Interlocked* protects the four-
// byte status/command values across 32- and 64-bit Foobar processes.
struct alignas(8) karaoke_snapshot {
    uint32_t magic;               // 0
    uint32_t version;             // 4
    volatile LONG request_seq;    // 8
    volatile LONG applied_seq;    // 12
    volatile LONG requested_mode; // 16 (Original/Vocals/Instrumental/Blend)
    volatile LONG requested_vocal;// 20 (0–100)
    volatile LONG requested_music;// 24 (0–100)
    volatile LONG current_mode;   // 28
    volatile LONG current_vocal;  // 32
    volatile LONG current_music;  // 36
    volatile LONG dsp_active;     // 40
    volatile LONG process_id;     // 44
    uint64_t heartbeat_ms;        // 48, system uptime GetTickCount64
    uint64_t dsp_tick_ms;         // 56
    uint64_t session_id;          // 64
};
static_assert(sizeof(karaoke_snapshot) == 72, "Interop layout size changed");
static_assert(offsetof(karaoke_snapshot, heartbeat_ms) == 48,
    "Interop heartbeat offset changed");

std::atomic<uint64_t> g_dspTick{0};
std::atomic<bool> g_shutdown{false};
std::thread g_worker;
HANDLE g_memoryHandle = nullptr;
HANDLE g_writerMutex = nullptr;
karaoke_snapshot* g_shared = nullptr;
bool g_ownsMutex = false;

LONG read_value(volatile LONG* field) noexcept {
    return InterlockedCompareExchange(field, 0, 0);
}

void publish_status() noexcept {
    auto* shared = g_shared;
    if (!shared) return;

    const uint64_t now = GetTickCount64();
    const uint64_t dsp = g_dspTick.load(std::memory_order_relaxed);
    InterlockedExchange(&shared->current_mode,
        static_cast<LONG>(stemmode::get()));
    InterlockedExchange(&shared->current_vocal, stemmode::vocal_percent());
    InterlockedExchange(&shared->current_music, stemmode::instrumental_percent());
    InterlockedExchange(&shared->dsp_active,
        dsp != 0 && now >= dsp && now - dsp < kDspFreshMs ? 1 : 0);
    InterlockedExchange64(
        reinterpret_cast<volatile LONG64*>(&shared->dsp_tick_ms),
        static_cast<LONG64>(dsp));
    InterlockedExchange64(
        reinterpret_cast<volatile LONG64*>(&shared->heartbeat_ms),
        static_cast<LONG64>(now));
}

void receive_commands(LONG& last_seq) noexcept {
    auto* shared = g_shared;
    if (!shared) return;
    LONG seq = read_value(&shared->request_seq);
    if (seq <= 0 || seq == last_seq) return;

    LONG mode = read_value(&shared->requested_mode);
    LONG vocal = read_value(&shared->requested_vocal);
    LONG music = read_value(&shared->requested_music);

    // Reject a partially replaced request instead of setting an unexpected
    // mix. Command sequence is published LAST by the Windows controller.
    if (seq != read_value(&shared->request_seq)) return;
    if (mode < 0 || mode > 3 || vocal < 0 || vocal > 100 ||
        music < 0 || music > 100) return;

    stemmode::set_vocal_percent(vocal);
    stemmode::set_instrumental_percent(music);
    stemmode::set(static_cast<stemmode::mode>(mode));
    last_seq = seq;
    InterlockedExchange(&shared->applied_seq, seq);
}

void run_bridge() noexcept {
    LONG last_seq = 0;
    while (!g_shutdown.load(std::memory_order_acquire)) {
        receive_commands(last_seq);
        publish_status();
        std::this_thread::sleep_for(std::chrono::milliseconds(kRefreshMs));
    }
}

class stem_karaoke_bridge_lifecycle final : public initquit {
public:
    void on_init() override {
        g_shutdown.store(false, std::memory_order_release);
        g_writerMutex = CreateMutexW(nullptr, FALSE, kWriterMutexName);
        if (!g_writerMutex) return;
        DWORD result = WaitForSingleObject(g_writerMutex, 0);
        if (result != WAIT_OBJECT_0 && result != WAIT_ABANDONED) {
            console::print("Stem Separator: karaoke bridge already owned by another Foobar instance");
            CloseHandle(g_writerMutex);
            g_writerMutex = nullptr;
            return;
        }
        g_ownsMutex = true;

        g_memoryHandle = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr,
            PAGE_READWRITE, 0, sizeof(karaoke_snapshot), kMemoryName);
        if (!g_memoryHandle) return;
        g_shared = static_cast<karaoke_snapshot*>(
            MapViewOfFile(g_memoryHandle, FILE_MAP_ALL_ACCESS,
                0, 0, sizeof(karaoke_snapshot)));
        if (!g_shared) return;

        // Reinitialize even when Windows Melisma still holds the old mapping
        // after Foobar exited. Never use its old request or playback state.
        ZeroMemory(g_shared, sizeof(*g_shared));
        g_shared->magic = kMagic;
        g_shared->version = kVersion;
        InterlockedExchange(&g_shared->process_id,
            static_cast<LONG>(GetCurrentProcessId()));
        g_shared->session_id =
            (GetTickCount64() << 16) ^ GetCurrentProcessId();
        g_dspTick.store(0, std::memory_order_relaxed);
        publish_status();
        g_worker = std::thread(run_bridge);
        console::print("Stem Separator: Melisma karaoke control bridge v1 ready (local-only)");
    }

    void on_quit() override {
        g_shutdown.store(true, std::memory_order_release);
        if (g_worker.joinable()) g_worker.join();
        if (g_shared) {
            // The viewer must stop accepting commands as soon as this
            // Foobar session ends, even if it retains the named mapping.
            InterlockedExchange64(
                reinterpret_cast<volatile LONG64*>(&g_shared->heartbeat_ms), 0);
            g_shared->magic = 0;
            UnmapViewOfFile(g_shared);
            g_shared = nullptr;
        }
        if (g_memoryHandle) { CloseHandle(g_memoryHandle); g_memoryHandle = nullptr; }
        if (g_ownsMutex && g_writerMutex) ReleaseMutex(g_writerMutex);
        if (g_writerMutex) { CloseHandle(g_writerMutex); g_writerMutex = nullptr; }
        g_ownsMutex = false;
    }
};
static initquit_factory_t<stem_karaoke_bridge_lifecycle> g_karaoke_lifecycle;
} // anonymous namespace

namespace stemkaraoke {
void mark_dsp_active() noexcept {
    g_dspTick.store(GetTickCount64(), std::memory_order_relaxed);
}
}
