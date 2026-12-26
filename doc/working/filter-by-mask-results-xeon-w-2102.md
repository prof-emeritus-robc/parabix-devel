# FilterByMask modes on an Intel Xeon W-2102 (AVX-512 without VBMI2)


## AVX-512, 1 bit streams: cycles per 512 positions

| Mask | current | default | few | many | default words | shift window | full | reference |
|---|---|---|---|---|---|---|---|---|
| random, half 1s | 109 | 108 | 102 | 105 | 102 | 109 | 114 | 302 |
| 1 in 3 kept | 106 | 108 | 102 | 104 | 101 | 107 | 110 | 303 |
| runs, mean 8 | 109 | 110 | 102 | 104 | 102 | 110 | 115 | 303 |
| runs, mean 32 | 111 | 110 | 121 | 122 | 120 | 112 | 116 | 303 |
| runs, mean 128 | 112 | 113 | 166 | 173 | 166 | 113 | 177 | 304 |
| runs, mean 512 | 104 | 103 | 133 | 106 | 133 | 104 | 106 | 303 |
| runs, mean 4096 | 71 | 50 | 54 | 50 | 54 | 49 | 50 | 304 |
| 1 in 100 deleted | 108 | 109 | 102 | 105 | 103 | 110 | 112 | 304 |
| 1 in 1000 deleted | 107 | 99 | 95 | 110 | 94 | 97 | 113 | 304 |
| 1 in 10000 deleted | 96 | 40 | 40 | 40 | 41 | 40 | 40 | 303 |
| 1 in 100 kept | 106 | 108 | 186 | 186 | 186 | 107 | 114 | 303 |
| 1 in 1000 kept | 64 | 64 | 65 | 58 | 64 | 64 | 59 | 305 |
| lines, 1 in 10 kept | 84 | 85 | 101 | 73 | 102 | 84 | 74 | 304 |
| UTF-8, French | 109 | 110 | 102 | 104 | 102 | 108 | 112 | 302 |
| UTF-8, Greek | 108 | 108 | 101 | 105 | 102 | 108 | 112 | 302 |
| UTF-8, Chinese | 109 | 109 | 101 | 104 | 102 | 108 | 112 | 306 |
| errors, 3 in all | 53 | 20 | 20 | 18 | 19 | 21 | 19 | 305 |
| lines, 1 in 100 kept | 28 | 28 | 28 | 31 | 29 | 28 | 31 | 303 |
| strings, 1 in 40 deleted | 109 | 109 | 102 | 104 | 102 | 110 | 112 | 303 |
| strings, 1 in 400 deleted | 108 | 107 | 101 | 154 | 101 | 107 | 160 | 303 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default | -6 | +2 (1 in 3 kept) | -57 (1 in 10000 deleted) |
| few | +1 | +79 (1 in 100 kept) | -57 (1 in 10000 deleted) |
| many | +2 | +80 (1 in 100 kept) | -56 (1 in 10000 deleted) |
| default words | +1 | +79 (1 in 100 kept) | -56 (1 in 10000 deleted) |
| shift window | -6 | +1 (1 in 100 deleted) | -57 (1 in 10000 deleted) |
| full | +2 | +64 (runs, mean 128) | -57 (1 in 10000 deleted) |

## AVX-512, 4 bit streams: cycles per 512 positions

