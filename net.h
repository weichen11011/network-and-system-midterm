/*
 * net.h — 共享函式庫 libprobe.so 的「目錄」
 *
 * .h 檔只放「宣告」：告訴編譯器函式名稱、參數與回傳型別。
 * 真正的程式碼寫在 net.c。client.c 與 server.c 都 #include 這個檔，
 * 所以兩邊用的是同一組收發函式。
 */

/* 確保同一次編譯中這個標頭檔只會被引入一次，避免重複宣告 */
#pragma once
/* 引入 size_t 型別（無號整數，專門表示「大小、長度」） */
#include <stddef.h>

/* 把字串 s 完整送到 socket fd。成功回傳 0，失敗回傳 -1 */
int send_text(int fd, const char *s);
/* 從 fd 讀「一行」（到 '\n' 為止）存進 buf，最多 cap 個位元組。
 * 回傳 1 = 完整一行；0 = 對方正常關閉；-1 = 錯誤 */
int read_line(int fd, char *buf, size_t cap);
/* 把字串轉成 1～65535 的整數，不合法回傳 -1。
 * 除了埠號，server 也拿它來檢查 PROBE_LIMIT、PROBE_TIMEOUT 這類正整數設定 */
int port_number(const char *s);

/* 編譯時關閉 DEBUG 會直接移除呼叫；啟用後仍需 PROBE_DEBUG=1 才輸出。
 * DEBUG 的值由 Makefile 以 -DDEBUG=1 或 -DDEBUG=0 傳入 */
#if DEBUG
/* DEBUG=1：debug_log 是真正的函式（實作在 net.c） */
void debug_log(const char *message);
#else
/* DEBUG=0：前置處理器把每個 debug_log(...) 換成「什麼都不做」的 ((void)0)，
 * 呼叫在編譯階段就消失，執行檔裡沒有任何除錯程式碼。
 * 寫成 ((void)0) 而不是空白，是為了讓 debug_log("x"); 仍是一條合法敘述 */
#define debug_log(message) ((void)0)
#endif
