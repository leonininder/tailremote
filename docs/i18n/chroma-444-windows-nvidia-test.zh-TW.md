# 4:4:4 測試步驟：Windows + NVIDIA

規劃與已測結果：[../chroma-444.md](../chroma-444.md)

**先知道：Windows 主機端已能編譯，編碼在 RTX 5080 和 RTX 4070 Ti 上通過（4K 每格 9.4 與 9.9 ms），第一次遠端連線也已顯示 `H264 4:4:4`；連線中的顏色、格率、掉封包和長時間使用還沒測。**

- **測試 A**：Windows 電腦當「檢視端」，連到已裝本分支版本的 Mac。
- **測試 C**：Windows 電腦當「主機端」，用本分支的程式送出 4:4:4。
- **測試 B**：確認這張 NVIDIA 顯示卡能編出正確的 4:4:4。**RTX 4070 Ti 與 RTX 5080 已通過**，數據見規劃文件。

## 測試 C：Windows 主機端送出 4:4:4

**開始前：Windows 必須登入在實體螢幕上，不能是遠端桌面（RDP）的工作階段。** RDP 中斷後，TailRemote 會顯示「The host is locked」，螢幕名稱可能是 `WinDisc`；RDP 連線中時，螢幕不是接在 NVIDIA 卡上的那一個，不能用來測 4:4:4。在電腦前登入，或在 TailRemote 面板開啟「Remote unlock」（需管理員同意），再從瀏覽器解鎖。「Remote unlock」只接受裝在受保護位置（例如 Program Files）的版本；直接從建置資料夾或 zip 執行的版本會被拒絕，請在電腦前登入。

需要 Git、CMake 3.24 以上、Visual Studio 2022 C++ Build Tools（含 Windows SDK）。在 PowerShell 逐行執行：

```powershell
git clone -b feat/chroma-444 https://github.com/leonininder/tailremote.git; cd tailremote
```

1. 建置：

   ```powershell
   .\windows\build.ps1 -Architecture x64 -UnitTests
   ```

2. 跑全部單元測試：

   ```powershell
   ctest --test-dir "$env:LOCALAPPDATA\TailRemoteBuild\build-x64" -C Release --output-on-failure
   ```

3. 單獨跑 4:4:4 測試，並把 1440p 串流存檔：

   ```powershell
   & "$env:LOCALAPPDATA\TailRemoteBuild\build-x64\Release\test_chroma444.exe" "$env:TEMP\tr444_"
   ```

   每張 NVIDIA 卡會印出 1440p 與 4K 每格的毫秒數。60 fps 需要小於 16.7 ms。再檢查存檔的實際像素（檔名數字換成印出的 adapter 編號）：

   ```powershell
   ffmpeg -y -i "$env:TEMP\tr444_0.h264" -vf "scale=in_color_matrix=bt709:flags=neighbor+accurate_rnd+full_chroma_int,format=rgb24,crop=4:1:600:700" -frames:v 1 -f rawvideo px.rgb; Format-Hex px.rgb
   ```

4. 結束已安裝的官方版 TailRemote（系統匣圖示 → 結束），再啟動本分支版本：

   ```powershell
   & "$env:LOCALAPPDATA\TailRemoteBuild\build-x64\Release\TailRemote.exe"
   ```

5. 開啟直連，並記下網址（含通行碼，不要貼到公開地方）：

   ```powershell
   & "$env:LOCALAPPDATA\TailRemoteBuild\build-x64\Release\tailremote.com" direct on
   ```

6. 在 Mac 的 Chrome 開那個網址，確認有畫面，再於同一分頁改開 `http://<Windows 的 IP>:7444/?chroma=444`。
7. 測完把第 5 步的 `on` 改成 `off`，結束本分支版本，再開回官方版。

| 項目 | 通過標準 |
|---|---|
| 建置與 ctest | 沒有失敗；4:4:4 測試不能顯示 `SKIP NVENC` |
| 存檔像素 | 紅、藍交替（同測試 B） |
| Mac 上的統計資訊 | 顯示 `H264 4:4:4` |
| 退回 | 不加參數時與原本相同；螢幕接在非 NVIDIA 顯示卡時為 4:2:0 |

