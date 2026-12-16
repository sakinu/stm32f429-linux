# Architecture

## 這個專案在做什麼

在 STM32F429-Discovery（Cortex-M4，實際跑 168MHz、內部 flash 2MB、內部 SRAM 256KB、外接
SDRAM）這種等級的微控制器上跑一套**真正的 Linux**（no-MMU / XIP，musl libc），並在
上面跑一個從零搭起來的 LVGL「手機模擬器」UI（`cellphone`）跟一個 DOOM 移植版
（`doomgeneric`），驗證一整套 Linux 使用者空間軟體棧（buildroot、DRM/KMS、觸控、
動態連結）能在這種資源等級的硬體上撐到什麼程度。

延伸自作者前一個里程碑（1MB RAM 的 STM32H750 上跑 Linux），這次改用 STM32F429 的
外接 SDRAM 探索更完整的軟體棧。

## 目錄結構總覽

```
stm32f429-linux/
├── Makefile                  # 唯一的進入點；所有 build 動作都從這裡發動
├── fetch.sh                  # 下載/解壓 buildroot、套用 patches/、複製各種 .config
├── check.sh                  # 建置後檢查關鍵產出檔案是否存在（CI 用）
├── generate_patch.sh         # 從 buildroot 內建好的 kernel tree 反推 linux.patch（維護用）
│
├── buildroot.config          # 頂層 buildroot defconfig（複製進 buildroot 樹）
├── linux.config               # kernel defconfig 片段（複製到 board 目錄）
├── busybox-minimal.config     # busybox defconfig
├── uClibc-ng.config           # uClibc 設定（備用，實際跑 musl）
├── patches/
│   ├── buildroot/*.patch     # 修補 buildroot 本身（board 定義、post-build 腳本等）
│   ├── linux/*.patch         # 修補 kernel（romfs-as-rootfs、裁減排程器、關掉不必要功能…）
│   ├── afboot-stm32/*.patch  # 修補 bootloader（開 DBG_SLEEP，讓 SWD 能連上閒置的 kernel）
│   └── musl/*.patch          # 修補 musl libc（FDPIC 動態連結相關，見下方說明）
│
├── init/                      # PID 1：極簡 C 程式，掛載 SD 卡、exec 進 busybox sh
│   ├── init.c
│   └── Makefile
│
├── swdpush/                   # 不拔卡更新 SD 卡上的檔案（見 RemoteUpdate.md）
│   ├── swdrecv.c              # 板上接收程式，只在傳檔時執行，放在 /root/bin
│   ├── swdpush.py             # 主機端：經 OpenOCD 寫進 swdrecv 的 RAM 緩衝區
│   └── test_host.py           # 主機端測試，不需要板子
│
├── cellphone/                 # LVGL「手機模擬器」App（見下方「顯示與圖形架構」）
│   ├── cellphone-build.sh
│   ├── 0001~0030-*.patch     # 疊在 lv_port_linux 上游 cellphone 分支上的功能/效能 patch
│   ├── lv_port_linux/         # 每次 full build 都會重新 clone 出來的上游樹（固定 commit，.gitignore）
│   └── tslib/                 # 觸控輸入函式庫（從上游 clone 固定 commit，建置後快取，.gitignore）
│
├── doomgeneric/                # DOOM 移植，git submodule（見下方「DOOM 架構」）
│   ├── doom-build.sh
│   ├── 0001-doom-stm32f429-drm-nommu.patch   # 這個專案對 doomgeneric 做的修改的「可攜記錄」
│   └── doomgeneric/            # DOOM 原始碼
│
├── buildroot-2026.02/          # `fetch.sh` 解壓出來的 buildroot 樹（.gitignore，不進 git）
├── rootfs/                     # `make initromfs` 產生：極簡 romfs，燒進 XIP flash
├── rootfs-ext2/ , rootfs-ext2.img  # `make rootfs-ext2` 產生：SD 卡上的實際應用程式檔案系統
├── kernels/                    # 存檔的 kernel，一顆一個 <commit>-<輸入雜湊>[-label]/，換 kernel 直接燒（.gitignore，見 WorkFlow.md「Kernel 存檔」）
└── datasheet/                  # STM32F427/F429 datasheet (DS9405)，查硬體週邊規格用
```

