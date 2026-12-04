# RemoteUpdate

這份文件回答一個問題：**「改了 SD 卡上的程式（`lvglsim`、`doomdrm`…），怎麼不拔卡就換上去？」**
建置請看 `WorkFlow.md`，板上操作的地雷請看 `Board.md`。

> **狀態：** 主機端測試已通過（`swdpush/test_host.py`），**尚未在板子上跑過**。
> 下面的速度是估計值，第一次上板時要量實際數字並更新這裡。

## 用法

```sh
make push FILES="cellphone/build/bin/lvglsim"
# 等同
swdpush/swdpush.py cellphone/build/bin/lvglsim                     # 目的地預設 /root/<檔名>
swdpush/swdpush.py doomgeneric/doomgeneric/doom1.wad:/root/doom1.wad
swdpush/swdpush.py --dry-run cellphone/build/bin/lvglsim             # 只列出計畫，不碰板子
```

| 選項 | 作用 |
|---|---|
| `--no-reset` | 傳檔前不重開。板上程式照跑，檔案用 rename 替換，執行中的舊版不受影響 |
| `--no-final-reset` | 傳檔後不重開 |
| `--dry-run` | 只檢查參數並列出要傳的檔案 |

結束碼：0 成功、2 參數錯誤、3 傳輸或 checksum 失敗、5 console 或 reset 失敗、6 板子或 ST-Link 正被使用。

**第一次使用前**，`/root/bin/swdrecv` 要在 SD 卡上：最後一次照舊 `make rootfs-ext2` 加
`make sdcard`。之後只有下列情況還需要拔卡：

- 整張 SD 卡重建（檔案系統損壞、改分割、大量檔案異動）。
- kernel、romfs、`init` 的改動不在 SD 卡上，本來就用 `make flash` 經 ST-Link 更新，不需要拔卡。

## 為什麼這樣做

限制條件：

1. 不改 kernel，也不改內部 flash 上的 XIP 區段（kernel、device tree、romfs 的 `/init`）。
2. 正式執行時，要載入 RAM 的東西（busybox 等）不能變大。

板子現況（建置設定）：沒有 MMU、沒有 `/dev/mem`、`CONFIG_USB_SUPPORT` 與 `CONFIG_NET` 都關閉，
`/root` 是 SD 卡上可寫的 ext2，busybox 有 `zcat`、`cksum`、`chmod`、`mv`、`sync`。

選擇的做法是 **SWD 寫入 RAM，板上小程式落地**：

- 沒有 MMU，程式拿到的位址就是實體位址。主機經 ST-Link（OpenOCD）直接寫進 `swdrecv`
  自己配置的緩衝區，不需要 kernel 支援。
- Cortex-M4 沒有資料快取，SWD 寫入後板上立刻看得到。CPU 照常執行，不需要暫停。
- `swdrecv` 放在 SD 卡的 `/root/bin`，約 9 KB，只在傳檔時由工具啟動，平常開機和執行 `lvglsim`
  時不會載入。kernel、romfs、busybox 都沒有改。

考慮過但沒採用的做法：

| 做法 | 不採用的原因 |
|---|---|
| **SWO** | SWO 是單向的，只能從板子送資料出來（PC 取樣、ITM），不能寫入 |
| UART 加 `busybox dd` | 不用新程式，但 `uart.py` 為了防 USART 漏字每 byte 間隔 2 ms，495 KB 要約 16 分鐘；不限速約 45 秒但沒驗證過，而且會佔用 console |
| USB gadget | 要開 USB 與 dwc2 gadget、改 device tree，違反限制 1。mass storage 還有一個硬傷：`/root/bin/sh` 就在 SD 卡上，卸載 SD 卡 shell 就壞了 |

## 流程

```
主機 swdpush.py                                 板子
─────────────────                               ──────────────────────────────
拿 /tmp/stm32-board.lock
hw_reset（ST-Link 拉 NRST）  ──────────────→    重開，等到 shell prompt
console: swdrecv /root/.swdpush.gz & ──────→    malloc 2 × 32 KB，印出 ctl 位址與 pid
拿 /tmp/swoprof.lock，開 OpenOCD
核對 ctl 的 magic、版本、pid
每塊 gzip 資料：
  等該格 SEQ == 0
  load_image 寫資料，再寫 LEN、SEQ = k ──→    看到 SEQ == k：寫入檔案，SEQ = 0
寫 TOTAL、EOF = 1           ───────────→        收完：fsync，STATE = DONE
讀到 STATE，寫 EOF = 2      ───────────→        收到確認才結束
關 OpenOCD，放 ST-Link 鎖
console: zcat > DEST.swdpush-new && chmod && cksum
比對 cksum，相同才 mv 到 DEST，再 sync
hw_reset，下一次量測從乾淨的記憶體開始
```

- **控制區** 是 `swdrecv.c` 裡的 `ctl[]`：一組 32-bit word，索引在 `swdrecv.c` 與 `swdpush.py`
  兩邊各定義一次，改一邊要同步改另一邊。
