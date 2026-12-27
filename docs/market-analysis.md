# Market and feasibility analysis (initial prototype)

## Reference products

| Product | Strength | Limitation for this project |
| --- | --- | --- |
| NVIDIA ShadowPlay / Instant Replay | Very low-friction hotkey workflow, hardware encoding, up to 4K60, recent replay window | NVIDIA-specific, fewer advanced storage and audio controls |
| OBS Studio Replay Buffer | Free, configurable, extensible, supports many capture sources | More setup, heavier user experience, not focused on a minimal background recorder |
| Medal | Fast clipping, library and sharing workflow, automatic highlight features | Cloud-oriented product surface and less control over local recording internals |
| Windows Game Bar | Built into Windows and easy to access | Limited tuning and less suitable as a specialized recorder |

## Feasibility

The project is technically feasible. The core workflow is a known pattern: capture frames, encode on the GPU, retain a bounded rolling window, and export the selected segments when a hotkey is pressed.

The main risks are capture compatibility across exclusive fullscreen, HDR, protected windows, anti-cheat environments, and multi-monitor setups. These should be validated before adding a polished overlay or clip library.

The product has a reasonable niche when it focuses on local-first behavior, predictable resource usage, configurable audio tracks, per-game profiles, and support for more than one encoder vendor. It should not try to compete with Medal on social sharing in the first release.

## Architecture decision

- C++ or another native Windows core for the capture and encoding path.
- Windows Graphics Capture or DXGI Desktop Duplication for frames.
- NVENC as the first hardware backend.
- WASAPI for system audio and microphone input.
- Short encoded segments on a bounded temporary disk ring.
- A separate tray/UI process that controls the capture worker.

The current code implements the storage ring independently from media APIs. This lets retention, crash recovery, and quota behavior be tested before GPU integration.

The CLI checks that the installed driver can actually encode with NVENC. An encoder can appear in the FFmpeg list even when the driver does not support the required API version. The native app uses NVENC directly and keeps its replay buffer in memory.

## Sources

- NVIDIA ShadowPlay overview: https://www.nvidia.com/en-us/geforce/guides/gfecnt/geforce-experience-shadowplay-is-now-share/
- NVIDIA Video Codec SDK: https://developer.nvidia.com/video-codec-sdk
- Microsoft Windows Graphics Capture: https://learn.microsoft.com/en-us/windows/uwp/audio-video-camera/screen-capture
- OBS Studio: https://obsproject.com/
- Medal: https://medal.tv/
