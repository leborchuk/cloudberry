# Phase 0 laptop conclusions

The complete, current analysis is in [REPORT.md](REPORT.md).

In brief, SF10 PAX and AOCO `count(*)` latency is tied at approximately one second, so the expected general PAX count gap is not reproduced. The CPU profiles support the per-row execution hypothesis: storage row glue accounts for 44.09% of PAX versus 30.77% of AOCO SF10 P-core cycles, while the stock executor and aggregate account for approximately half of both. Decompression is minor, ORCA plans PAX natively, and the local fresh-session empty-PAX cost is 1.47–4.75 ms rather than the hypothesized 30–50 ms.
