# Patches

這份文件回答一個問題：**「每個 repo 的變更是怎麼被記錄成 patch 的，以及這些 patch
怎麼進到 GitHub」**。

架構背景與目錄結構請先看 `Architecture.md`（其中「Patch 檔案的角色小結」是本文件的
摘要版）；「改了 X 要跑什麼指令」請看 `WorkFlow.md`。本文件只談**產生**與**發布**，
不談建置指令。

## Repo 地圖

專案底下有 4 個獨立 git repo，外加一份非 git 的 buildroot tarball：

| 來源 | 位置 | remote | 變更如何記錄 |
|---|---|---|---|
| 主 repo | `.` | `sakinu/stm32f429-linux`（README 指上游 `rota1001/stm32f429-linux`） | 直接 commit，並收納全部 patch 檔 |
| doomgeneric | `doomgeneric/` | `sakinu/doomgeneric` | 每個 commit **同時加一個** `NNNN-*.patch` |
| lv_port_linux | `cellphone/lv_port_linux/` | `rota1001/lv_port_linux`（上游，無推送權） | 分支 `cellphone-patches` 的 commit → `cellphone/` 的 `0001` 與 `*-port.patch` |
| lvgl | `…/lv_port_linux/lvgl/` | submodule，branch `stm32f429` | 分支 `cellphone-patches` 的 commit → `cellphone/*-lvgl.patch` |
| tslib | `cellphone/tslib/` | clone | 無 patch，只供建置連結 |
| buildroot | `buildroot-2026.02/` | tar.xz，**非 git** | `patches/buildroot/` |

主 repo 追蹤 93 個 patch 檔：`patches/linux/` 28、`patches/musl/` 20、
`patches/buildroot/` 11、`patches/afboot-stm32/` 1、`cellphone/` 33。`doomgeneric/*.patch` 不在主 repo 裡，它們
屬於那個獨立 repo。

## 五種 patch 產生方式

同樣叫 `.patch`，產生來源其實有五種，header 一看就能分辨。

### 1. `patches/linux/`（28 個）— `git format-patch`

```
From d551f723ce0666d368d5d8faa5c326cc018b2bd7 Mon Sep 17 00:00:00 2001
From: Chisheng Chen <…>
Date: Tue, 12 May 2026 19:27:39 +0800
Subject: [PATCH 19/20] Add time no set wallclock
```

有完整 SHA、作者、日期與 `[PATCH N/20]`，表示來自一個**外部 kernel git clone** 的
完整序列，用 `git format-patch` 匯出。前 20 個是一次性產生的整串；`0021`（SDIO TX FIFO 修正）之後是接續編號加上去的：
`0022` 把 SDIO 時脈記成 12 MHz（燒在板上的 kernel 從 2026-09-19 起就是 12 MHz，但只改在 buildroot 的樹裡），
`0023` 讓 CCM 的時脈開機後保持開著（見 `Hardware.md`「CCM 的用法規劃」）。
`0024`–`0027` 縮小 kernel：`0024` 讓 mmci 從 DT 的 `voltage-ranges` 取得 SD 卡電壓（3.3 V），才能關掉 `CONFIG_REGULATOR`；`0025` 新增 `CONFIG_DRM_NO_EDID`（固定面板用不到 EDID）；`0026` 讓 pinctrl 直接用 const 的腳位表，不再在 RAM 複製一份（F429 上 32 KB）；`0027` 新增 `CONFIG_PINCTRL_STM32_NO_FUNC_NAMES`（拿掉只有 debugfs 會印的替代功能名稱）。
`0028` 讓單核心的 `lru_add_drain_all()` 和 SMP 版一樣放掉 buffer_head LRU：否則 ext2 最近查過的 16 個 buffer 一直釘住所在的頁，對區塊裝置 `posix_fadvise(DONTNEED)` 丟不掉它們。

新增 kernel patch 的做法：解開 `dl/linux/linux-7.0.tar.xz`，依序套上 `patches/linux/`，`git init` 後提交成基準，
改完 `git commit -s`，再 `git format-patch --start-number N`。新 patch 也要複製到
`buildroot-2026.02/board/stmicroelectronics/stm32f429-disco/patches/linux/`，並在 `output/build/linux-7.0/` 套上
（`make build` 不會重新套用 patch）。