| Mask | current | default | few | many | default words | shift window | full | reference |
|---|---|---|---|---|---|---|---|---|
| random, half 1s | 201 | 201 | 228 | 218 | 229 | 201 | 205 | 304 |
| 1 in 3 kept | 195 | 196 | 223 | 214 | 224 | 196 | 197 | 305 |
| runs, mean 8 | 203 | 205 | 232 | 219 | 232 | 204 | 207 | 305 |
| runs, mean 32 | 199 | 201 | 242 | 229 | 239 | 201 | 203 | 302 |
| runs, mean 128 | 206 | 209 | 265 | 227 | 266 | 209 | 232 | 304 |
| runs, mean 512 | 175 | 179 | 211 | 129 | 213 | 177 | 130 | 303 |
| runs, mean 4096 | 107 | 79 | 93 | 67 | 91 | 79 | 68 | 304 |
| 1 in 100 deleted | 205 | 206 | 233 | 221 | 234 | 205 | 209 | 304 |
| 1 in 1000 deleted | 184 | 173 | 212 | 149 | 212 | 174 | 148 | 305 |
| 1 in 10000 deleted | 156 | 78 | 88 | 71 | 88 | 78 | 71 | 303 |
| 1 in 100 kept | 195 | 195 | 256 | 260 | 255 | 198 | 205 | 304 |
| 1 in 1000 kept | 111 | 115 | 92 | 78 | 92 | 113 | 77 | 305 |
| lines, 1 in 10 kept | 141 | 145 | 136 | 92 | 137 | 144 | 92 | 303 |
| UTF-8, French | 210 | 214 | 240 | 228 | 242 | 213 | 214 | 304 |
| UTF-8, Greek | 198 | 198 | 226 | 214 | 226 | 197 | 201 | 304 |
| UTF-8, Chinese | 196 | 197 | 225 | 214 | 226 | 198 | 199 | 304 |
| errors, 3 in all | 100 | 53 | 51 | 51 | 52 | 54 | 51 | 303 |
| lines, 1 in 100 kept | 45 | 44 | 43 | 41 | 42 | 43 | 41 | 304 |
| strings, 1 in 40 deleted | 199 | 200 | 226 | 213 | 226 | 200 | 201 | 303 |
| strings, 1 in 400 deleted | 194 | 197 | 232 | 204 | 233 | 196 | 208 | 306 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default | -7 | +4 (UTF-8, French) | -78 (1 in 10000 deleted) |
| few | +17 | +61 (1 in 100 kept) | -68 (1 in 10000 deleted) |
| many | -4 | +64 (1 in 100 kept) | -86 (1 in 10000 deleted) |
| default words | +17 | +60 (runs, mean 128) | -68 (1 in 10000 deleted) |
| shift window | -7 | +3 (lines, 1 in 10 kept) | -78 (1 in 10000 deleted) |
| full | -13 | +26 (runs, mean 128) | -85 (1 in 10000 deleted) |

## AVX-512, 8 bit streams: cycles per 512 positions

