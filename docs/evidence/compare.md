### Yoin: Regression

Probe P30 on CPU 0, budget 1000 µs, 10 trials per row.

| Row | Reply before | Reply after | Probe before | Probe after | Late after | Cause |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| one caller | 4175 µs | 113 µs | 76 µs | 4087 µs | 10/10 | inherited |
| second at P28 | 4200 µs | 105 µs | 35 µs | 4041 µs | 10/10 | inherited |
| second at P29 | 4212 µs | 91 µs | 40 µs | 4058 µs | 10/10 | inherited |
| second at P30 | 4271 µs | 118 µs | 47 µs | 4131 µs | 10/10 | inherited |
| second at P31 | 4212 µs | 97 µs | 52 µs | 4123 µs | 10/10 | inherited |
| second at P32 | 4228 µs | 125 µs | 59 µs | 4086 µs | 10/10 | boost |

REGRESSION: reply 4175 → 113 µs (37× faster); probe 76 → 4087 µs. New late rows: one caller, second at P28, second at P29, second at P30, second at P31, second at P32.
