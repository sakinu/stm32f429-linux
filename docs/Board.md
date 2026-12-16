# Board

這份文件回答一個問題：**「板子開機後，怎麼操作、除錯和量測，有哪些地雷？」**
建置與燒錄請看 `WorkFlow.md`。

> 文中提到的 `tools/*.py`（共用 console、SWO 取樣、截圖、觸控注入）是本機工具，目前沒有
> 隨 repo 發布。規則與硬體事實不依賴這些工具。

## Console

- USB-UART 轉接器，115200 8N1。shell 是 PID 1（busybox hush），跑在 `/dev/console`，
  `PATH=/root/bin`，程式都在 SD 卡掛載的 `/root`。
- 主機重開機後 `ttyUSB0`/`ttyUSB1` 可能對調，請用 `/dev/serial/by-id/` 的路徑認轉接器。
- STM32 的 USART 沒有 RX FIFO，貼上長指令會掉字。腳本要逐字元送，間隔約 2 ms。

## 板上 shell 的地雷

違反會卡死 console，或讓 PID 1 結束而 kernel panic。

| 不要做 | 後果 | 改用 |
|---|---|---|
| `while read l; do …; done < FILE` | 只有第一次從檔案讀，之後改讀 console，shell 卡住 | `busybox cat FILE`。已卡住時一次送一個 Ctrl-D，看到 prompt 就停 |
| 在 prompt 送 Ctrl-D | PID 1 結束 → panic | 不要送 |
| 前景執行會阻塞的程式 | 沒有 controlling tty，Ctrl-C 無效 | 加 `&`，用 `kill PID` 結束 |
| 直接打 `ps`、`cat` | 沒有 applet symlink | `busybox ps`；`busybox --list` 看有哪些 |

`[ … ]`／`test`、`busybox zcat` 從 musl patch `0025` 起可以用（2026-12-05 燒錄）。之前 FDPIC 的 `setjmp`
會讀錯 `__hwcap` 而執行 FPA 指令，PID 1 用到就 panic，子行程用到也會讓 kernel 卡死。如果 flash 上是更早
的 romfs，這兩件事仍然不能做。

## 記憶體

- no-MMU：每個映射都要實體連續，碎片化會一直累積到重開機。DOOM 結束後若再重開
  `lvglsim`，可能因為配不到連續記憶體而失敗（order-8），這時要 reset。
- page cache 落在當下最小的空閒區塊，nommu 又沒有 compaction，留下的頁會擋住相鄰區塊合併。DOOM 讀過的 WAD
  約 1.7 MB，所以 `lvglsim` 在 DOOM 結束後用 `posix_fadvise(DONTNEED)` 丟掉它（cellphone `0028`，kernel 開
  `CONFIG_ADVISE_SYSCALLS`）；啟動時也丟掉自己執行檔的 page cache（`0029`，nommu 執行時用的是複製出來的那份；DOOM 也一樣，doomgeneric `0013`）；DOOM 結束後也對 `/dev/mmcblk0p1` fadvise，丟掉 WAD 留下的 ext2 metadata（`0030`；kernel 需 linux `0028`，單核心的 `lru_add_drain_all()` 才會放掉 buffer_head LRU 對這些頁的引用）。之後擋住合併的主要是 DOOM 執行時配置的 slab，無法移動。`tools/physmap.py` 經 SWD
  畫出每一頁屬於誰。
- kernel 是 `HZ=100`：`HIGH_RES_TIMERS` 讓 `clock_gettime`、`usleep`、`poll` 逾時不受 HZ 影響，但行程的 CPU 時間
  （`TICK_CPU_ACCOUNTING`，rusage、`/proc/<pid>/stat`）每 10 ms 才取樣一次，要看長一點的區間；kernel 裡的 `msleep` 至少 10 ms。
- `lvglsim` 與 DOOM 都跑在 CCM 的 stack 上，連結時用 `-z stack-size=8192`（cellphone `0031`、doomgeneric `0012`），
  kernel 在 exec 時配置的 SDRAM stack 從 32 KB 降到最小值 8 KB，兩者實際各用約 3.3 KB。
- 量測前一律先 reset，起始條件才會一樣。
- `lvglsim` 閒置 30 秒會自動上鎖。