| Mask | current | default | few | many | default words | shift window | full | reference |
|---|---|---|---|---|---|---|---|---|
| random, half 1s | 304 | 303 | 412 | 378 | 378 | 303 | 303 | 302 |
| 1 in 3 kept | 295 | 294 | 402 | 367 | 369 | 294 | 294 | 303 |
| runs, mean 8 | 307 | 305 | 416 | 380 | 380 | 306 | 307 | 303 |
| runs, mean 32 | 302 | 305 | 415 | 379 | 380 | 304 | 303 | 303 |
| runs, mean 128 | 313 | 289 | 424 | 291 | 289 | 315 | 288 | 304 |
| runs, mean 512 | 259 | 157 | 330 | 157 | 156 | 258 | 157 | 304 |
| runs, mean 4096 | 153 | 84 | 145 | 85 | 85 | 112 | 85 | 303 |
| 1 in 100 deleted | 312 | 311 | 419 | 384 | 386 | 312 | 311 | 305 |
| 1 in 1000 deleted | 273 | 190 | 379 | 193 | 191 | 254 | 192 | 303 |
| 1 in 10000 deleted | 235 | 103 | 147 | 104 | 104 | 117 | 102 | 303 |
| 1 in 100 kept | 292 | 294 | 393 | 358 | 356 | 293 | 296 | 304 |
| 1 in 1000 kept | 157 | 94 | 140 | 95 | 95 | 157 | 94 | 304 |
| lines, 1 in 10 kept | 203 | 114 | 212 | 116 | 117 | 203 | 113 | 303 |
| UTF-8, French | 320 | 319 | 428 | 390 | 388 | 318 | 319 | 304 |
| UTF-8, Greek | 297 | 299 | 409 | 376 | 373 | 298 | 299 | 304 |
| UTF-8, Chinese | 299 | 298 | 410 | 372 | 373 | 297 | 297 | 305 |
| errors, 3 in all | 150 | 81 | 82 | 83 | 82 | 82 | 81 | 305 |
| lines, 1 in 100 kept | 55 | 47 | 59 | 47 | 47 | 56 | 45 | 302 |
| strings, 1 in 40 deleted | 304 | 303 | 413 | 376 | 374 | 303 | 301 | 304 |
| strings, 1 in 400 deleted | 295 | 262 | 420 | 266 | 266 | 292 | 262 | 305 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default | -34 | +3 (1 in 100 kept) | -132 (1 in 10000 deleted) |
| few | +66 | +125 (strings, 1 in 400 deleted) | -88 (1 in 10000 deleted) |
| many | +4 | +78 (UTF-8, Greek) | -131 (1 in 10000 deleted) |
| default words | +3 | +77 (runs, mean 32) | -131 (1 in 10000 deleted) |
| shift window | -13 | +2 (1 in 100 kept) | -118 (1 in 10000 deleted) |
| full | -34 | +4 (1 in 100 kept) | -133 (1 in 10000 deleted) |

## AVX-512, 12 bit streams: cycles per 512 positions

| Mask | current | default | few | many | default words | shift window | full | reference |
|---|---|---|---|---|---|---|---|---|
| random, half 1s | 408 | 412 | 557 | 521 | 519 | 408 | 409 | 303 |
| 1 in 3 kept | 397 | 399 | 539 | 511 | 507 | 399 | 400 | 305 |
| runs, mean 8 | 411 | 413 | 560 | 521 | 520 | 412 | 412 | 301 |
| runs, mean 32 | 407 | 406 | 548 | 504 | 509 | 404 | 407 | 304 |
| runs, mean 128 | 419 | 361 | 510 | 347 | 349 | 413 | 361 | 302 |
| runs, mean 512 | 336 | 185 | 406 | 179 | 181 | 332 | 184 | 303 |
| runs, mean 4096 | 193 | 99 | 184 | 97 | 98 | 138 | 98 | 304 |
| 1 in 100 deleted | 423 | 419 | 571 | 531 | 528 | 423 | 421 | 303 |
| 1 in 1000 deleted | 352 | 234 | 513 | 233 | 232 | 331 | 233 | 304 |
| 1 in 10000 deleted | 302 | 131 | 198 | 131 | 131 | 155 | 131 | 302 |
| 1 in 100 kept | 395 | 399 | 451 | 414 | 413 | 395 | 398 | 304 |
| 1 in 1000 kept | 199 | 107 | 173 | 106 | 107 | 198 | 107 | 305 |
| lines, 1 in 10 kept | 265 | 131 | 251 | 130 | 130 | 261 | 131 | 305 |
| UTF-8, French | 432 | 428 | 580 | 537 | 540 | 428 | 428 | 306 |
| UTF-8, Greek | 403 | 404 | 554 | 516 | 516 | 402 | 403 | 304 |
| UTF-8, Chinese | 401 | 404 | 555 | 512 | 513 | 403 | 402 | 302 |
| errors, 3 in all | 196 | 108 | 109 | 107 | 107 | 110 | 109 | 305 |
| lines, 1 in 100 kept | 63 | 47 | 68 | 48 | 48 | 63 | 47 | 303 |
| strings, 1 in 40 deleted | 409 | 407 | 558 | 517 | 518 | 409 | 411 | 303 |
| strings, 1 in 400 deleted | 389 | 328 | 569 | 321 | 322 | 390 | 325 | 305 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default | -49 | +4 (random, half 1s) | -171 (1 in 10000 deleted) |
| few | +83 | +180 (strings, 1 in 400 deleted) | -104 (1 in 10000 deleted) |
| many | -1 | +114 (1 in 3 kept) | -170 (1 in 10000 deleted) |
| default words | -0 | +113 (UTF-8, Greek) | -170 (1 in 10000 deleted) |
| shift window | -16 | +2 (1 in 3 kept) | -146 (1 in 10000 deleted) |
| full | -49 | +3 (1 in 100 kept) | -171 (1 in 10000 deleted) |

