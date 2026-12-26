# FilterByMask modes on an Intel Core i7-7700 (AVX2)


## AVX2, 1 bit streams: cycles per 512 positions

| Mask | current | default | few | many | default vector | reference |
|---|---|---|---|---|---|---|
| random, half 1s | 134 | 81 | 80 | 82 | 137 | 335 |
| 1 in 3 kept | 128 | 79 | 80 | 81 | 132 | 334 |
| runs, mean 8 | 139 | 82 | 81 | 82 | 140 | 337 |
| runs, mean 32 | 145 | 97 | 93 | 100 | 146 | 330 |
| runs, mean 128 | 144 | 125 | 127 | 265 | 154 | 330 |
| runs, mean 512 | 127 | 105 | 102 | 141 | 133 | 334 |
| runs, mean 4096 | 82 | 47 | 47 | 62 | 58 | 333 |
| 1 in 100 deleted | 137 | 81 | 82 | 86 | 140 | 330 |
| 1 in 1000 deleted | 143 | 75 | 74 | 152 | 127 | 330 |
| 1 in 10000 deleted | 131 | 43 | 43 | 55 | 53 | 329 |
| 1 in 100 kept | 121 | 140 | 141 | 147 | 125 | 331 |
| 1 in 1000 kept | 54 | 50 | 50 | 80 | 55 | 334 |
| lines, 1 in 10 kept | 85 | 84 | 83 | 106 | 88 | 333 |
| UTF-8, French | 137 | 80 | 81 | 82 | 139 | 331 |
| UTF-8, Greek | 133 | 79 | 80 | 86 | 134 | 330 |
| UTF-8, Chinese | 132 | 80 | 80 | 82 | 134 | 332 |
| errors, 3 in all | 71 | 26 | 26 | 23 | 25 | 330 |
| lines, 1 in 100 kept | 23 | 23 | 23 | 34 | 24 | 329 |
| strings, 1 in 40 deleted | 138 | 81 | 82 | 84 | 138 | 331 |
| strings, 1 in 400 deleted | 148 | 80 | 81 | 232 | 148 | 334 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default | -41 | +19 (1 in 100 kept) | -89 (1 in 10000 deleted) |
| few | -41 | +19 (1 in 100 kept) | -88 (1 in 10000 deleted) |
| many | -15 | +121 (runs, mean 128) | -77 (1 in 10000 deleted) |
| default vector | -6 | +10 (runs, mean 128) | -78 (1 in 10000 deleted) |

## AVX2, 4 bit streams: cycles per 512 positions

| Mask | current | default | few | many | default vector | reference |
|---|---|---|---|---|---|---|
| random, half 1s | 270 | 194 | 191 | 208 | 269 | 335 |
| 1 in 3 kept | 266 | 187 | 186 | 200 | 261 | 333 |
| runs, mean 8 | 272 | 197 | 192 | 209 | 275 | 331 |
| runs, mean 32 | 276 | 199 | 199 | 208 | 275 | 333 |
| runs, mean 128 | 277 | 207 | 207 | 324 | 274 | 335 |
| runs, mean 512 | 216 | 166 | 165 | 171 | 214 | 331 |
| runs, mean 4096 | 137 | 84 | 85 | 84 | 91 | 332 |
| 1 in 100 deleted | 275 | 197 | 198 | 211 | 280 | 330 |
| 1 in 1000 deleted | 244 | 180 | 179 | 202 | 224 | 332 |
| 1 in 10000 deleted | 225 | 93 | 90 | 96 | 103 | 332 |
| 1 in 100 kept | 241 | 196 | 196 | 215 | 246 | 332 |
| 1 in 1000 kept | 95 | 74 | 73 | 94 | 92 | 333 |
| lines, 1 in 10 kept | 149 | 113 | 114 | 126 | 144 | 330 |
| UTF-8, French | 271 | 188 | 191 | 204 | 268 | 328 |
| UTF-8, Greek | 272 | 189 | 191 | 202 | 263 | 333 |
| UTF-8, Chinese | 266 | 188 | 188 | 200 | 262 | 329 |
| errors, 3 in all | 129 | 57 | 57 | 59 | 58 | 333 |
| lines, 1 in 100 kept | 36 | 33 | 33 | 42 | 37 | 331 |
| strings, 1 in 40 deleted | 271 | 191 | 188 | 201 | 270 | 333 |
| strings, 1 in 400 deleted | 267 | 192 | 194 | 302 | 262 | 329 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default | -67 | -3 (lines, 1 in 100 kept) | -132 (1 in 10000 deleted) |
| few | -67 | -3 (lines, 1 in 100 kept) | -135 (1 in 10000 deleted) |
| many | -45 | +48 (runs, mean 128) | -129 (1 in 10000 deleted) |
| default vector | -14 | +5 (1 in 100 deleted) | -122 (1 in 10000 deleted) |