## 除錯：SWD / SWO

- Linux 閒置時停在 WFI。`DBGMCU_CR.DBG_SLEEP` 沒開的話 HCLK 會停，SWD 連不上。
  `patches/afboot-stm32/` 在 bootloader 設好這個位元；舊 bootloader 斷電後要用
  connect-under-reset 連一次，這會重開 Linux。
- SWO 需要焊上板子的 SB9。PC 取樣週期是 `(POSTPRESET+1) × 1024` cycles（CYCTAP=1）。
- ST-Link V2J17 韌體在高流量下會停止送 trace，只能重插 USB。取樣率約 10k/s、每次 15 秒
  以內較安全。
- 讀報告時先看 sleep 比例：比例高代表在等 I/O、SD 或 vsync，優化程式碼沒有用。低於約 1%
  的項目是雜訊。
- 經 SWD 讀 framebuffer 很慢（約 45 KiB/s），畫面更新中的截圖可能撕裂。
- SWD 也能寫 RAM：`swdpush/` 用它把檔案傳進板上的 `swdrecv`，不必拔 SD 卡（見 `RemoteUpdate.md`）。
  板子可經 ST-Link 拉 NRST 遠端重開，但無法遠端斷電。

## 效能事實（實測）

| 項目 | 數值 |
|---|---|
| 核心時脈 | 168 MHz |
| 從 SDRAM 抓指令 | 約 2.44 cycles/byte（沒有 I-cache） |
| 一次 stack spill | 約 48 cycles，相當於 20 bytes 指令 |
| DOOM 繪圖迴圈搬到內部 SRAM，加上區域變數化 | timedemo 5.64 → 9.35 fps |
| DOOM 的 `I_VideoBuffer` 搬到內部 SRAM | timedemo 9.41 → 10.48 fps |
| DOOM 的 `colormaps` 搬到 CCM（doomgeneric `0009`） | timedemo 10.47 → 11.34 fps |
| DOOM 的 stack 搬到 CCM（doomgeneric `0010`） | timedemo 11.34 → 12.35 fps |
| DOOM 的 zone 快取用滿所有 zone、zone 改成 1 MB（doomgeneric `0011`） | timedemo 13.50 → 16.12 fps |
| kernel `HZ` 1000 → 100（計時中斷每幀 22 → 6 ms） | timedemo 16.29 → 18.45 fps、Music 清單 7.4 → 8.3 fps、換主題 0.60 → 0.52 s |
| 字形尺寸快取（L1）8 → 64 組（cellphone `0032`） | Music 清單 8.3 → 9.3 fps、換主題 0.52 → 0.47 s |
| 字的遮罩混色與單色填滿改用 DMA2D（cellphone `0033`、`0034`） | Music 清單 9.3 → 11.3 fps、換主題 0.47 → 0.45 s |
| cellphone 主迴圈 stack 搬到 CCM（`0026`） | 換主題 0.80 → 0.61 s、App 第一次開啟合計 −23% |

cellphone 換主題、桌面滑動與 heap 的現況、量法和分析見 `Performance.md`，各版本的歷史紀錄在 `perf-log` 分支。

- 動畫中的畫面截圖會有橫線，LCD 上沒有：讀一張約 3.5 s，期間 buffer 已翻頁很多次，讀到的是
  還沒畫完的後台 buffer。先暫停 CPU 再讀就不會有。
- 不要用 `-Os`：當時它讓 DOOM 舊的旋轉迴圈多了 3 個 spill，慢了 18%。旋轉迴圈現在改用 DSP 指令並在 SRAM3 執行（doomgeneric `0014`、`0015`），換編譯參數前要重量。
- 內部 SRAM：Linux 不管理它，user program 直接用固定位址。DOOM 執行時占用兩塊，其他程式要用內部 SRAM 必須避開；
  cellphone 開 DOOM 時 lvglsim 還在背景：
  - SRAM1 `0x20000000`–`0x2000F9FF`（64,000 B）：`I_VideoBuffer`，DOOM 畫的 320×200 8-bit 畫面
    （doomgeneric `0007`）。編譯時加 `-DDOOM_VBUF_SDRAM` 可改回 SDRAM。
  - SRAM3 `0x20020000`–`0x2002FFFF`（64 KB）：DOOM 繪圖迴圈與旋轉迴圈 `I_Rotate` 的程式碼副本（doomgeneric `0004`、`0015`）。程式碼約 0.7 KB，
    但啟動檢查會寫到整塊的最後一個 word。執行時加 `-nosram` 可關閉。
  - 目前沒人用：SRAM1 剩下的部分和 SRAM2（`0x2000FA00`–`0x2001FFFF`）。
  - CCM（`0x10000000`）不能執行程式碼，LTDC 和 DMA 也讀不到。
  - 各塊記憶體分屬哪個匯流排 slave、哪些存取會互相搶，見 `Hardware.md`。