## AVX-512, 21 bit streams: cycles per 512 positions

| Mask | current | default | few | many | default words | shift window | full | reference |
|---|---|---|---|---|---|---|---|---|
| random, half 1s | 665 | 657 | 968 | 883 | 882 | 642 | 652 | 306 |
| 1 in 3 kept | 654 | 642 | 938 | 861 | 861 | 638 | 640 | 303 |
| runs, mean 8 | 674 | 653 | 970 | 886 | 888 | 645 | 654 | 303 |
| runs, mean 32 | 668 | 655 | 940 | 863 | 862 | 647 | 654 | 305 |
| runs, mean 128 | 664 | 485 | 819 | 491 | 491 | 649 | 485 | 305 |
| runs, mean 512 | 543 | 249 | 681 | 249 | 250 | 517 | 248 | 303 |
| runs, mean 4096 | 314 | 146 | 311 | 144 | 146 | 221 | 146 | 303 |
| 1 in 100 deleted | 706 | 664 | 1005 | 920 | 919 | 658 | 664 | 304 |
| 1 in 1000 deleted | 575 | 324 | 903 | 324 | 321 | 513 | 322 | 304 |
| 1 in 10000 deleted | 488 | 215 | 335 | 214 | 212 | 256 | 215 | 304 |
| 1 in 100 kept | 642 | 628 | 686 | 619 | 616 | 627 | 628 | 304 |
| 1 in 1000 kept | 290 | 133 | 255 | 133 | 133 | 288 | 135 | 304 |
| lines, 1 in 10 kept | 410 | 182 | 386 | 187 | 185 | 401 | 182 | 303 |
| UTF-8, French | 701 | 663 | 1005 | 919 | 921 | 660 | 665 | 306 |
| UTF-8, Greek | 671 | 652 | 976 | 888 | 888 | 654 | 652 | 305 |
| UTF-8, Chinese | 661 | 646 | 962 | 873 | 875 | 639 | 645 | 304 |
| errors, 3 in all | 299 | 168 | 162 | 167 | 169 | 169 | 166 | 303 |
| lines, 1 in 100 kept | 86 | 55 | 94 | 56 | 55 | 85 | 55 | 305 |
| strings, 1 in 40 deleted | 700 | 663 | 1005 | 919 | 920 | 669 | 664 | 303 |
| strings, 1 in 400 deleted | 642 | 444 | 1001 | 447 | 446 | 602 | 446 | 303 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default | -107 | -8 (random, half 1s) | -294 (runs, mean 512) |
| few | +167 | +358 (strings, 1 in 400 deleted) | -153 (1 in 10000 deleted) |
| many | -0 | +220 (strings, 1 in 40 deleted) | -294 (runs, mean 512) |
| default words | -1 | +220 (strings, 1 in 40 deleted) | -293 (runs, mean 512) |
| shift window | -44 | -2 (1 in 1000 kept) | -232 (1 in 10000 deleted) |
| full | -107 | -13 (random, half 1s) | -294 (runs, mean 512) |

The machine was steady: the reference took 301 to 306 in every row.

## AVX-512, 1 bit streams: cycles per 512 positions

