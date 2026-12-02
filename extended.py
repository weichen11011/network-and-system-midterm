"""Record Linux runtime observations from the released C programs.

extended.py — 延伸測試與證據收集

兩種用法：
  python3 extended.py           完整測試：4 種除錯組合 + 函式庫連結 + 監控指令 + 12 條同時連線
  python3 extended.py traffic   只跑 12 條同時連線（capture.sh 擷取封包時使用）
需要 server 未佔用的埠（預設 8080，可用環境變數 PORT 改），以及 pstree、ss、ldd、readelf。
"""
# os：讀環境變數
import os
# Path：路徑操作
from pathlib import Path
# Popen 啟動背景程式；PIPE 接管輸出；check_output 取輸出；run 執行並等待
from subprocess import Popen, PIPE, check_output, run
# socket：開 TCP 連線
import socket
# sys：讀命令列參數
import sys
# time：sleep
import time
# ExitStack：一次管理多個要關閉的資源
from contextlib import ExitStack

# 證據輸出資料夾
out = Path("evidence")
out.mkdir(exist_ok=True)
# 埠號：環境變數 PORT，沒設就用 8080
port = int(os.getenv("PORT", "8080"))
def save(name, value):
    """把文字存到 evidence/name，需要時自動建立子資料夾"""
    path = out / name
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(value)

# 同時保留 12 條連線，比對 worker PID、父子關係及連線關閉後的回收結果。
def traffic():
    with ExitStack() as stack:
        # 開 12 條連線（每條 4 秒逾時），全部同時存在
        peers = [stack.enter_context(socket.create_connection(("127.0.0.1",port),timeout=4)) for _ in range(12)]
        # makefile 把 socket 包成檔案物件，可以用 write / readline；buffering=0 不緩衝
        streams = [stack.enter_context(s.makefile("rwb", buffering=0)) for s in peers]
        def request(f, cmd):
            """送一筆指令（補換行），讀一行回覆並去掉頭尾空白"""
            f.write((cmd+"\n").encode())
            return f.readline().decode().strip()
        # 每條連線各送一次 INFO
        replies=[request(f,"INFO") for f in streams]
        # 從 "OK pid=503 os=..." 抓出 PID：split() 取第二段 "pid=503"，再切出 503
        pids={int(r.split()[1].split("=")[1]) for r in replies}
        # 必須有 12 個不同的 PID
        assert len(pids)==12
        # 從任一個 worker 的 /proc/<pid>/status 讀出 PPid（父行程 PID）
        parent=int(Path(f"/proc/{min(pids)}/status").read_text().split("PPid:")[1].split()[0])
        # 父行程目前的子行程清單
        children=Path(f"/proc/{parent}/task/{parent}/children")
        # 12 個 worker 必須「剛好」就是父行程的全部子行程
        assert pids==set(map(int,children.read_text().split()))
        # 存下行程樹（pstree）與子行程狀態（ps）
        save("concurrency/process_tree.txt",check_output(["pstree","-ap",str(parent)],text=True)+check_output(["ps","-o","pid,ppid,stat,cmd","--ppid",str(parent)],text=True))
        # 存下這個埠上的 TCP 連線狀態（應有 12 條 ESTAB）
        save("concurrency/socket_states.txt",check_output(["ss","-tn","sport","=",str(port)],text=True))
        # 12 條連線都還能回 PONG
        assert all(request(f,"PING")=="PONG" for f in streams)
        # 在第一條連線依序測試各監控指令，每個都要回 "OK "
        for cmd in "CPU MEM UPTIME LOAD PROC STATUS CLIENTS HELP".split():
            reply=request(streams[0],cmd)
            assert reply.startswith("OK "), (cmd,reply)
            # 12 條連線都開著，CLIENTS 的 active 必須是 12
            if cmd=="CLIENTS": assert "active=12 " in reply
            replies.append(cmd+" "+reply)
        save("concurrency/client_responses.txt","\n".join(replies)+"\n")
    # 離開 with → 12 條連線全部關閉。最多等 2 秒（100 × 0.02），直到子行程清單變空
    for _ in range(100):
        if not children.read_text().strip(): break
        time.sleep(.02)
    # 所有 worker 都必須已被回收
    assert not children.read_text().strip()
    save("concurrency/test_result.txt",f"PASS parent={parent} simultaneous={sorted(pids)} reaped=12\n")

if __name__=="__main__":
    # 參數是 traffic → 只跑同時連線測試（server 由呼叫者先啟動）
    if sys.argv[1:]==["traffic"]:
        traffic()
    else:
# 檢查兩種編譯設定與兩種環境設定，共四組除錯輸出組合。
        for build in (0,1):
            server=f"build/d{build}/server"
            client=f"build/d{build}/client"
            for runtime in (0,1):
                # 複製目前的環境變數，再設定 PROBE_DEBUG
                env=dict(os.environ,PROBE_DEBUG=str(runtime))
                # 啟動 server，接管它的 stdout 與 stderr
                with Popen([server,str(port)],stdout=PIPE,stderr=PIPE,env=env,text=True) as srv:
                    try:
                        assert srv.stdout.readline()=="READY\n"
                        # 用 client 查一次 INFO；check=True 表示結束碼不是 0 就丟例外
                        r=run([client,str(port),"INFO"],capture_output=True,text=True,check=True,env=env)
                        # 只在 d0 + PROBE_DEBUG=0 這一輪額外做功能測試
                        if (build,runtime)==(0,0):
                            traffic()
                            # 互動模式：一次餵四筆指令
                            commands="CPU\nMEM\nCLIENTS\nEXIT\n"
                            cli=run([client,str(port)],input=commands,text=True,capture_output=True,check=True)
                            # 剛好四行回覆
                            cpu,mem,counts,bye=cli.stdout.splitlines()
                            # CPU 百分比在 0～100 之間
                            assert 0<=float(cpu.split("=")[1])<=100
                            # 把 "total_kib=... used_kib=..." 轉成字典
                            fields=dict(x.split("=") for x in mem.split()[1:])
                            # 已用量在 0 到總量之間
                            assert 0<=int(fields["used_kib"])<=int(fields["total_kib"])
                            # 此時只有自己一條連線；累計 14 = 1 次 INFO + 12 次 traffic + 這一次
                            assert "active=1 " in counts and "total=14 " in counts and bye=="OK bye"
                            save("interactive.txt",cli.stdout)
                    finally:
                        # 不論成功失敗都要關掉 server，並取得它的 stderr（日誌）
                        srv.terminate()
                        _,log=srv.communicate(timeout=4)
                    # client 與 server 的 stderr 裡有沒有 DEBUG，
                    # 必須剛好等於「d1 且 PROBE_DEBUG=1」
                    for message in (r.stderr,log):
                        assert ("DEBUG pid=" in message)==bool(build and runtime)
                    save(f"debug/d{build}-r{runtime}.txt",r.stdout+r.stderr+log)
            # 同時驗證動態相依宣告與實際載入路徑，確認兩端使用 libprobe.so。
            for exe in (server,client):
                # ldd：執行時實際載入的路徑；readelf -d：執行檔宣告需要的函式庫（DT_NEEDED）
                ldd=check_output(["ldd",exe],text=True)
                elf=check_output(["readelf","-d",exe],text=True)
                assert "libprobe.so => /" in ldd and "[libprobe.so]" in elf
                save("linkage/"+exe.replace("/","-")+".txt",ldd+elf)
        print("PASS debug 4/4, linkage 4/4, monitoring, 12 concurrent clients and cleanup")
