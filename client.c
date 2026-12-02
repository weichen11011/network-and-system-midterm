/*
 * client.c — 用戶端
 *
 * 用法：
 *   client PORT COMMAND   單次查詢：送一筆、印出回覆就結束
 *   client PORT           互動模式：從鍵盤（或管線）讀多筆指令，全部走同一條連線
 * 結束碼：0 成功；1 連線錯誤或最後一筆回覆是 ERR；2 用法錯誤
 */

#include "net.h"       /* send_text、read_line、port_number、debug_log */
#include <arpa/inet.h> /* sockaddr_in、htons、htonl、INADDR_LOOPBACK */
#include <stdio.h>     /* fputs、fgets、puts、perror、snprintf */
#include <string.h>    /* strlen、strchr、strcmp、strncmp */
#include <unistd.h>    /* isatty、alarm、close */

int main(int argc,char **argv) {
    /* 參數是 2 個（程式名、埠號）或 3 個（再加指令）才解析埠號，否則設 -1 */
    int port=(argc==2 || argc==3)?port_number(argv[1]):-1;
    /* 埠號不合法 → 印用法並以結束碼 2 離開 */
    if (port<1) { fputs("usage: client PORT [COMMAND]\n",stderr);return 2; }
    /* 建立 IPv4（AF_INET）TCP（SOCK_STREAM）socket；失敗回傳 -1 */
    int fd=socket(AF_INET,SOCK_STREAM,0);
    /* 目標位址：127.0.0.1:port。
     * htons/htonl 把數字轉成網路位元組順序（大端序）；
     * h=host、n=network、s=short（16 位元）、l=long（32 位元） */
    struct sockaddr_in addr={.sin_family=AF_INET,.sin_port=htons(port),.sin_addr.s_addr=htonl(INADDR_LOOPBACK)};
    /* socket 建立失敗，或連不上（connect 回傳非 0）→ 印錯誤並離開。
     * perror 會在 "connect: " 後面印出原因，例如 Connection refused */
    if (fd<0 || connect(fd,(void*)&addr,sizeof addr)) { perror("connect");return 1; }
    /* cmd：要送的指令（最多 63 字元 + '\n' + '\0' = 65）；reply：收到的回覆 */
    char cmd[65],reply[1024];
    /* 最後的結束碼 */
    int result=0;
    /* 有 COMMAND 參數時只查詢一次；否則沿用同一條連線讀取多個命令。 */
    do {
        if (argc==3) {
            /* 單次查詢：指令超過 63 字元或含換行 → 結束碼 2（注意：不會印任何訊息） */
            if (strlen(argv[2])>63 || strchr(argv[2],'\n')) return 2;
            /* 在指令後面補上換行，例如 "INFO\n" */
            snprintf(cmd,sizeof cmd,"%s\n",argv[2]);
        } else {
            /* 互動模式：標準輸入是終端機（isatty(0) 為真）才印提示字元；
             * 用管線餵資料時就不印。fflush 讓提示立刻顯示 */
            if (isatty(0)) { fputs("sysprobe> ",stdout);fflush(stdout); }
            /* 讀一行指令（fgets 會保留結尾的 '\n'）；讀到檔尾（Ctrl+D）→ 結束迴圈 */
            if (!fgets(cmd,sizeof cmd,stdin)) break;
            /* 讀到的內容沒有 '\n' → 這行太長被截斷，或最後一行沒換行 → 結束碼 2 */
            if (!strchr(cmd,'\n')) { fputs("command too long or incomplete\n",stderr);result=2;break; }
        }
        /* 限制整次收送等待時間，並以 LF 判斷伺服器回覆是否完整。 */
        /* 10 秒內沒完成，SIGALRM 的預設動作會終止 client，避免永遠卡住 */
        alarm(10);
        /* 除錯訊息（d1 且 PROBE_DEBUG=1 才會印） */
        debug_log("request sent");
        /* 送出指令並讀一行回覆；任一失敗 → 印錯誤、結束碼 1、跳出迴圈。
         * 常見原因：server 逾時關閉連線、觸發速率限制、server 已停止 */
        if (send_text(fd,cmd) || read_line(fd,reply,sizeof reply)!=1) { fputs("connection closed or incomplete response\n",stderr);result=1;break; }
        /* alarm(0) 取消鬧鐘；印出回覆（puts 自動補換行）；
         * 回覆以 "ERR" 開頭 → result=1，否則 0 */
        alarm(0);puts(reply);result=!strncmp(reply,"ERR",3);
    /* 互動模式（argc==2）且剛送的不是 EXIT → 繼續下一筆；單次查詢只跑一輪 */
    } while (argc==2 && strcmp(cmd,"EXIT\n"));
    /* 關閉連線，回傳結束碼 */
    close(fd);return result;
}
