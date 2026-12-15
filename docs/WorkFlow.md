# WorkFlow

這份文件回答一個問題：**「我改了 X，接下來要跑什麼指令？」**
架構背景、目錄結構請先看 `Architecture.md`；patch 的產生與發布流程請見 `Patches.md`；
在板子上操作與除錯請見 `Board.md`；不拔卡更新 SD 卡上的程式請見 `RemoteUpdate.md`。
目前的效能現況請見 `Performance.md`；各版本的歷史紀錄在 `perf-log` 分支。

所有指令預設從 repo 根目錄執行。

## 從零開始

```sh
make            # = fetch defconfig build doom rootfs-ext2，跟 CI (.github/workflows/build.yml) 完全一樣
./check.sh      # 確認關鍵產出檔案都在（rootfs.romfs、xipImage、各種 .so、rootfs-ext2.img…）
```

第一次跑會花很久（buildroot 要編出整套交叉工具鏈 + kernel + busybox + libdrm 等）。

## 改了什麼 → 該跑什麼

### 1. `patches/{buildroot,linux,afboot-stm32,musl}/*.patch`、`buildroot.config`、
   `linux.config`、`busybox-minimal.config`、`uClibc-ng.config`

這些檔案是被 `fetch.sh` **複製/套用進** `buildroot-2026.02/` 這個已解壓的樹裡的。
`fetch.sh` 對一個「已經存在的」buildroot 樹重跑，行為並不保證乾淨（patch 可能因
為已經套用過而失敗/衝突）。最安全的做法是連同已解壓的樹一起重來：

```sh
rm -rf buildroot-2026.02
make fetch defconfig build
```

只改了 `linux.config`（kernel defconfig）而不想整個重跑，可以改用互動式流程：

```sh
make linux-menuconfig   # 對 buildroot-2026.02 裡的 kernel tree 開 menuconfig
make linux-rebuild       # 只重建 kernel（xipImage），不重跑整個 buildroot
make initromfs            # kernel 换了通常要重新打包 romfs
```

kernel 重建後、燒錄前：先跑 `tools/linux-check.sh` 確認 build tree 和 `patches/linux`、`linux.config` 一致，
再用 `tools/kernels.py save` 存檔（實驗用的改動加 `--label`）。之後要回到任何一顆存過的 kernel，
用 `tools/kernels.py flash <KEY>`，不要在 build tree 反向套 patch 重 build（見「8. Kernel 存檔」）。

> `uClibc-ng.config` 目前不影響實際建置結果（這個 target 走的是 musl，見
> `Architecture.md` 的工具鏈說明），改它不需要特別動作，但檔案還是會被
> `fetch.sh` 複製，習慣上跟其他設定檔一起處理。

### 2. `init/init.c`（PID 1，開機掛 SD 卡那支程式)

```sh
make initromfs
```

會重新編譯 `init`、重建 `rootfs/` 目錄、重新打包成
`buildroot-2026.02/output/images/rootfs.romfs`。這一步也是 `make build`
（跑完 buildroot 主編譯後）自動會做的最後一步，單獨改 `init.c` 不需要重跑整個
`make build`。

改完 romfs 後如果要燒到板子上，記得跟著跑 `make flash`（見下面「燒錄」章節）。

### 3. `cellphone/lv_port_linux/` 底下的原始碼（LVGL App 邏輯、`src/main.c`、
   `src/lib/*` 平台整合層等）

**看你改動要不要留到下次乾淨建置：**

- **只是想快速測試這次改動、還在反覆調整**：
  ```sh
  make cellphone-rebuild
  ```
  直接對「目前這個工作目錄」重跑 cmake 設定並 `cmake --build`，不會重新 clone、**不會**重套
  patch。前提是至少完整建置過一次（`lv_port_linux/` 目錄跟 cmake cache 要存在）。

