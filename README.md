## Melisma Karaoke test bridge (2.8.3, separate from stable 2.8.2)

This branch adds an opt-in **local-only bridge** used by Melisma Windows to command the exact Stem Separator live audio modes, not a second separation engine.

- Original (mode 0), Vocals (1), Instrumental (2), Blend (3), and each Blend gain (vocal/instrumental, 0–100%) map directly to the existing thread-safe `stemmode` setters. No changes to the ONNX engine, audio buffers, pre-cache, waveform rendering, exports, or DSP timing.
- The companion Windows viewer exchanges a 72-byte versioned status/command struct via `Local\\MelismaStemKaraoke_v1` named shared memory, created by this foobar component. Foobar is the sole writer of status, and the viewer only publishes explicit control commands. A 75ms worker handles IPC off the DSP/audio thread.
- Actual audio DSP activity is reported by a **single relaxed atomic tick** in `stem_dsp::on_chunk`, avoiding any I/O or locks in the real-time path. Melisma must show a warning if the plugin is present but the DSP is not in **Preferences → Playback → DSP Manager → Active DSPs**.
- Status includes current mode/gains, process/session identity, response sequence and a heartbeat. Closing/restarting Foobar clears this state, so an old session cannot incorrectly appear available.
- Default startup mode remains **Original**; the bridge never silently changes audio or turns on instrumental mode. Only an explicit request from Melisma changes it. Existing Foobar context menu controls continue to work and their actual current values are reflected in the viewer.

**Build:** PR test workflow `.github/workflows/karaoke-melisma-test.yml` compiles x86 and x64 2.8.3 DLLs and repacks them with **unchanged stable 2.8.2 ONNX runtimes and Spleeter models**, creating a test-only universal `.fb2k-component`. The main branch's 2.8.2 release and workflow are untouched.

**Safety:** The local shared-memory bridge is intended only for software on the same trusted Windows user session. It is not a remote server, does not route microphone audio or MP3 files, does not accept TCP connections, and does not operate while Foobar is closed.

**Rollback:** In Foobar Preferences → Components replace the test component with the official **Stem Separator v2.8.2 universal** release; restart Foobar. Re-enable the DSP if needed. Melisma without a working 2.8.3 bridge should show its karaoke controls as unavailable, not pretend it has changed audio.

---

# foo_stem_separator

Native foobar2000 v2 component for live two-stem vocal / instrumental separation, packaged universally for Win32 and x64.

## Current stable: 2.8.2

### Playback

- Original / Vocals / Instrumental / Blend switching during playback
- seek-safe read-ahead caching and restore barrier to prevent stale stem leakage
- track-start pre-cache option so a selected stem can be ready from the first sample
- 44.1 kHz and 48 kHz source playback support
- clean end-of-track handling
- automatic gain matching option

### Export

- Save Vocals or Instrumental as 32-bit float WAV
- Save Vocals or Instrumental as 320 kbps MP3
- whole-track offline separation for clean exported files

### Persistent stem cache

- lossless compressed on-disk cache
- enabled by default
- default maximum: 10 GB
- selectable limits: 2, 5, 10, 20, 50, and 100 GB
- Current Cache size display
- Clear Stem Cache command
- bounded least-recently-used whole-track cleanup when the limit is exceeded

### Processing backends

- x64: CPU and DirectML GPU processing
- Win32/x86: CPU ONNX processing
- DirectML adapter discovery and benchmark / backend selection on x64
- saved GPU preference by hardware identity
- automatic CPU fallback when the preferred x64 GPU is unavailable

## Important DSP setup

Stem Separator must be present in foobar2000's active DSP chain for live audio replacement.

Open **Preferences → Playback → DSP Manager** and move **Stem Separator (ONNX)** to **Active DSPs**. 32-bit and 64-bit foobar2000 keep separate DSP configurations, so enable it in each installation you use.

## Requirements

- Windows 10/11
- foobar2000 v2, 32-bit or 64-bit
- Visual Studio 2022 for source builds
- foobar2000 SDK compatible with the repository build workflow

The packaged component includes the required ONNX runtime libraries and Spleeter two-stem models; Python and Demucs are not required for normal use.

## Build

The supported build is `.github/workflows/build.yml`. It builds one universal `.fb2k-component`: Win32 at the package root, x64 under `x64/`, with shared Spleeter models.
