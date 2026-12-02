"""packet_report.py — 從 tcpdump 解碼結果產生封包分析報告

由 capture.sh 呼叫：python3 packet_report.py PORT
讀取 evidence/packets/packets.txt 與 payload_analysis.txt，
輸出 evidence/packets/packet_analysis.md 與專案根目錄的 sniff_result.md。
"""
# Path：路徑操作
from pathlib import Path
# re：正規表示式
import re
# sys：讀命令列參數
import sys

# 封包證據資料夾
d=Path("evidence/packets")
# 讀入解碼文字，每行一個封包
lines=(d/"packets.txt").read_text().splitlines()
# 命令列第一個參數是 server 埠號
port=sys.argv[1]
# 依旗標與目的埠找出開啟連線的 SYN，再擷取第一條連線作序號分析。
# 只有 [S]（不是 [S.]）且送往 server 埠的，才是 client 發起連線的 SYN
syn=[s for s in lines if "Flags [S]" in s and f"> 127.0.0.1.{port}:" in s]
# 至少要有 12 條連線（traffic 測試開了 12 條）
assert len(syn)>=12
# 從第一個 SYN 抓出 client 的「位址.埠」，例如 127.0.0.1.57894
peer=re.search(r"IP (127\.0\.0\.1\.\d+) >",syn[0])[1]
# 篩出這條連線的所有封包（client 位址後面接空白或冒號，兩個方向都會抓到）
flow=[s for s in lines if peer+" " in s or peer+":" in s]
# 統計每種旗標組合出現幾次，例如 S、S.、.、P.、F.、R、R.
flags={flag:sum("Flags ["+flag+"]" in s for s in lines) for flag in ("S","S.",".","P.","F.","R","R.")}
# 報告開頭：封包總數、連線數、旗標統計、序號判讀說明，接著放第一條連線的完整封包
report=f"""# SNIFF RESULT

Ubuntu loopback, TCP port {port}. The capture contains {len(lines)} decoded TCP records and {len(syn)} opening SYNs. Flag counts by exact combination: {flags}.

The first INFO exchange below uses absolute sequence numbers. SYN and FIN each consume one sequence number. ACK identifies the next expected byte. PSH accompanies application data. Payload length counts bytes, including the LF delimiter. A TCP segment boundary need not be an application record boundary.

```text
"""+ "\n".join(flow)+"\n```\n\n"
# 從 ASCII 解碼確認命令及回覆確實出現在擷取的封包中。
# errors="replace"：遇到無法解碼的位元組用替代字元，不要讓程式出錯
payload=(d/"payload_analysis.txt").read_bytes().decode(errors="replace")
for token in ("INFO","PONG","STATUS","OK busy_pct="):
    # 找到關鍵字第一次出現的位置（找不到會丟例外 → 報告失敗）
    start=payload.index(token)
    # 取從關鍵字開始的那一行，最多 200 字元，加進報告
    report+="* Observed payload: `"+payload[start:].splitlines()[0][:200]+"`\n"
report+="\nConcurrent sockets and the matching worker PIDs are recorded in ../concurrency/. The PCAP and both full decodes accompany this report.\n"
# 同一份報告寫到兩個位置
(d/"packet_analysis.md").write_text(report)
Path("sniff_result.md").write_text(report)
