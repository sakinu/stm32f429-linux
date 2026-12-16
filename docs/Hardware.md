# Hardware

這份文件回答一個問題：**「STM32F429 上哪些記憶體存取會在匯流排上互相搶，資料該放哪裡才不會搶？」**
板子的操作與量測請看 `Board.md`。

資料來源：`datasheet/DS_stm32f427vg.pdf` §3.7 Figure 5、§5 Figure 19；連線關係與仲裁取自 RM0090 §2、
AN4031、AN4861（見文末）。本文的衝突分析是依文件推論，除了「效能事實」引用的數字，都還沒在板子上實測。

## 匯流排怎麼接

Bus matrix 是 master × slave 的交叉開關（32-bit multi-AHB）。

- **Master（10 個）**：CPU 的 I-bus、D-bus、S-bus，DMA1 memory、DMA2 memory、DMA2 peripheral、
  Ethernet DMA、USB OTG HS DMA、LTDC、DMA2D。
- **Slave（8 個）**：Flash ICode、Flash DCode、SRAM1、SRAM2、SRAM3、AHB1（含 APB1/APB2）、AHB2、FMC。
- 不同 master 打**不同 slave** 時可以同時進行。
- 多個 master 打**同一個 slave** 時用 round-robin 輪流，沒有可設定的優先權（DMA 的 stream priority
  只在 DMA 內部的 stream 之間有效，不影響 bus matrix）。
- 一個 master port 同一時間只做一筆。CPU 經 S-bus 的取指令和資料存取會互相排隊，
  即使目標是不同 slave 也一樣。

## 位址 → slave 對照

判斷會不會衝突，要看位址落在哪個 **slave**，不是看位址是否相鄰。

| Slave | 位址 | 誰能存取 | 備註 |
|---|---|---|---|
| Flash ICode / DCode | `0x0800_0000`–`0x081F_FFFF`（alias 在 `0x0000_0000`） | CPU I/D-bus；DMA2、Ethernet、USB HS、LTDC、DMA2D | kernel XIP 在這裡；DMA1 不能讀 flash |
| CCM（64 KB） | `0x1000_0000`–`0x1000_FFFF` | **只有 CPU D-bus** | 不在 bus matrix 上，永遠不會被搶；不能執行程式碼，LTDC/DMA 讀不到 |
| **SRAM1**（112 KB） | `0x2000_0000`–`0x2001_BFFF` | CPU S-bus、所有 DMA 類 master | 一整塊是**一個** slave |
| **SRAM2**（16 KB） | `0x2001_C000`–`0x2001_FFFF` | 同上 | 獨立 slave |
| **SRAM3**（64 KB） | `0x2002_0000`–`0x2002_FFFF` | 同上 | 獨立 slave |
| AHB1 | `0x4000_0000`–`0x4007_FFFF`（APB1 `0x4000_xxxx`、APB2 `0x4001_xxxx`、AHB1 `0x4002_0000`起） | CPU S-bus、DMA2 peripheral port | APB1、APB2 共用這個 slave |
| AHB2 | `0x5000_0000`–`0x5006_0BFF`（USB OTG FS、DCMI、RNG…） | CPU S-bus、DMA2 peripheral port | |
| **FMC** | `0x6000_0000`–`0xDFFF_FFFF`（外部記憶體 + FMC 暫存器） | CPU I/D/S-bus、DMA1/2、Ethernet、USB HS、LTDC、DMA2D | 整個 FMC **只有一個** slave，SDRAM 的所有 bank 都會互相搶 |

DMA1 的 peripheral port 不經過 bus matrix，直接接到 APB1 bridge。所以 DMA1 不能做 memory-to-memory，
只能服務 APB1 的周邊。這是依 AN4031 的架構圖，RM0090 §2 沒有逐字寫出來。

## 這塊板子的 SDRAM 走哪條匯流排

- afboot-stm32（`stm32f429i-disco.c`）設定 `SYSCFG_MEMRMP.SWP_FMC = 1`，把 Discovery 接在 SDRAM bank 2
  （原本 `0xD000_0000`）的 8 MB SDRAM 換到 `0x9000_0000`。device tree 是 `memory@90000000`。
- `0x9000_0000` 不在 code region（`0x0000_0000`–`0x1FFF_FFFF`）內，所以 **CPU 從 SDRAM 抓指令走
  S-bus**，不走 I-bus。
- 只有 `MEM_MODE` 能把 FMC 對映到 `0x0`，而且只限 NOR bank 1 或 SDRAM bank 1。Discovery 的 SDRAM
  接在 bank 2，所以沒辦法改走 I-bus。

## 會衝突的地方

依嚴重程度排序。

### 1. SDRAM（FMC slave）：最擁擠

