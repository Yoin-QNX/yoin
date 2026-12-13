### Yoin: Regression

Probe P30 on CPU 0, budget 1000 µs, 10 trials per row.

| Row | Reply before | Reply after | Probe before | Probe after | Late after | Cause |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| one caller | 4265 µs | 100 µs | 79 µs | 4096 µs | 10/10 | inherited |
| second at P28 | 4307 µs | 104 µs | 45 µs | 3995 µs | 10/10 | inherited |
| second at P29 | 4157 µs | 107 µs | 34 µs | 4032 µs | 10/10 | inherited |
| second at P30 | 4193 µs | 100 µs | 39 µs | 4121 µs | 10/10 | inherited |
| second at P31 | 4315 µs | 109 µs | 63 µs | 4028 µs | 10/10 | inherited |
| second at P32 | 4237 µs | 90 µs | 55 µs | 4021 µs | 10/10 | boost |

REGRESSION: reply 4265 → 100 µs (42× faster); probe 79 → 4096 µs. New late rows: one caller, second at P28, second at P29, second at P30, second at P31, second at P32.