## AVX2, 8 bit streams: cycles per 512 positions

| Mask | current | default | few | many | default vector | reference |
|---|---|---|---|---|---|---|
| random, half 1s | 453 | 329 | 344 | 331 | 463 | 330 |
| 1 in 3 kept | 444 | 326 | 337 | 327 | 451 | 332 |
| runs, mean 8 | 457 | 336 | 347 | 336 | 472 | 331 |
| runs, mean 32 | 457 | 328 | 338 | 331 | 466 | 330 |
| runs, mean 128 | 446 | 406 | 330 | 407 | 403 | 327 |
| runs, mean 512 | 332 | 214 | 265 | 214 | 215 | 339 |
| runs, mean 4096 | 207 | 108 | 132 | 107 | 111 | 332 |
| 1 in 100 deleted | 463 | 341 | 353 | 342 | 471 | 327 |
| 1 in 1000 deleted | 379 | 262 | 318 | 259 | 262 | 331 |
| 1 in 10000 deleted | 342 | 137 | 155 | 137 | 141 | 333 |
| 1 in 100 kept | 412 | 302 | 297 | 299 | 423 | 334 |
| 1 in 1000 kept | 140 | 109 | 111 | 112 | 110 | 336 |
| lines, 1 in 10 kept | 220 | 150 | 170 | 151 | 149 | 333 |
| UTF-8, French | 455 | 328 | 342 | 332 | 463 | 329 |
| UTF-8, Greek | 447 | 330 | 338 | 328 | 460 | 331 |
| UTF-8, Chinese | 444 | 325 | 338 | 324 | 453 | 333 |
| errors, 3 in all | 202 | 96 | 91 | 95 | 97 | 334 |
| lines, 1 in 100 kept | 47 | 47 | 46 | 47 | 48 | 328 |
| strings, 1 in 40 deleted | 457 | 328 | 341 | 329 | 462 | 331 |
| strings, 1 in 400 deleted | 416 | 383 | 345 | 380 | 386 | 328 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default | -102 | -1 (lines, 1 in 100 kept) | -205 (1 in 10000 deleted) |
| few | -94 | -1 (lines, 1 in 100 kept) | -187 (1 in 10000 deleted) |
| many | -102 | -1 (lines, 1 in 100 kept) | -206 (1 in 10000 deleted) |
| default vector | -36 | +15 (runs, mean 8) | -202 (1 in 10000 deleted) |

## AVX2, 12 bit streams: cycles per 512 positions

| Mask | current | default | few | many | default vector | reference |
|---|---|---|---|---|---|---|
| random, half 1s | 646 | 481 | 497 | 481 | 653 | 328 |
| 1 in 3 kept | 634 | 476 | 494 | 477 | 641 | 329 |
| runs, mean 8 | 648 | 482 | 499 | 481 | 653 | 331 |
| runs, mean 32 | 645 | 465 | 490 | 467 | 650 | 330 |
| runs, mean 128 | 615 | 458 | 451 | 463 | 476 | 331 |
| runs, mean 512 | 431 | 245 | 357 | 248 | 246 | 333 |
| runs, mean 4096 | 271 | 134 | 182 | 135 | 135 | 333 |
| 1 in 100 deleted | 651 | 496 | 514 | 496 | 658 | 330 |
| 1 in 1000 deleted | 523 | 318 | 466 | 320 | 317 | 331 |
| 1 in 10000 deleted | 470 | 194 | 230 | 194 | 188 | 331 |
| 1 in 100 kept | 587 | 389 | 400 | 390 | 587 | 331 |
| 1 in 1000 kept | 177 | 121 | 142 | 120 | 120 | 336 |
| lines, 1 in 10 kept | 282 | 164 | 213 | 166 | 169 | 332 |
| UTF-8, French | 645 | 477 | 499 | 483 | 652 | 330 |
| UTF-8, Greek | 642 | 478 | 492 | 474 | 643 | 335 |
| UTF-8, Chinese | 637 | 476 | 492 | 478 | 634 | 331 |
| errors, 3 in all | 266 | 135 | 131 | 138 | 133 | 333 |
| lines, 1 in 100 kept | 55 | 48 | 55 | 49 | 49 | 331 |
| strings, 1 in 40 deleted | 652 | 476 | 495 | 479 | 651 | 328 |
| strings, 1 in 400 deleted | 573 | 451 | 505 | 452 | 467 | 333 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default | -154 | -7 (lines, 1 in 100 kept) | -276 (1 in 10000 deleted) |
| few | -122 | -1 (lines, 1 in 100 kept) | -240 (1 in 10000 deleted) |
| many | -153 | -7 (lines, 1 in 100 kept) | -276 (1 in 10000 deleted) |
| default vector | -66 | +8 (UTF-8, French) | -282 (1 in 10000 deleted) |