## 開機與執行期架構：兩層 rootfs

因為內部 flash/SRAM 極度吃緊，這個專案刻意把 rootfs 拆成兩層：

```
內部 flash (XIP, 0x08000000起)          SD 卡 (/dev/mmcblk0p1)
┌─────────────────────────────┐        ┌──────────────────────────┐
│ afboot-stm32 bootloader       │        │ rootfs-ext2.img (ext2)    │
│ device tree (.dtb)            │        │  - busybox                │
│ xipImage (kernel, XIP 執行)   │        │  - lvglsim (cellphone UI) │
│ rootfs.romfs                  │        │  - doomdrm / doomdrm-single│
│  ├─ init  (PID 1)             │        │  - doom1.wad               │
│  ├─ /lib/libc.so, ld-musl-*   │        │  - ts.conf / pointercal    │
│  └─ /usr/lib/libts*, libdrm*, │        │  - assets/photos/          │
│      libevdev*                │        └──────────────────────────┘
└─────────────────────────────┘                    ▲
         │ kernel 開機後掛載 romfs 當根目錄            │ init.c 掛載到 /root
         ▼                                            │
   執行 /init (init/init.c) ──── mount("/dev/mmcblk0p1", "/root", "ext2") ──┘
         │
         ▼
   execve("/root/bin/sh")  ── 進入互動 shell，可以手動執行 lvglsim / doomdrm
```

- **XIP（execute-in-place）**：SRAM 太小裝不下解壓後的 kernel，所以 kernel 直接在
  flash 上原地執行，不解壓進 RAM。`patches/linux/` 裡有對應的 kernel 改動
  （`0001-Modify-device-tree-to-use-romfs.patch`、
  `0009-Change-back-to-romfs-as-an-initfs.patch` 等）。
- **romfs（燒進 flash）**：只放開機必需的東西 —— `init` 這支極簡 C 程式（見
  `init/init.c`）、動態連結需要的 `libc.so`/`ld-musl-arm.so.1`，以及 `libts`/
  `libdrm`/`libevdev` 這幾個之後 app 會用到的共享函式庫。空間極度受限，所以刻意精簡。
- **ext2 image（SD 卡）**：真正的應用程式（`lvglsim`、`doomdrm`）、資源檔、busybox
  都放這裡，因為體積遠超 flash 容量。`init.c` 開機時會一直重試掛載
  `/dev/mmcblk0p1`，掛上後 `execve` 到 `/root/bin/sh`（busybox 的 symlink）。
- `init.c` 也順手 export 了 tslib 需要的環境變數
  （`TSLIB_CALIBFILE`/`TSLIB_CONFFILE`/`TSLIB_TSDEVICE`…），所以任何要用觸控的
  app（cellphone、doomdrm）都不用自己再設一次。

## 工具鏈與設定檔分層

`fetch.sh` 是唯一負責「組裝」buildroot 樹的地方：下載/解壓官方 buildroot tarball，
然後：
1. 套用 `patches/buildroot/*.patch`，並把 `patches/{linux,afboot-stm32,musl}/*.patch`
   複製到 buildroot 會自動套用的位置
2. 把頂層的 `buildroot.config` 複製成
   `buildroot-2026.02/configs/stm32f429_disco_xip_defconfig`
3. 把 `linux.config` 複製到 board 目錄（作為 kernel defconfig 片段）
4. 把 `busybox-minimal.config` / `uClibc-ng.config` 複製進對應 package 目錄

`make defconfig` 再用這份 `stm32f429_disco_xip_defconfig` 產生 buildroot 的
`.config`；`make build` 才是真正跑 buildroot（下載/編譯 toolchain、kernel、
busybox、各種 lib）。編出來的交叉編譯工具鏈固定在
`buildroot-2026.02/output/host/bin/arm-linux-gcc`，`cellphone-build.sh` 和
`doom-build.sh` 都直接假設這條路徑已經存在。

`musl` 的 patch 特別多（`patches/musl/0007~0027`），因為這個 target 用的是
**FDPIC 動態連結**（no-MMU 平台上做位置無關動態連結的機制），這部分是 musl 上游
還不完整支援、需要大量修補的地方。

