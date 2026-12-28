# Full-chroma (4:4:4) streaming

繁體中文測試步驟: [i18n/chroma-444-windows-nvidia-test.zh-TW.md](i18n/chroma-444-windows-nvidia-test.zh-TW.md)

4:2:0 video keeps one colour sample per 2x2 pixels, so small coloured text smears. This branch adds an opt-in 8-bit SDR 4:4:4 path. **macOS host to Chrome works. Windows and Linux hosts are planned below and not implemented.**

## Use

Open the viewer with `?chroma=444`. The stats HUD shows `H264 4:4:4` only when the SPS of the running stream says 4:4:4. Without the parameter nothing changes.

The viewer's screen needs at least as many physical pixels as the host display. Otherwise the stream is scaled down first and fine detail is lost regardless of chroma.

## How it works

1. The viewer asks only if the host reports `chroma444`, the browser lists H.264 `f400xx`, and the accepted level fits the native size.
2. The host prefers the `f400xx` payload (`tailrtc_set_prefer_h264_high444`). Default scoring is unchanged.
3. ScreenCaptureKit delivers BGRA instead of NV12. VideoToolbox converts it and encodes High 4:4:4 Predictive.
4. If the encoder refuses the profile, the same payload carries ordinary High 4:2:0.
5. HDR, HEVC and data saver exclude 4:4:4. Frame rate is capped at 60 up to 6.2 MP and 30 above.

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
| 4 | One chroma type through capture and encoder | macOS done |
| 5 | Browser check: receive list plus a real decode | Receive list done; sample decode open |
| 6 | Offer: prefer `f400`, raise level, send `chroma444` | Done |
| 7 | SDP selection and answer for `f400` | Done, shared by all hosts |
| 8 | Host reports the capability; old and new versions still connect | macOS done |
| 9 | Windows: colour conversion without averaging (`DesktopColor.cpp`, `Desktop.cpp`) | Open |
| 10 | Windows capture paths: DXGI, window capture, GDI, lock screen | Open |
| 11 | Windows NVENC backend, `nvEncodeAPI64.dll` from System32 only | Open |
| 12 | NVENC: `chromaFormatIDC = 3`, High 4:4:4, CAVLC, no B-frames, BT.709 tags | Open |
| 13 | Encoder selection by real capability; AMD, Intel and old GPUs stay 4:2:0 | Open |
| 14 | Windows memory layout: the 4:2:0 size `height * 3 / 2` is fixed today | Open |
| 15 | Bitrate, level and frame rate rules | macOS done; low-bandwidth order open |
| 16 | Fallback during a session | Encoder creation done; runaway detection open |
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

Order for Windows: 11, 12, 9, 14, 13, 8, then 10 and 16. NVENC can take ARGB directly, which would avoid most of item 9, but its colour matrix must be measured against the BT.709 tags first.
