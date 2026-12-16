# cellphone 效能現況

這份文件只放**目前**的效能：最新一次的數字、現行的量法，以及仍然成立的分析。每次量完新版本，
就用新數字取代這裡的舊值。

各版本的歷史紀錄放在 `perf-log` 分支，不在開發分支上：

- `perf/History.md`：每版一列的歷史表，以及當時的分析。
- `perf/raw/`：原始輸出。
- `tools/`：量測工具。

用法見該分支的 `perf/README.md`。不切換分支也能看，例如
`git show perf-log:perf/History.md`。

## 現況（linux `0028`，文字大小 Normal；App 開啟時間表是 `b641b05` 的）

板上數字（STM32F429-Discovery，168 MHz）。全部 App 常駐：

| 項目 | 數值 | 量到的版本 |
|---|---|---|
| 換主題（中位數，從按下算） | 0.44–0.46 s（中位數 0.45；`0033`–`0034` 前 0.47；`0032` 前 0.52；`HZ=1000` 時 0.60；同時段交替量的基準 `926f0f8` 0.80 s） | `0034`、kernel `HZ=100` |
| 桌面滑動幀間隔：中位數 / p90 / 最長 | 45 / 77 / 163 ms（`0033`–`0034` 前 44 / 92 / 168；`0032` 前 46 / 77 / 165；`HZ=1000` 時 46 / 123 / 198；CCM 前 77 / 168 / 251） | `0034`、kernel `HZ=100` |
| Music 清單（標題跑馬燈）：幀率 | 11.25–11.35 fps（交替量：只有 `0033` 10.85–10.95，兩者都沒有 9.26–9.36；`0032` 前 8.3–8.4；`HZ=1000` 時 7.4；`ca4d8e5` 5.3–5.9 fps） | `0034`、kernel `HZ=100` |
| Music 播放畫面 | 每秒更新一次（進度與時間） | `037d3f1` |
| LVGL heap：在桌面 / 全部常駐 / 峰值 | 36.9 KB / 142 KB / 225 KB，`0032` 的 L1 表另加約 5.5 KB（池 384 KB，mmap 在 SDRAM bank 2）。桌面快照與相片檢視的解碼圖在 heap 外的 3 × 128 KB 大緩衝區 | linux `0028` |
| lvglsim 主迴圈 stack（CCM） | 最深約 10.2 KB／32 KB（`tools/ccm/stack.py`） | `b641b05` |
| 系統 MemFree：開機 / 桌面 / DOOM 執行中 / DOOM 結束後 | 4,412–4,424 / 2,796–2,820 / 468–548 / 3,408–3,448 kB（kernel 縮小前 4,300–4,336 / 2,676–2,708 / 468–576 / 3,308–3,324；`0029` 前桌面 1,764–1,768；`0028` 前 DOOM 結束後 1,460–1,564）。DOOM 結束後 page cache（不含 DRM）11–15 頁，使用中 buffer_head 2 個（superblock／GDT）：lvglsim 對 `/dev/mmcblk0p1` fadvise，linux `0028` 讓它放得掉 buffer_head LRU（之前 26–32 頁，其中 15 頁是 LRU 留住的 WAD indirect block）。最大連續空閒 512 KB–1 MB，4 次都沒有配置失敗（`0030` 前 6 次裡 5 次 256 KB、1 次 order-7 配置失敗）。DOOM 執行中最大連續空閒 256 KB。doomgeneric `0011` 後 1 次：DOOM 執行中 484、結束後 3,384 kB，結束後最大連續空閒 1 MB。兩者 SDRAM stack 改 8 KB 後（cellphone `0031`、doomgeneric `0012`）1 次：桌面 2,840、DOOM 執行中 576、結束後 3,448 kB | cellphone `0031` |
| kernel 大小 | xipImage 1,263,925 B，flash 剩約 188 KB（縮小前 1,453,719 B、約 2.4 KB） | linux `0028` |
| 換文字大小（從按下算，含下拉選單收起） | 切回 Normal 0.94–1.00、Small 1.00–1.05、Large 0.96–1.02、X-Large 1.01–1.06 s（基準 1.30–1.34 / 1.38–1.41 / 1.33–1.36 / 1.36 s）。結果裡的 `CLOCK` 是狀態列時鐘的翻頁，不算 | `b641b05` |
| `lvglsim` text 大小 | 706,490 B；bss 5.2 KB | `b641b05` |
| DOOM timedemo（tic 70→245） | 21.80 fps（3 次相同）。`I_FinishUpdate` 的旋轉每幀 2.23–2.30 ms：改用 DSP 指令 `UXTB16`／`PKHBT`／`PKHTB`（內迴圈 158 → 100 bytes，doomgeneric `0014`）並搬進 SRAM3 執行（`0015`）。同條件交替量：`0014` 前 18.23–18.28 fps、旋轉 11.16–11.25 ms，`0014` 後 19.32 fps、8.17–8.24 ms。之前記錄的 18.45 fps（2 次相同；kernel `HZ=1000` 時 16.29；DOOM 啟動時丟掉自己執行檔的 page cache 前 16.12–16.16，doomgeneric `0013`）：DOOM 的 zone 改成 1 MB（拿不到時分成較小的 zone），`Z_Malloc` 先用所有 zone 的空位才丟快取。常駐與關卡資料約 420–460 KB，其餘當快取；給 1.25 MB 時 demo1–3 都沒有比較快（doomgeneric `0011`，之前 13.49–13.52）。kernel 縮小後 DOOM 的 text（`0x9038_0000`，bank 1）與 data（`0x9070_0000`，bank 3）落在不同 bank，見 perf-log「pageblock」的 bank 掃描（更早 12.35；stack 放 CCM 前 11.34，`colormaps` 放 CCM 前 10.47 fps） | doomgeneric `0015` |
| 主機：每次換主題（x86，不含繪圖，只適合前後對照） | 約 1.38 ms，357 次 alloc/realloc | `01071e4` |

