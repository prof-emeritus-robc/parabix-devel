### How each engine's time grows, by role of the pattern

**icgrep**

| class | vulnerable | fixed | other | schema | all |
|---|---:|---:|---:|---:|---:|
| linear | 90 | 10 | 1 | 0 | 101 |
| linear (below floor) | 235 | 47 | 22 | 5 | 309 |
| rejected | 34 | 16 | 1 | 0 | 51 |

**python**

| class | vulnerable | fixed | other | schema | all |
|---|---:|---:|---:|---:|---:|
| cubic+ | 7 | 1 | 0 | 0 | 8 |
| exponential | 73 | 1 | 0 | 0 | 74 |
| linear | 90 | 32 | 4 | 1 | 127 |
| linear (below floor) | 98 | 21 | 10 | 3 | 132 |
| quadratic | 73 | 16 | 9 | 1 | 99 |
| rejected | 4 | 2 | 1 | 0 | 7 |
| super-linear | 14 | 0 | 0 | 0 | 14 |

**pcre2**

| class | vulnerable | fixed | other | schema | all |
|---|---:|---:|---:|---:|---:|
| gave up (limit) | 38 | 0 | 0 | 0 | 38 |
| gave up (limit) (after some sizes) | 101 | 17 | 2 | 0 | 120 |
| linear | 81 | 29 | 9 | 5 | 124 |
| linear (below floor) | 84 | 18 | 6 | 0 | 108 |
| quadratic | 24 | 2 | 2 | 0 | 28 |
| rejected | 7 | 1 | 1 | 0 | 9 |
| super-linear | 24 | 6 | 4 | 0 | 34 |

**ripgrep**

| class | vulnerable | fixed | other | schema | all |
|---|---:|---:|---:|---:|---:|
| linear | 59 | 12 | 5 | 3 | 79 |
| linear (below floor) | 250 | 30 | 15 | 2 | 297 |
| rejected | 49 | 31 | 4 | 0 | 84 |
| super-linear | 1 | 0 | 0 | 0 | 1 |

### icgrep's throughput at 256 MiB (MB/s, less the empty-file time)

| threads | patterns | min | 5% | 10% | 25% | median | 75% | 90% | max |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| default (4 here) | 410 | 49 | 299 | 645 | 4221 | 5305 | 5913 | 6437 | 9038 |
| 1 | 410 | 52 | 337 | 841 | 3082 | 4117 | 4863 | 5785 | 6991 |

### Patterns where a backtracking engine takes 2 s or more

Sizes are the smallest input that took 2 s or more (or hit the 10 s timeout); icgrep's time is at 256 MiB, and its throughput leaves out its empty-file time.