## 顯示與圖形架構

STM32F429 有 **LTDC**（LCD-TFT 顯示控制器，內建每層 256 色 CLUT）跟 **DMA2D /
Chrom-ART Accelerator**（記憶體對記憶體的 bit-blit + pixel format conversion，
STM32F427xx 也有）這兩顆圖形相關硬體週邊（詳見 `datasheet/DS_stm32f427vg.pdf`
3.10、3.11 節）。這個專案透過 mainline Linux 的
`drivers/gpu/drm/stm/ltdc.c` DRM/KMS 驅動來使用 LTDC：

- 使用者空間（`cellphone`、`doomgeneric_drm.c`）都是透過 **libdrm**（`/dev/dri/card0`）
  以 dumb buffer 的方式操作畫面，不是自己戳暫存器。
- `doomgeneric_drm.c` 用 `DRM_FORMAT_C8`（8-bit 調色盤索引）建立 dumb buffer，
  再透過 `drmModeCrtcSetGamma()` 把 DOOM 的調色盤寫進 LTDC 硬體 CLUT —— 索引轉
  顏色完全在硬體 scan-out 時發生，CPU 端（`i_video.c` 的 `I_FinishUpdate`）只搬
  raw byte，不做任何色彩換算（這是這個分支 `optimize-cellphone-performance`
  做的其中一項效能優化）。
- `cellphone/lv_port_linux/src/lib/dma2d_stm32.h` 則是給 LVGL 的
  `src/drivers/display/st_ltdc`／`src/draw/dma2d` 後端用的 DMA2D 暫存器定義，
  讓 LVGL 的畫面合成/填色可以丟給 DMA2D 硬體做，而不是純 CPU rasterize。

## cellphone App 架構

`cellphone/` 本身**不是**這個 repo 直接維護原始碼，而是每次「完整建置」時去
clone 作者自己 fork 的 `lv_port_linux`（`cellphone` 分支）、再用 `git am` 依序疊上 35 個
patch（lvgl 24 個、port 11 個，各是一個 commit）：

