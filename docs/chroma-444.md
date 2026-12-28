# Full-chroma (4:4:4) streaming

繁體中文測試步驟: [i18n/chroma-444-windows-nvidia-test.zh-TW.md](i18n/chroma-444-windows-nvidia-test.zh-TW.md)

4:2:0 video keeps one colour sample per 2x2 pixels, so small coloured text smears. This branch adds an opt-in 8-bit SDR 4:4:4 path. **macOS host to Chrome works. The Windows host with an NVIDIA GPU is written, passes the unit tests in CI, and its encoder keeps colour on an RTX 5080 (9.4 ms per 2160p frame) and an RTX 4070 Ti (9.9 ms). A first remote session to Chrome on a Mac reported `H264 4:4:4`; colour, frame rate, packet loss and long use have not been measured in a session yet.** Linux hosts are planned below.

## Use

Open the viewer with `?chroma=444`. The stats HUD shows `H264 4:4:4` only when the SPS of the running stream says 4:4:4. Without the parameter nothing changes.

The viewer's screen needs at least as many physical pixels as the host display. Otherwise the stream is scaled down first and fine detail is lost regardless of chroma.

## How it works

1. The viewer asks only if the host reports `chroma444`, the browser lists H.264 `f400xx`, and the accepted level fits the native size.
2. The host prefers the `f400xx` payload (`tailrtc_set_prefer_h264_high444`). Default scoring is unchanged.
3. ScreenCaptureKit delivers BGRA instead of NV12. VideoToolbox converts it and encodes High 4:4:4 Predictive.
4. If the encoder refuses the profile, the same payload carries ordinary High 4:2:0.
5. HDR, HEVC and data saver exclude 4:4:4. Frame rate is capped at 60 up to 6.2 MP and 30 above.

### Windows host (NVIDIA)

- Media Foundation has no 4:4:4 H.264 type, so `NvencEncoder.cpp` calls the driver's `nvEncodeAPI64.dll`, loaded from System32 only. It reuses the ABI definitions of the Linux host; their sizes, field offsets and version values match NVIDIA's `nvEncodeAPI.h` 12.0.
- The capture shader writes BT.709 limited-range AYUV itself. NVENC could convert ARGB, but its matrix is not documented well enough to match the stream tags.
- Capture and encoding stay on one GPU. A display on an AMD or Intel GPU, software GDI capture, a missing driver, or any encoder error returns the session to the existing 4:2:0 path.
- The host reports `chroma444` only if a display is attached to an NVIDIA GPU and the driver confirms H.264 4:4:4.
- `test_chroma444` checks the shader colours, then encodes 1440p and 2160p on every NVIDIA GPU, prints the time per frame, and is skipped without one.

Two VideoToolbox behaviours to know:

- Low-latency rate control **accepts the 4:4:4 profile, returns success and emits 4:2:0**. Only the SPS shows it. 4:4:4 therefore uses ordinary rate control.
- `DataRateLimits` plus several forced key frames can make the 4:4:4 encoder run away. On 1-pixel red/blue stripes: 7 of 9 runs with it, 0 of 9 without it.

## Measured (M3 Pro, macOS 27.3, Chrome 159, same machine)

Real screen capture, 3024x1964, 1-pixel red/blue columns, final code, one run of 4:2:0 and two of 4:4:4:

| | Decoded pixels | fps | Decode |
|---|---|---|---|
| Default (HEVC 4:2:0) | `252,0,0` `180,0,0` (blue lost) | 60 | 2.8 ms |
| `?chroma=444` | `255,0,0` `1,1,255` | 60 | 3.4-4.3 ms |

Generated coloured text, 2560x1440 at 60 fps, through the real encoder, tailrtc and Chrome:

| | Coloured pixels off by more than 24/255 | Host encode |
|---|---|---|
| H.264 4:2:0 | 52% | 9 ms |
| H.264 4:4:4, 8 runs | 0.05-0.08% | 21-37 ms |

Known limits:

- Encoding takes longer than low-latency 4:2:0: about 35-60 ms against 16 ms at 3024x1964. Input-to-display delay was not measured.
- With the stripe pattern, one of six full-path runs still ran away after the `DataRateLimits` change (81 Mbps, broken picture). The coloured text did not in 8 runs. There is no automatic recovery yet.
- 3840x2160 holds 30 fps and fails at 40 and above.
- Not tested: a real network, packet loss, Safari, Firefox, Windows viewers, long sessions.
- The Swift unit tests were run through a small XCTest stand-in, because full Xcode was not available.

## Plan

| # | Item | State |
|---|---|---|
| 1 | Gate: real 4:4:4 stream with P-frames, negotiated as `f400xx` | Done on macOS; packet loss open |
| 2 | Colour test pattern with pass limits | Method below; not in CI |
| 3 | Scope: 8-bit SDR, opt-in, exclusive with HDR | Done |
| 4 | One chroma type through capture and encoder | macOS done; Windows written |
| 5 | Browser check: receive list plus a real decode | Receive list done; sample decode open |
| 6 | Offer: prefer `f400`, raise level, send `chroma444` | Done |
| 7 | SDP selection and answer for `f400` | Done, shared by all hosts |
| 8 | Host reports the capability; old and new versions still connect | macOS done; Windows written |
| 9 | Windows: colour conversion without averaging (`DesktopColor.cpp`, `Desktop.cpp`) | Written |
| 10 | Windows capture paths: DXGI, window capture, GDI, lock screen | Shared conversion; software GDI falls back; not run |
| 11 | Windows NVENC backend, `nvEncodeAPI64.dll` from System32 only | Written |
| 12 | NVENC: `chromaFormatIDC = 3`, High 4:4:4, CAVLC, no B-frames, BT.709 tags | Written |
| 13 | Encoder selection by real capability; AMD, Intel and old GPUs stay 4:2:0 | Written |
| 14 | Windows memory layout: the 4:2:0 size `height * 3 / 2` is fixed today | Not needed: AYUV stays on the GPU |
| 15 | Bitrate, level and frame rate rules | macOS done; low-bandwidth order open |
| 16 | Fallback during a session | Encoder creation done, Windows also on encode errors; runaway detection open |
| 17 | User interface | URL parameter and HUD done; settings switch open |
| 18 | Linux: NVENC (`tr_encoder_nvenc.c` sets `chromaFormatIDC = 1`), then VA-API | Open |
| 19 | macOS host | Done, within the limits above |
| 20 | Tests, SDP fuzzing, latency and quality measurements | Unit tests done; rest open |

### NVENC gate: passed

ffmpeg `h264_nvenc`, 1-pixel red/blue columns, 2560x1440, 1200 frames, driver 617.42:

| | RTX 4070 Ti | RTX 5080 (98-99% busy with other work) | 4:2:0 control (4070 Ti) |
|---|---|---|---|
| Stream | High 4:4:4 Predictive, yuv444p | same | High, yuv420p |
| Colour | kept | kept | merged into purple |
| Speed | 3.83x real time | 3.47x | 3.89x |

This is throughput, not per-frame latency. WebRTC transport from Windows and packet loss are still open. Chrome 159 on Windows lists H.264 4:4:4 for receiving but reports software decoding only.

"Written" means the code is on this branch and still has to pass a complete session on real hardware. The 30 fps cap above 6.2 MP comes from the Mac encoder; the measured NVENC times leave room for 60 fps on those two cards, but the cap is unchanged until a complete session is tested.
