/*
 * monitor.h — 系統指標模組的介面
 * server 的 worker 收到 INFO、CPU、MEM、UPTIME、LOAD、PROC、STATUS 時，
 * 呼叫 monitor() 產生回覆文字。
 */

/* 確保只被引入一次 */
#pragma once
/* size_t 型別 */
#include <stddef.h>
/* 正值表示回覆長度，0 表示未知命令，負值表示讀取或組合指標失敗。
 *   cmd：指令字串（例如 "CPU"）
 *   out：寫入回覆的緩衝區
 *   cap：out 的大小 */
int monitor(const char *cmd, char *out, size_t cap);
