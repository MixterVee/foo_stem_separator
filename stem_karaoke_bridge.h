#pragma once

// Called on the audio thread only to report active DSP processing.
// No I/O, allocation, locks or cross-process memory mapping on the
// real-time DSP path.
namespace stemkaraoke {
void mark_dsp_active() noexcept;
}
