#!/bin/sh
# =====================================================================
# capture.sh — 擷取 Sysprobe 的 TCP 封包並產生分析報告
#
# 用法：先 make，再 sudo sh capture.sh（tcpdump 需要 root）
# 擷取內容：3 筆單次查詢（INFO、PING、STATUS）+ 12 條同時連線
# 產出：evidence/packets/ 底下的 pcap、解碼文字、分析報告，以及 sniff_result.md
# =====================================================================

# -e：任何指令失敗就立刻結束；-u：使用未定義的變數視為錯誤
set -eu
# 埠號：環境變數 PORT，沒設就用 8080（${PORT:-8080} 是 shell 的預設值語法）
port=${PORT:-8080}
# 輸出資料夾
dir=evidence/packets
mkdir -p "$dir"
# 確認有安裝 tcpdump；沒有的話這行失敗，set -e 讓腳本結束
command -v tcpdump >/dev/null
# server、cap 分別存 server 與 tcpdump 的 PID，先設為空字串
server=
cap=
# 無論正常結束或遭中斷，都停止本腳本啟動的擷取與伺服器行程。
cleanup() {
    # tcpdump 還在跑 → 送 SIGINT（等同 Ctrl+C）讓它寫完檔案再結束；|| true 避免清理中斷
    if [ -n "$cap" ]; then kill -INT "$cap" 2>/dev/null || true; wait "$cap" || true; fi
    # server 還在跑 → 送 SIGTERM 結束並等待
    if [ -n "$server" ]; then kill "$server" 2>/dev/null || true; wait "$server" || true; fi
}
# 腳本離開（EXIT）時自動呼叫 cleanup
trap cleanup EXIT
# 收到 Ctrl+C 或 SIGTERM 時以錯誤結束（接著觸發上面的 EXIT → cleanup）
trap 'exit 1' INT TERM
# 先啟動 loopback 封包擷取，再等待就緒，避免漏掉三向交握。
#   -U 每個封包立刻寫檔   -i lo 監聽本機迴路介面   -nn 不把 IP 與埠轉成名稱
#   -s 0 擷取完整封包    -w 寫成 pcap 檔          "tcp port $port" 只抓這個埠
#   2>... 把 tcpdump 的狀態訊息存到 tcpdump.log；最後的 & 讓它在背景執行
tcpdump -U -i lo -nn -s 0 -w "$dir/sysprobe.pcap" "tcp port $port" 2>"$dir/tcpdump.log" &
# $! = 最後一個背景程式的 PID
cap=$!
# 等待函式：一直檢查檔案 $1 裡有沒有出現文字 $2，同時確認行程 $3 還活著
wait_ready() {
    i=0
    until grep -q "$2" "$1"; do
        # kill -0 不送訊號，只檢查行程是否存在；不存在 → 失敗 → 腳本結束
        kill -0 "$3"
        # 最多等 100 × 0.05 = 5 秒；超過時 [ ] 判斷失敗 → 腳本結束
        i=$((i+1)); [ "$i" -lt 100 ]; sleep .05
    done
}
# 等 tcpdump 印出 "listening on"
wait_ready "$dir/tcpdump.log" 'listening on' "$cap"
# 先清空 server.log（: 是什麼都不做的指令，> 把檔案截成空的）
: >"$dir/server.log"
# 在背景啟動 server，stdout 與 stderr（2>&1）都寫進 server.log
build/d1/server "$port" >"$dir/server.log" 2>&1 &
server=$!
# 等 server 印出 READY
wait_ready "$dir/server.log" READY "$server"
# 先執行單次查詢，再製造 12 條重疊連線，供封包與行程證據交叉比對。
for cmd in INFO PING STATUS; do build/d1/client "$port" "$cmd"; done
PORT="$port" python3 extended.py traffic
# 等 2 秒，讓所有連線的 FIN/ACK 封包也被抓到
sleep 2
# 停止擷取並等待 tcpdump 寫完；清空 cap，避免 cleanup 再 kill 一次
kill -INT "$cap"; wait "$cap"; cap=
# 解碼成文字：-tttt 完整日期時間、-S 絕對序號、-r 讀檔
tcpdump -nn -tttt -S -r "$dir/sysprobe.pcap" >"$dir/packets.txt"
# 同上，再加 -A 用 ASCII 顯示封包內容（看得到 INFO、PONG 等文字）
tcpdump -nn -tttt -S -A -r "$dir/sysprobe.pcap" >"$dir/payload_analysis.txt"
# 檢查解碼結果裡真的有這三個關鍵字；缺一個 → grep 失敗 → 腳本結束
for word in INFO PONG busy_pct; do grep -q "$word" "$dir/payload_analysis.txt"; done
# 產生分析報告
python3 packet_report.py "$port"
