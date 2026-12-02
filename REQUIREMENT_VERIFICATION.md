# Requirement Verification

Recorded refers to evidence supplied with the repository. All local screenshot reviews remain pending. Paths named without a directory in rows 1 and 3 are under evidence/concurrency/. For the timed overlap criterion, see SS-07 in the execution guide. The local capture uses a separate file from the archived experiment.

| Requirement | Implementation | Verification procedure | Evidence status | Record or outstanding check |
|---|---|---|---|---|
| 1. Fork per client | server.c main/session/reap | SS-06 | Recorded | process_tree.txt maps children 503–514 to parent 500. |
| 2. Ten concurrent clients | fork, shared counters; extended.py traffic | SS-06, SS-07 | Sessions recorded; service timing pending | 12 ESTAB entries, 12 worker PIDs and reaped=12 in evidence/concurrency/. |
| 3. System information | monitor.c; client.c | SS-04, SS-05 | Recorded | client_responses.txt includes CPU, MEM, INFO and STATUS. |
| 4. Dynamic shared library | Makefile; net.c and net.h | SS-08 | Recorded | Four files under evidence/linkage/ include loader resolution and DT_NEEDED. |
| 5. Two debug controls | net.h #if DEBUG; net.c debug_log | SS-09, SS-10 | Recorded | evidence/debug/d{0,1}-r{0,1}.txt covers all four combinations. |
| 6. Robustness mechanisms | server.c session; net.c read_line | SS-11–SS-13 | Recorded | evidence/runtime.txt contains bounded-line, framing and deadline outcomes. |
| 7. Three behavioral comparisons | Makefile baseline; verify.py | SS-11–SS-13 | Recorded | Split line, idle session and oversized line differ in runtime.txt. |
| 8. tcpdump capture | capture.sh; packet_report.py | SS-14–SS-16 | Recorded | evidence/packets/sysprobe.pcap; capture log reports 206 packets, zero drops. |
| 9. Dedicated SNIFF RESULT section | Report section 7 | SS-14–SS-16 | Section present | Historical packet analysis is attributed separately from the planned single-flow local capture. |
| 10. Build and execution | Makefile all/baseline; both ELF build trees | SS-01–SS-03, SS-17 | Artifacts and execution recorded; local clean build pending | build/d0, build/d1 and test logs establish prior execution; compiler version and build transcript await local capture. |