### App 開啟時間

從按下到最後一次翻頁，按下後約 0.07 s 第一次翻頁（按下的回饋）。下表是 2026-12-10 同一時段的交替量測，每次重開機：
基準 `926f0f8` 一次；`0026`（stack 放 CCM）三次；`0026`+`0027` 兩次，加上 `b641b05` 的最終一次：

| App | 首次 基準 | 首次 `0026` | 首次 `b641b05` | 再次開啟（常駐）基準 | 再次 `b641b05` |
|---|---|---|---|---|---|
| Phone | 0.78 s | 0.58–0.60 s | 0.56–0.59 s | 0.25 s | 0.20–0.21 s |
| Contacts | 0.93 s | 0.70–0.71 s | 0.71–0.74 s | 0.26 s | 0.20–0.23 s |
| Messages | 0.60 s | 0.44–0.47 s | 0.46–0.47 s | 0.24 s | 0.19–0.21 s |
| Calculator | 0.69 s | 0.52–0.55 s | 0.53–0.54 s | 0.27 s | 0.21–0.22 s |
| Photos | 1.17 s（含解碼縮圖） | 0.97–0.99 s | 0.97–0.99 s | 0.82 s（縮圖每次開啟重新解碼） | 0.69–0.72 s |
| Camera | 0.72 s | 0.54–0.55 s | 0.53–0.55 s | 0.31 s | 0.24–0.26 s |
| Settings | 2.54 s | 1.93–1.95 s | 1.88–1.93 s | 0.21 s | 0.15–0.17 s |
| Call Log | 1.53 s | 1.13–1.16 s | 1.12–1.14 s | 0.27 s | 0.22–0.24 s |
| 合計 | 8.96 s | 6.85–6.94 s | 6.82–6.92 s | 2.63 s | 2.17–2.21 s |

- **最新（`0034`，單次）：** 首次開啟合計 5.59 s（`0033` 前 5.73 s；Phone、Photos 被時鐘換分鐘蓋到，取 App 自己的換頁），關閉 0.31–0.36 s（之前 0.34–0.39 s）。
- **kernel `HZ=100`（單次）：** 首次開啟合計 5.88 s（`HZ=1000` 時同一天 6.79 s）；再次開啟沒有重量。
- **linux `0028`（單次）：** 首次開啟合計 6.82 s、再次開啟合計 2.20 s（`0c506ad` 同一晚 6.72 s、2.25 s），在開機之間的變動內。
- **`0026` 把主迴圈的 stack 搬到 CCM，所有 UI 操作快約 23–25%。** stack 原本在 SDRAM，每次 spill、區域變數和
  call frame 都要和取指令搶 S-bus 與 SDRAM（而且常和 `.text` 同 bank，會關掉取指令要用的 row）。CCM 走 D-bus，
  和取指令平行。滑動中位數 77 → 46 ms。分析與做法見 `Hardware.md`「CCM 的用法規劃」。
