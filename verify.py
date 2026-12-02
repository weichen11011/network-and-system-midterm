"""Linux integration demo. Run with make test.

verify.py — 正常版與錯誤版的對照測試

用法：PROBE_TIMEOUT=5 python3 verify.py build/d1   （由 make test / make evidence 呼叫）

測試內容：
  1. 正常版：同時開 12 條連線，證明是 12 個子行程「同時」服務
  2. 兩版各跑四組異常輸入（超長、分段、NUL、閒置），斷言兩版結果不同
  3. 每輪最後用 C 寫的 client 開新連線，確認 server 還活著
任何 assert 失敗都會丟出例外、以非 0 結束碼離開；全部通過才印 PASS。
注意：閒置測試只等 5.5 秒，所以正常版必須以 PROBE_TIMEOUT=5 啟動（預設是 30 秒）。
"""
# ExitStack：動態累積多個「離開時要做的清理動作」
from contextlib import ExitStack
# Path：物件導向的路徑操作（可以用 / 串接）
from pathlib import Path
# re：正規表示式，用來從回覆抓出 PID
import re
# platform：取得核心版本
import platform
# socket：直接操作 TCP，才能做出分段、NUL 等異常輸入
import socket
# subprocess：啟動 server 與 client
import subprocess
# sys：讀命令列參數
import sys
# time：sleep
import time

# 第一個參數是輸出目錄，例如 build/d1
build = Path(sys.argv[1])
# 測試用的固定埠號
port = 41873

# 將 Ubuntu 版本與核心版本一併記錄，方便辨識測試環境。
for field in Path("/etc/os-release").read_text().splitlines():
    if field.startswith("PRETTY_NAME="):
        # split("=", 1) 只切第一個等號；strip('"') 去掉雙引號
        print("System:", field.split("=", 1)[1].strip('"'))
        break
print("Kernel:", platform.release())

def connect():
    """連到測試 server；timeout=8 表示任何操作超過 8 秒就丟例外，避免卡死"""
    return socket.create_connection(("127.0.0.1", port), timeout=8)

## 讀取測試回復
def line(sock):
    """一次讀 1 byte，直到讀到換行或對方關閉，回傳讀到的 bytes（含換行）"""
    data = bytearray()
    while not data.endswith(b"\n"):
        part = sock.recv(1)
        ## 對方關閉連線
        # recv 回傳空的 b"" 代表對方關閉
        if not part:
            break
        data.extend(part)
    return bytes(data)

# 以相同輸入比較保護版與基準版，驗證分段、超長、NUL 與閒置逾時行為。
for name in ("server", "baseline"):
    # protected = True 代表正在測正常版
    protected = name == "server"
    ## 管理Server
    # with 區塊結束時，ExitStack 會「倒序」執行登記的清理動作
    with ExitStack() as stack:
        ## 啟動並透過管線取得標準輸出
        # PROBE_TIMEOUT 由 Makefile 設在環境變數裡，子行程會繼承
        srv = subprocess.Popen([build/name, str(port)], stdout=subprocess.PIPE)
        # 倒序執行 → 離開時先 terminate（送 SIGTERM），再 wait 等它結束
        stack.callback(srv.wait)
        stack.callback(srv.terminate)
        ## 等待ready確認server已可接受連線
        assert srv.stdout.readline() == b"READY\n"
        print(name, "parent", srv.pid)

        # ---------- 測試 1（只測正常版）：12 條同時連線 ----------
        if protected:
            # 用另一個 ExitStack 管理 12 條連線，區塊結束時全部關閉
            with ExitStack() as clients:
                # 一口氣開 12 條連線，而且都不關，讓它們同時存在
                peers = [clients.enter_context(connect()) for _ in range(12)]
                pids = set()
                for s in peers:
                    s.sendall(b"INFO\n")
                    reply = line(s)
                    # 從 "OK pid=數字 os=" 抓出數字
                    pid = int(re.match(rb"OK pid=(\d+) os=", reply)[1])
                    pids.add(pid)
                    # 印出本地埠號與回覆
                    print(s.getsockname()[1], reply.decode().strip())
                # 取得父行程目前仍存活的子行程，核對同時連線證據。
                children = Path(f"/proc/{srv.pid}/task/{srv.pid}/children").read_text()
                ## 要求恰有12個不同的PID
                # 而且全都是父行程「當下」的子行程（<= 在集合上代表子集合）
                assert len(pids) == 12 and pids <= set(map(int, children.split()))
                print("12 open clients; simultaneous children:", children)
                # 沿用原連線送出 PING，確認每個 worker 仍可回覆 PONG。
                for s in peers:
                    s.sendall(b"PING\n")
                    assert line(s) == b"PONG\n"

        # ---------- 測試 2：超長指令（80 個 X） ----------
        # 在新連線送出超長命令，比較兩版本的處理方式。
        with connect() as s:
            s.sendall(b"X"*80+b"\n")
            try:
                observed=line(s)
            except ConnectionResetError:
                # server 關閉時還有未讀資料，核心會送 RST → 連線被重設
                observed=b""
            print("oversized:", repr(observed))
            # 正常版：read_line 超過 64 字元回 -1 → 直接關閉，收不到任何回覆
            # 錯誤版：把前 63 個 X 當成一筆指令 → ERR unknown command
            assert observed == (b"" if protected else b"ERR unknown command\n")

        # ---------- 測試 3：分段傳送 "PI" + "NG\n" ----------
        with connect() as s:
            s.sendall(b"PI")
            if protected:
                # 正常版：停 0.1 秒讓 "PI" 單獨到達；server 應繼續等換行，不回應
                time.sleep(0.1)
            else:
                # 錯誤版：一次 recv 就當一筆，"PI" 立刻被判為未知指令
                assert line(s) == b"ERR unknown command\n"
            s.sendall(b"NG\n")
            result = line(s)
            assert result == (b"PONG\n" if protected else b"ERR unknown command\n")
            print("split PING:", result)

        # ---------- 測試 4：夾帶 NUL 字元 ----------
        with connect() as s:
            s.sendall(b"PING\0junk\n")
            try:
                result = line(s)
            except ConnectionResetError:
                result = b""
            # 正常版：拒絕並關閉；錯誤版：C 字串在 \0 截斷，誤判為 PING
            assert result == (b"" if protected else b"PONG\n")
            print("embedded NUL:", result or "connection closed")

        # ---------- 測試 5：閒置 5.5 秒 ----------
        with connect() as s:
            time.sleep(5.5)
            if protected:
                # 正常版：5 秒期限到，worker 被 SIGALRM 終止，recv 讀到空
                assert s.recv(1) == b""
                print("idle 5.5s: worker closed connection")
            else:
                # 錯誤版：沒有期限，worker 還在，送 PING 依然有回應
                s.sendall(b"PING\n")
                assert line(s) == b"PONG\n"
                print("idle 5.5s: worker still serves PING")

        # ---------- 收尾：C client 開新連線查 INFO ----------
        # check_output：執行程式並取得輸出；結束碼不是 0 就丟例外
        print("fresh client:", subprocess.check_output([build/"client", str(port), "INFO"], text=True).strip())
# 走到這裡代表所有 assert 都通過
print("PASS")