燒錄前跑 `tools/linux-check.sh`（約 6 分鐘；`--board` 另外讀回板上的 flash 比對；`tools/` 不進 main，腳本在 perf-log）。它只用 git 追蹤的
tarball、`patches/linux/`、`linux.config`，在 `tmp/linux-check/` 重新編譯 kernel，再和 buildroot 的 build 比對原始碼、
`.config`、dtb、System.map 與 xipImage（沿用原本 build 的使用者、主機、`#N` 與日期，沒改過時逐 byte 相同）。
看 `tmp/linux-check/report/summary.txt`：`source.diff` 或 `untracked.txt` 不是空的，就是 build tree 有沒進 patch 的改動；
`config.diff` 不是空的，就是 `.config` 沒存回 `linux.config`。exit 0 表示全部一致。
舊的 `generate_patch.sh` 會對 build tree 跑 `distclean`，不要拿來檢查。
檢查通過後用 `tools/kernels.py save` 把這顆 kernel 存進 `kernels/`，之後切換 kernel 改燒存檔（見 `WorkFlow.md`「Kernel 存檔」）。

### 2. `patches/buildroot/`（11 個）— format-patch，但分批編號

`0003-Add-romfs.patch` 的 header 是 `Subject: [PATCH 3/3]` —— 分母是 **3** 而不是
11。這表示這 11 個不是一次匯出的，而是多次分批產生、每批自己從 1 開始編號，再手動
重新命名併入同一個目錄。

> 看 `[PATCH N/M]` 的 M 不等於目錄檔案數時，不要以為漏檔了。

### 3. `patches/musl/`（0007–0027，20 個）— 外部匯入與自製

```
From 0000000000000000000000000000000000000000 Mon Sep 17 00:00:00 2001
From: cortexm-linux <…>
Subject: [PATCH] musl fdpic add crtreloc.c for static FDPIC self-relocation

Upstream: https://github.com/jserv/cortexm-linux/blob/main/support/arm-fdpic-crtreloc.c
```

SHA 是全零、作者是外部專案、並帶 `Upstream:` 行 —— 這些是從 jserv 的
cortexm-linux 搬過來的，不是本專案產生的。

編號從 **0007** 起跳是因為 buildroot 的 `package/musl/` 已經自帶 `0001`–`0006`
（`0001-avoid-kernel-if_ether.h.patch` 等），本專案的序列必須接下去才不會撞號。
另外 `0015` 是跳號的，序列並不連續。

`0025`–`0027` 是本專案自製的（作者是本專案、沒有 `Upstream:` 行）。`0025`、`0026` 修的是 FDPIC 下 ARM 組語的兩個錯：

- `0025`：`setjmp`／`longjmp` 用 PC 相對位址讀 `__hwcap`，在 XIP 下讀到錯的值而執行 FPA 指令。shell 的
  `[`／`test`、`zcat` 會讓板子 panic 或卡死。
- `0026`：`clone` 把函式描述子當成程式碼位址跳過去。`posix_spawn()`、`system()`、`popen()` 都會當掉。

`0027` 讓 musl 一律先試 time64 的 syscall。kernel 沒開 `CONFIG_COMPAT_32BIT_TIME`（當時 kernel 的 flash 區只剩約
2.4 KB，放不下那些 syscall；`0024`–`0027` 與 config 縮減後剩約 188 KB），所以舊的 32-bit time syscall 都回 ENOSYS；musl 原本在數值放得進 32 位元時只呼叫舊的，
結果 `usleep`、`nanosleep`、`busybox sleep`、`pselect`、`ppoll`、`clock_getres` 都立刻失敗，lvglsim 的主迴圈也因此
一直空轉、CPU 100%。

同類的 `src/thread/arm/__aeabi_read_tp.s` 也用 PC 相對位址讀 `__a_gettp_ptr`，但目前沒有程式用到
（只有 `__thread` 變數會用），所以沒有修。