| Mask | current | default | few | many | default words | shift window | full | reference |
|---|---|---|---|---|---|---|---|---|
| lines, 1 in 10 kept | 85 | 84 | 101 | 75 | 101 | 84 | 74 | 303 |
| UTF-8, French | 108 | 109 | 103 | 105 | 102 | 109 | 112 | 303 |
| UTF-8, Greek | 109 | 109 | 102 | 105 | 102 | 109 | 112 | 304 |
| UTF-8, Chinese | 108 | 108 | 102 | 105 | 101 | 108 | 112 | 303 |
| errors, 3 in all | 90 | 23 | 22 | 20 | 22 | 22 | 20 | 306 |
| lines, 1 in 100 kept | 28 | 28 | 28 | 31 | 28 | 28 | 31 | 304 |
| strings, 1 in 40 deleted | 108 | 109 | 103 | 105 | 102 | 109 | 112 | 304 |
| strings, 1 in 400 deleted | 107 | 107 | 103 | 156 | 102 | 106 | 161 | 303 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default | -8 | +1 (strings, 1 in 40 deleted) | -67 (errors, 3 in all) |
| few | -10 | +16 (lines, 1 in 10 kept) | -68 (errors, 3 in all) |
| many | -5 | +48 (strings, 1 in 400 deleted) | -69 (errors, 3 in all) |
| default words | -10 | +16 (lines, 1 in 10 kept) | -68 (errors, 3 in all) |
| shift window | -8 | +1 (UTF-8, French) | -68 (errors, 3 in all) |
| full | -1 | +54 (strings, 1 in 400 deleted) | -70 (errors, 3 in all) |

## AVX-512, 4 bit streams: cycles per 512 positions

| Mask | current | default | few | many | default words | shift window | full | reference |
|---|---|---|---|---|---|---|---|---|
| lines, 1 in 10 kept | 143 | 145 | 138 | 94 | 138 | 145 | 93 | 303 |
| UTF-8, French | 199 | 199 | 227 | 214 | 228 | 199 | 200 | 305 |
| UTF-8, Greek | 196 | 198 | 226 | 215 | 225 | 197 | 200 | 305 |
| UTF-8, Chinese | 196 | 198 | 226 | 214 | 226 | 196 | 199 | 303 |
| errors, 3 in all | 149 | 54 | 54 | 52 | 53 | 54 | 52 | 304 |
| lines, 1 in 100 kept | 44 | 44 | 44 | 41 | 43 | 44 | 41 | 303 |
| strings, 1 in 40 deleted | 210 | 214 | 240 | 228 | 239 | 213 | 214 | 305 |
| strings, 1 in 400 deleted | 195 | 196 | 233 | 205 | 233 | 196 | 208 | 306 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default | -11 | +4 (strings, 1 in 40 deleted) | -95 (errors, 3 in all) |
| few | +7 | +38 (strings, 1 in 400 deleted) | -96 (errors, 3 in all) |
| many | -9 | +19 (UTF-8, Greek) | -97 (errors, 3 in all) |
| default words | +7 | +38 (strings, 1 in 400 deleted) | -96 (errors, 3 in all) |
| shift window | -11 | +3 (strings, 1 in 40 deleted) | -95 (errors, 3 in all) |
| full | -16 | +13 (strings, 1 in 400 deleted) | -97 (errors, 3 in all) |

## AVX-512, 8 bit streams: cycles per 512 positions