`0x9000_0000` 起的 8 MB 同時要服務四件事：

| Master | 在做什麼 |
|---|---|
| CPU S-bus | 抓 user program 的指令（lvglsim、DOOM 不在 SRAM 的部分），以及 heap、stack 的讀寫 |
| LTDC | 依 pixel clock 持續讀 framebuffer，晚到就 underrun |
| DMA2D | LVGL 的填色、合成，以及軟體繪圖的字形混色與單色填滿（cellphone `0033`、`0034`） |
| DMA2（SDIO） | SD 卡讀寫的資料 buffer 也在 SDRAM |

這四個 master 在同一個 slave 上 round-robin，而 SDRAM 本身延遲高。這是 user program 慢的
主因之一（`Board.md`：從 SDRAM 抓指令約 2.44 cycles/byte）。

- LTDC 每次讀 64 byte，bus matrix 不允許 burst 跨過 1 KB 邊界。每行長度不是 64 byte 的倍數時，
  burst 會被拆開，SDRAM 頻寬就不夠，可能 underrun（AN4861）。
- 一般建議 framebuffer 放內部 SRAM，但 240×320 RGB565 一張就要 150 KB，放不進任何一塊 SRAM。

### 2. CPU 的 S-bus：自己跟自己排隊

程式在 SDRAM 執行時，取指令、讀寫 SRAM、讀寫周邊全都走 S-bus，只能一筆一筆做。
把資料搬到 SRAM 可以避開 LTDC/DMA2D 的競爭，但 CPU 這端仍然要排隊。程式碼放在 SRAM 也一樣
走 S-bus（SRAM1 只有在 `MEM_MODE` 對映到 `0x0` 時才能走 I-bus，Linux 用的是 flash 對映，所以不能用）。

### 3. 內部 SRAM：切成三個 slave

- SRAM1 的 112 KB 是**一個** slave。兩個 master 同時存取 SRAM1 的不同位置，一樣要輪流。
- 想讓 DMA 和 CPU 平行工作，就把雙方的 buffer 分到不同塊。邊界在 `0x2001_C000`（SRAM1/SRAM2）
  和 `0x2002_0000`（SRAM2/SRAM3）。
- DOOM 現在的配置：`I_VideoBuffer` 在 SRAM1，繪圖迴圈與旋轉迴圈在 SRAM3，LTDC 讀的 framebuffer 在 SDRAM。
  三者是不同 slave，彼此不搶，這和搬到 SRAM 後 fps 提升的結果一致（數字見 `Board.md`）。
- SRAM2（16 KB）目前沒人用，是最乾淨的獨立 slave。

### 4. 周邊（AHB1 slave）

- APB1、APB2 和 AHB1 周邊（GPIO、DMA 暫存器、RCC…）共用一個 slave。CPU 輪詢周邊暫存器時，
  會和 DMA2 peripheral port 搬周邊資料（例如 SDIO 在 APB2 `0x4001_2C00`）互相搶。
- APB 的 8/16-bit 存取會被轉成 32-bit 存取。

### 5. Flash

- kernel XIP 時，CPU 經 I-bus 抓指令、經 D-bus 讀 literal pool / `.rodata`。
- DMA2、LTDC、DMA2D 等 master 讀 flash 時，會和 CPU 的 D-bus 搶 DCode。目前沒有 DMA 讀 flash，影響可忽略。

### 不會衝突的

- **CCM**：只有 CPU D-bus 能存取，適合放 CPU 專用、頻繁讀寫的資料（例如 stack、查表）。
  缺點：不能執行程式碼，DMA、LTDC、DMA2D 也讀不到。Linux 開機時會關掉它的時脈（kernel `0023` 修正），用法見下一節。

## CCM 的用法規劃

CCM 是 `0x1000_0000` 起的 64 KB。「適合放什麼」的前三項已實作（cellphone `0026`、`0027`，doomgeneric `0009`），
量到的效果寫在各項；第 4 項還沒做。

### 時脈：Linux 開機時會關掉它，kernel `0023` 讓它保持開著

- 2026-12-09 在板上讀 `RCC_AHB1ENR`（`0x4002_3830`）得到 `0x008007ff`，bit 20 `CCMDATARAMEN` 是 0。
- reset 時這個 bit 預設是 1。Linux 的 `clk-stm32f4.c` 把它註冊成 gate `ccmdatam`，flags 是 0，
  device tree 裡也沒有人用它，所以開機時 `clk_disable_unused` 把它關了。
- kernel patch `0023` 給這個 gate 加上 `CLK_IGNORE_UNUSED`，開機後時脈保持開著。
- Linux 不管理 CCM：device tree 的 memory 只有 `0x9000_0000` 那 8 MB。沒有 MPU，
  user program 用固定位址存取，和 SRAM1–3 一樣，要自己協調誰用哪一段（`Board.md`「內部 SRAM」）。

