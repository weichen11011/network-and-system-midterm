/*
 * net.c — 共享函式庫 libprobe.so 的實作
 *
 * Makefile 用 -fPIC -shared 把這個檔編成 build/d?/libprobe.so，
 * client 與 server 執行時都會動態載入它。
 */

#include "net.h"        /* 自己的宣告，確保實作與宣告一致 */
#include <sys/socket.h> /* send、recv、MSG_NOSIGNAL */
#include <errno.h>      /* errno、EINTR：系統呼叫失敗時的錯誤代碼 */
#include <stdio.h>      /* fprintf、stderr */
#include <stdlib.h>     /* getenv、strtol */
#include <string.h>     /* strcmp、strlen */
#include <unistd.h>     /* getpid */

/* ===================================================================
 * debug_log：印出除錯訊息（第二層「執行期」開關）
 * 只有 DEBUG=1 編譯時這段才存在；DEBUG=0 時整段不編譯（見 net.h）
 * =================================================================== */
#if DEBUG
void debug_log(const char *message) {
    /* 讀環境變數 PROBE_DEBUG；沒設定時 getenv 回傳 NULL */
    const char *setting = getenv("PROBE_DEBUG");
    /*變數存在且設定為1才執行*/
    /* setting 必須寫在 && 前面：若它是 NULL，&& 會「短路」，
     * 不會執行 strcmp(NULL, ...) 而當掉。strcmp 在兩字串相等時回傳 0 */
    if (setting && strcmp(setting, "1") == 0)
        /* 以 PID 區分 client 與 server 的除錯訊息。 */
        /* 寫到 stderr，不會混進 stdout 的正常輸出；
         * pid_t 大小因系統而異，所以轉成 long 再用 %ld 印 */
        fprintf(stderr, "DEBUG pid=%ld %s\n", (long)getpid(), message);
}
#endif

/* ===================================================================
 * port_number：驗證連接埠或正整數設定值，合法範圍為 1 到 65535。
 * 例："8080" → 8080；"abc"、"80x"、"0"、"70000"、"" → -1
 * =================================================================== */
int port_number(const char *s) {
    /* strtol 會讓 end 指向「第一個沒被轉換的字元」 */
    char *end;
    /* 把 s 當十進位（第三個參數 10）解析成 long */
    long n = strtol(s, &end, 10);
    /*要求輸入非空 解析到字串結尾 且數值為1~65535*/
    /*   *s          字串不是空的
     *   !*end       解析到字串結尾，沒有多餘字元（擋掉 "80abc"）
     *   n > 0       大於 0（擋掉 "0"、"-5"）
     *   n <= 65535  不超過 16 位元上限
     * 條件運算子 ?: ：全部成立回傳 (int)n，否則回傳 -1 */
    return (*s && !*end && n > 0 && n <= 65535) ? (int)n : -1;
}

/* ===================================================================
 * send_text：保證把整個字串送完
 * =================================================================== */
int send_text(int fd, const char *s) {
    /* send 可能只送出部分資料，持續補送；MSG_NOSIGNAL 避免斷線觸發 SIGPIPE。 */
    /* 這叫「短寫（short write）」：要送 100 bytes 可能只送出 60 就回來。
     * left = 還剩幾個位元組沒送 */
    size_t left = strlen(s);
    /* 還有剩就繼續送 */
    while (left) {
        /* n = 實際送出的位元組數（失敗為 -1）。
         * MSG_NOSIGNAL：對方已斷線時，Linux 預設會發 SIGPIPE 直接殺掉程式，
         * 加上這個旗標改成「回傳錯誤」，讓程式自己處理。
         * ssize_t 是有號版的 size_t，因為要能表示 -1 */
        ssize_t n = send(fd, s, left, MSG_NOSIGNAL);
        /*呼叫被訊號打斷且未成功送出 重新嘗試*/
        if (n < 0 && errno == EINTR) continue;
        /*其他錯誤或沒有進度時*/
        if (n <= 0) return -1;
        /* 指標往後移 n 格，跳過已送出的部分 */
        s += n;
        /* 剩餘量扣掉 n */
        left -= (size_t)n;
    }
    /* 全部送完 → 成功 */
    return 0;
}

/* ===================================================================
 * read_line：從 TCP 讀「一行」
 * 逐位元組讀到 LF：完整命令回傳 1，乾淨 EOF 回傳 0，格式或 I/O 錯誤回傳 -1。
 *
 * 為什麼需要它？TCP 是「位元組串流」，沒有「一則訊息」的概念：
 * 對方送 "PING\n"，你可能分兩次收到 "PI" 和 "NG\n"，也可能兩行黏在一起。
 * 所以要自己定義邊界（這裡用 '\n'），一直讀到邊界出現為止。
 * =================================================================== */
int read_line(int fd, char *buf, size_t cap) {
    /* buf 目前已存了幾個字元 */
    size_t used = 0;
    /* 緩衝區還沒滿就繼續讀 */
    while (used < cap) {
        char c;
        /* 從 TCP socket 讀一個 byte；回傳值 n 表示讀到的數量或錯誤。 */
        ssize_t n = recv(fd, &c, 1, 0);
        /* 被訊號打斷 → 重讀 */
        if (n < 0 && errno == EINTR) continue;
        /*對方關閉連線時，若已收到半行則回傳-1，完全沒有新資料則回傳0*/
        if (n == 0) return used ? -1 : 0;
        /*其他讀取錯誤*/
        /* 或收到 NUL 字元（'\0'）→ 拒絕。C 字串遇到 '\0' 就當成結尾，
         * "PING\0junk" 交給 strcmp 會被誤認為 "PING"，BASELINE 版就是這樣被騙 */
        if (n < 0 || c == 0) return -1;
        /* 讀到換行 = 一行結束 */
        if (c == '\n') {
            /* 在換行的位置補上字串結尾 '\0'（換行本身不存）。
             * 此時 used 一定 < cap，不會寫出界 */
            buf[used] = 0;
            return 1;
        }
        /* 一般字元：存進 buf[used]，然後 used 加 1 */
        buf[used++] = c;
    }
    /* 迴圈結束代表 buf 滿了還沒遇到換行 → 指令太長 → 錯誤 */
    return -1;
}
