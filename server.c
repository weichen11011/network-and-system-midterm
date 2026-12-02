/*
 * server.c — 伺服器
 *
 * 用法：[PROBE_LIMIT=N] [PROBE_TIMEOUT=秒] server PORT
 * 架構：
 *   父行程：poll + accept 等新連線、檢查名額、fork 出 worker、回收結束的 worker
 *   worker（子行程）：執行 session()，在同一條連線上處理多筆指令
 *   共享記憶體：父行程在 fork 前建立，存放 active / total / rejected 三個計數
 * 編譯時加 -DBASELINE 會產生「錯誤示範版」，用來和正常版對照。
 */

/* 開啟 GNU 擴充功能，才能使用 SOCK_NONBLOCK 等 Linux 專屬旗標 */
#define _GNU_SOURCE
#include "net.h"         /* send_text、read_line、port_number、debug_log */
#include "monitor.h"     /* monitor()：產生系統指標回覆 */
#include <arpa/inet.h>   /* sockaddr_in、htons、ntohs、INADDR_LOOPBACK */
#include <errno.h>       /* errno、EINTR、EAGAIN */
#include <fcntl.h>       /* 檔案控制常數 */
#include <poll.h>        /* poll、struct pollfd */
#include <signal.h>      /* sigaction、signal、kill、SIGTERM、SIGINT */
#include <stdio.h>       /* puts、fputs、perror、snprintf */
#include <stdlib.h>      /* getenv */
#include <string.h>      /* strcmp、strcpy、strcat、strspn、strcspn */
#include <sys/mman.h>    /* mmap、munmap：共享記憶體 */
#include <sys/wait.h>    /* waitpid、WNOHANG：回收子行程 */
#include <time.h>        /* time */
#include <unistd.h>      /* fork、close、alarm、sleep、write、getpid、_exit */

/* 名額陣列的大小，也是 PROBE_LIMIT 的上限 */
#define SLOTS 64
/* 父行程更新共享計數，子行程透過繼承的映射讀取；各欄位不是原子快照。 */
/* active   = 目前正在服務的連線數
 * total    = 啟動以來成功建立 worker 的累計數
 * rejected = 因為額滿或 fork 失敗而拒絕的次數 */
struct shared {
    unsigned active, total, rejected;
};
/* 名額表：workers[i] 存佔用第 i 格的 worker PID，0 代表空位。
 * 只有父行程使用這個陣列 */
static pid_t workers[SLOTS];

/* 指向共享記憶體中的計數結構 */
static struct shared *state;
/* 停止旗標。volatile sig_atomic_t 是「訊號處理函式可以安全寫入」的型別 */
static volatile sig_atomic_t stopping;
/* 訊號處理函式只設定旗標，交由主迴圈結束服務並清理資源。 */
/* (void)sig 只是告訴編譯器「這個參數故意不用」，避免 -Werror 的警告 */
static void stop(int sig) { (void)sig; stopping=1; }
/* 回收已結束的 worker 後，釋放槽位並扣除活動連線數。 */
/* 在名額表裡找到這個 PID，把那格設回 0，active 減 1 */
static void reap(pid_t pid) {
    for (int i=0;i<SLOTS;i++) if (workers[i]==pid) { workers[i]=0; state->active--; break; }
}
/* 產生 CLIENTS 指令的回覆，數字直接讀共享記憶體 */
static void clients(char *out,size_t cap) {
    snprintf(out,cap,"OK active=%u total=%u rejected=%u",state->active,state->total,state->rejected);
}

/* ===================================================================
 * session：worker 的工作——服務一條連線
 *   fd      這條連線的 socket
 *   port    client 的埠號（只用在日誌）
 *   timeout 每筆指令的等待期限（秒）
 * =================================================================== */