- **兩格輪流：** 板上寫 SD 卡時，主機同時寫另一格。
- **主機斷線：** 超過 30 秒（`-t`）沒有進展，`swdrecv` 會刪掉暫存檔並結束，不會一直佔用記憶體。
- **結束前等確認：** `swdrecv` 結束後記憶體可能被別人拿去用，晚到的讀取會讀到垃圾。所以它設好
  STATE 後要等主機寫 `EOF = 2` 才結束。

## 正確性

- **先壓縮再傳：** lvglsim 941 KB → gzip 495 KB。不用 xz：預設字典很大，8 MB 的板子不一定解得開。
- **一定要比對 `cksum`：** busybox 的 `zcat` 遇到 CRC 錯誤時**仍回傳 0**（主機上實測），不能只看
  指令有沒有成功。工具比對板上與主機的 POSIX `cksum`（值與大小都要相同）。
- **先寫暫存檔再 rename：** 傳到一半失敗，`DEST` 仍是舊版。執行中的程式不會遇到 `ETXTBSY`，
  因為舊檔沒有被覆寫。
- **檔案權限** 從主機的原始檔複製。
- 不會再出現「換卡後讀到舊的頁面快取」：寫入經過 kernel，快取一定是新的。

## 和其他使用者共用板子

| 鎖 | 持有時間 | 誰會拿 |
|---|---|---|
| `/tmp/stm32-board.lock` | 整次執行，從第一次 reset 到最後一次 reset | 目前只有 `swdpush.py` |
| `/tmp/swoprof.lock` | 開著 OpenOCD 的期間 | `swdpush.py`、`swoprof.py`、`screenshot.py`、`uart.py reset` |

- 兩把鎖都拿不到時立刻結束（結束碼 6），不會等待。
- 另外會檢查 OpenOCD 的 Tcl 埠 6666 有沒有人在用，因為 `lvmem.py` 開 OpenOCD 時不拿鎖。
- **限制：** 板子鎖是自願遵守的。其他量測腳本目前不拿它，所以 `swdpush.py` 預設的 reset 仍可能打斷
  正在進行的量測。確定板子沒人在用再執行，或用 `--no-reset --no-final-reset`。
- console 的使用者會看到工具送出的指令，標記為 `swdpush`。

## 遠端重開

- `tools/uart.py reset`（`hw_reset()`）用 OpenOCD 讓 ST-Link 拉 NRST
  （`connect_assert_srst` + `reset run`）。這是系統 reset：CPU、kernel、SDRAM 重新開始。
  它也會設好 DBG_SLEEP，之後 OpenOCD 才連得上閒置中的板子。
- **不能遠端斷電：** 板子的電來自 ST-Link 那條 USB，ST-Link 無法切斷自己的電源；主機的 hub
  （Intel 8087:0024）也不支援逐埠斷電。NRST reset 不會重置 SD 卡、LCD 和觸控晶片的電源，
  ST-Link 本身卡死（SWO 的已知問題）也救不回來。真的需要時，要加支援逐埠斷電、可用 `uhubctl`
  控制的 USB hub，或 USB 電源繼電器。
- 更換 SD 卡上的程式只需要 NRST reset，不需要斷電。

## 速度（估計，未實測）

| 項目 | 估計 |
|---|---|
| SWD 寫入 | 截圖讀 150 KB 約 3.5 s（含 OpenOCD 啟動），所以至少約 45 KB/s；2 MHz 的理論上限約 160 KB/s |
| lvglsim（gzip 495 KB） | SWD 約 3–11 s，加上兩次 reset 與 console，整次約 1 分鐘 |
| doom1.wad（4.2 MB） | 壓縮率低，SWD 約 30–90 s |

工具每個檔案都會印出實際的 SWD 時間與 KiB/s，第一次上板後把實測值填回這一節。

## 測試

```sh
swdpush/test_host.py
```

在主機上編譯同一份 `swdrecv.c`，用 `/proc/PID/mem` 代替 SWD，用本機 shell 代替板上 console
（`/root` 對應到暫存目錄）。涵蓋：空檔、1 byte、剛好一塊、1 MB、3 MB、覆蓋舊檔、傳輸中資料損壞
（要拒絕且保留舊檔）、主機中途斷線（`swdrecv` 要逾時結束並刪掉暫存檔）。

主機測試涵蓋不到：OpenOCD 的 `load_image`、`mdw`、`mww`，板上 hush 的語法，以及實際速度。
第一次上板時要確認。

## 檔案

| 檔案 | 內容 |
|---|---|
| `swdpush/swdrecv.c` | 板上接收程式（`make swdrecv` 交叉編譯，`make rootfs-ext2` 放進 `/root/bin`） |
| `swdpush/swdpush.py` | 主機端工具。console 與 reset 用主 checkout 的本機 `tools/board.py`、`tools/uart.py` |
| `swdpush/test_host.py` | 主機端測試 |