| Patch | 內容 |
|---|---|
| `0001-Enable-dynamic-linked-tslib.patch` | tslib 改成動態連結 |
| `0002` (lvgl) | 相簿 (photo viewer) 效能優化：解碼進 RAM、縮圖快取、RGB565、關動畫 |
| `0003` / `0004` (port / lvgl) | 桌面 (home) 圖示快取：每頁做成不透明 RGB565 快照 + 滑動切換、純色壁紙 |
| `0005` (lvgl / port) | 鎖定畫面的 DMA2D 友善分段漸層、桌面滑動穩定 gate、tile fill 優化、`LV_MEM_SIZE` 1MB→768KB |
| `0006` (lvgl) | DOOM App：用 `vfork` 啟動 `doomdrm`（交出 DRM master、釋放/重建畫面 buffer 讓 SDRAM 空間給 DOOM 用），並在桌面註冊「Doom」圖示 |
| `0007` (lvgl) | 主題共用樣式（`lv_demo_cellphone_style.c`）：背景與前景分成不同角色。所有隨主題變色的畫面都已改用；換主題只更新樣式並重繪，不重建元件 |
| `0008` (lvgl) | 簡訊列表改成可換行，聯絡人名稱不再被預覽文字擠到寬度 0 |
| `0009` (lvgl) | App 關閉時保留畫面，再次開啟只切換顯示，不重建元件 |
| `0010` (lvgl) | 共用標題列（常駐 overlay，畫面只登記標題與按鈕）與共用分隔線樣式 |
| `0011` (lvgl) | LVGL 核心：螢幕已標記需要排版時，不再重複送 `LV_EVENT_REFR_REQUEST`（換主題時每次都要掃過所有 label 的回呼） |
| `0012` (lvgl) | 文字大小：Settings → Display 可選 Normal 或 Small（各字級小一號，圖示與版面不變），字型原地重建 |
| `0013` (lvgl) | 外框（狀態列、導覽列、標題列、桌面、鍵盤、鎖定畫面、遊戲等）固定 Normal 字級，內容跟著文字大小；新增 Large、X-Large |
| `0014` (lvgl) | Camera 拿掉傾斜的道路與反光：SW 繪圖不支援 skew，它們的 transform layer 從未畫出，draw task 每次開啟漏約 530 B |
| `0015` (lvgl) | Camera 的道路與反光改用矩形加三角形畫出傾斜形狀，不用 transform layer |
| `0016` (lvgl) | Music 清單的標題只在清單位於最上層時跑馬燈；被 Now Playing 蓋住時停止，不再一直重畫 |
| `0017` (lvgl) | 每個 vec 字型的 glyph 快取開到能裝下 UI 在該字級用到的所有字（四種文字大小取最大再加 10%），合計約 34 KB |
| `0018` (lvgl) | label 繪製時，一行超過裁切範圍右緣就停止，右側看不到的字不再查字形資料 |
| `0019` (lvgl) | multi-rect 重畫：起點物件相同的髒區合成一次走訪，draw task 只在各髒區內執行 |
| `0020` (port) | 預設開啟 `0019` 的 multi-rect 重畫，環境變數 `LV_MR=0` 可關閉 |
| `0021` (lvgl) | 三個 128 KB 大緩衝區（一次 mmap 384 KB，不在 LVGL heap）：桌面放目前頁與左右頁的快照、相片檢視放目前與左右張的解碼結果（各取 `% 3`）；進 DOOM 前 munmap，交出連續的 256 KB + 128 KB |
| `0022` (lvgl) | Photos 縮圖只在 Photos 顯示時解碼，隱藏時釋放 |
| `0023` (port) | `LV_MEM_SIZE` 768KB→384KB（大緩衝區已移出 heap） |
| `0024` (lvgl) | `lv_conf` 樣板不再無條件 `#undef` `LV_MEM_POOL_INCLUDE`/`LV_MEM_POOL_ALLOC`，build 可以用 `-D` 指定 |
| `0025` (port) | LVGL heap 改用 mmap 配置，放在 SDRAM bank 2（至少不和程式碼同 bank）；`.bss` 少 384 KB（`src/lib/mem_pool_bank.c`） |
| `0026` (port) | 主迴圈的 stack 移到 CCM（`0x1000_0000` 起 32 KB），不再和取指令搶 SDRAM 與 S-bus；未用的部分填 `0x5a5a5a5a`，`tools/ccm/stack.py` 讀深度（`src/lib/ccm.h`） |
| `0027` (port) | `lv_global_t` 放 CCM（`0x1000_8000`，`LV_GLOBAL_CUSTOM`），取用不必經 GOT |
| `0028` (lvgl) | DOOM 結束後、重新配置畫面與大緩衝區之前，用 `posix_fadvise(DONTNEED)` 丟掉 `doom1.wad` 與 `doomdrm-single` 的 page cache（kernel 需 `CONFIG_ADVISE_SYSCALLS`） |
| `0029` (port) | 啟動時對自己的執行檔（`/proc/self/exe`）`posix_fadvise(DONTNEED)`：nommu 在 exec 時已把整個程式複製進行程記憶體，檔案的 page cache（約 930 KB）不會再用到 |
| `0030` (lvgl) | DOOM 結束後也對 `/dev/mmcblk0p1` `posix_fadvise(DONTNEED)`，丟掉 WAD 的 indirect block 等 ext2 metadata（約 15 頁）。這些頁被 kernel 最近 16 個 buffer_head 的 LRU 引用著，要 linux `0028` 才丟得掉 |
| `0031` (port) | 連結時 `-z stack-size=8192`：主迴圈跑在 CCM 的 stack 上，kernel 在 exec 時配置的 SDRAM stack 只放參數、環境變數與啟動程式碼（用到約 3.3 KB），改成 kernel 的最小值 8 KB，省 24 KB |
| `0032` (port) | 向量字型的字形尺寸快取（L1）從 8 組改成 LVGL 預設的 64 組（128 筆、6.4 KB）：Music 清單的查詢失誤 43% → 3.7% |
| `0033` (lvgl) | 軟體繪圖把顏色透過 A8 遮罩混到 RGB565 時（主要是字：遮罩就是字型快取裡的點陣），改用一次 DMA2D 傳輸（`src/draw/dma2d/lv_draw_dma2d_mask.c`）。遮罩或畫面在 CCM 時仍用 CPU |
| `0034` (lvgl) | 軟體繪圖的單色填滿（≥ 64 px）也交給 DMA2D；啟動後不等完成，在下一次傳輸、CPU 混色、繪圖任務結束、釋放 draw buffer 前才等（`lv_draw_dma2d_sw_wait()`）。字型快取的點陣不會變，不必等；其他遮罩是逐列重算的暫存區，仍等傳完 |