static void session(int fd, unsigned port,int timeout) {
    /* cmd：收到的指令（最多 63 字元 + '\0'）；reply：要回傳的內容 */
    char cmd[64],reply[1024];
    /* start = 連線建立時間；window = 目前這一秒的速率計算視窗 */
    time_t start=time(NULL),window=start;
    /* 這一秒內已處理的指令數 */
    unsigned rate=0;
    debug_log("worker started");
    /* 無限迴圈：同一條連線依序處理多筆指令，直到 break */
    for (;;) {
/* 基準版本將一次 recv 視為命令；保護版本等待 LF，避免 TCP 分段造成誤判。 */
#ifdef BASELINE
        /* ---------- 錯誤示範版 ---------- */
        /* 這版不用 timeout，(void) 用來避免「未使用參數」警告 */
        (void)timeout;
        /* 一次 recv 最多讀 63 bytes，直接當成一筆指令（錯誤假設：一次 send = 一次 recv） */
        ssize_t n=recv(fd,cmd,sizeof cmd-1,0);
        /* 對方斷線（0）或錯誤（-1）→ 結束 */
        if (n<=0) break;
        /* 補上字串結尾 */
        cmd[n]=0;
        /* strcspn 回傳第一個 '\n' 的位置，把它改成 '\0' 去掉換行 */
        cmd[strcspn(cmd,"\n")]=0;
#else
        /* ---------- 正常版 ---------- */
        /* 每次讀取前重設期限；逾時由預設 SIGALRM 終止此 worker。 */
        /* alarm 會覆蓋上一次的倒數，所以每等一筆新指令就重新計時 */
        alarm(timeout);
        /* 讀完整一行；不是 1（完整一行）就結束 session */
        if (read_line(fd,cmd,sizeof cmd)!=1) break;
#endif
        /* 以整秒為視窗限制每個連線的命令數，超過 32 次後回覆並關閉。 */
        time_t now=time(NULL);
        /* 進入新的一秒 → 重設視窗與計數 */
        if (now!=window) { window=now; rate=0; }
        /* 先把計數加 1，再判斷是否超過 32；超過就回 ERR rate limit */
        if (++rate>32) strcpy(reply,"ERR rate limit");
        /* 以下是 server 自己處理的指令 */
        else if (!strcmp(cmd,"PING")) strcpy(reply,"PONG");
        else if (!strcmp(cmd,"HELP")) strcpy(reply,"OK INFO PING CPU MEM UPTIME LOAD PROC STATUS CLIENTS HELP EXIT");
        else if (!strcmp(cmd,"EXIT")) strcpy(reply,"OK bye");
        else if (!strcmp(cmd,"CLIENTS")) clients(reply,sizeof reply);
        /* 其他指令交給 monitor.c */
        else {
            int n=monitor(cmd,reply,sizeof reply);
            /* 0 = monitor 也不認得 */
            if (!n) strcpy(reply,"ERR unknown command");
            /* 負值 = 讀 /proc 失敗 */
            if (n<0) strcpy(reply,"ERR metrics unavailable");
        }
        /* 日誌僅記錄合法大寫命令，避免原始輸入夾帶控制字元。 */
        char logline[256];
        /* valid = 指令非空，且每個字元都是 A～Z（strspn 算出開頭連續符合的字元數） */
        int valid=*cmd && strspn(cmd,"ABCDEFGHIJKLMNOPQRSTUVWXYZ")==strlen(cmd);
        /* 組出一行日誌：時間、worker PID、client 埠、指令、結果、連線已建立秒數。
         * 結果是 ERR 時記完整訊息，否則只記 OK */
        int len=snprintf(logline,sizeof logline,"time=%ld pid=%ld peer=127.0.0.1:%u cmd=%s result=%s duration_s=%ld\n",
            (long)now,(long)getpid(),port,valid?cmd:"invalid",!strncmp(reply,"ERR",3)?reply:"OK",(long)(now-start));
        /* 長度正常（沒出錯、沒截斷）才寫到 stderr（檔案描述元 2）；
         * 直接用 write 系統呼叫，一次寫完一整行 */
        if (len>0 && (size_t)len<sizeof logline) if (write(2,logline,(size_t)len)<0) perror("log");
        /* 回覆補上換行（協定規定每行以 LF 結尾） */
        strcat(reply,"\n");
        /* 送出回覆；送失敗、指令是 EXIT、或觸發速率限制 → 結束 session */
        if (send_text(fd,reply)<0 || !strcmp(cmd,"EXIT") || rate>32) break;
    }
}

/* ===================================================================
 * main：父行程
 * =================================================================== */