- **改動已經定案，想確保下次乾淨建置（`make cellphone`）也會生效**：
  lvgl 的改動在 `cellphone/lv_port_linux/lvgl/` 提交，其餘在 `cellphone/lv_port_linux/` 提交
  （兩邊都在 `cellphone-patches` 分支），再匯出成 patch：
  ```sh
  cd cellphone/lv_port_linux/lvgl
  git add <檔案> && git commit -s       # 要併入既有改動時用 --amend 或 rebase
  cd -
  make cellphone-patches                # 更新 cellphone/*.patch
  git add cellphone/*.patch && git commit -s
  ```
  一個 commit 對應一個 patch。message 寫原本的問題、做法和實測結果，不要只寫改了什麼。
  既有的 commit 保留原檔名（依順序對應），新 commit 自動取下一個編號。在中間插入或調換 commit
  會讓後面的內容與檔名錯位，需要自己改名；刪掉 commit 時要先刪對應的 patch。

  `make cellphone` 會 **刪掉整個 `lv_port_linux/`、重新 clone，再用 `git am` 把 patch 重建成
  commit**，所以 commit 紀錄會一起回來，hash 也固定。如果目錄裡有未提交、未匯出的改動，
  或有獨立 commit 的其他分支、stash，它會停下來；確定要丟棄時用 `make cellphone FORCE=1`。
  `cellphone/cellphone-build.sh check` 可以單獨檢查。套用 `profiling` 的計時程式後目錄會有未提交
  改動，先 `profiling.sh remove` 再完整建置。

  注意事項：
  - **換了 patch（pull、切換主 repo 分支、手改 patch 檔）之後**，現有目錄和 patch 不一致，
    `make cellphone` 也會停下來。確認目錄裡沒有自己的改動，再用 `FORCE=1`。此時不要跑
    `make cellphone-patches`，它會用舊的 commit 覆蓋新的 patch。
  - **在 `lv_port_linux/` 不要用 `git add -A` 或 `git commit -a`**，只加自己改的檔案。那裡的
    `git status` 固定會顯示 `D cross_compile.cmake`（刻意刪除）和 `M lvgl`（submodule 停在
    `cellphone-patches`），兩者都不能提交，否則會匯出到 patch。
  - **committer 是 `cellphone-build`**，日期取 author date，這樣每次重建的 hash 才會相同；作者仍是
    原作者。自己新提交的 commit 重建後 hash 會變，所以主 repo 的文件不要引用 lvgl 的 hash，
    改引用主 repo 的 commit。既有 message 的 `Main-repo:` 那行就是主 repo 的 commit。
  - **其他本機分支不會保留**：重新 clone 後只有 `cellphone-patches` 和上游的預設分支。

之後任何一種都要跟著跑 `make rootfs-ext2`（見第 6 點）才會把新的 `lvglsim`
打包進 SD 卡 image。

### 4. `doomgeneric/doomgeneric/` 底下的原始碼（例如這次改的 `i_video.c`、
   `doomgeneric_drm.c`）

```sh
make doom-rebuild
```

`doomgeneric` 不是 clone+patch 模式（跟 cellphone 不一樣），原始碼本身就是持續
修改的巢狀 git repo，所以**直接改檔案、跑 `doom-rebuild` 就會生效**，不需要動
`doomgeneric/0001-doom-stm32f429-drm-nommu.patch`（那份 patch 只是給全新 clone
用的「可攜記錄」，建置流程不會用到它）。

注意 `make doom`（不加 `-rebuild`）只有在 `cellphone/build/bin/doomdrm`
**還不存在**時才會編译；如果它已經存在，`make doom` 什麼都不做，**不會**撿到你
的原始碼修改 —— 這是這次工作階段一開始容易搞混的地方，改了 DOOM 原始碼後永遠
要用 `doom-rebuild`。

會編出兩個 binary：`doomdrm-single`（單緩衝，預設，cellphone 用這個）跟 `doomdrm`
（雙緩衝，靠 `-DDOOM_DOUBLE_BUFFER` 編譯期切換）。

> DOOM 的建置依賴 `cellphone/build`（tslib 的 include/lib），所以第一次跑
> `doom-rebuild` 前至少要成功跑過一次 `make cellphone`。

跟 cellphone 一樣，改完要跑 `make rootfs-ext2` 才會進 SD 卡 image。

### 5. `datasheet/`、`docs/`、`README.md` 等純文件

不影響任何建置產物，改完不用跑任何腳本。

### 6. 任何最終要出現在 SD 卡（`rootfs-ext2.img`）裡的東西
   （`lvglsim`、`doomdrm`/`doomdrm-single`、`doom1.wad`、`cellphone/ts.conf`、
   `cellphone/pointercal`、`lv_demo_cellphone` 的 `assets/photos`…）

```sh
make rootfs-ext2
```

這步**只打包，不重新編譯**——它假設 `cellphone/build/bin/` 跟
`doomgeneric` 的 binary 已經是你要的最新版本。所以改動 cellphone/doom 原始碼
後，正確順序永遠是：