計時／診斷用的程式不在這個系列裡，放在主 repo 的 `profiling` 分支
（`cellphone/profiling/`，用 `profiling.sh apply|remove` 套用或移除）。

實際的 App 畫面邏輯在
`cellphone/lv_port_linux/lvgl/demos/cellphone/`（`lv_demo_cellphone_home.c`、
`_lock.c`、`_photo.c`、`_dialer.c`、`_game.c`… 每個畫面一個檔案），平台整合層在
`cellphone/lv_port_linux/src/`（`main.c`、`lib/driver_backends.c` 等，負責選
DRM/SDL/fbdev 等後端）。

## DOOM 架構

`doomgeneric/doomgeneric/` 是 [doomgeneric](https://github.com/ozkl/doomgeneric)
的移植，多了一個 `doomgeneric_drm.c` 後端（本專案自己寫的）：

- 用原生 DRM/KMS（不是 fbdev）操作 `/dev/dri/cardN` 的 dumb buffer。buffer 數量在編譯時決定：
  `doomdrm-single` 是單 buffer，為預設，cellphone 用的就是它；`doomdrm` 用 `-DDOOM_DOUBLE_BUFFER`
  編成雙 buffer，在 vblank 換頁、不撕裂
- 執行時占用內部 SRAM：SRAM1 放 `I_VideoBuffer`，SRAM3 放繪圖迴圈與旋轉迴圈。位址見 `Board.md`
- 用 tslib 讀觸控，面板左側 200px 是遊戲畫面、右側 40px 是保留給按鈕的 strip
  （目前只有「點擊 = 離開」）
- 由 cellphone App 用 `vfork` 啟動（見上面 `0006` patch），啟動時會拿到 DRM
  master 權限
- `i_video.c` 是這個專案改過的 DOOM 影像輸出層：把 DOOM 原生 320×200 的畫面旋轉
  90 度、塞進 240×320 直向面板，並透過 LTDC 硬體 CLUT 做調色盤轉換（見上面
  「顯示與圖形架構」）

`doomgeneric/` 是 **git submodule**（`sakinu/doomgeneric`，追蹤 `master`，登記在
`.gitmodules`）。clone 主 repo 要加 `--recurse-submodules`，或事後執行
`git submodule update --init`。
`doomgeneric/0001-doom-stm32f429-drm-nommu.patch` 是這些修改（no-MMU 版
`Z_Init`、旋轉版 `i_video.c`、`doomgeneric_drm.c` 後端）相對原始 doomgeneric 的
「可攜記錄」，方便在全新 clone 上重現，但**實際建置永遠是直接編譯
`doomgeneric/doomgeneric/` 目前的原始碼**，不是重新套用這個 patch（跟 cellphone
的 clone+patch 模式不同，細節見 `WorkFlow.md`）。

## Patch 檔案的角色小結

這個專案大量使用「上游原始碼 + 疊 patch」的模式，但兩個地方的疊法不一樣，容易混淆：

- **buildroot / linux / musl / cellphone(lv_port_linux)**：每次完整建置都是
  「重新取得乾淨上游 → 套用 patches/*.patch」，patch 檔案是唯一的 source of
  truth，直接改已經 clone 出來的樹（`buildroot-2026.02/`、
  `cellphone/lv_port_linux/`）不會在下次完整建置後留下來。
- **doomgeneric**：原始碼本身（`doomgeneric/doomgeneric/`）就是 source of
  truth，是一個持續修改的巢狀 git repo；那份 `.patch` 檔只是「歷史記錄/可攜版
  本」，不是建置流程實際會用到的東西。

詳細「改了什麼要跑什麼指令」請見 `WorkFlow.md`；patch 本身是怎麼產生、怎麼發上
GitHub，請見 `Patches.md`。