## AVX2, 21 bit streams: cycles per 512 positions

| Mask | current | default | few | many | default vector | reference |
|---|---|---|---|---|---|---|
| random, half 1s | 1110 | 855 | 887 | 858 | 1115 | 330 |
| 1 in 3 kept | 1099 | 849 | 875 | 850 | 1099 | 337 |
| runs, mean 8 | 1119 | 855 | 881 | 864 | 1122 | 333 |
| runs, mean 32 | 1120 | 826 | 865 | 839 | 1126 | 333 |
| runs, mean 128 | 1039 | 622 | 758 | 626 | 627 | 335 |
| runs, mean 512 | 736 | 344 | 622 | 339 | 338 | 332 |
| runs, mean 4096 | 463 | 209 | 309 | 206 | 202 | 332 |
| 1 in 100 deleted | 1114 | 867 | 902 | 870 | 1155 | 334 |
| 1 in 1000 deleted | 898 | 461 | 825 | 469 | 468 | 336 |
| 1 in 10000 deleted | 815 | 321 | 395 | 320 | 322 | 331 |
| 1 in 100 kept | 998 | 625 | 644 | 615 | 1000 | 331 |
| 1 in 1000 kept | 277 | 144 | 221 | 146 | 145 | 331 |
| lines, 1 in 10 kept | 465 | 217 | 345 | 219 | 219 | 331 |
| UTF-8, French | 1144 | 866 | 903 | 874 | 1170 | 336 |
| UTF-8, Greek | 1113 | 855 | 889 | 860 | 1118 | 333 |
| UTF-8, Chinese | 1101 | 843 | 874 | 843 | 1103 | 334 |
| errors, 3 in all | 460 | 236 | 226 | 233 | 233 | 333 |
| lines, 1 in 100 kept | 81 | 61 | 80 | 59 | 58 | 333 |
| strings, 1 in 40 deleted | 1147 | 873 | 905 | 869 | 1186 | 332 |
| strings, 1 in 400 deleted | 977 | 638 | 904 | 640 | 659 | 332 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default | -285 | -20 (lines, 1 in 100 kept) | -494 (1 in 10000 deleted) |
| few | -198 | -0 (lines, 1 in 100 kept) | -421 (1 in 10000 deleted) |
| many | -284 | -22 (lines, 1 in 100 kept) | -495 (1 in 10000 deleted) |
| default vector | -140 | +41 (1 in 100 deleted) | -494 (1 in 10000 deleted) |

The machine was steady: the reference took 327 to 339 in every row.

## AVX2, 1 bit streams: cycles per 512 positions

| Mask | current | default | few | many | default vector | reference |
|---|---|---|---|---|---|---|
| lines, 1 in 10 kept | 86 | 84 | 84 | 106 | 88 | 333 |
| UTF-8, French | 138 | 82 | 81 | 84 | 138 | 332 |
| UTF-8, Greek | 134 | 81 | 82 | 83 | 137 | 331 |
| UTF-8, Chinese | 132 | 81 | 82 | 83 | 131 | 330 |
| errors, 3 in all | 123 | 30 | 31 | 27 | 32 | 331 |
| lines, 1 in 100 kept | 23 | 22 | 23 | 34 | 24 | 330 |
| strings, 1 in 40 deleted | 138 | 81 | 80 | 83 | 137 | 331 |
| strings, 1 in 400 deleted | 143 | 81 | 81 | 235 | 147 | 332 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default | -47 | -1 (lines, 1 in 100 kept) | -93 (errors, 3 in all) |
| few | -47 | -1 (lines, 1 in 100 kept) | -92 (errors, 3 in all) |
| many | -23 | +92 (strings, 1 in 400 deleted) | -95 (errors, 3 in all) |
| default vector | -10 | +4 (UTF-8, Greek) | -90 (errors, 3 in all) |