### 4. `patches/afboot-stm32/`（1 個）— 手寫

```
Subject: [PATCH] Enable DBG_SLEEP for debugger attach

Linux idles in WFI. With DBGMCU_CR.DBG_SLEEP cleared (its power-on
value), HCLK stops in Sleep mode and an SWD attach to the running
kernel fails ...
---
```

只有 `Subject:` + 說明文字 + `---` + diff，沒有 From/SHA/Date。純手寫，說明本身就是
patch 的主要價值（記錄為什麼需要它）。

### 5. `doomgeneric/`（13 個）與 `cellphone/`（33 個）

**doomgeneric** 是純 `git diff`，沒有 header，第一行就是 `diff --git`。規則：每個 commit 在改原始碼的同時，新增一個等於
`git diff <commit>~1 <commit> -- doomgeneric/` 的 patch 檔；只改 build 腳本的 commit（`0012`）是
`-- doom-build.sh`。

```
0337c0a  0004-run-draw-loops-from-internal-sram.patch | 171 +++++
         doomgeneric/r_draw.c                         |  93 ++++
         doomgeneric/r_draw.h                          |   3 +
```

**cellphone** 是 `git format-patch` 格式，由 `make cellphone-patches` 匯出，建置時用 `git am`
重建成 commit。每個改動的意義寫在 commit message，`Main-repo:` 那行指回主 repo 的原始 commit。
後綴對應 commit 所在的 repo，不是對應內容主題：

- `*-port.patch`（和 `0001`）→ `lv_port_linux/`
- `*-lvgl.patch` → `lvgl/` 子模組

同一個功能常常同時需要兩個檔（例如 `0003`+`0004` 是 home-cache 的 port 與 lvgl 兩
半）。

## 套用機制：誰在什麼時候打 patch

四種不同的套用路徑，都由 `fetch.sh` 的 `patch_buildroot()` 或各自的 build script
負責：

| 對象 | 機制 |
|---|---|
| buildroot 本體 | `fetch.sh` 用 `patch -p1` 迴圈直接打進解壓後的樹（buildroot 不是 package，沒有自動機制） |
| linux、afboot-stm32 | `fetch.sh` 複製到 `board/…/stm32f429-disco/patches/<pkg>/`，由 `BR2_GLOBAL_PATCH_DIR` 自動套用 |
| musl | `fetch.sh` 複製到 `package/musl/`，走 buildroot 的 per-package patch 慣例 |
| cellphone | `cellphone-build.sh` 用 `git am` 套到 `lv_port_linux/` 與 `lvgl/` 的 `cellphone-patches` 分支 |
| **doomgeneric** | **不套用**。`doom-build.sh` 直接編譯 `doomgeneric/doomgeneric/` 工作目錄 |

`fetch.sh` 同時也把四份設定檔複製進 buildroot：

```
buildroot.config       → configs/stm32f429_disco_xip_defconfig
linux.config           → board/stmicroelectronics/stm32f429-disco/
busybox-minimal.config → package/busybox/
uClibc-ng.config       → package/uclibc/
```

### source of truth 在哪裡不一樣

這是最容易搞錯的一點：

- **buildroot / linux / musl / cellphone**：patch 檔是唯一的 source of truth。直接
  改已解壓或已 clone 的樹（`buildroot-2026.02/`、`cellphone/lv_port_linux/`），下次
  乾淨建置就會被覆蓋掉。
- **doomgeneric**：原始碼本身是 source of truth，patch 只是歷史記錄與可攜版本。

## `generate_patch.sh` 不是維護 series 的工具

容易誤會的一支腳本。它做的是：

```sh
diff -urN tmp/linux-7.0  buildroot-2026.02/output/build/linux-7.0  > linux.patch
```

把乾淨的 kernel tarball 跟建置樹整體比對，產出**單一**的 `linux.patch`。那不是
`patches/linux/` 那串編號序列，而且 `linux.patch` 與 `tmp/` 都沒被 git 追蹤。