考慮過的做法：

| 做法 | 評估 |
|---|---|
| `ccmdatam` gate 加 `CLK_IGNORE_UNUSED`（**採用，`0023`**） | 只是一個 flag，kernel 不變大 |
| device tree 加 `mmio-sram` 節點並開 `CONFIG_SRAM` | DT 上會記下這塊記憶體，但要多編 SRAM driver 和 genalloc。kernel 結束在 `0x0816_8690`，romfs 從 `0x0816_9000` 開始，只剩 2,416 B，放不下（當時；kernel 縮小後剩約 188 KB） |
| bootargs 加 `clk_ignore_unused` | 所有沒用到的 gate 都不關，不建議 |
| user program 自己設 `RCC_AHB1ENR` bit 20 | 和 kernel 對 RCC 的 read-modify-write 會互相蓋掉，只適合實驗 |

### 為什麼值得用

- **0 wait state**，不在 bus matrix 上，LTDC、DMA2D、SDIO 都搶不到它。
- **CCM 不是 SDRAM**，沒有 bank 和 row 的問題。lvglsim 的程式碼和資料若在同一個 SDRAM bank，每次讀資料都會關掉
  下一個取指令要用的 row（perf-log `551a036`）。patch 0025 把 LVGL heap 移到 bank 2，
  但 data/bss 和 stack 還是由 loader 決定位置，常常跟 `.text` 在同一個 bank。2026-12-09 一次 swdpush 開機後的 maps：
  `.text` 在 `0x9030_0000`，data 在 `0x902e_8000`，stack 在 `0x902f_0000`，三者都在 bank 1。
- **走 D-bus，不和取指令排隊**：`0x1000_0000` 在 code region 內，CPU 讀寫 CCM 走 D-bus。
  程式碼在 SDRAM 時取指令走 S-bus，兩者可以同時進行。資料放 SRAM1–3 或 SDRAM 都要和取指令共用 S-bus。
  所以 CCM 是唯一一塊能讓資料存取和取指令平行的記憶體。

### 適合放什麼（依預期效益排序）

1. **lvglsim 主執行緒的 stack**（**已實作，`0026`**）：原本 32 KB 的 stack 在 SDRAM。這塊板子一次 spill 約 48 cycles（`Board.md`），
   stack 移到 CCM 後，spill、區域變數和 call frame 都不必再碰 SDRAM。
   做法：`main()` 把 `0x1000_0000`–`0x1000_7FFF` 填滿 `0x5a5a5a5a`，切換 `sp` 後呼叫原本的 main。
   FDPIC 下要經函式描述子呼叫：經過 PLT 的呼叫會把 r9 換成 libc 的 GOT，編譯器不保證 asm 前 r9 是自己的。
   跑完 `+all` 與換文字大小後最深用到約 10.2 KB（`tools/ccm/stack.py`）。
   效果（與基準交替量）：換主題 0.80 → 0.61 s，8 個 App 第一次開啟合計 8.96 → 6.85–6.90 s，
   桌面滑動幀間隔中位數 77 → 46 ms，換文字大小 Normal 1.30 → 0.98 s。
2. **LVGL 的全域狀態 `lv_global_t`**（608 B，**已實作，`0027`**）：幾乎每個 LVGL 函式都會讀它。
   `LV_GLOBAL_CUSTOM` 定成常數 `0x1000_8000`，取用時不再經 GOT 多讀一次，text 少約 2.5 KB。
   CCM 在 reset 後保留舊內容，`lv_init()` 又會先讀 `inited`，所以 `main()` 先把這 1 KB 清成 0。
   效果（與只有第 1 項交替量）：換主題 0.61 → 0.58–0.59 s，第一次開啟合計 6.94 → 6.82–6.84 s，
   換文字大小 Normal 0.98–1.01 → 0.94–0.98 s；滑動不變。但最終一次（同一個 binary）是 0.61 s、6.92 s，
   差距和開機之間的變動一樣大，只能說效果很小。
3. **DOOM 繪圖迴圈要查的表與 stack**（**已實作，doomgeneric `0009`、`0010`**）：`colormaps`（34 × 256 = 8,704 B），
   每畫一個 pixel 查一次。繪圖迴圈本身在 SRAM3（S-bus），查表改走 D-bus 後兩者可以平行。
   `R_InitColormaps` 把 lump 讀進 `0x1000_DE00`（貼齊 CCM 頂端）。效果：timedemo 10.47 → 11.34 fps（+8.3%）。
   DOOM 的 stack（宣告 32 KB，實際約 4.5 KB）用和 lvglsim 一樣的方法切到 `0x1000_C000`–`0x1000_DDFF`（7.5 KB），
   CCM 上量到最深約 3.9 KB（`tools/ccm/stack.py --doom`）。stack 放在 `colormaps` 下面，用超過時蓋到的是保留區，
   不是 `colormaps`。效果：timedemo 11.34 → 12.35 fps（+8.9%）。兩次都是交替量各 3 次，每次結果都相同。