| Mask | current | default | few | many | default words | shift window | full | reference |
|---|---|---|---|---|---|---|---|---|
| lines, 1 in 10 kept | 204 | 116 | 213 | 117 | 117 | 206 | 115 | 304 |
| UTF-8, French | 302 | 302 | 412 | 374 | 372 | 301 | 302 | 303 |
| UTF-8, Greek | 298 | 298 | 409 | 372 | 373 | 299 | 298 | 303 |
| UTF-8, Chinese | 295 | 297 | 410 | 373 | 374 | 296 | 298 | 304 |
| errors, 3 in all | 222 | 83 | 84 | 84 | 84 | 86 | 84 | 304 |
| lines, 1 in 100 kept | 55 | 46 | 58 | 46 | 47 | 56 | 47 | 303 |
| strings, 1 in 40 deleted | 321 | 319 | 430 | 389 | 390 | 320 | 318 | 304 |
| strings, 1 in 400 deleted | 295 | 263 | 419 | 267 | 266 | 294 | 262 | 303 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default | -33 | +1 (UTF-8, Chinese) | -139 (errors, 3 in all) |
| few | +55 | +124 (strings, 1 in 400 deleted) | -138 (errors, 3 in all) |
| many | +4 | +78 (UTF-8, Chinese) | -138 (errors, 3 in all) |
| default words | +4 | +78 (UTF-8, Chinese) | -138 (errors, 3 in all) |
| shift window | -17 | +2 (lines, 1 in 10 kept) | -136 (errors, 3 in all) |
| full | -34 | +2 (UTF-8, Chinese) | -138 (errors, 3 in all) |

## AVX-512, 12 bit streams: cycles per 512 positions

| Mask | current | default | few | many | default words | shift window | full | reference |
|---|---|---|---|---|---|---|---|---|
| lines, 1 in 10 kept | 266 | 133 | 252 | 133 | 132 | 264 | 133 | 304 |
| UTF-8, French | 409 | 409 | 558 | 516 | 516 | 409 | 408 | 304 |
| UTF-8, Greek | 402 | 405 | 554 | 514 | 516 | 402 | 405 | 303 |
| UTF-8, Chinese | 402 | 402 | 551 | 514 | 513 | 403 | 401 | 302 |
| errors, 3 in all | 286 | 111 | 111 | 111 | 110 | 113 | 111 | 304 |
| lines, 1 in 100 kept | 62 | 47 | 66 | 47 | 48 | 63 | 47 | 304 |
| strings, 1 in 40 deleted | 430 | 430 | 579 | 537 | 540 | 430 | 431 | 303 |
| strings, 1 in 400 deleted | 389 | 328 | 571 | 324 | 324 | 392 | 330 | 305 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default | -48 | +3 (UTF-8, Greek) | -175 (errors, 3 in all) |
| few | +75 | +181 (strings, 1 in 400 deleted) | -174 (errors, 3 in all) |
| many | +6 | +112 (UTF-8, Greek) | -174 (errors, 3 in all) |
| default words | +6 | +114 (UTF-8, Greek) | -175 (errors, 3 in all) |
| shift window | -21 | +2 (strings, 1 in 400 deleted) | -173 (errors, 3 in all) |
| full | -48 | +3 (UTF-8, Greek) | -175 (errors, 3 in all) |

## AVX-512, 21 bit streams: cycles per 512 positions

| Mask | current | default | few | many | default words | shift window | full | reference |
|---|---|---|---|---|---|---|---|---|
| lines, 1 in 10 kept | 413 | 183 | 387 | 185 | 185 | 400 | 183 | 304 |
| UTF-8, French | 693 | 664 | 1004 | 918 | 920 | 661 | 665 | 304 |
| UTF-8, Greek | 668 | 653 | 975 | 890 | 889 | 646 | 649 | 304 |
| UTF-8, Chinese | 658 | 644 | 959 | 876 | 876 | 648 | 646 | 305 |
| errors, 3 in all | 453 | 190 | 180 | 191 | 190 | 189 | 189 | 306 |
| lines, 1 in 100 kept | 86 | 55 | 94 | 55 | 54 | 85 | 55 | 304 |
| strings, 1 in 40 deleted | 702 | 665 | 1007 | 918 | 921 | 658 | 665 | 303 |
| strings, 1 in 400 deleted | 643 | 449 | 1000 | 451 | 450 | 606 | 447 | 303 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default | -102 | -14 (UTF-8, Chinese) | -263 (errors, 3 in all) |
| few | +161 | +356 (strings, 1 in 400 deleted) | -273 (errors, 3 in all) |
| many | +21 | +225 (UTF-8, French) | -262 (errors, 3 in all) |
| default words | +21 | +227 (UTF-8, French) | -264 (errors, 3 in all) |
| shift window | -53 | -1 (lines, 1 in 100 kept) | -264 (errors, 3 in all) |
| full | -102 | -12 (UTF-8, Chinese) | -264 (errors, 3 in all) |