用途是看「目前總共偏離上游多少」，不是用來產生或更新 patch series 的。要新增一個
編號 patch，得回到外部 kernel git clone 裡 commit 再 `format-patch`。

## 如何發上 GitHub

主 repo 的 patch 都是**普通檔案**，所以
`git push` 就等於發布整套 patchset。

CI 定義在 `.github/workflows/build.yml`：

```yaml
on: push / pull_request to main, workflow_dispatch
runs-on: ubuntu-24.04
steps:
  - 清出磁碟空間（移除 dotnet / android / ghc）
  - actions/checkout@v6 (fetch-depth: 1)
  - apt install build-essential libncurses-dev rsync bc cpio python3 unzip wget git file
  - make          # = fetch defconfig build doom rootfs-ext2
  - ./check.sh
```

`check.sh` 檢查 13 個產出檔案存在（`xipImage`、`rootfs.romfs`、`rootfs/lib/libc.so`、
`libts.so.0`、`libevdev.so`、`libdrm.so.2`、`lvglsim`、`rootfs-ext2.img` 等），
再印出 lib 清單與 `lvglsim` 的 `NEEDED`。

**所以 CI 驗證的命題是：「這套 patch series 能否在一台乾淨的 ubuntu-24.04 上從零完
整建置出可用映像」。** 它不跑板子、不測效能、不驗正確性。

### 推論出來的幾條規則

1. **任何建置需要的檔案都必須被 git 追蹤**，否則 CI 會失敗（它只有
   `fetch-depth: 1` 的 checkout，拿不到你本機的未追蹤檔案）。
2. **`Makefile` 新增 target 時，它引用的原始碼必須一起 commit。**
3. **改了 doomgeneric 要同步更新主 repo 的 submodule 指標**：先 push doomgeneric，再在主 repo
   `git add doomgeneric` 並 commit，否則 CI 建置的是舊版。指標指到沒 push 的 commit，
   別人會 clone 失敗。
4. `tools/`、`knowledge/`、`profiles/`、`meeting/`、`datasheet/`、`AGENTS.md`、`.claude/`
   都在 `.gitignore` 裡，不會隨 repo 發布；要公開的資訊寫進 `docs/`。

## 外部原始碼怎麼固定版本

| 目錄 | 機制 | 更新方式 |
|---|---|---|
| `doomgeneric/` | git submodule | 見上面第 3 點 |
| `cellphone/lv_port_linux/` | `cellphone-build.sh` 的 `LV_PORT_COMMIT` | 改 commit，確認 21 個 patch 仍套得上 |
| `cellphone/tslib/` | `cellphone-build.sh` 的 `TSLIB_COMMIT` | 改 commit，刪掉 `cellphone/build/lib/libts.so.0` 後重建 |

後兩個不用 submodule，因為 build script 會刪掉重新 clone 並套 patch，和 submodule 衝突。
兩個目錄都在 `.gitignore` 裡。

## 新增一個 patch 的流程速查

| 要改的對象 | 做法 |
|---|---|
| Linux kernel | 外部 kernel git clone 裡 commit → `git format-patch` → 放進 `patches/linux/`，接續編號 |
| buildroot | 同上，但在 buildroot 的 git clone 裡做；注意 `[PATCH N/M]` 的 M 會是該批數量 |
| musl | 多為外部匯入；自製的話沿用相同 header 格式並接 `0027` 往下編 |
| afboot-stm32 | 手寫 `Subject:` + 說明 + `---` + diff |
| lv_port_linux / lvgl | 在各自的 repo 提交 → `make cellphone-patches`（見 `WorkFlow.md` 第 3 點） |
| doomgeneric | 在 `doomgeneric/` repo 改好 → `git diff HEAD~1 HEAD -- doomgeneric/` → 與原始碼同一個 commit 一起提交 |

> doomgeneric 的 `.gitignore` 含有 `doomgeneric` 這一行，所以要用
> `git add -u -- doomgeneric/<file>` 才加得進去。另外該 repo 的工作目錄長期有未提交
> 的編輯，產生 patch 時務必用 commit range，不要用工作目錄的 diff。