## AVX2, 4 bit streams: cycles per 512 positions

| Mask | current | default | few | many | default vector | reference |
|---|---|---|---|---|---|---|
| lines, 1 in 10 kept | 147 | 115 | 115 | 127 | 146 | 332 |
| UTF-8, French | 270 | 194 | 191 | 202 | 267 | 331 |
| UTF-8, Greek | 267 | 191 | 192 | 202 | 268 | 333 |
| UTF-8, Chinese | 264 | 190 | 189 | 201 | 267 | 330 |
| errors, 3 in all | 211 | 67 | 68 | 70 | 69 | 330 |
| lines, 1 in 100 kept | 37 | 33 | 34 | 42 | 37 | 338 |
| strings, 1 in 40 deleted | 273 | 190 | 188 | 204 | 270 | 334 |
| strings, 1 in 400 deleted | 264 | 194 | 194 | 300 | 262 | 331 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default | -70 | -4 (lines, 1 in 100 kept) | -144 (errors, 3 in all) |
| few | -71 | -3 (lines, 1 in 100 kept) | -143 (errors, 3 in all) |
| many | -48 | +36 (strings, 1 in 400 deleted) | -142 (errors, 3 in all) |
| default vector | -18 | +3 (UTF-8, Chinese) | -142 (errors, 3 in all) |

## AVX2, 8 bit streams: cycles per 512 positions

| Mask | current | default | few | many | default vector | reference |
|---|---|---|---|---|---|---|
| lines, 1 in 10 kept | 221 | 153 | 170 | 152 | 151 | 331 |
| UTF-8, French | 455 | 330 | 341 | 327 | 462 | 330 |
| UTF-8, Greek | 454 | 327 | 341 | 331 | 459 | 335 |
| UTF-8, Chinese | 446 | 327 | 337 | 324 | 456 | 331 |
| errors, 3 in all | 315 | 110 | 107 | 112 | 113 | 335 |
| lines, 1 in 100 kept | 49 | 48 | 46 | 51 | 49 | 333 |
| strings, 1 in 40 deleted | 459 | 327 | 341 | 330 | 465 | 333 |
| strings, 1 in 400 deleted | 412 | 380 | 350 | 383 | 388 | 330 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default | -101 | -1 (lines, 1 in 100 kept) | -205 (errors, 3 in all) |
| few | -97 | -3 (lines, 1 in 100 kept) | -208 (errors, 3 in all) |
| many | -100 | +2 (lines, 1 in 100 kept) | -203 (errors, 3 in all) |
| default vector | -33 | +10 (UTF-8, Chinese) | -202 (errors, 3 in all) |

## AVX2, 12 bit streams: cycles per 512 positions

| Mask | current | default | few | many | default vector | reference |
|---|---|---|---|---|---|---|
| lines, 1 in 10 kept | 283 | 171 | 219 | 167 | 173 | 338 |
| UTF-8, French | 645 | 476 | 495 | 475 | 650 | 333 |
| UTF-8, Greek | 635 | 475 | 491 | 476 | 646 | 331 |
| UTF-8, Chinese | 633 | 476 | 491 | 477 | 634 | 330 |
| errors, 3 in all | 435 | 172 | 165 | 169 | 163 | 333 |
| lines, 1 in 100 kept | 57 | 50 | 55 | 50 | 52 | 331 |
| strings, 1 in 40 deleted | 648 | 483 | 495 | 480 | 652 | 328 |
| strings, 1 in 400 deleted | 576 | 452 | 507 | 452 | 472 | 329 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default | -145 | -6 (lines, 1 in 100 kept) | -263 (errors, 3 in all) |
| few | -124 | -1 (lines, 1 in 100 kept) | -270 (errors, 3 in all) |
| many | -146 | -7 (lines, 1 in 100 kept) | -266 (errors, 3 in all) |
| default vector | -59 | +11 (UTF-8, Greek) | -273 (errors, 3 in all) |

## AVX2, 21 bit streams: cycles per 512 positions