The machine was steady: the reference took 302 to 306 in every row.

## AVX-512, i8: cycles per 512 positions

| Mask | current | current (again) | default | by packs | copy blocks | table | by runs | reference |
|---|---|---|---|---|---|---|---|---|
| lines, 1 in 10 kept | 116 | 116 | 118 | 371 | 118 | 175 | 90 | 303 |
| UTF-8, French | 404 | 404 | 403 | 368 | 402 | 251 | 1354 | 302 |
| UTF-8, Greek | 400 | 402 | 400 | 373 | 399 | 252 | 9576 | 305 |
| UTF-8, Chinese | 401 | 401 | 400 | 373 | 400 | 251 | 6675 | 303 |
| errors, 3 in all | 261 | 260 | 78 | 222 | 78 | 78 | 106 | 304 |
| lines, 1 in 100 kept | 37 | 36 | 34 | 375 | 34 | 45 | 50 | 303 |
| strings, 1 in 40 deleted | 429 | 427 | 426 | 381 | 424 | 267 | 1048 | 303 |
| strings, 1 in 400 deleted | 310 | 309 | 262 | 259 | 260 | 217 | 188 | 303 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| current (again) | -0 | +2 (UTF-8, Greek) | -2 (strings, 1 in 40 deleted) |
| default | -30 | +1 (lines, 1 in 10 kept) | -183 (errors, 3 in all) |
| by packs | +45 | +338 (lines, 1 in 100 kept) | -51 (strings, 1 in 400 deleted) |
| copy blocks | -30 | +2 (lines, 1 in 10 kept) | -184 (errors, 3 in all) |
| table | -103 | +58 (lines, 1 in 10 kept) | -183 (errors, 3 in all) |
| by runs | +2091 | +9176 (UTF-8, Greek) | -156 (errors, 3 in all) |

## AVX-512, i16: cycles per 512 positions

| Mask | current | current (again) | default | by packs | copy blocks | table | reference |
|---|---|---|---|---|---|---|---|
| lines, 1 in 10 kept | 118 | 119 | 121 | 584 | 123 | 179 | 303 |
| UTF-8, French | 614 | 613 | 617 | 594 | 615 | 270 | 303 |
| UTF-8, Greek | 612 | 614 | 614 | 594 | 615 | 267 | 302 |
| UTF-8, Chinese | 613 | 612 | 612 | 593 | 613 | 265 | 303 |
| errors, 3 in all | 615 | 616 | 119 | 594 | 119 | 120 | 303 |
| lines, 1 in 100 kept | 26 | 26 | 27 | 582 | 27 | 40 | 304 |
| strings, 1 in 40 deleted | 615 | 614 | 615 | 595 | 615 | 269 | 303 |
| strings, 1 in 400 deleted | 613 | 613 | 475 | 594 | 474 | 231 | 303 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| current (again) | +0 | +2 (UTF-8, Greek) | -1 (UTF-8, Chinese) |
| default | -78 | +3 (UTF-8, French) | -495 (errors, 3 in all) |
| by packs | +113 | +556 (lines, 1 in 100 kept) | -21 (errors, 3 in all) |
| copy blocks | -78 | +5 (lines, 1 in 10 kept) | -495 (errors, 3 in all) |
| table | -273 | +60 (lines, 1 in 10 kept) | -495 (errors, 3 in all) |

The machine was steady: the reference took 302 to 305 in every row.
