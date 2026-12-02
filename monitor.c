/*
 * monitor.c — 系統指標模組
 *
 * 所有數字都來自 Linux 核心提供的虛擬檔案系統 /proc 與 uname()：
 *   CPU    → /proc/stat     MEM  → /proc/meminfo   UPTIME → /proc/uptime
 *   LOAD   → /proc/loadavg  PROC → /proc 底下的數字目錄   INFO → uname()
 * 每個函式都把結果用 snprintf 寫成 "OK ..." 字串，回傳寫入的長度。
 */

#include "monitor.h"     /* 自己的宣告 */
#include <stdio.h>       /* fopen、fscanf、fgets、sscanf、snprintf */
#include <string.h>      /* strcmp、strcpy */
#include <dirent.h>      /* opendir、readdir、closedir：讀目錄 */
#include <ctype.h>       /* isdigit */
#include <stdlib.h>      /* 標準函式庫 */
#include <time.h>        /* nanosleep、struct timespec */
#include <sys/utsname.h> /* uname、struct utsname */
#include <unistd.h>      /* getpid */

/* 讀取整體 CPU 的前八個累計計時欄位，idle 與 iowait 合併視為閒置。
 * /proc/stat 第一行長這樣：
 *   cpu  user nice system idle iowait irq softirq steal ...
 * 每個數字是開機以來 CPU 花在該狀態的累計時間（單位 tick）。 */
static int cpu_sample(unsigned long long *total, unsigned long long *idle) {
    /* 開啟 /proc/stat 讀取 */
    FILE *f = fopen("/proc/stat","r");
    /* 存八個欄位的陣列 */
    unsigned long long t[8];
    /* 開檔失敗 → 回報錯誤 */
    if (!f) return -1;
    /* 依格式讀出 "cpu" 後面的八個數字；t+1 等同 &t[1]。n = 成功讀到的欄位數 */
    int n = fscanf(f,"cpu %llu %llu %llu %llu %llu %llu %llu %llu",
        t,t+1,t+2,t+3,t+4,t+5,t+6,t+7);
    /* 讀完就關檔 */
    fclose(f);
    /* 沒讀滿八個 → 格式不符 → 錯誤 */
    if (n != 8) return -1;
    /* 總時間 = 八個欄位相加 */
    *total = 0;
    for (int i=0;i<8;i++) *total += t[i];
    /* 閒置時間 = idle（t[3]）+ iowait（t[4]） */
    *idle = t[3]+t[4];
    /* 成功 */
    return 0;
}

/* ===================================================================
 * metrics：處理單一指標指令
 * 回傳值：>0 回覆長度；0 不認得這個指令；-1 讀取失敗
 * =================================================================== */