- **`0027`（`lv_global_t` 放 CCM）效果很小。** 交替量時換主題 0.61 → 0.58–0.59 s、首次開啟合計 6.94 → 6.82–6.84 s，
  但最終一次（同一個 binary）是 0.61 s、6.92 s，和開機之間的變動一樣大。
- **heap 的 bank（`0025`）仍然成立：** `ca4d8e5` 的 heap 和 `.text` 同 bank 時慢約 10%，改成 mmap 在 bank 2 後恢復
  （perf-log `551a036`）。
- Music 有跑馬燈持續翻頁，這個量法量不出開啟時間。
- 同一個 App 重跑一次就會差 ±10–30 ms。比較兩個版本要用同一段時間內交替量（見「量法上的陷阱」）。

### 文字大小與字型快取

Settings → Display → Text size：Normal、Small、Large、X-Large。只有內容的字會變
（Contacts、Call Log、Messages、Settings、Music、Photos 縮圖標題），外框固定 Normal 字級
（狀態列、導覽列、標題列、桌面、Dialer、Calculator、鍵盤、鎖定畫面、遊戲、Camera）。

| 字級 px（sm / normal / heading / large / clock） | Normal | Small | Large | X-Large |
|---|---|---|---|---|
| 內容字級 | 12/14/16/22/32 | 11/12/14/20/28 | 14/16/18/26/36 | 16/18/20/28/40 |

字型快取（`0017`）的大小是四種文字大小各自用到的字形取最大再加 10%，所以每個字級都裝得下全部
字形。Normal 下 `ca4d8e5` 量到換主題、Music 兩個畫面、鎖定畫面都不再重新點陣化（Music 清單 10 s 內
0 個，`037d3f1` 1 個），只有 App 第一次開啟時點陣化第一次用到的字；其他文字大小在 `0017` 之後沒有量。

## 仍然成立的分析

### 換主題的時間花在哪（`42f6517` 的 SWO，`f15bd1e` 更新）

觸控注入結束後忙碌約 1.18 s，主要類別：

- display 事件分派約 420 ms，`f15bd1e`（`0011`）後降到約 50 ms。
- 文字量測與 label 排版約 185 ms。
- kernel 約 180 ms。
- 樣式查詢約 140 ms。
- 物件事件約 120 ms。
- 繪圖與字形點陣化約 80 ms。

主機上每次換主題約 354 次 alloc/realloc（約 13.9 KB，換完大多釋放）：

- 280 次是 `lv_theme_default_init()` 重設 LVGL 預設主題的樣式，每個屬性 realloc 一次。
- 其餘是 label 在 display 註冊回呼，以及 grid 與 flex 排版的暫存。

### 字型快取

- 一個字重新點陣化約 1.7–2.0 ms，所以快取裝不下時代價很大（`0017` 之前 Music 清單每幀重新點陣化約
  70 個字，只有約 2.6 fps）。
- `0017` 的快取合計約 34 KB。`tools/theme_bench/f_fontcache.py` 每段會印出各字級快取的用量
  （`fill`），字型或 UI 的字變多時，用它確認還裝得下。
- 字形尺寸快取（L1）是整個行程共用的 2-way 表，每組 100 B。`0032` 從 8 組改成 LVGL 預設的 64 組（heap 多約 5.5 KB），
  Music 清單每 10 s 的字形尺寸查詢失誤 16,600 → 1,560 次（43% → 3.7%），換主題 693 → 184 次。

### Music 清單每幀的時間（現況）

SWO 取樣只算 Music 清單（自動上鎖前約 10 s），按類別拆每幀：

| 類別 | `HZ=1000`、L1 8 組（7.4 fps） | `HZ=100`、L1 8 組（8.3 fps） | `HZ=100`、L1 64 組（9.3 fps） | DMA2D（`0034`，11.3 fps） |
|---|---|---|---|---|
| 畫像素 | 34 ms | 34 ms | 33 ms | 13 ms |
| 字形 | 28 ms | 29 ms | 18 ms | 19 ms |
| 走訪與 draw task | 16 ms | 16 ms | 16 ms | 16 ms |
| 樣式查詢 | 14 ms | 14 ms | 13 ms | 13 ms |
| 物件事件 | 7 ms | 7 ms | 7 ms | 7 ms |
| kernel | 22 ms | 6 ms | 6 ms | 5 ms |
| TLSF、鏈結串列、其他 | 9 ms | 9 ms | 9 ms | 9 ms |
| blur 檢查 | 4 ms | 4 ms | 4 ms | 4 ms |
| 合計 | 135 ms | 120 ms | 108 ms | 89 ms |

