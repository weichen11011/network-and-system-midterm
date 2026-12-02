# Sysprobe 第一階段
在 Ubuntu 的專案目錄執行：

```sh
make DEBUG=1 all
./build/d1/server 8080
```

在第二個終端機進入相同目錄，執行 `./build/d1/client 8080`。在提示符號依序輸入 CPU、MEM、CLIENTS、EXIT。單次查詢可用 `./build/d1/client 8080 INFO`。

CPU 以兩次間隔約 100 ms 的 /proc/stat 讀值計算整體忙碌百分比。MEM 的已用容量為 MemTotal 減 MemAvailable，單位為 KiB。

父行程在 fork 前建立 MAP_SHARED 匿名映射並維護連線計數。active 包含查詢者本身，父行程回收子行程後才扣除。total 是自啟動起成功建立 worker 的累計數，rejected 記錄容量不足或建立 worker 失敗的次數。子行程只讀取計數。快速連入或離開時，各欄位可能取自不同瞬間。

## 驗證
停止手動啟動的 server，再執行 make evidence。需要 gcc、make、Python 3、binutils、pstree 和 ss。證據位於 evidence/。本階段未重新擷取封包。