```
make cellphone-rebuild   # 或 make cellphone / make doom-rebuild，視改了什麼
make rootfs-ext2
```

### 7. 想燒到實體 STM32F429-Discovery 板子上

```sh
make flash
```

透過 buildroot board 目錄下的 `flash.sh`，用 OpenOCD/SWD 把
`bootloader + dtb + xipImage + rootfs.romfs` 組成一份 flat binary，寫進內部
flash（`0x08000000` 起）。這只涵蓋**內部 flash 的內容**（見 `Architecture.md`
的兩層 rootfs 說明）。

`make flash` 燒的是 buildroot `output/images/` 現在的 kernel。燒新 kernel 前先 `tools/kernels.py save`；
要燒以前的 kernel 則用 `tools/kernels.py flash <KEY>`（kernel 和 dtb 用存檔的，bootloader 與 romfs 用現在的），
見「8. Kernel 存檔」。

SD 卡內容（`rootfs-ext2.img`）另外燒，寫進板子上 `init.c` 會掛載的那個分割區
（`/dev/mmcblk0p1`）：

```sh
make sdcard SDCARD_DEV=/dev/sdX1
```

它會先重跑 `rootfs-ext2`，再要求重打一次裝置路徑確認。`SDCARD_DEV` 必須是**分割區**，
沒有預設值，也會拒絕整顆磁碟與主機的系統碟。若 `rootfs-ext2/` 曾用 root 建過，一般使用者
會刪不掉，改用 `sudo make sdcard …`。

**只換 SD 卡上的幾個檔案時不必拔卡：** SD 卡上已有 `/root/bin/swdrecv` 之後，可以經 ST-Link 傳檔，
詳見 `RemoteUpdate.md`：

```sh
make cellphone-rebuild
make push FILES="cellphone/build/bin/lvglsim"
```

### 8. Kernel 存檔：實驗間切換 kernel 不重新 build

每顆燒上板子的 kernel 都存一份在 `kernels/<KEY>/`（不進 git），之後要回到它就直接燒存檔，
不必在 buildroot 的 build tree 裡反向套 patch、改 config、重新 build。工具是
`tools/kernels.py`（`tools/` 不進 main，腳本在 perf-log）：

```sh
tools/kernels.py save [--label pb7] [--note "..."]   # 存下 buildroot 現在 build 出的 kernel
tools/kernels.py build <commit> [--note "..."]       # 在 tmp/kernel-build 依某個 main commit 補建一份
tools/kernels.py list                                # 列出存檔
tools/kernels.py which                               # 板上跑的是哪一份（比對 /proc/version）
tools/kernels.py flash <KEY>                         # 燒錄某一份並驗證
```

- **KEY** 是 `<main commit>-<輸入雜湊>[-<label>]`。雜湊涵蓋 kernel tarball、`patches/linux/*.patch`、
  `linux.config`，輸入相同雜湊就相同。輸入和 commit 不同（實驗中）時必須加 `--label`。
- **存什麼：** `xipImage`、dtb（燒錄用）；`System.map`、`vmlinux`、`offsets.json`（physmap、swoprof
  讀的符號和 struct 位置）；`config`、`inputs/`（當時的 `linux.config` 與 patches）；`INFO`；`SHA256SUMS`。
  只存 kernel：bootloader 和 `rootfs.romfs` 燒錄時用 `output/images/` 現有的。
- **save** 只收 `tools/linux-check.sh` 檢查過、和 git 追蹤的輸入完全一致的 build；沒有最近一次乾淨的
  檢查時它會自己先跑。**build** 用 linux-check 的方式在自己的目錄建置，不動 buildroot 的 build tree。
- **flash** 檢查 `SHA256SUMS`，經 `flash.sh` 燒錄，用 SWD 讀回 flash 比對，開機後確認 `/proc/version`
  和存檔一致。
- **分析工具：** `KERNEL=<KEY>` 讓 `tools/physmap.py`（含 `scenario_mem.py --physmap`）和
  `tools/swoprof.py` 改用存檔的符號；不設就用 buildroot 的 build tree。physmap 會經 SWD 讀板上的
  `linux_banner`，和所選的 kernel 不同就停止；swoprof 只警告，並把 KEY 記在 `meta.json`，之後
  `--analyze` 會用同一份。

做 kernel 實驗的流程：