- kernel 的 22 ms 有一半以上是每毫秒一次的計時中斷；`HZ=100` 後剩 6 ms。
- 字形查詢的 `vec_get_glyph_dsc_cb` 每幀 11.1 → 2.6 ms（L1 64 組）。
- `0032` 時最大的是畫像素：`lv_draw_sw_blend_color_to_rgb565` 18 ms（字的 A8 遮罩混色約 13 ms、單色填滿約 4.6 ms）、`lv_color_16_16_mix` 5 ms。
  每幀約 171 個字（平均 68 px），CPU 每像素約 145 cycles：程式碼從 SDRAM 抓指令，逐像素的迴圈很貴。
- `0033`：軟體繪圖的遮罩混色改成一次 DMA2D 傳輸（前景是字型快取裡的 A8 點陣，不複製），`0034`：單色填滿（≥ 64 px）
  也交給 DMA2D，且不等傳輸完成，CPU 先去處理下一個字。DMA2D 函式每幀 1.6 ms（多半是等上一個字），CPU 混色剩 0.55 ms。
  畫面和 CPU 版每個色版最多差 1 LSB（四捨五入不同）。板上小測試 `tools/dma2dbench/`：72 px 的字 CPU 119 µs、DMA2D 10.7 µs。
- 現在最大的是字形走訪與查詢、走訪與 draw task、樣式查詢，都是 CPU 的邏輯，不是像素。

### Music 清單每幀的時間（`037d3f1`）

清單的 8 個標題同時在跑馬燈，每幀有 7–8 塊髒區（每列標題一塊）。SWO 取樣按類別拆每幀 168 ms
（同一個 binary 以 `LV_MR=0` 關閉時為 215 ms）：

| 類別 | 關閉 | 開啟 |
|---|---|---|
| 字形（查詢、點陣快取、逐字走訪） | 37 ms | 38 ms |
| 畫像素（混色、DMA2D、memset） | 34 ms | 35 ms |
| kernel（計時中斷、DRM 翻頁） | 34 ms | 27 ms |
| 走訪與 draw task（裁切、分派） | 26 ms | 21 ms |
| 樣式查詢 | 41 ms | 20 ms |
| 物件事件 | 23 ms | 10 ms |
| 失效時的 blur 檢查 | 4 ms | 5 ms |
| 其他（TLSF、鏈結串列等） | 16 ms | 12 ms |

- **樣式查詢、物件事件：** LVGL 沒有樣式的解析結果快取，每畫一個物件都重新查一次
  樣式。`0019` 之前每塊髒區各從螢幕走訪一次整棵樹，同一個清單容器、捲軸會被畫 7–8 次（每幀約 150 次
  物件重畫、3,900 次樣式查詢）。kernel 占的比例不變（約 16%），每幀變短所以分到的時間少了。
- **字形查詢：** `0018` 讓一行超過裁切範圍右緣就停止，右側看不到的字不再查字形，每幀字形查詢
  548 → 381 次。左側捲出去的字仍會查（每幀約 158 次）。
- **畫像素：** 混色與 DMA2D 的時間在 `0018`、`0019` 前後不變。
- **blur 檢查約 6 ms：** 每次標記髒區，`obj_invalidate_area_internal()` 都會走訪整個螢幕和各 layer
  的物件，看有沒有設了 blur 的物件要一起失效（`blur_walk_cb`、`has_blur`）。cellphone 沒有用 blur，
  這段全是白工，還沒改。
- **播放畫面：** 每秒一次更新，CPU 約 85% 閒置；開啟 multi-rect 後忙碌時間 1.51 → 1.43 s / 10 s。

`0019` 的 multi-rect 重畫：髒區先依「最上層完全蓋住它的物件」（重畫起點）分組，起點相同的一組只走訪
一次，走訪時跳過不碰到任何一塊髒區的物件，draw task 再到各塊髒區內各執行一次（髒區先切成互不重疊，
半透明的字才不會混色兩次）。主機上 Music 清單、全部 UI 四種文字大小、DPI 130 與 94、單雙 buffer 的
畫面 hash 都與關閉時相同。

同一個 binary 以 `LV_MR=0` 與預設開啟交替量（關、開、關、開）：開 App 首次差 +3 ms、重開約 +1 ms，
換主題、滑動、heap 都相同。Music 清單 4.6 → 6.1 fps。

### 記憶體配置（`926f0f8`）

