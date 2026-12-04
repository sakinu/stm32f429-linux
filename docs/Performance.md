# cellphone 效能現況

這份文件只放**目前**的效能：最新一次的數字、現行的量法，以及仍然成立的分析。每次量完新版本，
就用新數字取代這裡的舊值。

各版本的歷史紀錄放在 `perf-log` 分支，不在開發分支上：

- `perf/History.md`：每版一列的歷史表，以及當時的分析。
- `perf/raw/`：原始輸出。
- `tools/`：量測工具。

用法見該分支的 `perf/README.md`。不切換分支也能看，例如
`git show perf-log:perf/History.md`。

## 現況（`6c72dad`，文字大小 Normal）

板上數字（STM32F429-Discovery，168 MHz）。全部 App 常駐：

| 項目 | 數值 | 量到的版本 |
|---|---|---|
| 換主題（中位數，含約 1.3 s 觸控注入） | 1.87 s | `6c72dad` |
| 桌面滑動幀間隔：中位數 / p90 / 最長 | 91 / 230 / 261 ms（p90 與最長值每次波動大） | `6c72dad` |
| LVGL heap：App 內 / 桌面 | 約 182.6 KB / 約 417.2 KB（池 768 KB），換主題、反覆開關 App 都沒有累積 | `6c72dad` |
| 系統 MemFree：開機 / 桌面 / DOOM 執行中 / DOOM 結束後 | 4,352 / 1,804 / 456 / 1,840 kB（DOOM 兩項每次相差可到約 140 kB） | `6c72dad` |
| 換文字大小（含約 1.1 s 觸控注入與下拉選單收起） | 2.38–2.53 s；非 Normal 時 heap 多約 4 KB，切回 Normal 即釋放 | `01071e4` |
| `lvglsim` text 大小 | 705,021 B | `16bb0ca` |
| 主機：每次換主題（x86，不含繪圖，只適合前後對照） | 約 1.38 ms，357 次 alloc/realloc | `01071e4` |

### App 開啟時間

從按下圖示到新畫面出現，已扣掉注入觸控到第一次反應的約 1.1 s。

| App | 首次開啟（`01071e4`，Camera 為 `16bb0ca`） | 再次開啟（常駐，`f15bd1e`） |
|---|---|---|
| Phone | 約 0.8 s | 約 0.35 s |
| Contacts | 約 1.0 s | 約 0.4 s |
| Messages | 約 0.7 s | 約 0.4 s |
| Calculator | 約 0.75 s | 約 0.35 s |
| Photos | 約 1.2 s（含解碼縮圖） | 約 0.4 s |
| Camera | 約 0.75 s | 約 0.45 s |
| Settings | 約 2.5 s | 未量 |
| Call Log | 約 1.6 s | 約 0.45 s |
| 返回桌面 | 約 0.75 s | |

- Music 有跑馬燈持續翻頁，這個量法量不出開啟時間。
- 再次開啟在 `78f0f0b`、`01071e4` 沒有量（沒有加跑 `+reopen`），表中是最近一次的值。

### 文字大小與字型快取

Settings → Display → Text size：Normal、Small、Large、X-Large。只有內容的字會變
（Contacts、Call Log、Messages、Settings、Music、Photos 縮圖標題），外框固定 Normal 字級
（狀態列、導覽列、標題列、桌面、Dialer、Calculator、鍵盤、鎖定畫面、遊戲、Camera）。

| 字級 px（sm / normal / heading / large / clock） | Normal | Small | Large | X-Large |
|---|---|---|---|---|
| 內容字級 | 12/14/16/22/32 | 11/12/14/20/28 | 14/16/18/26/36 | 16/18/20/28/40 |
| Music 清單：幀數 / 10 s，每幀重新點陣化 | 26，71 | 47，36 | 28，70 | 24，87 |
| Music 播放畫面：幀數 / 10 s，每幀重新點陣化 | 45，35 | 101，2 | 36，49 | 24，85 |
| 開啟再返回一個 App：每幀重新點陣化 | 14–23 | 16–20 | 13–24 | 15–28 |
| 換主題：每幀重新點陣化 | 4 | 2 | 6 | 14 |

全部是 `01071e4` 的數字。桌面、鎖定畫面不受文字大小影響（桌面滑動每幀約 1 個，鎖定畫面 0）。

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

- 一個字重新點陣化約 1.7–2.0 ms。
- **Music 的瓶頸：**
  - Music 兩個畫面約 32% 的時間花在點陣化與快取維護。
  - 約 6% 花在字形尺寸查詢：尺寸快取只有 8 組 × 2 筆，Music 清單 10 s 內失誤 8675 次。
  - 就算快取全部命中，Music 清單每幀仍約 250 ms，其餘時間是繪圖與樣式查詢。
- **快取用量：**
  - Normal 下 12 px、14 px 的快取一直是滿的。
  - 16 px 和 32 px 沒有快取。
- **Music 隨字級變快或變慢：** 快取預算是按字型物件給的固定位元組，字形面積隨 px² 成長。
  Small 時放得下較多字，Music 清單快約 1.8 倍；X-Large 時兩個畫面都只剩約 2.4 fps。
- **播放畫面大幅變快的原因沒有查證：** 降幅大於字形變小能解釋的程度，可能是標題不必再捲動。
- **換主題：** 只需重新點陣化 15 個左右的字，加大快取對換主題幫助不大。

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
- 觸控事件經 UART 注入，約每 0.1 s 一點，所以拖曳階段的幀率受輸入限制。

## 量法

`tools/theme_bench/all_fast.sh VERSION [+doom] [+titlebar] [+reopen] [+font] [+all]`。工具本身
不在開發分支上：`tools/` 被 `.gitignore` 排除，快照放在 `perf-log` 分支。

1. **基本，每次燒錄後（約 9 分鐘）：**
   - 重開機。
   - 開啟全部 App 一輪：記錄 heap 和截圖。
   - 換主題 6 次：在 Settings → Display 輪流選 Olive 和 Dark。經 SWD 輪詢 framebuffer，取最後一次變化的時間，每次之後讀 LVGL 的 TLSF pool。
   - 桌面左右滑 10 次：經 SWD 輪詢 LTDC 的 framebuffer 位址，翻頁一次算一幀。
2. **加跑，改到相關部分時：**
   - `+doom`：走訪時加 DOOM。用於記憶體配置、`LV_MEM_SIZE`、DRM、kernel 的改動。
   - `+titlebar`：標題列測試。排在最後，才不會先開過 Contacts、Messages。
   - `+reopen`：再次開啟的第二輪。用於常駐、show/hide 的改動。
   - `+font`：字型快取（`f_fontcache.py`）。
3. **merge 前：** 用 `+all` 全跑。
4. **專項工具：**
   - `f_textsize.py`：文字大小的切換（輪流 Normal ↔ 各大小）、heap 與各大小的截圖；
     `set SIZE` 只切換，之後可接 `f_fontcache.py` 量該字級的快取。
   - SWO 取樣（`tools/swoprof.py`）：看時間花在哪個函式，要按時間切段看，閒置時間才不會混進平均。

## 量完之後

1. 在開發分支更新這份文件的數字（沒量的項目保留舊值，並在「量到的版本」欄寫出是哪一版）。
2. 在 `perf-log` 分支新增一筆紀錄：
   - 在 `History.md` 加一列。
   - 原始輸出放進 `perf/raw/<項目>-<commit>.txt`。
   - 步驟見 `perf/README.md`。