4. **其他程式的小型熱資料**：查表、ring buffer 的索引、計數器。

### 不能放什麼

- **程式碼**：I-bus 沒有接到 CCM，doomgeneric `0004` 那種複製到 SRAM3 執行的做法不能用在 CCM。
- **任何要給 DMA、LTDC、DMA2D 讀寫的 buffer**：framebuffer、DRM dumb buffer、DMA2D 的來源和目的地都不行。
  LVGL 的 draw buffer 和 heap 裡的圖片會交給 DMA2D，所以也不能放。
- **用 `O_DIRECT` 讀寫 SD 卡的 buffer**：一般的 `read()`/`write()` 經 page cache，由 CPU 複製，可以放在 CCM；
  `O_DIRECT` 會讓 SDIO 的 DMA 直接存取這塊 buffer，就不行。
- CCM 不支援 bit-band（bit-band 只涵蓋 SRAM 和周邊）。

### 分區建議

cellphone 開 DOOM 時，lvglsim 還在背景（`Board.md`），它的 stack 和全域狀態仍然有效。所以兩者的區段不能重疊：

| 範圍 | 給誰 |
|---|---|
| `0x1000_0000`–`0x1000_7FFF`（32 KB） | lvglsim stack（量過實際深度後可縮小） |
| `0x1000_8000`–`0x1000_83FF`（1 KB） | lvglsim `lv_global_t` |
| `0x1000_8400`–`0x1000_BFFF`（15 KB） | 保留 |
| `0x1000_C000`–`0x1000_DDFF`（7.5 KB） | DOOM stack（從 `0x1000_DE00` 往下長，最深約 3.9 KB） |
| `0x1000_DE00`–`0x1000_FFFF`（8,704 B） | DOOM `colormaps` |

CCM 在 NRST reset 後保留原本的內容，所以用到的程式要自己初始化，`tools/ccm/stack.py` 也只在新版 lvglsim 跑過之後才有意義。
從 lvglsim 開 DOOM、再回到 lvglsim 的流程量過（walk 的 DOOM 步驟），兩邊的區段沒有互相干擾。
沒有 MPU，區段之間沒有保護：用超過會直接蓋到下一段，只有 lvglsim 的 stack 超出 CCM 底部時會 bus fault。

## 放置資料的原則

| 用途 | 建議位置 | 理由 |
|---|---|---|
| CPU 專用的熱資料、stack | CCM（kernel `0023` 起可用） | 永遠不被搶，也不和取指令排隊 |
| CPU 熱迴圈的程式碼 | SRAM3 或 SRAM1 | 避開 FMC；但仍經 S-bus |
| CPU 寫、DMA/DMA2D 讀的 buffer | 和 CPU 其他熱資料不同塊的 SRAM | 不同 slave 才能平行 |
| LTDC framebuffer | SDRAM（放不進 SRAM） | 注意行寬 64 byte 對齊；其他 SDRAM 流量越少越好 |
| DMA1 | 只能接 APB1 周邊 | peripheral port 不經過 bus matrix |

## 參考資料

- `datasheet/DS_stm32f427vg.pdf`（DS9405）§3.6 Embedded SRAM、§3.7 Multi-AHB bus matrix（Figure 5）、§5 Memory mapping（Figure 19）
- RM0090 §2 Memory and bus architecture：<https://www.st.com/resource/en/reference_manual/rm0090-stm32f405415-stm32f407417-stm32f427437-and-stm32f429439-advanced-armbased-32bit-mcus-stmicroelectronics.pdf>
  （非官方 HTML 轉檔：<https://docs.dirba.io/rm0090-stm32f405-415-407-417-427-437-429-439/02-memory-and-bus-architecture/>）
- AN4031 Using the STM32F2, STM32F4 and STM32F7 Series DMA controller：<https://www.st.com/resource/en/application_note/dm00046011-using-the-stm32f2-stm32f4-and-stm32f7-series-dma-controller-stmicroelectronics.pdf>
- AN4861 LCD-TFT display controller (LTDC) on STM32 MCUs：<https://www.st.com/resource/en/application_note/dm00287603-lcdtft-display-controller-ltdc-on-stm32-mcus-stmicroelectronics.pdf>
- afboot-stm32 `stm32f429i-disco.c`：`SYSCFG_MEMRMP = SWP_FMC << 10`