LVGL heap 只放物件、樣式、字型快取與繪圖暫存。heap 本身由 `0025` 用 mmap 配置：mmap 到的位置若和程式碼
同一個 SDRAM bank 就再 mmap 一次（最多 6 次，優先要 bank 2），所以不占 lvglsim 的 bss。整個螢幕大小的點陣圖放在 heap 外的三個 128 KB 大緩衝區
（`0021`）：

- **配置方式：** 一次 mmap 384 KB。no-MMU 的 kernel 從一個 512 KB 的 buddy 區塊切出來，多的 128 KB 還回去，
  所以前 256 KB 與後 128 KB 各是一個 buddy 區塊。
- **誰在用：**
  - 桌面：目前頁與左右頁的快照（117 KB），第 `p` 頁放第 `p % 3` 個緩衝區。目前只有兩頁。
  - 相片檢視：目前與左右張的解碼圖（124 KB），第 `i` 張放第 `i % 3` 個。
  - 兩者不會同時存在。從相片檢視直接回桌面時，檢視畫面要等返回動畫結束（約 270 ms）才刪除，
    桌面會等到緩衝區空出來再建快照。
- **DOOM：** 啟動前 munmap，連續的 256 KB + 128 KB 交給 kernel；結束後再 mmap。
  - mmap 失敗（記憶體碎片化）時，改成三個緩衝區各自 mmap。
  - 某個緩衝區拿不到時，桌面那一頁改為即時繪製，相片檢視改為從檔案邊讀邊畫。
- **Photos 縮圖（`0022`）：** 只在 Photos 顯示時解碼，隱藏時釋放（6 × 11 KB）。代價是每次開啟多約 0.5 s。

- **CCM（`0026`、`0027`）：** 主迴圈 stack 在 `0x1000_0000` 起的 32 KB，`lv_global_t` 在 `0x1000_8000`；
  DOOM 的 stack 在 `0x1000_C000`–`0x1000_DDFF`、`colormaps` 在 `0x1000_DE00`（doomgeneric `0009`、`0010`）。分區見 `Hardware.md`。

heap 由 768 KB 改為 384 KB（`0023`），lvglsim 的總記憶體不變。`CELLPHONE_KEEP_SCREENS` 的門檻也從
512 KB 降到 384 KB。各情境的 heap（`tools/theme_bench/f_mempool.py`）：

| 情境 | 使用中 | 峰值 | 最大空閒 |
|---|---|---|---|
| 開機鎖定畫面 | 29.7 KB | 30.7 KB | 350 KB |
| 全部 App 常駐，在桌面 | 142.9 KB | 146.4 KB | 212 KB |
| 相片格狀（含縮圖） | 213.9 KB | 231.2 KB | 148 KB |
| 相片檢視回桌面 | 148.7 KB | 235.3 KB | 212 KB |
| X-Large，在桌面 | 169.5 KB | 170.8 KB | 199 KB |

### 畫面不能用 skew

SW 繪圖單元不支援 skew。用了 skew 的物件，LVGL 仍會配置一個 ARGB transform layer 並畫進去，但沒有
繪圖單元接手合成，所以畫面上看不到，layer 裡的 draw task 也不會釋放（`0014` 之前 Camera 每次開啟
在板上漏約 380 B）。旋轉和縮放可以用，但同樣要配置 transform layer，代價高。

要畫傾斜的形狀，就在繪製回呼裡用矩形加三角形拼出來（`0015` 的 Camera 道路與反光）：

- 從桌面重開 Camera（整頁一幀）：沒有道路與反光 1.481 s，加上後 1.516 s（+35 ms）；原本的 skew
  版本 1.523 s，而且什麼都沒畫出來。
- 主機上拆開看，增加的時間約三分之二來自反光：約 2 萬個像素以 10% 透明度混色，加上斜邊逐列算遮罩。
- 只有取景框整片重畫時才有這個成本（開啟、換主題、快門閃光），停在 Camera 畫面不動時沒有。

`tools/theme_bench/f_leak.py` 反覆開關 App 並讀桌面的 heap，檢查有沒有累積；`f_vf.py N reopen`
量重開 Camera 的時間。

### 量法上的陷阱

- 開啟時間取窗口內最後一次翻頁。狀態列時鐘每分鐘重畫一次，落在窗口內就會多算。
  - 工具會比對窗口前後的時鐘像素，有重畫的值標 `CLOCK`，不計入中位數。
  - `f_textsize.py` 也有這個比對（`01071e4` 起）。