- DOOM 的 fps 有兩種，量法和差異見下方「DOOM 的 fps 量法」。

計時與診斷程式放在 `profiling` 分支的 `cellphone/profiling/`，用法：

```sh
git checkout profiling
git merge <工作分支>
cellphone/profiling/profiling.sh apply
make cellphone-rebuild rootfs-ext2
# 量完後
cellphone/profiling/profiling.sh remove
git checkout <工作分支>
```

## DOOM 的 fps 量法

DOOM 有兩種 fps 數字，意義不同。**比較改動前後用 timedemo**；UART 的每幀統計用來看時間花在哪，
以及實際遊玩的更新率。

### timedemo（A/B 標準）

`tools/scenario_doom.py timedemo [--doom NAME] [--tics 70:245]`：

- 每次從剛開機開始，在 shell 執行 `doomdrm-single -nogui -timedemo demo1`。
- timedemo 重播錄好的 demo1，**每個 gametic 一定畫一幀**，不會補跑 tic。
- DOOM 每 35 個 tic 在 stderr 印一行 `td <gametic> <realtics>`，realtics 是實際經過的時間，單位 1/35 秒。
- 只計算 tic 70→245：fps = 175 × 35 / realtics。前 70 個 tic 是開場便宜的幀，略過不算。
- 每個版本畫的都是同一批 175 幀，重複量的差距在 0.02 fps 內。
- 要固定 gametic 範圍，不要固定秒數，否則快的版本會播到不同的畫面。

### UART 每幀統計

`doomgeneric_drm.c` 的主迴圈每 30 次 `doomgeneric_Tick()` 在 stdout 印一行：

```
DOOM[single] /frame: game=… rot=… pal=… vsync=… total=… us  fps=…  tics=…/frame  cpu=… us (…%)  csw=…/…
```

- fps = 30 / 這 30 次 `doomgeneric_Tick()` 的總時間。
- 時間拆成這幾項：
  - `rot`：`I_FinishUpdate` 的旋轉複製
  - `pal`：調色盤和 CLUT
  - `vsync`：等換頁，單 buffer 版約 0
  - `game`：其餘時間，包含遊戲邏輯和 3D 繪圖
- 從 cellphone 開 DOOM 時，DOOM 的 stdout 繼承自 lvglsim。lvglsim 要用 `>/dev/console` 啟動，
  UART 上才看得到這行。

### 兩者為什麼不同

2026-12-05 用同一個 `doomdrm-single`（doomgeneric `0008`）實測：

| | UART：標題畫面 | UART：遊戲中 | timedemo |
|---|---|---|---|
| fps | 22.2 | 7.9–9.3 | 10.5 |
| 每幀跑幾個 tic | 1.5–1.7 | 2.6–4.3 | 固定 1 |
| 每幀時間 | game 27 + rot 18 ms | game 89–106 + rot 18 ms | 約 95 ms |

1. **每幀的工作量不同（主因）。** 正常遊玩時，遊戲邏輯固定每秒跑 35 tic。畫得慢，下一幀就要先補跑好幾個 tic。
   這是正回饋：畫得越慢，每幀補的 tic 越多，那一幀就更慢。timedemo 固定一幀一個 tic。
2. **畫面不同。** UART 是整段跑下來，每 30 幀取平均，會包含標題畫面、換場和換調色盤。
3. **buffer 數。** 雙 buffer 的 `doomdrm` 每幀還要等 vblank 8–16 ms，UART fps 約 7.5–8.5。

所以 UART 的 fps 要搭配 `tics=` 一起看，不適合用來判斷一個優化有沒有效。
