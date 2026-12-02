# =====================================================================
# Makefile — 自動化編譯與測試
#
# 常用指令：
#   make               編譯 build/d1 的 server、client（含除錯功能）
#   make baseline      編譯錯誤示範版 build/d1/baseline
#   make DEBUG=0 all   編譯 build/d0 的版本（除錯呼叫在編譯期被移除）
#   make test          編譯全部後執行 extended.py 與 verify.py
#   make evidence      make test 之後把結果存進 evidence/
#   make capture       編譯後執行封包擷取（需要 root，建議改用 sudo sh capture.sh）
#   make clean         刪除 build/
#
# 注意：Makefile 的註解不能寫在變數設定的同一行後面，
#       否則 # 前面的空白會被算進變數值。
# =====================================================================

# 將兩種 DEBUG 版本分開輸出，避免重用不同編譯設定的成品。
# ?= 表示「外部沒指定才設定」：直接打 make 時 DEBUG=1
DEBUG ?= 1
# 輸出目錄：build/d1 或 build/d0
D := build/d$(DEBUG)
# 編譯參數：
#   -std=c11                    使用 C11 標準
#   -D_POSIX_C_SOURCE=200809L   開啟 POSIX 函式的宣告
#   -DDEBUG=$(DEBUG)            把 DEBUG 傳給程式碼（net.h 用 #if DEBUG 判斷）
#   -Wall -Wextra -Werror       開啟警告，並把警告當錯誤
#   -O2                         最佳化等級 2
FLAGS := -std=c11 -D_POSIX_C_SOURCE=200809L -DDEBUG=$(DEBUG) -Wall -Wextra -Werror -O2
# 執行時從程式所在目錄載入 libprobe.so，方便整個建置目錄一起搬移。
#   -L$(D)                到輸出目錄找函式庫
#   -lprobe               連結 libprobe.so（-l 會自動補上 lib 前綴與 .so）
#   -Wl,-rpath,'$$ORIGIN' 執行時到「執行檔所在目錄」找 .so；$$ 是 Makefile 中 $ 的跳脫寫法
LINK := -L$(D) -lprobe -Wl,-rpath,'$$ORIGIN'
# .PHONY：這些名稱不是真的檔案，每次都要執行
.PHONY: all baseline test
# 預設目標（第一個目標）：server 與 client
all: $(D)/server $(D)/client
# 錯誤示範版
baseline: $(D)/baseline
# 建立輸出目錄；$@ 代表這條規則的目標名稱
$(D):
	mkdir -p $@
# 網路共用函式以位置獨立碼編譯成動態函式庫，供 client 與 server 連結。
#   | $(D)    「僅順序相依」：目錄要先存在，但目錄時間戳改變不會觸發重編
#   -fPIC     產生位置獨立碼（共享函式庫必須）
#   -shared   輸出成 .so
$(D)/libprobe.so: net.c net.h | $(D)
	$(CC) $(FLAGS) -fPIC -shared net.c -o $@
# 靜態樣式規則：build/d1/client 對應 client.c；$< 是第一個相依檔（client.c）
$(D)/client: $(D)/%: %.c $(D)/libprobe.so
	$(CC) $(FLAGS) $< $(LINK) -o $@
# server 由 server.c 與 monitor.c 兩個檔一起編成；任一檔或 monitor.h 改了就重編
$(D)/server: server.c monitor.c monitor.h $(D)/libprobe.so
	$(CC) $(FLAGS) server.c monitor.c $(LINK) -o $@
# 錯誤示範版：同樣的檔案，多加 -DBASELINE 讓 #ifdef BASELINE 那段生效
$(D)/baseline: server.c monitor.c monitor.h $(D)/libprobe.so
	$(CC) $(FLAGS) -DBASELINE server.c monitor.c $(LINK) -o $@
# 測試流程：
#   1. 先確保目前設定的 all 與 baseline 已編好
#   2. $(MAKE) 遞迴呼叫 make，分別編出 d0 與 d1（extended.py 兩種都要用）
#   3. extended.py：除錯開關、函式庫連結、監控指令、12 條同時連線
#   4. verify.py：正常版與錯誤版對照；PROBE_TIMEOUT=5 讓逾時測試只需等 5 秒
test: all baseline
	$(MAKE) DEBUG=0 all
	$(MAKE) DEBUG=1 all
	python3 extended.py
	PROBE_TIMEOUT=5 python3 verify.py $(D)

.PHONY: evidence
# 產生證據檔（先跑完整 test）：
#   1. 建立 evidence 目錄
#   2. verify.py 結果先寫到 runtime.new；失敗就印出內容並以錯誤結束
#   3. 成功才改名成 runtime.txt，避免失敗時蓋掉舊證據
#   4. 印出結果
#   5. 用 ldd 記錄 server、client 實際載入哪個 libprobe.so
evidence: test
	mkdir -p evidence
	PROBE_TIMEOUT=5 python3 verify.py $(D) > evidence/runtime.new || { cat evidence/runtime.new; exit 1; }
	mv evidence/runtime.new evidence/runtime.txt
	cat evidence/runtime.txt
	ldd $(D)/server $(D)/client > evidence/linkage.txt

.PHONY: clean capture
# 刪除所有編譯產物
clean:
	rm -rf build
# 先編譯，再執行封包擷取腳本（tcpdump 需要 root 權限）
capture: all
	sh capture.sh