Mac 內建螢幕是 3024x1964，Windows 若為 3840x2160 會先縮小。比較細字時，先把 Windows 解析度改成 2560x1440。4K 目前上限 30 fps，等第 3 步量到速度再決定是否放寬。

## 測試 A：Windows Chrome 看 Mac

1. Mac 執行，並記下顯示的網址（含通行碼，不要貼到公開地方）：

   ```bash
   ~/Applications/TailRemote.app/Contents/MacOS/TailRemote direct on
   ```

2. 兩台電腦在同一個區域網路。Windows 用 Chrome 開那個網址，確認有畫面。
3. 同一分頁改開 `http://<Mac 的 IP>:7444/?chroma=444`。
4. 打開統計資訊，應顯示 `H264 4:4:4`。若只有 `H264` 或 `H.265`，代表已退回 4:2:0。
5. 在 Mac 畫面放深色底的紅字、藍字，與不加 `?chroma=444` 的畫面比較。
6. Windows Chrome 159 回報 H.264 4:4:4 只能軟體解碼，請同時留意 CPU 使用率。另開 `chrome://webrtc-internals`，記下 `decoderImplementation`、`framesPerSecond`、`framesDropped`、`packetsLost`。
7. 測完關閉直連：

   ```bash
   ~/Applications/TailRemote.app/Contents/MacOS/TailRemote direct off
   ```

Windows 螢幕的實際像素要不少於 Mac（3024x1964），否則畫面會先縮小，看不出差別。螢幕是 2560x1440 時，改看較大的彩色文字，或先把 Mac 解析度調低。

| 項目 | 通過標準 |
|---|---|
| 統計資訊 | 顯示 `H264 4:4:4` |
| 彩色小字 | 邊緣清楚、不暈開 |
| 流暢度 | 接近 60 fps，操作 10 分鐘沒有卡住或破圖 |
| 退回 | 不加參數時與原本相同 |

## 測試 B：NVIDIA 能否編出 4:4:4

需要含 `h264_nvenc` 的 ffmpeg。在 PowerShell 逐行執行：

```powershell
ffmpeg -y -f lavfi -i "color=black:s=2560x1440,format=gbrp,geq=r='255*not(mod(X\,2))':g=0:b='255*mod(X\,2)'" -frames:v 1 pattern.png
```

```powershell
ffmpeg -y -benchmark -loop 1 -framerate 60 -i pattern.png -t 20 -vf "scale=out_color_matrix=bt709:out_range=tv,format=yuv444p" -c:v h264_nvenc -profile:v high444p -preset p4 -tune ull -rc cbr -b:v 40M -bf 0 -color_primaries bt709 -color_trc bt709 -colorspace bt709 nv444.mp4
```

```powershell
ffprobe -v error -select_streams v -show_entries stream=profile,pix_fmt -of csv=p=0 nv444.mp4
```

```powershell
ffmpeg -y -ss 10 -i nv444.mp4 -vf "scale=in_color_matrix=bt709:flags=neighbor+accurate_rnd+full_chroma_int,format=rgb24,crop=4:1:600:700" -frames:v 1 -f rawvideo px.rgb
```

```powershell
Format-Hex px.rgb
```

| 項目 | 通過標準 |
|---|---|
| ffprobe | `High 4:4:4 Predictive,yuv444p` |
| 像素（每 3 個位元組是一點） | 紅、藍交替，例如 `F0 00 0C`、`06 00 FF`；四點都偏紫就是失敗 |
| 編碼速度 | 第二個指令最後一行的 `speed` 大於 `1x` |

有兩張以上的 NVIDIA 顯示卡時，在 `h264_nvenc` 後加 `-gpu 0` 或 `-gpu 1`。ffmpeg 的編號可能和 `nvidia-smi` 相反，請確認實際用到哪一張。

請記下顯示卡型號、驅動版本、Chrome 版本，以及 A、B 的結果。

已驗證範圍：測試 B 的圖樣、檢查指令與判定標準已在 Mac 用 `libx264` 試過，能分辨 4:4:4 與 4:2:0。`h264_nvenc` 那一行已在 RTX 4070 Ti 與 RTX 5080 上跑過。測試 A 還沒做；測試 C 第 1 到 3 步已在 Windows 做過，並已從 Mac 連線看到 `H264 4:4:4`；顏色比較、退回與長時間使用還沒做。
