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
| `[ … ]` / `test` | musl 的 FDPIC `setjmp` 以 PC 相對位址讀 `__hwcap`，讀到錯值後執行 FPA 指令 → UsageFault → panic | `read x < FILE 2>/dev/null && …` 判斷檔案是否存在 |
| `while read l; do …; done < FILE` | 只有第一次從檔案讀，之後改讀 console，shell 卡住 | `busybox cat FILE`。已卡住時一次送一個 Ctrl-D，看到 prompt 就停 |
| 在 prompt 送 Ctrl-D | PID 1 結束 → panic | 不要送 |
| 前景執行會阻塞的程式 | 沒有 controlling tty，Ctrl-C 無效 | 加 `&`，用 `kill PID` 結束 |
| 直接打 `ps`、`cat` | 沒有 applet symlink | `busybox ps`；`busybox --list` 看有哪些 |

## 記憶體

- no-MMU：每個映射都要實體連續，碎片化會一直累積到重開機。DOOM 結束後若再重開
  `lvglsim`，可能因為配不到連續記憶體而失敗（order-8），這時要 reset。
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

## 效能事實（實測）

| 項目 | 數值 |
|---|---|
| 核心時脈 | 168 MHz |
| 從 SDRAM 抓指令 | 約 2.44 cycles/byte（沒有 I-cache） |
| 一次 stack spill | 約 48 cycles，相當於 20 bytes 指令 |
| DOOM 繪圖迴圈搬到內部 SRAM，加上區域變數化 | timedemo 5.64 → 9.35 fps |

cellphone 換主題與桌面滑動（`0019688` 起換主題不重建畫面，之前的版本會重建）：

| 項目 | 數值 |
|---|---|
| 換主題，`31af9ac`：點選項到新畫面出現（Settings → Display，20 次） | 中位數 6.76 s（選單關閉後約 5.6 s） |
| 換主題，`7a4e16d`：同上，同樣先 reset、走訪、開過 DOOM（8 次） | 中位數 6.85 s |
| 換主題，`0019688`：同上（8 次） | 中位數 4.06 s（4.02–4.08 s） |
| 桌面左右滑，`31af9ac`：幀間隔（每次約 10–14 幀，24 次） | 中位數 92 ms、平均約 99 ms、p90 184 ms、最長 276 ms |
| 桌面左右滑，`7a4e16d`：同上 | 中位數 92 ms、平均約 100 ms、p90 184–199 ms、最長 276 ms |
| 桌面左右滑，`0019688`：同上 | 中位數 92 ms、平均約 98 ms、p90 184 ms、最長 276 ms |
| LVGL heap，`0019688`：Display 頁連續換主題 20 次 | 每次之後 107.7–107.8 KB，沒有累積；回桌面 328.5 KB，與換之前相同 |

- 量法：不改程式，經 SWD 輪詢 LTDC 的 framebuffer 位址，翻頁一次算一幀。滑動的觸控事件經
  UART 注入，約每 0.1 s 一點，所以拖曳階段的幀率受輸入限制，只適合用同一個量法比較版本。
- 換主題的時間會隨 `lvglsim` 這次執行的狀態變動：同一個 `7a4e16d` 在別的狀態量到 7.25 s 和
  7.64 s，原因未查。比較版本時要用同樣的步驟（reset → 走訪 → DOOM → 量）。
- 換主題的時間從開始注入觸控算起，注入本身約 1.3 s。
- 動畫中的畫面截圖會有橫線，LCD 上沒有：讀一張約 3.5 s，期間 buffer 已翻頁很多次，讀到的是
  還沒畫完的後台 buffer。先暫停 CPU 再讀就不會有。
- 不要用 `-Os`：它讓 DOOM 的旋轉迴圈多了 3 個 spill，慢了 18%。
- 內部 SRAM `0x20020000` 起放 DOOM 的繪圖迴圈；CCM（`0x10000000`）不能執行程式碼。
- 比較 fps 要固定 gametic 範圍，不要固定秒數，否則快的版本會播到不同的畫面。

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