static int metrics(const char *cmd, char *out, size_t cap) {
    /* ---- INFO：worker PID、作業系統、核心版本、CPU 架構 ---- */
    if (!strcmp(cmd,"INFO")) {
        /* uname 會把系統資訊填進這個結構 */
        struct utsname u;
        /* uname 成功回傳 0；非 0 表示失敗 */
        if (uname(&u)) return -1;
        /* getpid() 是「這個 worker」的 PID，所以每條連線的值都不同 */
        return snprintf(out,cap,"OK pid=%ld os=%s kernel=%s arch=%s",(long)getpid(),u.sysname,u.release,u.machine);
    }
    /* ---- CPU：短時間內的 CPU 忙碌百分比 ---- */
    if (!strcmp(cmd,"CPU")) {
        /* 間隔約 100 ms 取樣，以忙碌 ticks 占總增量的比例計算使用率。 */
        /* a、i = 第一次取樣的總時間與閒置時間；b、j = 第二次 */
        unsigned long long a,b,i,j;
        /* 等待時間：0 秒 + 100,000,000 奈秒 = 0.1 秒 */
        struct timespec delay={0,100000000};
        /* 依序：取樣 → 等 0.1 秒 → 再取樣；接著做合理性檢查：
         *   b<=a     總時間沒有增加（無法計算）
         *   j<i      閒置時間倒退（不合理）
         *   j-i>b-a  閒置增量比總增量還大（不合理）
         * 任何一步失敗都回報錯誤（|| 短路：前面失敗就不做後面） */
        if (cpu_sample(&a,&i) || nanosleep(&delay,NULL) || cpu_sample(&b,&j) || b<=a || j<i || j-i>b-a) return -1;
        /* 忙碌率 = 1 − 閒置增量 / 總增量，乘 100 變百分比，保留兩位小數 */
        return snprintf(out,cap,"OK busy_pct=%.2f",100.0*(1.0-(double)(j-i)/(b-a)));
    }
    /* ---- PROC：目前的行程數 ---- */
    if (!strcmp(cmd,"PROC")) {
        /* /proc 下以數字開頭的目錄對應目前可見的行程。 */
        /* 例如 /proc/1、/proc/332，目錄名稱就是 PID */
        DIR *d=opendir("/proc");
        if (!d) return -1;
        unsigned count=0;
        struct dirent *e;
        /* 逐一讀出目錄項目，名稱第一個字是數字就計數。
         * 轉成 unsigned char 是 isdigit 的正確用法，避免負值字元出錯 */
        while ((e=readdir(d))) if (isdigit((unsigned char)e->d_name[0])) count++;
        closedir(d);
        return snprintf(out,cap,"OK processes=%u",count);
    }
    /* ---- MEM：總記憶體與已用記憶體 ---- */
    if (!strcmp(cmd,"MEM")) {
        FILE *f=fopen("/proc/meminfo","r");
        if (!f) return -1;
        /* 使用量採 MemTotal 減 MemAvailable，保留核心提供的 KiB 單位。 */
        unsigned long total=0,avail=0;
        /* 一次讀一行的緩衝區 */
        char line[256];
        /* fgets 逐行讀取，讀到檔尾回傳 NULL 結束迴圈 */
        while (fgets(line,sizeof line,f)) {
            /* 這行是 MemTotal → 記下數值，繼續讀下一行 */
            if (sscanf(line,"MemTotal: %lu",&total)==1) continue;
            /* 這行是 MemAvailable → 記下數值；兩個都拿到了，提早結束 */
            if (sscanf(line,"MemAvailable: %lu",&avail)==1) break;
        }
        fclose(f);
        /* 沒讀到總量，或可用量比總量大（不合理）→ 錯誤 */
        if (!total || avail>total) return -1;
        return snprintf(out,cap,"OK total_kib=%lu used_kib=%lu",total,total-avail);
    }
    /* ---- LOAD 與 UPTIME 共用一段程式 ---- */
    /* load = 1 代表指令是 LOAD，0 代表不是 */
    int load=!strcmp(cmd,"LOAD");
    /* 既不是 LOAD 也不是 UPTIME → 不認得的指令 → 回傳 0 */
    if (!load && strcmp(cmd,"UPTIME")) return 0;
    /* LOAD 讀 /proc/loadavg，UPTIME 讀 /proc/uptime */
    FILE *f=fopen(load?"/proc/loadavg":"/proc/uptime","r");
    if (!f) return -1;
    double a,b,c;
    /* loadavg 開頭是三個小數（1、5、15 分鐘平均負載）；uptime 開頭是開機秒數 */
    int n=load?fscanf(f,"%lf %lf %lf",&a,&b,&c):fscanf(f,"%lf",&a);
    fclose(f);
    /* 讀到正確數量就組回覆 */
    if (load && n==3) return snprintf(out,cap,"OK load1=%.2f load5=%.2f load15=%.2f",a,b,c);
    if (!load && n==1) return snprintf(out,cap,"OK uptime_s=%.2f",a);
    /* 格式不符 → 錯誤 */
    return -1;
}

/* ===================================================================
 * monitor：對外的入口（宣告在 monitor.h）
 * 一般指令直接交給 metrics；STATUS 則把五項指標合成一行
 * =================================================================== */
int monitor(const char *cmd,char *out,size_t cap) {
    /* 不是 STATUS（strcmp 不等於 0）→ 直接交給 metrics 處理 */
    if (strcmp(cmd,"STATUS")) return metrics(cmd,out,cap);
    /* STATUS 依序查詢各項指標並移除重複 OK；任何失敗或截斷都回報錯誤。 */
    /* 要合併的五個指標 */
    const char *names[]={"CPU","MEM","UPTIME","LOAD","PROC"};
    /* used = out 目前已寫入的長度；先寫入開頭的 "OK"，所以是 2 */
    size_t used=2;
    strcpy(out,"OK");
    /* sizeof names/sizeof *names = 陣列元素個數（5） */
    for (size_t i=0;i<sizeof names/sizeof *names;i++) {
        /* 暫存單一指標的回覆，例如 "OK busy_pct=0.00" */
        char part[256];
        /* 任一指標失敗（<=0）→ 整個 STATUS 失敗 */
        if (metrics(names[i],part,sizeof part)<=0) return -1;
        /* part+2 跳過開頭的 "OK"，只接上 " busy_pct=0.00" 這段；
         * 寫到 out 尾端（out+used），最多寫 cap-used 個位元組 */
        int n=snprintf(out+used,cap-used,"%s",part+2);
        /* snprintf 出錯，或空間不夠被截斷 → 錯誤 */
        if (n<0 || (size_t)n>=cap-used) return -1;
        /* 更新已寫入長度 */
        used+=(size_t)n;
    }
    /* 回傳總長度 */
    return (int)used;
}