int main(int argc,char **argv) {
    /* 需要剛好一個參數（埠號） */
    int port=argc==2?port_number(argv[1]):-1;
    /* 讀兩個環境變數；沒設定時 getenv 回傳 NULL */
    const char *setting=getenv("PROBE_LIMIT"),*deadline=getenv("PROBE_TIMEOUT");
    /* 沒設定就用預設：名額 32、逾時 30 秒；有設定就用 port_number 驗證是正整數 */
    int limit=setting?port_number(setting):32, timeout=deadline?port_number(deadline):30;
    /* 任一設定不合法（名額須 1～64、逾時須 ≥1）→ 印錯誤、結束碼 2 */
    if (port<1 || limit<1 || limit>SLOTS || timeout<1) { fputs("invalid port, limit or timeout\n",stderr); return 2; }
    /* 必須在 fork 前建立 MAP_SHARED，父子行程才會共用同一份計數。 */
    /* mmap 參數：NULL 讓核心挑位址；大小 = 結構大小；可讀可寫；
     * MAP_ANONYMOUS 不對應任何檔案；MAP_SHARED 讓 fork 出的子行程看到同一份。
     * 一般變數在 fork 後會「各自一份」，只有共享映射才是真正共用 */
    state=mmap(NULL,sizeof *state,PROT_READ|PROT_WRITE,MAP_ANONYMOUS|MAP_SHARED,-1,0);
    if (state==MAP_FAILED) { perror("shared state");return 1; }
    /* 設定 Ctrl+C（SIGINT）與 kill（SIGTERM）都交給 stop() 處理 */
    struct sigaction sa={.sa_handler=stop};
    /* 初始化訊號遮罩（使用 sigaction 的標準步驟） */
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM,&sa,NULL); sigaction(SIGINT,&sa,NULL);
    /* 僅監聽本機 IPv4；非阻塞的監聽 socket 配合 poll 定期檢查停止旗標。 */
    /* SOCK_NONBLOCK：accept 沒有連線時立刻回傳，不會卡住。同一行也宣告 yes=1 */
    int fd=socket(AF_INET,SOCK_STREAM|SOCK_NONBLOCK,0),yes=1;
    /* 綁定位址 127.0.0.1:port */
    struct sockaddr_in addr={.sin_family=AF_INET,.sin_port=htons(port),.sin_addr.s_addr=htonl(INADDR_LOOPBACK)};
    /* 依序：socket 是否成功 → SO_REUSEADDR（重啟時可立刻重用埠）→ bind → listen（佇列 64）。
     * 任一失敗 → 印錯誤（例如 listen: Address already in use）並結束 */
    if (fd<0 || setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&yes,sizeof yes) || bind(fd,(void*)&addr,sizeof addr) || listen(fd,64)) { perror("listen");return 1; }
    /* 宣告就緒；fflush 確保接管線時（測試程式）立刻收到 READY */
    puts("READY");fflush(stdout);
    /* 主迴圈：直到收到 Ctrl+C 或 SIGTERM（stopping 變成 1） */
    while (!stopping) {
        pid_t done;
        /* 非阻塞回收所有已結束的子行程，避免累積殭屍行程。 */
        /* waitpid(-1, ..., WNOHANG)：有結束的子行程就回傳其 PID，沒有就回傳 0，不等待 */
        while ((done=waitpid(-1,NULL,WNOHANG))>0) reap(done);
        /* 監看監聽 socket 是否有新連線（POLLIN） */
        struct pollfd p={.fd=fd,.events=POLLIN};
        /* 最多等 50 毫秒；沒事（0）或被訊號打斷（-1）→ 回到迴圈開頭，
         * 順便檢查 stopping、回收子行程。這就是不會卡死在 accept 的原因 */
        if (poll(&p,1,50)<=0) continue;
        /* addr 在這裡被重複利用：accept 會把 client 的位址寫進去 */
        socklen_t size=sizeof addr;
        /* 取得這條連線專用的新 socket */
        int peer=accept(fd,(void*)&addr,&size);
        /* 失敗：被訊號打斷或暫時沒連線（EAGAIN）就直接重試；其他錯誤記錄並等一秒 */
        if (peer<0) { if (errno!=EINTR && errno!=EAGAIN) { perror("accept"); sleep(1); } continue; }
        /* 先檢查 worker 容量，額滿時直接回覆 ERR busy。 */
        /* 從第 0 格開始找第一個空位 */
        int slot=0;
        while (slot<limit && workers[slot]) slot++;
        /* 找到 limit 都沒空位 → 拒絕：計數加 1、回 ERR busy、關閉連線 */
        if (slot==limit) { state->rejected++; send_text(peer,"ERR busy\n");close(peer);continue; }
        /* 先把計數加上去（fork 失敗時會再扣回） */
        state->active++;
        state->total++;
        /* 每條連線交由獨立子行程處理；父子關閉各自不使用的描述符。 */
        /* fork 回傳：0 → 現在在子行程；>0 → 在父行程（值為子行程 PID）；-1 → 失敗 */
        pid_t pid=fork();
        if (!pid) {
            /* 子行程：把 SIGTERM、SIGINT 改回預設動作（直接結束），
             * 不要沿用父行程的 stop()；再關掉用不到的監聽 socket */
            signal(SIGTERM,SIG_DFL); signal(SIGINT,SIG_DFL); close(fd);
            /* 服務這條連線；ntohs 把網路位元組順序的埠號轉回一般數字。
             * 結束後關閉連線，用 _exit 離開（不清空從父行程繼承的 stdio 緩衝區） */
            session(peer,ntohs(addr.sin_port),timeout);close(peer);_exit(0);
        }
        /* fork 失敗：把剛加的計數扣回，記錄錯誤，算一次拒絕 */
        if (pid<0) { state->active--; state->total--; perror("fork");state->rejected++; }
        /* fork 成功：把 worker 的 PID 記進名額表 */
        else workers[slot]=pid;
        /* 父行程不需要這條連線（已交給子行程），關掉自己的那份 */
        close(peer);
    }
    /* 離開主迴圈 = 收到停止訊號。先關掉監聽 socket，不再接新連線 */
    close(fd);
    /* 停止接收後終止剩餘 worker，等待回收再解除共享映射。 */
    /* SIGKILL 無法被攔截，保證 worker 一定結束 */
    for (int i=0;i<limit;i++) if (workers[i]) kill(workers[i],SIGKILL);
    /* 阻塞地回收所有子行程；被訊號打斷（EINTR）就繼續等，沒有子行程了才離開 */
    while (waitpid(-1,NULL,0)>0 || errno==EINTR) {}
    /* 釋放共享記憶體 */
    munmap(state,sizeof *state);
    return 0;
}