- 換主題的時間會隨 `lvglsim` 當時的狀態變動，所以比較版本時要用同樣的步驟（重開機 → 走訪 → 量）。
- 觸控事件約每 0.1 s 一點，所以拖曳階段的幀率受輸入限制。
- **量測工具以 `037d3f1` 為分界更新過**（`perf-log` 上「新量測工具」那筆紀錄）：觸控改經 SWD 注入
  （`/root/bin/swdtouch`），換主題、換文字大小、開啟時間都從按下算；heap 只讀 TLSF free list。
  之前經 UART 注入，換主題含約 1.06 s 送到按下的時間，拖曳期間每秒約 500 次 RX 中斷也拉長幀間隔
  （92 / 214 / 307 ms）。分界前後的數字不能直接比，之後的分析都以新工具為準。`SWDTOUCH=0` 仍走 UART。
- 板子狀態會隨時間漂移：同一個 binary 隔兩小時，換主題從 1.85 s 變成 1.90 s。小於約 20 ms 的差異，
  要用同一個 binary 加開關、在同一段時間內交替量（例如 `LV_MR=0`），不能拿不同時段的結果直接比。
- 截圖是 lvglsim 還在畫時經 SWD 讀 framebuffer，可能讀到畫一半的畫面（例如綠色帶狀）。要比對畫面時，
  先 `busybox kill -STOP <pid>` 暫停 lvglsim 再截圖。
- 板子的 DPI 是 94（DRM 由面板寬 65 mm 算出），排版與主機預設的 130 不同；主機上要和板子比畫面時用
  DPI 94。

## 量法

`tools/theme_bench/all_fast.sh VERSION [+doom] [+titlebar] [+reopen] [+font] [+all]`。工具本身
不在開發分支上：`tools/` 被 `.gitignore` 排除，快照放在 `perf-log` 分支。

1. **基本，每次燒錄後（約 5 分鐘；`+all` 約 11 分鐘）：**
   - 重開機。
   - 開啟全部 App 一輪：記錄 heap 和截圖。
   - 換主題 6 次：在 Settings → Display 輪流選 Olive 和 Dark。經 SWD 輪詢 framebuffer，取最後一次變化的時間，每次之後讀 LVGL 的 TLSF heap（只讀 free list，約 0.1 s；used 取 LVGL 的 `cur_used`）。
   - 桌面左右滑 10 次：經 SWD 輪詢 LTDC 的 framebuffer 位址，翻頁一次算一幀。
2. **加跑，改到相關部分時：**
   - `+doom`：走訪時加 DOOM。用於記憶體配置、`LV_MEM_SIZE`、DRM、kernel 的改動。
   - `+titlebar`：標題列測試。排在最後，才不會先開過 Contacts、Messages。
   - `+reopen`：再次開啟的第二輪。用於常駐、show/hide 的改動。
   - `+font`：字型快取（`f_fontcache.py`）。
3. **merge 前：** 用 `+all` 全跑。
4. **前置：** 觸控經 SWD 注入，板上要有 `/root/bin/swdtouch`（`tools/swdtouch/build.sh`，再用
   `swdpush/swdpush.py tools/swdtouch/build/swdtouch:/root/bin/swdtouch` 放上 SD 卡）。
5. **專項工具：**
   - `f_textsize.py`：文字大小的切換（輪流 Normal ↔ 各大小）、heap 與各大小的截圖；
     `set SIZE` 只切換，之後可接 `f_fontcache.py` 量該字級的快取。
   - SWO 取樣（`tools/swoprof.py`）：看時間花在哪個函式，要按時間切段看，閒置時間才不會混進平均。
6. **kernel：** 量之前用 `tools/kernels.py which` 確認板上跑的是哪一顆存檔的 kernel。比較不同 kernel
   時，用 `tools/kernels.py flash <KEY>` 切換，不重新 build；`physmap`、`swoprof` 設 `KERNEL=<KEY>`
   才會用對的符號（見 `WorkFlow.md`「Kernel 存檔」）。

## 量完之後

1. 在開發分支更新這份文件的數字（沒量的項目保留舊值，並在「量到的版本」欄寫出是哪一版）。
2. 在 `perf-log` 分支新增一筆紀錄：
   - 在 `History.md` 加一列。
   - 原始輸出放進 `perf/raw/<項目>-<commit>.txt`。
   - 步驟見 `perf/README.md`。
   - commit 會帶 `Measured-on: <開發 commit>` 和 `Kernel: <kernel 存檔的 KEY>` 兩個 trailer。