| Mask | current | default | few | many | default vector | reference |
|---|---|---|---|---|---|---|
| lines, 1 in 10 kept | 470 | 218 | 346 | 216 | 221 | 331 |
| UTF-8, French | 1149 | 860 | 900 | 870 | 1180 | 334 |
| UTF-8, Greek | 1107 | 860 | 891 | 853 | 1124 | 331 |
| UTF-8, Chinese | 1092 | 842 | 873 | 842 | 1105 | 330 |
| errors, 3 in all | 742 | 291 | 274 | 291 | 290 | 332 |
| lines, 1 in 100 kept | 84 | 60 | 80 | 59 | 59 | 330 |
| strings, 1 in 40 deleted | 1141 | 876 | 908 | 874 | 1170 | 333 |
| strings, 1 in 400 deleted | 986 | 650 | 901 | 648 | 665 | 332 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default | -264 | -25 (lines, 1 in 100 kept) | -450 (errors, 3 in all) |
| few | -199 | -4 (lines, 1 in 100 kept) | -468 (errors, 3 in all) |
| many | -265 | -25 (lines, 1 in 100 kept) | -451 (errors, 3 in all) |
| default vector | -120 | +31 (UTF-8, French) | -452 (errors, 3 in all) |

The machine was steady: the reference took 328 to 338 in every row.

## AVX2, i8: cycles per 512 positions

| Mask | current | current (again) | default | by packs | copy blocks | table | by runs | reference |
|---|---|---|---|---|---|---|---|---|
| lines, 1 in 10 kept | 195 | 194 | 105 | 1232 | 190 | 102 | 81 | 331 |
| UTF-8, French | 1155 | 1149 | 176 | 1060 | 1143 | 177 | 1228 | 332 |
| UTF-8, Greek | 1321 | 1321 | 178 | 1273 | 1336 | 177 | 10030 | 333 |
| UTF-8, Chinese | 1323 | 1328 | 179 | 1275 | 1326 | 176 | 6968 | 332 |
| errors, 3 in all | 506 | 501 | 73 | 420 | 79 | 74 | 93 | 331 |
| lines, 1 in 100 kept | 44 | 43 | 29 | 1274 | 38 | 28 | 43 | 333 |
| strings, 1 in 40 deleted | 1072 | 1072 | 179 | 975 | 1051 | 181 | 949 | 327 |
| strings, 1 in 400 deleted | 580 | 578 | 142 | 497 | 370 | 143 | 162 | 330 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| current (again) | -1 | +5 (UTF-8, Chinese) | -6 (UTF-8, French) |
| default | -642 | -15 (lines, 1 in 100 kept) | -1144 (UTF-8, Chinese) |
| by packs | +226 | +1230 (lines, 1 in 100 kept) | -97 (strings, 1 in 40 deleted) |
| copy blocks | -83 | +14 (UTF-8, Greek) | -427 (errors, 3 in all) |
| table | -642 | -16 (lines, 1 in 100 kept) | -1146 (UTF-8, Chinese) |
| by runs | +1670 | +8708 (UTF-8, Greek) | -418 (strings, 1 in 400 deleted) |

## AVX2, i16: cycles per 512 positions

| Mask | current | current (again) | default | by packs | copy blocks | table | reference |
|---|---|---|---|---|---|---|---|
| lines, 1 in 10 kept | 190 | 189 | 104 | 1276 | 191 | 103 | 332 |
| UTF-8, French | 1371 | 1369 | 197 | 1198 | 1378 | 202 | 329 |
| UTF-8, Greek | 1414 | 1413 | 197 | 1314 | 1464 | 198 | 333 |
| UTF-8, Chinese | 1414 | 1419 | 193 | 1311 | 1458 | 192 | 330 |
| errors, 3 in all | 854 | 855 | 125 | 703 | 151 | 124 | 334 |
| lines, 1 in 100 kept | 36 | 37 | 23 | 1314 | 38 | 23 | 336 |
| strings, 1 in 40 deleted | 1287 | 1280 | 199 | 1096 | 1281 | 196 | 333 |
| strings, 1 in 400 deleted | 920 | 917 | 165 | 751 | 544 | 164 | 331 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| current (again) | -1 | +5 (UTF-8, Chinese) | -7 (strings, 1 in 40 deleted) |
| default | -786 | -13 (lines, 1 in 100 kept) | -1222 (UTF-8, Chinese) |
| by packs | +185 | +1278 (lines, 1 in 100 kept) | -191 (strings, 1 in 40 deleted) |
| copy blocks | -122 | +51 (UTF-8, Greek) | -703 (errors, 3 in all) |
| table | -786 | -13 (lines, 1 in 100 kept) | -1222 (UTF-8, Chinese) |

The machine was steady: the reference took 327 to 336 in every row.