1. `tools/kernels.py which`：確認板上的 kernel 有存檔；沒有的話先查清楚是誰燒的。
2. 改 kernel、`make linux-rebuild`、`tools/linux-check.sh`，`tools/kernels.py save --label <名稱>`，再燒錄。
3. 量測時設 `KERNEL=<KEY>`；`tools/perf_record.sh commit` 會在 perf-log 的紀錄加上 `Kernel: <KEY>`
   trailer（取 `$KERNEL`，沒設就用 `which` 問板子）。
4. 回到原本的 kernel：`tools/kernels.py flash <原本的 KEY>`。build tree 不必還原；之後要採用哪個版本，
   再把它的輸入（存檔的 `inputs/`）提交進 main。

## 常用組合速查表

| 改了什麼 | 跑什麼 |
|---|---|
| 全新環境 / 想重現 CI | `make` |
| `patches/*`、`buildroot.config`、`linux.config` | `rm -rf buildroot-2026.02 && make fetch defconfig build` |
| 只想改 kernel `.config` | `make linux-menuconfig && make linux-rebuild && make initromfs`，燒錄前 `tools/linux-check.sh` + `tools/kernels.py save --label <名稱>` |
| `init/init.c` | `make initromfs` |
| `cellphone/lv_port_linux/` 原始碼（快速迭代） | `make cellphone-rebuild && make rootfs-ext2` |
| `lv_port_linux/` 或 `lvgl/` 的改動要留下來 | 在該 repo `git commit -s`，再 `make cellphone-patches`，然後提交 `cellphone/*.patch` |
| 拿到新的 `cellphone/000N-*.patch`（pull、切換分支） | `make cellphone FORCE=1 && make rootfs-ext2`（會丟棄 `lv_port_linux/` 的本機改動） |
| `doomgeneric/doomgeneric/*.c`（例如 `i_video.c`） | `make doom-rebuild && make rootfs-ext2` |
| 只想重新打包 SD 卡 image（binary 沒變） | `make rootfs-ext2` |
| 燒錄 kernel 前確認沒有未追蹤的改動並存檔 | `tools/linux-check.sh`（`--board` 連板上 flash 一起比），看 `tmp/linux-check/report/summary.txt`；通過後 `tools/kernels.py save` |
| 燒錄內部 flash | `make flash` |
| 存下這次 build 的 kernel / 換回某個存檔的 kernel | `tools/kernels.py save` / `tools/kernels.py flash <KEY>`（見「Kernel 存檔」） |
| 板上跑的是哪一顆 kernel | `tools/kernels.py which` |
| 重新打包並燒錄 SD 卡 | `make sdcard SDCARD_DEV=/dev/sdX1` |
| 不拔卡更換 SD 卡上的檔案 | `make push FILES="cellphone/build/bin/lvglsim"`（見 `RemoteUpdate.md`） |
| 建置完想驗收 | `./check.sh` |

## 常見誤區

- **改了 DOOM 或 cellphone 原始碼，卻沒加 `-rebuild`**：`make doom` 有「已存在就跳過」的檢查，
  所以沒有效果。`make cellphone` 則會重新 clone 並套 patch；有未匯出的改動時它會停下來，這時
  不要直接加 `FORCE=1`，那會洗掉改動。只是要測試就用 `make cellphone-rebuild`。
- **改完 cellphone/doom 原始碼，忘記跑 `make rootfs-ext2`**：`cellphone-rebuild`
  / `doom-rebuild` 只更新 `cellphone/build/bin/` 底下的 binary，SD 卡 image
  （`rootfs-ext2.img`）不會自動重新打包。
- **改了 `patches/musl/*.patch`**：同樣不會自動重新套用。只換 musl 不必重建整個 buildroot：
  把新 patch 複製到 `buildroot-2026.02/package/musl/`，跑
  `make -C buildroot-2026.02 musl-dirclean musl`，再 `make -o cellphone initromfs` 重新打包 romfs
  （`-o cellphone` 跳過 cellphone 的重新 clone），最後 `make flash`。程式都是動態連結 libc，
  busybox、lvglsim 不用重編。燒錄前可以把新的 `libc.so` 放到 SD 卡，用
  `-Wl,-dynamic-linker,/root/<目錄>/libc.so` 連結測試程式，先在板上試新的 libc。
- **改了 `patches/linux/*.patch` 卻直接 `make build`**：`build` 不會重新套用
  patch，它只是對已經解壓/套過 patch 的 `buildroot-2026.02/` 樹跑編譯。要先
  `rm -rf buildroot-2026.02 && make fetch`。