| id | pattern | attack | python | pcre2 | ripgrep | icgrep at 256 MiB |
|---|---|---|---|---|---|---|
| R001 | `^(a+)+$` | `"" + "a"×k + "X"` | 64 B | gave up (limit) | linear (below floor) | 0.0873 s (5535 MB/s) |
| R002 | `(a+)+$` | `"" + "a"×k + "!"` | 64 B | gave up (limit) | linear (below floor) | 0.1005 s (4474 MB/s) |
| R003 | `([a-zA-Z]+)*$` | `"" + "a"×k + "!"` | 64 B | gave up (limit) | linear (below floor) | 0.0839 s (6547 MB/s) |
| R004 | `(a\|aa)+$` | `"" + "a"×k + "é"` | 64 B | gave up (limit) | linear (below floor) | 0.0828 s (6848 MB/s) |
| R005 | `(a\|a?)+$` | `"" + "a"×k + "!"` | 64 B | gave up (limit) | linear (below floor) | 0.0884 s (5233 MB/s) |
| R006 | `^([a-zA-Z0-9])(([\-.]\|[_]+)?([a-zA-Z0-9]+))…` | `"" + "a"×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 0.0907 s (5569 MB/s) |
| R007 | `^(([a-z])+.)+[A-Z]([a-z])+$` | `"" + "b"×k + "a"` | 64 B | gave up (limit) | linear (below floor) | 0.0849 s (7101 MB/s) |
| R016 | `^[a-zA-Z]+(([\'\,\.\- ][a-zA-Z ])?[a-zA-Z]*)…` | `"" + "a"×k + "!"` | 64 B | gave up (limit) | linear (below floor) | 0.0952 s (5546 MB/s) |
| R017 | `^([0-9a-zA-Z]([-.\w]*[0-9a-zA-Z])*@(([0-9a-z…` | `"a@" + "a"×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 0.1069 s (4776 MB/s) |
| R018 | `^[a-zA-Z]+(([\'\,\.\- ][a-zA-Z ])?[a-zA-Z]*)…` | `"" + "a"×k + "!"` | 64 B | gave up (limit) | linear (below floor) | 0.1022 s (4596 MB/s) |
| R019 | `^\d*[0-9](\|.\d*[0-9]\|)*$` | `"" + "1"×k + "0\t"` | 64 B | gave up (limit) | linear (below floor) | 0.1009 s (4677 MB/s) |
| R020 | `^([a-z0-9]+([\-a-z0-9]*[a-z0-9]+)?\.){0,}([a…` | `"" + "a"×k + "!"` | 64 B | gave up (limit) at 1048576 | linear | rejected |
| R021 | `(a+)+X` | `"" + "a"×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 0.0944 s (5202 MB/s) |
| R022 | `^\[(,.*)*\]$` | `"[" + ","×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 0.0946 s (5305 MB/s) |
| R023 | `\A([A-Z,a-z]*\s?[0-9]*[A-Z,a-z]*)*\Z` | `"" + "a"×k + "!"` | 64 B | gave up (limit) | rejected | rejected |
| R025 | `(a+)+\u0001` | `"" + "a"×k + "!"` | 64 B | rejected | linear (below floor) | 0.0876 s (6991 MB/s) |
| R026 | `(a\|a)+$` | `"" + "a"×k + "x"` | 64 B | gave up (limit) | linear (below floor) | 0.1053 s (4268 MB/s) |
| R027 | `(a+)*$` | `"" + "a"×k + "!"` | 64 B | gave up (limit) | linear | 0.0927 s (5592 MB/s) |
| R028 | `(a\|aa)*c` | `"" + "a"×k + "a"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 0.1033 s (4726 MB/s) |
| R045 | `(\n\s*)+$` | `"" + "\n"×k + "!"` | 64 B | linear | rejected | 0.1027 s (4907 MB/s) |
| R046 | `^(\d+\|(\d*\.\d+))+$` | `"" + "0"×k + "!"` | 64 B | gave up (limit) | linear (below floor) | 5.5525 s (49 MB/s) |
| R050 | `(a+)+b` | `"" + "a"×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 0.0904 s (6901 MB/s) |
| R053 | `^(a*)*b$` | `"" + "a"×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 0.0893 s (6115 MB/s) |
| R061 | `ip[honead]+(?:.*os\s([\w]+)*\slike\smac\|;\s…` | `"ipaos " + "a"×k + "!"` | 64 B | gave up (limit) | linear (below floor) | 0.1105 s (4743 MB/s) |
| R126 | `(\w+[\.\_\-]*)*\w+@[\w]+(.)*\w+$` | `"" + "a"×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 0.0915 s (5501 MB/s) |
| R135 | `([0-9]*)+(\.[0-9]+)+` | `"" + "0"×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 0.0898 s (5675 MB/s) |
| R136 | `\[(\d+;)?(\d+)*m` | `"[" + "0"×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 0.0906 s (5663 MB/s) |
| R137 | `"((?:\\[\x00-\x7f]\|[^\x00-\x08\x0a-\x1f\x7f…` | `"\"" + "\\a"×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 1.1739 s (238 MB/s) |
| R138 | `^(?:\.?[a-zA-Z_][a-zA-Z_0-9]*)+$` | `"" + "a"×k + "!"` | 64 B | gave up (limit) | linear (below floor) | 0.0896 s (5604 MB/s) |
| R142 | `(a+\|b)♦1\s+\s+(a+\|b)1(\d+)+(\s\|\t)+(a*b+a…` | `"a♦1  a1" + "0"×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 0.1154 s (3697 MB/s) |
| R153 | `^("(\\["\\]\|[^"])*"\|[^\n])*$` | `"\"" + "\\\\"×k + "\t"` | 64 B | gave up (limit) | linear (below floor) | 5.0335 s (54 MB/s) |
| R154 | `^\b_((?:__\|[\s\S])+?)_\b\|^\*((?:\*\*\|[\s\…` | `"_" + "__"×k + "0"` | 64 B | gave up (limit) | rejected | 1.2473 s (224 MB/s) |
| R155 | `^'(a+)*'$` | `"'" + "a"×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 0.0872 s (5401 MB/s) |
| R156 | `^(.\|[^"])*"` | `"" + "a"×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 0.0833 s (6316 MB/s) |
| R159 | `^(\S+\.{1})*([^\.]\s+)?$` | `"" + "a."×k + "!"` | 64 B | gave up (limit) | linear (below floor) | 0.0859 s (7197 MB/s) |
| R162 | `[/][*](\s\|.)+?[*][/]` | `"/*" + " "×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 0.091 s (5434 MB/s) |
| R163 | `(?:.*,)*\s*Negotiate\s*([^,]*),?` | `"" + ","×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 0.0858 s (5798 MB/s) |
| R164 | `^[\_$a-z][\_$a-z0-9]*(\[.*?\])*(\.[\_$a-z][\…` | `"a" + "[]"×k + "!"` | 64 B | gave up (limit) | linear (below floor) | 0.0964 s (4907 MB/s) |
| R181 | `(a\|a)+b` | `"" + "a"×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 0.0929 s (5094 MB/s) |
| R187 | `^(https?\|ftp):\/\/(-\.)?([^\s\/?\.#]+\.?)+(…` | `"http://" + "a"×k + " "` | 64 B | gave up (limit) | linear | 0.117 s (3598 MB/s) |
| R188 | `D[oD]?(\[[^\[\]]*\]\|\s+)+MMMM?` | `"D" + " "×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 4.1422 s (65 MB/s) |
| R195 | `^(;(([ \t]*[0-9a-zA-Z]+=[\x21-\x7E]*)*)[ \t]…` | `";" + "a="×k + "é"` | 64 B | gave up (limit) | linear (below floor) | 0.0951 s (4944 MB/s) |
| R200 | `^(ab\|a\|b)+$` | `"" + "ab"×k + "!"` | 64 B | gave up (limit) | linear (below floor) | 0.0968 s (4980 MB/s) |
| R214 | `(?:.*,)*[ \t]*([^ \t]+)[ \t]+realm=([\"']?)(…` | `"" + ","×k + "!"` | 64 B | gave up (limit) at 1048576 | rejected | rejected |
| R230 | `<([a-z]+)>(a\|a)+</\1>` | `"<a>" + "a"×k + "!"` | 64 B | gave up (limit) | rejected | rejected |
| R232 | `(a\|a)*b` | `"" + "a"×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 0.1014 s (4281 MB/s) |
| R233 | `^(a+)+[a-zA-Z]$` | `"" + "a"×k + "!"` | 64 B | gave up (limit) | linear | 0.1106 s (4018 MB/s) |
| R237 | `(a\|b\|ab)*bc` | `"" + "ab"×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 0.097 s (5467 MB/s) |
| R302 | `(x+x+)+y` | `"" + "xx"×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 0.0903 s (5535 MB/s) |
| R308 | `^(.*?,){11}P` | `"" + ","×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | rejected |
| R315 | `(x\w{1,10})+y` | `"" + "xa"×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 0.1445 s (2557 MB/s) |
| R326 | `^(\w+\s?)*$` | `"" + "a"×k + "!"` | 64 B | gave up (limit) | linear (below floor) | 0.086 s (5952 MB/s) |
| R327 | `^(\d+)*$` | `"" + "0"×k + "!"` | 64 B | gave up (limit) | linear | 0.0884 s (5369 MB/s) |
| R331 | `A(B\|C+)+D` | `"A" + "C"×k + "X"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 0.0901 s (5535 MB/s) |
| R333 | `D[oD]?(\[[^\[\]]*\]\|\s+){0,10}MMMM?` | `"D" + " "×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 0.1618 s (2191 MB/s) |
| R338 | `(a{1,1000}){1,1000}$` | `"" + "a"×k + "!"` | 64 B | gave up (limit) | 1 KiB | 0.23 s (1398 MB/s) |
| R353 | `^(a\|b\|ab)+$` | `"" + "ab"×k + "!"` | 64 B | gave up (limit) | linear (below floor) | 0.0845 s (5785 MB/s) |
| R355 | `^(b\|ab\|a)+$` | `"" + "ab"×k + "!"` | 64 B | gave up (limit) | linear (below floor) | 0.089 s (6059 MB/s) |
| R361 | `ab\|a([bc]+)+d` | `"a" + "c"×k + "!"` | 64 B | gave up (limit) | linear (below floor) | 0.0955 s (4872 MB/s) |
| R363 | `a(a\|((a[bc])+)+)b` | `"a" + "ac"×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 0.0877 s (5861 MB/s) |
| R407 | `<([^>]\|\n)*>\|\t\|\r` | `"<" + "\n"×k + "!"` | 64 B | linear | rejected | 0.0951 s (6331 MB/s) |
| R425 | `(a\|b\|ab)*c` | `"" + "ab"×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 0.087 s (6059 MB/s) |
| R427 | `(a\|b\|ab)*c\|.*` | `"" + "ab"×k + "!"` | 64 B | gave up (limit) | linear (below floor) | 0.0874 s (5558 MB/s) |
| R432 | `d.*\|((c\|d)(a\|a))*b` | `"" + "ca"×k + "!"` | 64 B | gave up (limit) | linear (below floor) | 0.091 s (5501 MB/s) |
| R438 | `^(([a-zA-Z0-9_\-\.]+)@([a-zA-Z0-9_\-\.]+)\.(…` | `"a@a." + "aa"×k + "!"` | 64 B | gave up (limit) | linear (below floor) | 0.0957 s (5113 MB/s) |
| R439 | `(a\|b\|ab)*c$` | `"" + "ab"×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 0.0945 s (5074 MB/s) |
| R441 | `^(a\|b\|ab)*c\|.*$` | `"" + "ab"×k + "!"` | 64 B | gave up (limit) | linear (below floor) | 0.0901 s (6073 MB/s) |
| R447 | `<project(.\|\s)*?>` | `"<project" + " "×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 0.0931 s (5284 MB/s) |
| R450 | `^(a+\|a?)+$` | `"" + "a"×k + "!"` | 64 B | gave up (limit) | linear (below floor) | 0.1016 s (4811 MB/s) |
| R451 | `^(a+)+b$` | `"" + "a"×k + "!"` | 64 B | gave up (limit) at 1048576 | linear (below floor) | 0.087 s (6243 MB/s) |
| R064 | `(?:(?:\"\|'\|\]\|\}\|\\\|\d\|(?:nan\|infinit…` | `"\"" + "-"×k + "é"` | 256 B | gave up (limit) at 1048576 | rejected | rejected |
| R169 | `abc(123\|\d)*x` | `"abc" + "123"×k + "0"` | 256 B | gave up (limit) at 1048576 | linear (below floor) | 0.9771 s (288 MB/s) |
| R190 | `(?:[\w-]\|\$[-\w]+\|#\{\$[-\w]+\})+(?=\s*:)` | `"" + "a$a"×k + "!"` | 256 B | gave up (limit) | rejected | 0.1175 s (3495 MB/s) |
| R356 | `^(a(b\|b)c)+$` | `"" + "abc"×k + "a"` | 256 B | gave up (limit) at 256 | linear (below floor) | 0.0954 s (4734 MB/s) |
| R057 | `^([^\/ ]+\/[^\s;]+)(?:(?:\s*;\s*boundary=(?:…` | `"a/a" + ";boundary=\"a\""×k + "X"` | 1 KiB | gave up (limit) at 1024 | linear | 1.9054 s (144 MB/s) |
| R062 | `((?:[A-z0-9]+\|[A-z\-]+ ?)?(?: the )?(?:[Ss]…` | `"" + "c"×k + "a"` | 1 KiB | gave up (limit) at 4096 | linear (below floor) | 0.11 s (4358 MB/s) |
| R222 | `a+.*(cd\|e)+f` | `"a" + "a"×k + "\t"` | 1 KiB | gave up (limit) at 1048576 | linear (below floor) | 0.0895 s (6073 MB/s) |
| R392 | `.*a{0,100}a{200}1` | `"" + "a"×k + "!"` | 1 KiB | gave up (limit) at 1048576 | linear (below floor) | 0.0967 s (4980 MB/s) |
| R436 | `([^a]*b)*[^c]{1000}` | `"" + "b"×k + "!"` | 1 KiB | gave up (limit) at 1024 | linear (below floor) | 0.4104 s (736 MB/s) |
| R460 | `^([^\/]+\/[^\s;]+)(?:(?:\s*;\s*boundary=(?:"…` | `"a/a" + ";boundary=\"a\""×k + ","` | 1 KiB | gave up (limit) at 1024 | linear (below floor) | 1.9738 s (139 MB/s) |
| R029 | `a*b?a*c` | `"" + "a"×k + "a"` | 4 KiB | 1 MiB | linear (below floor) | 0.0968 s (5222 MB/s) |
| R035 | `\s*#?\s*$` | `"" + " \t"×k + ","` | 4 KiB | gave up (limit) at 16384 | linear (below floor) | 0.0958 s (5152 MB/s) |
| R065 | `.*(?:.*=.*)` | `"" + "a"×k + "é"` | 4 KiB | 1 MiB | linear (below floor) | 0.1051 s (4408 MB/s) |
| R066 | `.*.*=.*` | `"" + "a"×k + "!"` | 4 KiB | 1 MiB | linear (below floor) | 0.1073 s (5036 MB/s) |
| R067 | `.*.*=.*;` | `"=" + "a"×k + "é"` | 4 KiB | 1 MiB | linear (below floor) | 0.0814 s (8389 MB/s) |
| R068 | `.*?.*?=.*?` | `"" + "a"×k + "\t"` | 4 KiB | gave up (limit) at 16777216 | linear (below floor) | 0.0849 s (6243 MB/s) |
| R069 | `.*?.*?=.*?;` | `"=" + "a"×k + "\t"` | 4 KiB | gave up (limit) at 4194304 | linear (below floor) | 0.0842 s (6046 MB/s) |
| R121 | `((?:[A-z0-9]+\|[A-z-]+ ?)?(?: the )?(?:[Ss][…` | `"" + "c"×k + "\t"` | 4 KiB | 16 KiB | linear (below floor) | 0.1113 s (4351 MB/s) |
| R129 | `(a*)\1b` | `"" + "a"×k + "#"` | 4 KiB | 1 MiB | rejected | rejected |
| R149 | `\d+\.?\d+$` | `"" + "9"×k + "_"` | 4 KiB | 256 KiB | linear (below floor) | 0.0953 s (4980 MB/s) |
| R165 | `\d+1\d+2` | `"01" + "1"×k + " "` | 4 KiB | 1 MiB | linear (below floor) | 0.0899 s (5628 MB/s) |
| R166 | `(a*)a(a*)b` | `"" + "a"×k + "X"` | 4 KiB | 1 MiB | linear (below floor) | 0.0867 s (5965 MB/s) |
| R221 | `.*a.*b` | `"" + "a"×k + "!"` | 4 KiB | 1 MiB | linear (below floor) | 0.0927 s (5358 MB/s) |
| R271 | `\x3C\x21ENTITY\s+.*\s+\x22\x26[^\x22]{700}` | `"<!ENTITY " + " \t"×k + "#"` | 4 KiB | gave up (limit) at 1048576 | linear (below floor) | 0.0954 s (5926 MB/s) |
| R344 | `.*(?=[ ]*[;]).*` | `"" + " "×k + "é"` | 4 KiB | 256 KiB | rejected | 0.2992 s (1047 MB/s) |
| R347 | `.*.*=` | `"" + "a"×k + "\t"` | 4 KiB | 1 MiB | linear (below floor) | 0.0896 s (5592 MB/s) |
| R056 | `(?:charset\|encoding)\s*=\s*['\"]? *([\w\-]+)` | `"charset=" + " "×k + ","` | 16 KiB | 256 KiB | linear (below floor) | 0.1095 s (5192 MB/s) |
| R063 | `(?=.*\bAndroid\b)(?=.*\bMobile\b)` | `"" + "a"×k + "_"` | 16 KiB | 64 KiB | rejected | 1.8845 s (147 MB/s) |
| R092 | `\w*:+\d*` | `"" + "b"×k + "#"` | 16 KiB | linear (below floor) | linear (below floor) | 0.0921 s (6331 MB/s) |
| R116 | `(a\|b)+(ab)+` | `"" + "a"×k + "a"` | 16 KiB | 1 MiB | linear (below floor) | 0.1004 s (4881 MB/s) |
| R120 | `(a\|b)*c` | `"" + "a"×k + "X"` | 16 KiB | 1 MiB | linear (below floor) | 0.0973 s (5347 MB/s) |
| R132 | `(\w+)\s*?\x3D\s*?document\x2Ecreateelement.*…` | `"" + "ab"×k + "_"` | 16 KiB | 1 MiB | rejected | rejected |
| R134 | `(\w\|\d)+$` | `"" + "ab"×k + " "` | 16 KiB | 64 KiB | linear | 0.0935 s (5008 MB/s) |
| R196 | `([A-Z]+)([A-Z][a-z])` | `"" + "B"×k + "0"` | 16 KiB | gave up (limit) at 16777216 | linear (below floor) | 0.0927 s (5581 MB/s) |
| R247 | `\(\s*TIMESTAMP\s*(\s*(\x27[^\x27]+’\|\x22[^\…` | `"(TIMESTAMP" + " "×k + "_"` | 16 KiB | 1 MiB | linear | 0.1143 s (3989 MB/s) |
| R305 | `(a+b+\|c+d+)+y` | `"" + "abcd"×k + "é"` | 16 KiB | 1 MiB | linear (below floor) | 0.0861 s (5861 MB/s) |
| R318 | `(x[a-wyz0-9_]{1,10})+y` | `"" + "xb"×k + "_"` | 16 KiB | 1 MiB | linear (below floor) | 0.0875 s (5558 MB/s) |
| R372 | `@@ \-(\d+),?(\d+)? \+(\d+),?(\d+)? @@` | `"@@ -0 +0" + "1"×k + "\t"` | 16 KiB | 256 KiB | linear (below floor) | 0.0995 s (4759 MB/s) |
| R393 | `(a\|b)*a(a\|b){2^n}` | `"" + "a"×k + " "` | 16 KiB | 1 MiB | rejected | rejected |
| R429 | `(a\|b).*\|c*(a\|ab\|b)*d` | `"" + "c"×k + "_"` | 16 KiB | linear (below floor) | linear (below floor) | 0.1004 s (4999 MB/s) |
| R430 | `(c\|a\|b)(a\|b).*\|c*(a\|b\|ab)*d` | `"" + "c"×k + "0"` | 16 KiB | linear | linear (below floor) | 0.0966 s (5008 MB/s) |
| R431 | `(a\|a\|b\|b)*(a.*\|c)` | `"" + "b"×k + "!"` | 16 KiB | gave up (limit) | linear (below floor) | 0.0881 s (6331 MB/s) |
| R435 | `([a-c]\|b)*d` | `"" + "b"×k + ","` | 16 KiB | gave up (limit) at 1048576 | linear (below floor) | 0.0847 s (7965 MB/s) |
| R442 | `(a\|b\|c\|ab\|bc)*a.*` | `"" + "b"×k + "!"` | 16 KiB | 1 MiB | linear (below floor) | 0.0913 s (6677 MB/s) |
| R443 | `(a\|b)*[^c].*\|(c)*(a\|b\|ab)*d` | `"" + "c"×k + "!"` | 16 KiB | 64 KiB | linear (below floor) | 0.0937 s (5123 MB/s) |
| R457 | `(\-)?(?:(\d*)[. ])?(\d+)\:(\d+)(?:\:(\d+)\.?…` | `"" + "1"×k + "_"` | 16 KiB | 1 MiB | linear (below floor) | 0.0919 s (5337 MB/s) |
| R458 | `^\d*\.?\d*(?:e[+-]?\d*(?:\d\.?\|\.?\d)\d*)?$` | `"e" + "0"×k + "_"` | 16 KiB | 256 KiB | linear (below floor) | 0.0919 s (5628 MB/s) |
| R459 | `^((?:\d+)?\.?\d+) *(milliseconds?\|msecs?\|m…` | `"" + "0"×k + "0,"` | 16 KiB | 256 KiB | linear (below floor) | 0.1219 s (3677 MB/s) |
| R015 | `(.*a){x}` | `"" + "a"×k + ","` | 64 KiB | gave up (limit) at 16777216 | rejected | rejected |
| R031 | `([^a]*a)+` | `"" + "b"×k + "é"` | 64 KiB | 1 MiB | linear (below floor) | 0.0985 s (5133 MB/s) |
| R036 | `\s*\.#\s*$` | `"" + " \t"×k + ".#0"` | 64 KiB | linear (below floor) | linear (below floor) | 0.0898 s (7692 MB/s) |
| R039 | `[a-zA-Z-0-9_\/-]+\.json` | `"" + "c"×k + "!"` | 64 KiB | linear | linear (below floor) | 0.093 s (6059 MB/s) |
| R042 | `^[$_a-z]+[$_a-z0-9-]*$` | `"" + "c"×k + ","` | 64 KiB | gave up (limit) at 16384 | linear (below floor) | 0.1017 s (4793 MB/s) |
| R054 | `[^=]+=` | `"" + "a"×k + " "` | 64 KiB | linear | linear (below floor) | 0.1035 s (4386 MB/s) |
| R058 | ` *, *` | `"" + " "×k + "_"` | 64 KiB | linear | linear (below floor) | 0.1015 s (4793 MB/s) |
| R071 | `.+@.+\.[a-z]+` | `"" + "a"×k + "!"` | 64 KiB | linear | linear (below floor) | 0.0862 s (5979 MB/s) |
| R080 | `\w*0\d*` | `"" + "b"×k + "é"` | 64 KiB | linear (below floor) | linear (below floor) | 0.0985 s (4890 MB/s) |
| R086 | `P*SQ*` | `"" + "P"×k + "é"` | 64 KiB | linear | linear (below floor) | 0.0918 s (5074 MB/s) |
| R090 | `\w*:\d*` | `"" + "c"×k + "X"` | 64 KiB | linear (below floor) | linear (below floor) | 0.084 s (6644 MB/s) |
| R091 | `\w*:0\d*` | `"" + "a"×k + "!"` | 64 KiB | linear | linear (below floor) | 0.0947 s (5094 MB/s) |
| R097 | `[a-zA-Z_]*0\d*` | `"" + "c"×k + "é"` | 64 KiB | linear (below floor) | linear (below floor) | 0.0905 s (5233 MB/s) |
| R114 | `b+c` | `"" + "b"×k + "#"` | 64 KiB | linear (below floor) | linear (below floor) | 0.0944 s (5639 MB/s) |
| R115 | `(b+c)+` | `"" + "b"×k + "0"` | 64 KiB | 1 MiB | linear (below floor) | 0.0958 s (5604 MB/s) |
| R128 | `(a*)b\1` | `"" + "a"×k + "bX"` | 64 KiB | 256 KiB | rejected | rejected |
| R130 | `<object[^>]*?id\s*=\s*[\x22\x27](\w+)[^>]*?c…` | `"<objectid=\"" + "c"×k + "classid=\"09F…` | 64 KiB | gave up (limit) at 16384 | rejected | rejected |
| R131 | `([A-Z\d_]+)\.write\x28.*?\1\.getCosObj\x28` | `"" + "B"×k + ".write(.getCosObj(#"` | 64 KiB | 64 KiB | rejected | rejected |
| R140 | `[a-z][A-Z]\|[A-Z]{2,}[a-z]\|[0-9][a-zA-Z]\|[…` | `"" + "A"×k + "X"` | 64 KiB | 256 KiB | linear | 0.0851 s (6779 MB/s) |
| R141 | `\s+(?=\t)\s+` | `"" + " "×k + " 0"` | 64 KiB | gave up (limit) at 16777216 | rejected | 0.0844 s (6391 MB/s) |
| R145 | `(a*b+a*)+` | `"" + "a"×k + "\t"` | 64 KiB | 1 MiB | linear (below floor) | 0.0857 s (5736 MB/s) |
| R147 | `(a+b+a+)+` | `"" + "a"×k + "a"` | 64 KiB | 256 KiB | linear (below floor) | 0.0814 s (6531 MB/s) |
| R150 | `\s+$` | `"" + " \t"×k + "#"` | 64 KiB | gave up (limit) at 16777216 | linear (below floor) | 0.0846 s (6272 MB/s) |
| R157 | `.*?tn=.*id=.*` | `"" + "a"×k + "a"` | 64 KiB | gave up (limit) at 16777216 | linear (below floor) | 0.0875 s (5798 MB/s) |
| R189 | `^(\d\.\|\.\d\|\d)+$` | `"" + "0."×k + ","` | 64 KiB | gave up (limit) at 16384 | linear (below floor) | 1.5654 s (176 MB/s) |
| R191 | `^__[^\W_]+\w+__$` | `"__a" + "ab"×k + "_"` | 64 KiB | 256 KiB | linear (below floor) | 0.0889 s (5699 MB/s) |
| R192 | `^(>=?\|<=?)\s*(\d*\.?\d+)%$` | `">" + "1"×k + "0%X"` | 64 KiB | 256 KiB | linear (below floor) | 0.0896 s (6883 MB/s) |
| R193 | `@([\w\-]+\.[\w\-:]+)+[:/]` | `"@a." + "ab"×k + ","` | 64 KiB | 64 KiB | linear (below floor) | 0.0957 s (4828 MB/s) |
| R194 | `^([ab]+d[ac]+e?)+$` | `"ad" + "a"×k + "é"` | 64 KiB | 256 KiB | linear (below floor) | 0.0912 s (5192 MB/s) |
| R198 | `[ab](ca+)+d` | `"a" + "ca"×k + "a"` | 64 KiB | 1 MiB | linear (below floor) | 0.0924 s (6073 MB/s) |
| R199 | `[ab](ca{1,2}da)+e` | `"a" + "cada"×k + "é"` | 64 KiB | 1 MiB | linear (below floor) | 0.0978 s (4934 MB/s) |
| R216 | `^(?:[^,]*,)*[ \t]*([^ \t]+)[ \t]+realm=([\"'…` | `"" + ","×k + "!"` | 64 KiB | 1 MiB | rejected | rejected |
| R224 | `.*\s+` | `"" + "a"×k + "!"` | 64 KiB | gave up (limit) at 16777216 | linear (below floor) | 0.1021 s (4596 MB/s) |
| R238 | `.*a.{k}` | `"" + "a"×k + "#"` | 64 KiB | gave up (limit) at 16777216 | rejected | rejected |
| R251 | `\s*\x28(\x27[^\x27]{64}\|\x27[^\x27]*\x27\s*…` | `"(''," + " \t"×k + "0"` | 64 KiB | linear | linear (below floor) | 0.3091 s (1017 MB/s) |
| R279 | `\s{230,}\.htr` | `"" + " \t"×k + "X"` | 64 KiB | 16 MiB | linear (below floor) | 0.361 s (837 MB/s) |
| R303 | `xx+y` | `"x" + "x"×k + "0"` | 64 KiB | linear | linear (below floor) | 0.0846 s (6316 MB/s) |
| R304 | `x{2,}y` | `"" + "x"×k + "0"` | 64 KiB | linear | linear (below floor) | 0.0959 s (5123 MB/s) |
| R317 | `(x[\w&&[^x]]{1,10})+y` | `"" + "xa]"×k + "!"` | 64 KiB | 1 MiB | linear | 0.1242 s (3169 MB/s) |
| R323 | `a.*?b.*?c` | `"ab" + "a"×k + "\t"` | 64 KiB | gave up (limit) at 16777216 | linear (below floor) | 0.0842 s (5699 MB/s) |
| R324 | `a[^b]*b[^c]*c` | `"a" + "a"×k + "_"` | 64 KiB | linear | linear (below floor) | 0.0816 s (6046 MB/s) |
| R336 | `a+$` | `"" + "a"×k + "0"` | 64 KiB | linear | linear (below floor) | 0.0798 s (6301 MB/s) |
| R337 | `^[\s\S]*?a+$` | `"" + "a"×k + "a!"` | 64 KiB | 256 KiB | linear | 0.0835 s (5992 MB/s) |
| R343 | `((?=.*).)*` | `"" + "a"×k + "a_"` | 256 KiB | 64 KiB | rejected | 0.082 s (6032 MB/s) |
| R345 | `[^;]*[;].*` | `"" + "a"×k + ","` | 64 KiB | linear | linear (below floor) | 0.087 s (5760 MB/s) |
| R348 | `..*(?<=[=])` | `"a" + "a"×k + "!"` | 64 KiB | gave up (limit) at 16777216 | rejected | 0.0924 s (5913 MB/s) |
| R351 | `(?=(.*)[ ]([0-9][:]\1[:][:])*).*` | `"" + "a"×k + "!"` | 64 KiB | 64 KiB | rejected | 0.9076 s (312 MB/s) |
| R357 | `^(ab+)+a(\w+)$` | `"" + "ab"×k + "aa "` | 64 KiB | 256 KiB | linear (below floor) | 1.6431 s (168 MB/s) |
| R365 | `(a+b)+c*` | `"" + "a"×k + "X"` | 64 KiB | 1 MiB | linear | 0.0954 s (4898 MB/s) |
| R374 | `^\n*(.*?)\s*$` | `"" + " "×k + "_"` | 64 KiB | gave up (limit) at 16384 | rejected | 0.0826 s (7457 MB/s) |
| R382 | `.*cc.*(cor.*ang.*\|heart.*\|icd.*\|pace.*\|c…` | `"cccardi" + "a"×k + " "` | 64 KiB | 1 MiB | linear (below floor) | 0.118 s (3541 MB/s) |
| R390 | `.*\W\D\W\D\W\D\W\D\W\D$` | `"" + "a"×k + "é"` | 64 KiB | gave up (limit) at 16777216 | linear (below floor) | 0.0874 s (5823 MB/s) |
| R394 | `(?s)<(?:style\|script)[^<>]*>.*?</(?:style\|…` | `"<style" + "ab"×k + "a"` | 64 KiB | 1 MiB | linear (below floor) | rejected |
| R397 | `(?:[^”])*[^,]”\|“(?:[^”])*[^,]”` | `"“" + "a"×k + "_"` | 64 KiB | 1 MiB | linear (below floor) | 0.1016 s (4644 MB/s) |
| R400 | `(\([^)]*\)\|♪[^♪]*♪\|[A-Z]{2,} ?:)` | `"" + "AB"×k + "0"` | 64 KiB | 256 KiB | linear (below floor) | 0.0897 s (6954 MB/s) |
| R401 | `^([a-zA-Z0-9-_./]+) m\\\|([^\|]+)\\\|([is]{0…` | `"" + "b"×k + "é"` | 64 KiB | gave up (limit) at 16777216 | linear (below floor) | 0.0979 s (6728 MB/s) |
| R405 | `(\(.*\))\|([., ]+(com\|inc)[ ,.]*$)\|( )\|(^…` | `"" + ","×k + "com!"` | 64 KiB | linear | linear (below floor) | 0.1002 s (4793 MB/s) |
| R410 | `\s*impl(<.*?>)?\s+(\w+)(<.*?>)?(\s+for\s+(\w…` | `"" + " "×k + "!"` | 64 KiB | linear (below floor) | linear (below floor) | 0.0856 s (7294 MB/s) |
| R414 | `(?ims).+?src=\s*?”(.+?)”\|’(.+?)’` | `"asrc=" + " \t"×k + "!"` | 64 KiB | gave up (limit) at 16777216 | linear (below floor) | rejected |
| R456 | `^(([^=;]+))\s*=\s*([^\n\r\0]*)` | `"a" + " "×k + "#"` | 64 KiB | 1 MiB | rejected | 0.0888 s (5456 MB/s) |
| R052 | `^a*a*b$` | `"" + "a"×k + "b\t"` | 256 KiB | 256 KiB | linear (below floor) | 0.0846 s (6199 MB/s) |
| R055 | `ab[^=]+=` | `"" + "ab"×k + "..."` | 256 KiB | linear | linear (below floor) | 0.1012 s (4768 MB/s) |
| R170 | `a*b` | `"" + "a"×k + "\t"` | 256 KiB | linear (below floor) | linear (below floor) | 0.0775 s (9038 MB/s) |
| R209 | `^a+a+b$` | `"a" + "a"×k + "é"` | 256 KiB | 1 MiB | linear (below floor) | 0.094 s (5202 MB/s) |
| R218 | `a+b` | `"" + "a"×k + ","` | 256 KiB | linear | linear (below floor) | 0.0895 s (6437 MB/s) |
| R306 | `(x+x+)++y` | `"" + "x"×k + ","` | 256 KiB | 1 MiB | linear (below floor) | 0.0918 s (5337 MB/s) |
| R307 | `(?>(x+x+)+)y` | `"x" + "x"×k + " "` | 256 KiB | 1 MiB | rejected | rejected |
| R325 | `a[^b]*+b[^c]*+c` | `"ab" + "a"×k + "_"` | 256 KiB | linear | linear | 0.0791 s (6391 MB/s) |
| R342 | `(a*)\1` | `"" + "a"×k + "\t"` | 256 KiB | linear | rejected | rejected |
| R346 | `(?=[^,]).*,(?=[^,]).*,(?=[^,]).*,(?=[^,]).*,…` | `",," + "a"×k + "a"` | 256 KiB | 1 MiB | rejected | 0.0901 s (5558 MB/s) |
| R349 | `[^=]*[=]([=]\|[^=][^=]*[=])*` | `"" + "a"×k + "!"` | 256 KiB | linear (below floor) | linear (below floor) | 0.0821 s (6453 MB/s) |
| R433 | `a.*\|(c*a(b\|b))*d` | `"" + "c"×k + ","` | 256 KiB | 256 KiB | linear (below floor) | 0.0949 s (5036 MB/s) |
| R178 | `ab*\w{1024}c` | `"a" + "a"×k + "cé"` | 1 MiB | 4 MiB | linear | 0.5085 s (577 MB/s) |
| R260 | `document\.execCommand \(\s*[\x22\x27]InsertU…` | `"document.execCommand (\"InsertUnordere…` | 1 MiB | 16 MiB | linear (below floor) | 0.3668 s (829 MB/s) |
| R013 | `(a\|aa)+` | `"" + "a"×k + "X"` | 16 MiB | linear | linear (below floor) | 0.1064 s (4726 MB/s) |
| R014 | `(a\|a?)+` | `"" + "a"×k + "X"` | 16 MiB | linear | linear (below floor) | 0.1042 s (4604 MB/s) |
| R083 | `(a\|b\|ab)*` | `"" + "a"×k + "!"` | 16 MiB | linear | linear (below floor) | 0.0875 s (6301 MB/s) |
| R088 | `(P\|Q\|...)*` | `"" + "P"×k + "!"` | 16 MiB | linear | linear | 0.0858 s (5810 MB/s) |
| R094 | `(a:\|b\|ab)*` | `"" + "b"×k + "!"` | 16 MiB | linear | linear (below floor) | 0.0854 s (5913 MB/s) |
| R095 | `(:0?\w*)*` | `"" + ":"×k + "!"` | 16 MiB | gave up (limit) at 16777216 | linear (below floor) | 0.0851 s (5874 MB/s) |
| R101 | `(0?[a-zA-Z_])*` | `"" + "a"×k + "!"` | 16 MiB | gave up (limit) at 16777216 | linear | 0.0888 s (5639 MB/s) |
| R146 | `(ab*b*)+` | `"" + "a"×k + "!"` | 16 MiB | gave up (limit) at 16777216 | linear | 0.0827 s (6032 MB/s) |
| R220 | `<(.+?)(\s.*?)?>.*?</.+?>` | `"<a></" + "a"×k + "!"` | 16 MiB | gave up (limit) at 4194304 | linear (below floor) | 0.0941 s (6500 MB/s) |
| R319 | `(.\|\s)*` | `"" + "a"×k + "!"` | 16 MiB | linear | linear | 0.0794 s (8415 MB/s) |
| R332 | `D[oD]?(\[[^\[\]]*\]\|\s)+MMMM?` | `"D" + " "×k + "!"` | 16 MiB | gave up (limit) at 16777216 | linear (below floor) | 4.1084 s (66 MB/s) |
| R452 | `^(a?)+a{100}$` | `"" + "a"×k + "#"` | 16 MiB | gave up (limit) at 4194304 | linear | 0.0989 s (4837 MB/s) |

### icgrep and ripgrep at 16 MiB

Both engines finished 16 MiB on 372 patterns.  icgrep was faster on 129 of them in wall time, and on 289 once each engine's empty-file time is taken off (icgrep's is about 40 ms, ripgrep's about 4 ms).  The patterns where the difference is largest in wall time:

| id | pattern | icgrep | ripgrep |
|---|---|---:|---:|
| R046 | `^(\d+\|(\d*\.\d+))+$` | 0.3775 s | 0.0314 s |
| R153 | `^("(\\["\\]\|[^"])*"\|[^\n])*$` | 0.3526 s | 0.0333 s |
| R212 | `^__[^\W_]{1,500}\w{1,500}__$` | 0.0677 s | 0.387 s |
| R178 | `ab*\w{1024}c` | 0.0729 s | 0.3604 s |
| R188 | `D[oD]?(\[[^\[\]]*\]\|\s+)+MMMM?` | 0.2933 s | 0.0323 s |
| R332 | `D[oD]?(\[[^\[\]]*\]\|\s)+MMMM?` | 0.3074 s | 0.066 s |
| R366 | `\"(?:\\.\|[^\"\\\r\n])*\"\|'(?:\\.\|[^'\\\r\n])*'` | 0.2181 s | 0.045 s |
| R452 | `^(a?)+a{100}$` | 0.0478 s | 0.2176 s |
| R337 | `^[\s\S]*?a+$` | 0.0447 s | 0.2095 s |
| R146 | `(ab*b*)+` | 0.0414 s | 0.1775 s |
| R358 | `a(ba*)+$` | 0.1657 s | 0.0323 s |
| R328 | `^(\w+\s)*\w*$` | 0.1666 s | 0.0351 s |
| R032 | `a*a*` | 0.0465 s | 0.1727 s |
| R057 | `^([^\/ ]+\/[^\s;]+)(?:(?:\s*;\s*boundary=(?:"([^"…` | 0.1799 s | 0.0636 s |
| R228 | `.*.*` | 0.0439 s | 0.1539 s |

### Patterns icgrep does not accept

| id | role | pattern | icgrep's message |
|---|---|---|---|
| R015 | vulnerable | `(.*a){x}` | Expecting integer |
| R020 | vulnerable | `^([a-z0-9]+([\-a-z0-9]*[a-z0-9]+)?\.){0,}([a-z0-9…` | a bounded repetition neither of a fixed length nor with a characteristic subexpression is expanded, here to 6… |
| R023 | vulnerable | `\A([A-Z,a-z]*\s?[0-9]*[A-Z,a-z]*)*\Z` | Undefined escape sequence \Z: a backslash before a letter must form an escape. |
| R064 | vulnerable | `(?:(?:\"\|'\|\]\|\}\|\\\|\d\|(?:nan\|infinity\|tr…` | Expecting ) but { encountered |
| R123 | vulnerable | `%(\s*)(?:=+ +)+=+(?:(?:\r?\n\|\r)\1.+)+(?:\r?\n\|…` | a back reference must be to a capture of fixed length at a fixed distance: Ref "\1.0" MatchEnds: a back refer… |
| R128 | other | `(a*)b\1` | a back reference must be to a capture of fixed length at a fixed distance: Ref "\1.0" |
| R129 | vulnerable | `(a*)\1b` | a back reference must be to a capture of fixed length at a fixed distance: Ref "\1.0" |
| R130 | vulnerable | `<object[^>]*?id\s*=\s*[\x22\x27](\w+)[^>]*?classi…` | a back reference must be to a capture of fixed length at a fixed distance: Ref "\1.0" |
| R131 | vulnerable | `([A-Z\d_]+)\.write\x28.*?\1\.getCosObj\x28` | a back reference must be to a capture of fixed length at a fixed distance: Ref "\1.0" |
| R132 | vulnerable | `(\w+)\s*?\x3D\s*?document\x2Ecreateelement.*?\1\x…` | a back reference must be to a capture of fixed length at a fixed distance: Ref "\1.0" MatchEnds: a back refer… |
| R133 | vulnerable | `xmlns:(\S+)=[\x27\x22]http:\/\/xml\.apache\.org\/…` | a back reference must be to a capture of fixed length at a fixed distance: Ref "\1.0" |
| R160 | vulnerable | `a*([a-z])a*(\1)a*` | a back reference must be to a capture of fixed length at a fixed distance: Ref "\1.0" |
| R171 | vulnerable | `%module(\s*\(.*\))?\s+(\"?)(.+)\2` | a back reference must be to a capture of fixed length at a fixed distance: Ref "\2.0" |
| R172 | vulnerable | `(?:\b\w*(\w\w?)\1{2,}\w*\b)` | a back reference must be to a capture of fixed length at a fixed distance: Ref "\1.0" |
| R174 | vulnerable | `<<-?(\w+\b)[\s\S]*?^[ \t]*\1` | a back reference must be to a capture of fixed length at a fixed distance: Ref "\1.0" |
| R182 | vulnerable | `{([\s\S]+?)}` | Quantifier { has nothing to repeat; write \{ for the character {. |
| R183 | fixed | `^{([\s\S]+?)}` | Expecting integer |
| R184 | fixed | `{([\s\S]{1,500}?)}` | Quantifier { has nothing to repeat; write \{ for the character {. |
| R185 | fixed | `{((?:(?!{)[\s\S])+?)}` | Quantifier { has nothing to repeat; write \{ for the character {. |
| R186 | fixed | `{([^{]+?)}` | Quantifier { has nothing to repeat; write \{ for the character {. |
| R214 | vulnerable | `(?:.*,)*[ \t]*([^ \t]+)[ \t]+realm=([\"']?)([^\"'…` | a back reference must be to a capture of fixed length at a fixed distance: Ref "\2.0" |
| R215 | fixed | `(?:^\|,)[ \t]*([^ \t]+)[ \t]+realm=([\"']?)([^\"'…` | a back reference must be to a capture of fixed length at a fixed distance: Ref "\2.0" |
| R216 | fixed | `^(?:[^,]*,)*[ \t]*([^ \t]+)[ \t]+realm=([\"']?)([…` | a back reference must be to a capture of fixed length at a fixed distance: Ref "\2.0" |
| R230 | vulnerable | `<([a-z]+)>(a\|a)+</\1>` | a back reference must be to a capture of fixed length at a fixed distance: Ref "\1.0" |
| R231 | vulnerable | `('\|\")\w+\1` | a back reference must be to a capture of fixed length at a fixed distance: Ref "\1.0" |
| R238 | vulnerable | `.*a.{k}` | Expecting integer |
| R261 | vulnerable | `\(\s*[A-Za-z\(\)\"\’\.\=\]{1,75}\s*\)\s*document\…` | Illegal escape sequence |
| R275 | vulnerable | `\sPARTIAL.*BODY\.PEEK\[[^\]]\1024` | Back reference \1 without prior capture group. |
| R307 | fixed | `(?>(x+x+)+)y` | Atomic grouping not supported. |
| R308 | vulnerable | `^(.*?,){11}P` | a bounded repetition neither of a fixed length nor with a characteristic subexpression is expanded, here to 1… |
| R310 | fixed | `^(?>(.*?,){11})P` | Atomic grouping not supported. |
| R311 | fixed | `^(?>((?>[^,\r\n]*),){11})P` | Atomic grouping not supported. |
| R312 | fixed | `^(?>([^,\r\n]*+,){11})P` | Atomic grouping not supported. |
| R314 | fixed | `<html>(?>.*?<head>)(?>.*?<title>)(?>.*?</title>)(…` | Atomic grouping not supported. |
| R329 | fixed | `^((?=(\w+))\2\s?)*$` | Back reference \2 to a capture within a lookaround is not supported from outside it. |
| R330 | fixed | `^((?=(?<word>\w+))\k<word>\s?)*$` | Illegal (? syntax. |
| R334 | fixed | `A(?>B\|C+)+D` | Atomic grouping not supported. |
| R335 | fixed | `A(?=(B\|C+))\1+D` | Back reference \1 to a capture within a lookaround is not supported from outside it. |
| R339 | vulnerable | `<(.*)>.*</\1>` | a back reference must be to a capture of fixed length at a fixed distance: Ref "\1.0" |
| R340 | fixed | `<([^>]*)>[^<]*</\1>` | a back reference must be to a capture of fixed length at a fixed distance: Ref "\1.0" |
| R342 | vulnerable | `(a*)\1` | a back reference must be to a capture of fixed length at a fixed distance: Ref "\1.0" |
| R385 | vulnerable | `\A(\".{60,}\"\n){2}\Z` | Undefined escape sequence \Z: a backslash before a letter must form an escape. |
| R393 | vulnerable | `(a\|b)*a(a\|b){2^n}` | Expecting , but ^ encountered |
| R394 | vulnerable | `(?s)<(?:style\|script)[^<>]*>.*?</(?:style\|scrip…` | Unsupported mode flag. |
| R404 | vulnerable | `(\[\”(.*?)\”\])\|(\[\’(.*?)\’\])` | Illegal escape sequence |
| R406 | vulnerable | `\$(\w+)\|\[\[([\s\S]+?)(?::(\w+))?\]\]\|\${(\w+)(…` | Expecting integer |
| R412 | vulnerable | `!\[.*?\]\((.*?)\)\|<img.*?src=[\’\”](.*?)[\’\”].*…` | Illegal escape sequence |
| R414 | vulnerable | `(?ims).+?src=\s*?”(.+?)”\|’(.+?)’` | Unsupported mode flag. |
| R419 | vulnerable | `\*\*/\|\*\|[^[?*{]+\|{[^}]+}\|\?` | Expecting ] but end of input encountered |
| R437 | vulnerable | `([a-zA-z]:(((([-*\.*\w+\s+\d+]+)\|(w+)\)+)(w+.zip…` | Expecting ) but end of input encountered |
| R449 | vulnerable | `(a)*\1` | a back reference must be to a capture of fixed length at a fixed distance: Ref "\1.0" |

### icgrep's slowest cases at 256 MiB

| id | pattern | empty-file time | time at 256 MiB | growth b | MB/s | 1 thread: time, MB/s |
|---|---|---:|---:|---:|---:|---:|
| R046 | `^(\d+\|(\d*\.\d+))+$` | 0.0408 | 5.5525 (256 MiB) | 1.01 | 49 | 5.2336 s, 52 |
| R153 | `^("(\\["\\]\|[^"])*"\|[^\n])*$` | 0.0387 | 5.0335 (256 MiB) | 0.97 | 54 | 4.8778 s, 55 |
| R188 | `D[oD]?(\[[^\[\]]*\]\|\s+)+MMMM?` | 0.0422 | 4.1422 (256 MiB) | 1.01 | 65 | 4.0906 s, 66 |
| R332 | `D[oD]?(\[[^\[\]]*\]\|\s)+MMMM?` | 0.0412 | 4.1084 (256 MiB) | 0.96 | 66 | 4.0569 s, 67 |
| R366 | `\"(?:\\.\|[^\"\\\r\n])*\"\|'(?:\\.\|[^'\\\r\n])*'` | 0.0386 | 2.8927 (256 MiB) | 0.98 | 94 | 2.838 s, 96 |
| R328 | `^(\w+\s)*\w*$` | 0.0402 | 2.162 (256 MiB) | 1.01 | 127 | 2.057 s, 133 |
| R049 | `^[^@]+@([^\.@]+\.)+$` | 0.0423 | 2.1247 (256 MiB) | 0.99 | 129 | 2.0243 s, 135 |
| R460 | `^([^\/]+\/[^\s;]+)(?:(?:\s*;\s*boundary=(?:"([^"]…` | 0.0401 | 1.9738 (256 MiB) | 0.95 | 139 | 1.6666 s, 165 |
| R358 | `a(ba*)+$` | 0.0441 | 1.9494 (256 MiB) | 0.98 | 141 | 1.8793 s, 146 |
| R057 | `^([^\/ ]+\/[^\s;]+)(?:(?:\s*;\s*boundary=(?:"([^"…` | 0.0456 | 1.9054 (256 MiB) | 0.94 | 144 | 1.675 s, 164 |
| R063 | `(?=.*\bAndroid\b)(?=.*\bMobile\b)` | 0.0609 | 1.8845 (256 MiB) | 1.07 | 147 | 2.2792 s, 121 |
| R070 | `^[\s\u200c]+\|[\s\u200c]+$` | 0.0398 | 1.7478 (256 MiB) | 1.01 | 157 | 1.6749 s, 164 |
| R357 | `^(ab+)+a(\w+)$` | 0.0411 | 1.6431 (256 MiB) | 0.99 | 168 | 1.6517 s, 167 |
| R189 | `^(\d\.\|\.\d\|\d)+$` | 0.0391 | 1.5654 (256 MiB) | 1.0 | 176 | 1.5454 s, 178 |
| R295 | `(\(\s*(\x27[^\x27]*\x27\|\x22[^\x22]+\x22)\s*,\s*…` | 0.0475 | 1.3365 (256 MiB) | 1.26 | 208 | 0.8644 s, 325 |
| R154 | `^\b_((?:__\|[\s\S])+?)_\b\|^\*((?:\*\*\|[\s\S])+?…` | 0.0484 | 1.2473 (256 MiB) | 1.06 | 224 | 1.093 s, 256 |
| R137 | `"((?:\\[\x00-\x7f]\|[^\x00-\x08\x0a-\x1f\x7f"])*)"` | 0.0455 | 1.1739 (256 MiB) | 1.02 | 238 | 1.0835 s, 257 |
| R259 | `embed src=\s*(\x27[^\x27]{1000}\|\x22[^\x22]{1000…` | 0.0426 | 1.0838 (256 MiB) | 1.0 | 258 | 0.885 s, 317 |
| R169 | `abc(123\|\d)*x` | 0.0455 | 0.9771 (256 MiB) | 1.0 | 288 | 0.9453 s, 296 |
| R250 | `TIME_ZONE\s*=\s*((\x27[^\x27]{1000,})\|(\x22[^\x2…` | 0.0433 | 0.9706 (256 MiB) | 0.97 | 289 | 0.6672 s, 428 |

### icgrep's time on an empty file (start-up, with a warm object cache)

Median 0.0429 s over 410 patterns; the largest:

| id | pattern | empty-file time |
|---|---|---:|
| R063 | `(?=.*\bAndroid\b)(?=.*\bMobile\b)` | 0.0609 |
| R401 | `^([a-zA-Z0-9-_./]+) m\\\|([^\|]+)\\\|([is]{0,2})(?: (.*))?$` | 0.058 |
| R056 | `(?:charset\|encoding)\s*=\s*['\"]? *([\w\-]+)` | 0.0578 |
| R255 | `NUMTO(DS\|YM)INTERVAL\s*\(\s*\d+\s*,\s*((\x27[^\x27]{1000,}…` | 0.0564 |
| R036 | `\s*\.#\s*$` | 0.0549 |
| R037 | `(\w\|\d)+` | 0.0547 |
| R066 | `.*.*=.*` | 0.054 |
| R061 | `ip[honead]+(?:.*os\s([\w]+)*\slike\smac\|;\sopera)` | 0.0539 |
| R044 | `Chrome\/([\w\W]*?)\.` | 0.0534 |
| R398 | `<[^>]*>\|&#?\w+;\|[gl]t;` | 0.0532 |

### Engines that disagree on whether the attack line matches

Compared at the largest size that the engines finished.  Left out: R045, R177, R377, R385, R407, whose attacks hold line breaks, so that the grep tools count many short lines while Python searches one string.

| id | pattern | icgrep | python | pcre2 | ripgrep |
|---|---|---|---|---|---|
| R104 | `\w{,10}\d{,10}` | 1 | 1 | 0 |  |
| R106 | `\w{,10}:*\d{,10}` | 1 | 1 | 0 |  |
| R107 | `(\w\|\d){,10}` | 1 | 1 | 0 |  |
| R108 | `(a\|b\|ab){,10}` | 1 | 1 | 0 |  |
| R109 | `(0?\w{,10}){,10}` | 1 | 1 | 0 |  |
