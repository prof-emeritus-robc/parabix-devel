# FilterByMask modes on x86_64, 2 CPUs (Intel Sapphire Rapids virtual machine)

Written by `QA/filter_by_mask_perf.py --size 4000000 --repeat 5` on 2026-12-25, with LLVM 18.
Median cycles of the filter kernels per 512 positions of the mask, one thread.  The two
columns "current" are the same mode: their difference is noise, up to about 10% here and
more in a few rows, so small differences between modes mean nothing.  "AVX2" and "AVX2
without BMI2" are the same CPU with features turned off.

## AVX-512, 1 bit streams

| Mask | current | current (again) | shift stride | shift block | runs 1 | runs 2 | runs 3 | copy 4 | copy 8 | copy 16 | all | state output | state parallel |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| random, half 1s | 54 | 52 | 55 | 55 | 54 | 61 | 52 | 59 | 56 | 56 | 64 | 57 | 64 |
| 1 in 3 kept | 50 | 49 | 51 | 53 | 53 | 51 | 58 | 55 | 59 | 55 | 61 | 50 | 55 |
| runs, mean 8 | 57 | 61 | 55 | 57 | 60 | 55 | 56 | 62 | 58 | 58 | 60 | 54 | 61 |
| runs, mean 32 | 54 | 54 | 56 | 57 | 54 | 60 | 63 | 58 | 60 | 62 | 66 | 56 | 67 |
| runs, mean 128 | 55 | 58 | 56 | 59 | 55 | 53 | 53 | 59 | 64 | 93 | 67 | 55 | 61 |
| runs, mean 512 | 54 | 54 | 55 | 54 | 47 | 49 | 47 | 49 | 52 | 49 | 54 | 54 | 61 |
| runs, mean 4096 | 38 | 38 | 34 | 32 | 35 | 35 | 35 | 29 | 30 | 29 | 26 | 38 | 46 |
| 1 in 100 deleted | 54 | 55 | 54 | 57 | 58 | 61 | 67 | 58 | 56 | 58 | 66 | 51 | 57 |
| 1 in 1000 deleted | 51 | 46 | 51 | 46 | 51 | 49 | 49 | 56 | 52 | 50 | 55 | 51 | 57 |
| 1 in 10000 deleted | 42 | 41 | 24 | 23 | 41 | 45 | 40 | 44 | 36 | 37 | 24 | 42 | 48 |
| 1 in 100 kept | 52 | 48 | 53 | 56 | 53 | 55 | 54 | 52 | 53 | 62 | 58 | 52 | 53 |
| 1 in 1000 kept | 43 | 51 | 44 | 47 | 36 | 36 | 36 | 29 | 28 | 28 | 30 | 44 | 49 |
| lines, 1 in 10 kept | 51 | 51 | 52 | 56 | 40 | 41 | 41 | 41 | 39 | 40 | 43 | 50 | 55 |

## AVX-512, 8 bit streams

| Mask | current | current (again) | shift stride | shift block | runs 1 | runs 2 | runs 3 | copy 4 | copy 8 | copy 16 | all | state output | state parallel |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| random, half 1s | 165 | 162 | 170 | 180 | 180 | 175 | 174 | 165 | 172 | 169 | 173 | 182 | 194 |
| 1 in 3 kept | 165 | 160 | 166 | 164 | 163 | 162 | 169 | 161 | 171 | 169 | 172 | 164 | 178 |
| runs, mean 8 | 169 | 164 | 158 | 178 | 168 | 171 | 168 | 173 | 168 | 175 | 172 | 164 | 185 |
| runs, mean 32 | 166 | 166 | 172 | 174 | 169 | 176 | 158 | 174 | 172 | 174 | 178 | 166 | 190 |
| runs, mean 128 | 160 | 172 | 164 | 181 | 146 | 142 | 143 | 171 | 160 | 164 | 140 | 164 | 194 |
| runs, mean 512 | 165 | 173 | 165 | 152 | 142 | 134 | 138 | 116 | 79 | 79 | 81 | 167 | 187 |
| runs, mean 4096 | 114 | 107 | 92 | 83 | 96 | 100 | 99 | 59 | 60 | 59 | 57 | 116 | 126 |
| 1 in 100 deleted | 170 | 159 | 169 | 171 | 172 | 171 | 171 | 177 | 170 | 176 | 173 | 168 | 187 |
| 1 in 1000 deleted | 146 | 136 | 145 | 120 | 151 | 142 | 138 | 153 | 103 | 98 | 100 | 148 | 175 |
| 1 in 10000 deleted | 125 | 126 | 70 | 64 | 114 | 124 | 125 | 94 | 77 | 76 | 62 | 129 | 144 |
| 1 in 100 kept | 147 | 159 | 159 | 160 | 152 | 140 | 141 | 167 | 166 | 162 | 155 | 151 | 168 |
| 1 in 1000 kept | 139 | 135 | 140 | 137 | 122 | 115 | 107 | 53 | 50 | 53 | 52 | 148 | 150 |
| lines, 1 in 10 kept | 148 | 151 | 148 | 163 | 123 | 121 | 116 | 78 | 61 | 63 | 67 | 150 | 170 |

## AVX-512, 21 bit streams

| Mask | current | current (again) | shift stride | shift block | runs 1 | runs 2 | runs 3 | copy 4 | copy 8 | copy 16 | all | state output | state parallel |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| random, half 1s | 360 | 363 | 392 | 381 | 377 | 368 | 418 | 364 | 373 | 379 | 355 | 357 | 405 |
| 1 in 3 kept | 352 | 362 | 405 | 364 | 369 | 365 | 405 | 369 | 344 | 374 | 374 | 354 | 398 |
| runs, mean 8 | 361 | 360 | 398 | 396 | 386 | 381 | 395 | 347 | 382 | 355 | 369 | 365 | 423 |
| runs, mean 32 | 373 | 347 | 411 | 401 | 379 | 354 | 391 | 370 | 379 | 374 | 371 | 368 | 418 |
| runs, mean 128 | 366 | 365 | 394 | 388 | 340 | 317 | 353 | 358 | 353 | 289 | 302 | 366 | 429 |
| runs, mean 512 | 347 | 332 | 399 | 335 | 294 | 298 | 345 | 213 | 138 | 143 | 146 | 349 | 372 |
| runs, mean 4096 | 213 | 216 | 194 | 180 | 210 | 200 | 225 | 90 | 89 | 85 | 85 | 224 | 276 |
| 1 in 100 deleted | 356 | 386 | 404 | 401 | 390 | 377 | 407 | 386 | 384 | 385 | 368 | 370 | 397 |
| 1 in 1000 deleted | 315 | 330 | 325 | 264 | 335 | 294 | 339 | 302 | 193 | 169 | 187 | 325 | 384 |
| 1 in 10000 deleted | 273 | 271 | 192 | 157 | 285 | 276 | 331 | 166 | 134 | 134 | 133 | 273 | 340 |
| 1 in 100 kept | 343 | 357 | 373 | 362 | 331 | 317 | 361 | 352 | 356 | 362 | 329 | 348 | 391 |
| 1 in 1000 kept | 319 | 303 | 331 | 304 | 238 | 243 | 271 | 87 | 74 | 75 | 76 | 309 | 338 |
| lines, 1 in 10 kept | 351 | 328 | 375 | 370 | 281 | 283 | 327 | 143 | 103 | 103 | 105 | 326 | 392 |

## AVX-512, bytes

| Mask | current | current (again) | by packs | by runs |
|---|---|---|---|---|
| random, half 1s | 45 | 44 | 61 | 3605 |
| 1 in 3 kept | 37 | 34 | 39 | 2085 |
| runs, mean 8 | 44 | 38 | 45 | 1213 |
| runs, mean 32 | 52 | 47 | 46 | 439 |
| runs, mean 128 | 46 | 48 | 41 | 136 |
| runs, mean 512 | 42 | 51 | 42 | 64 |
| runs, mean 4096 | 34 | 35 | 38 | 52 |
| 1 in 100 deleted | 55 | 53 | 53 | 263 |
| 1 in 1000 deleted | 55 | 54 | 53 | 72 |
| 1 in 10000 deleted | 52 | 53 | 51 | 65 |
| 1 in 100 kept | 41 | 40 | 31 | 167 |
| 1 in 1000 kept | 29 | 29 | 36 | 38 |
| lines, 1 in 10 kept | 40 | 37 | 32 | 54 |

## AVX2, 1 bit streams

| Mask | current | current (again) | shift stride | shift block | runs 1 | runs 2 | runs 3 | copy 4 | copy 8 | copy 16 | all | state output | state parallel |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| random, half 1s | 95 | 98 | 98 | 98 | 111 | 111 | 113 | 128 | 116 | 114 | 131 | 102 | 107 |
| 1 in 3 kept | 97 | 98 | 103 | 98 | 102 | 108 | 112 | 114 | 116 | 114 | 132 | 95 | 96 |
| runs, mean 8 | 101 | 103 | 100 | 97 | 102 | 119 | 114 | 117 | 118 | 122 | 128 | 100 | 108 |
| runs, mean 32 | 99 | 99 | 100 | 98 | 111 | 155 | 162 | 120 | 115 | 179 | 175 | 104 | 104 |
| runs, mean 128 | 99 | 104 | 106 | 102 | 133 | 131 | 136 | 118 | 139 | 136 | 137 | 101 | 107 |
| runs, mean 512 | 98 | 95 | 95 | 92 | 117 | 106 | 111 | 88 | 81 | 82 | 80 | 98 | 94 |
| runs, mean 4096 | 60 | 60 | 40 | 39 | 62 | 62 | 63 | 54 | 53 | 55 | 35 | 59 | 66 |
| 1 in 100 deleted | 102 | 102 | 103 | 99 | 109 | 153 | 167 | 119 | 130 | 202 | 176 | 101 | 105 |
| 1 in 1000 deleted | 95 | 99 | 77 | 69 | 97 | 104 | 111 | 113 | 97 | 96 | 85 | 94 | 100 |
| 1 in 10000 deleted | 89 | 88 | 32 | 30 | 86 | 86 | 90 | 86 | 81 | 81 | 33 | 85 | 81 |
| 1 in 100 kept | 92 | 97 | 95 | 94 | 139 | 146 | 145 | 112 | 120 | 161 | 157 | 90 | 93 |
| 1 in 1000 kept | 66 | 70 | 67 | 69 | 80 | 80 | 80 | 45 | 45 | 47 | 47 | 65 | 71 |
| lines, 1 in 10 kept | 81 | 79 | 81 | 79 | 98 | 101 | 99 | 64 | 64 | 63 | 64 | 81 | 89 |

## AVX2, 8 bit streams

| Mask | current | current (again) | shift stride | shift block | runs 1 | runs 2 | runs 3 | copy 4 | copy 8 | copy 16 | all | state output | state parallel |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| random, half 1s | 321 | 311 | 322 | 313 | 337 | 333 | 300 | 338 | 335 | 344 | 350 | 313 | 335 |
| 1 in 3 kept | 324 | 312 | 316 | 300 | 332 | 331 | 333 | 323 | 314 | 311 | 319 | 315 | 319 |
| runs, mean 8 | 319 | 313 | 315 | 302 | 334 | 304 | 336 | 310 | 319 | 322 | 348 | 319 | 335 |
| runs, mean 32 | 314 | 320 | 327 | 317 | 335 | 353 | 350 | 347 | 340 | 399 | 367 | 322 | 332 |
| runs, mean 128 | 310 | 320 | 318 | 307 | 290 | 294 | 291 | 311 | 221 | 218 | 219 | 322 | 335 |
| runs, mean 512 | 283 | 283 | 274 | 244 | 256 | 249 | 266 | 158 | 130 | 141 | 129 | 283 | 297 |
| runs, mean 4096 | 160 | 162 | 103 | 93 | 155 | 151 | 160 | 98 | 97 | 90 | 65 | 164 | 177 |
| 1 in 100 deleted | 334 | 340 | 327 | 310 | 344 | 360 | 355 | 341 | 341 | 383 | 360 | 323 | 343 |
| 1 in 1000 deleted | 260 | 265 | 204 | 166 | 264 | 262 | 263 | 251 | 184 | 169 | 160 | 257 | 264 |
| 1 in 10000 deleted | 231 | 227 | 100 | 91 | 233 | 235 | 238 | 178 | 162 | 170 | 86 | 221 | 247 |
| 1 in 100 kept | 306 | 304 | 302 | 294 | 323 | 301 | 297 | 305 | 305 | 318 | 292 | 316 | 317 |
| 1 in 1000 kept | 228 | 220 | 221 | 224 | 187 | 189 | 191 | 69 | 68 | 67 | 70 | 222 | 220 |
| lines, 1 in 10 kept | 260 | 259 | 260 | 256 | 222 | 216 | 224 | 93 | 90 | 90 | 91 | 255 | 274 |

## AVX2, 21 bit streams

| Mask | current | current (again) | shift stride | shift block | runs 1 | runs 2 | runs 3 | copy 4 | copy 8 | copy 16 | all | state output | state parallel |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| random, half 1s | 698 | 734 | 771 | 700 | 728 | 734 | 748 | 727 | 689 | 740 | 738 | 723 | 751 |
| 1 in 3 kept | 674 | 700 | 697 | 689 | 734 | 747 | 723 | 714 | 720 | 704 | 739 | 697 | 752 |
| runs, mean 8 | 707 | 710 | 667 | 700 | 764 | 746 | 752 | 731 | 732 | 669 | 723 | 720 | 776 |
| runs, mean 32 | 726 | 693 | 715 | 689 | 715 | 675 | 650 | 740 | 746 | 731 | 671 | 725 | 759 |
| runs, mean 128 | 736 | 738 | 664 | 674 | 605 | 587 | 577 | 643 | 343 | 330 | 344 | 713 | 751 |
| runs, mean 512 | 618 | 612 | 603 | 514 | 498 | 497 | 519 | 236 | 188 | 184 | 186 | 612 | 657 |
| runs, mean 4096 | 351 | 396 | 227 | 193 | 301 | 301 | 320 | 137 | 134 | 137 | 110 | 347 | 352 |
| 1 in 100 deleted | 716 | 739 | 741 | 695 | 733 | 692 | 678 | 720 | 690 | 642 | 674 | 699 | 716 |
| 1 in 1000 deleted | 634 | 527 | 455 | 309 | 593 | 621 | 613 | 463 | 283 | 274 | 266 | 577 | 607 |
| 1 in 10000 deleted | 498 | 581 | 219 | 194 | 580 | 477 | 579 | 275 | 231 | 235 | 173 | 515 | 546 |
| 1 in 100 kept | 691 | 687 | 719 | 635 | 634 | 577 | 571 | 707 | 592 | 466 | 496 | 692 | 722 |
| 1 in 1000 kept | 438 | 448 | 459 | 427 | 349 | 340 | 374 | 87 | 84 | 80 | 83 | 458 | 484 |
| lines, 1 in 10 kept | 588 | 571 | 574 | 535 | 470 | 510 | 427 | 141 | 110 | 129 | 124 | 544 | 588 |

## AVX2, bytes

| Mask | current | current (again) | by packs | by runs |
|---|---|---|---|---|
| random, half 1s | 1003 | 990 | 979 | 3550 |
| 1 in 3 kept | 978 | 997 | 985 | 2135 |
| runs, mean 8 | 878 | 963 | 995 | 1121 |
| runs, mean 32 | 685 | 689 | 818 | 421 |
| runs, mean 128 | 319 | 316 | 593 | 138 |
| runs, mean 512 | 157 | 163 | 468 | 71 |
| runs, mean 4096 | 100 | 106 | 445 | 55 |
| 1 in 100 deleted | 438 | 469 | 442 | 265 |
| 1 in 1000 deleted | 205 | 199 | 191 | 84 |
| 1 in 10000 deleted | 200 | 181 | 170 | 69 |
| 1 in 100 kept | 298 | 309 | 860 | 179 |
| 1 in 1000 kept | 63 | 61 | 770 | 45 |
| lines, 1 in 10 kept | 116 | 123 | 747 | 60 |

## AVX2 without BMI2, 1 bit streams

| Mask | current | current (again) | shift stride | shift block | runs 1 | runs 2 | runs 3 | copy 4 | copy 8 | copy 16 | all | state output | state parallel |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| random, half 1s | 139 | 143 | 141 | 149 | 159 | 160 | 159 | 163 | 164 | 158 | 180 | 139 | 144 |
| 1 in 3 kept | 137 | 138 | 140 | 137 | 152 | 162 | 157 | 158 | 161 | 159 | 173 | 141 | 142 |
| runs, mean 8 | 149 | 140 | 138 | 141 | 155 | 158 | 156 | 165 | 163 | 162 | 180 | 141 | 151 |
| runs, mean 32 | 142 | 141 | 147 | 147 | 167 | 170 | 177 | 167 | 162 | 198 | 191 | 141 | 148 |
| runs, mean 128 | 143 | 143 | 155 | 146 | 146 | 137 | 140 | 156 | 146 | 141 | 136 | 140 | 147 |
| runs, mean 512 | 116 | 127 | 126 | 114 | 114 | 113 | 111 | 93 | 88 | 83 | 84 | 124 | 133 |
| runs, mean 4096 | 67 | 69 | 46 | 48 | 66 | 66 | 64 | 51 | 53 | 54 | 36 | 67 | 76 |
| 1 in 100 deleted | 138 | 141 | 147 | 131 | 152 | 183 | 169 | 159 | 158 | 211 | 195 | 137 | 145 |
| 1 in 1000 deleted | 106 | 106 | 93 | 74 | 108 | 106 | 105 | 135 | 97 | 99 | 86 | 107 | 117 |
| 1 in 10000 deleted | 84 | 88 | 34 | 34 | 87 | 92 | 85 | 90 | 78 | 87 | 34 | 87 | 92 |
| 1 in 100 kept | 139 | 141 | 140 | 136 | 162 | 137 | 149 | 153 | 152 | 158 | 159 | 132 | 139 |
| 1 in 1000 kept | 88 | 92 | 94 | 96 | 79 | 76 | 73 | 45 | 47 | 48 | 45 | 91 | 100 |
| lines, 1 in 10 kept | 113 | 120 | 115 | 130 | 94 | 98 | 96 | 66 | 72 | 65 | 63 | 115 | 118 |

## AVX2 without BMI2, 8 bit streams

| Mask | current | current (again) | shift stride | shift block | runs 1 | runs 2 | runs 3 | copy 4 | copy 8 | copy 16 | all | state output | state parallel |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| random, half 1s | 408 | 394 | 413 | 438 | 420 | 421 | 428 | 409 | 425 | 425 | 453 | 411 | 428 |
| 1 in 3 kept | 397 | 409 | 380 | 431 | 419 | 423 | 424 | 423 | 428 | 435 | 429 | 393 | 396 |
| runs, mean 8 | 389 | 391 | 383 | 455 | 417 | 430 | 428 | 389 | 429 | 440 | 436 | 413 | 425 |
| runs, mean 32 | 380 | 387 | 410 | 446 | 412 | 358 | 349 | 414 | 430 | 465 | 390 | 425 | 423 |
| runs, mean 128 | 403 | 413 | 398 | 437 | 307 | 300 | 260 | 373 | 226 | 216 | 224 | 404 | 428 |
| runs, mean 512 | 342 | 333 | 327 | 328 | 262 | 260 | 264 | 147 | 132 | 129 | 132 | 336 | 363 |
| runs, mean 4096 | 162 | 169 | 115 | 116 | 160 | 157 | 154 | 86 | 91 | 89 | 61 | 165 | 182 |
| 1 in 100 deleted | 403 | 404 | 419 | 411 | 423 | 385 | 366 | 425 | 413 | 412 | 404 | 409 | 441 |
| 1 in 1000 deleted | 280 | 279 | 231 | 183 | 280 | 256 | 259 | 272 | 188 | 179 | 159 | 271 | 290 |
| 1 in 10000 deleted | 222 | 229 | 100 | 93 | 233 | 223 | 225 | 178 | 160 | 157 | 90 | 209 | 249 |
| 1 in 100 kept | 402 | 404 | 410 | 443 | 349 | 311 | 308 | 420 | 361 | 312 | 298 | 411 | 411 |
| 1 in 1000 kept | 266 | 260 | 268 | 274 | 183 | 186 | 179 | 68 | 63 | 62 | 69 | 270 | 263 |
| lines, 1 in 10 kept | 328 | 338 | 324 | 368 | 215 | 208 | 218 | 106 | 86 | 85 | 91 | 339 | 323 |

## AVX2 without BMI2, 21 bit streams

| Mask | current | current (again) | shift stride | shift block | runs 1 | runs 2 | runs 3 | copy 4 | copy 8 | copy 16 | all | state output | state parallel |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| random, half 1s | 848 | 850 | 876 | 947 | 903 | 955 | 937 | 856 | 870 | 859 | 887 | 840 | 886 |
| 1 in 3 kept | 834 | 862 | 860 | 950 | 905 | 892 | 895 | 777 | 854 | 788 | 892 | 882 | 877 |
| runs, mean 8 | 861 | 881 | 877 | 956 | 857 | 880 | 902 | 883 | 885 | 857 | 833 | 859 | 903 |
| runs, mean 32 | 811 | 874 | 876 | 888 | 837 | 706 | 742 | 882 | 873 | 795 | 726 | 802 | 907 |
| runs, mean 128 | 833 | 840 | 844 | 862 | 642 | 565 | 667 | 740 | 351 | 319 | 341 | 837 | 898 |
| runs, mean 512 | 685 | 704 | 680 | 672 | 506 | 536 | 612 | 244 | 187 | 187 | 189 | 662 | 693 |
| runs, mean 4096 | 374 | 373 | 234 | 232 | 321 | 379 | 375 | 139 | 135 | 133 | 111 | 413 | 402 |
| 1 in 100 deleted | 853 | 842 | 855 | 911 | 910 | 732 | 734 | 855 | 842 | 705 | 732 | 891 | 892 |
| 1 in 1000 deleted | 569 | 583 | 466 | 387 | 566 | 509 | 589 | 488 | 274 | 277 | 271 | 572 | 626 |
| 1 in 10000 deleted | 478 | 486 | 218 | 197 | 595 | 475 | 554 | 270 | 230 | 216 | 170 | 573 | 564 |
| 1 in 100 kept | 838 | 846 | 848 | 841 | 705 | 653 | 683 | 841 | 692 | 501 | 549 | 842 | 884 |
| 1 in 1000 kept | 540 | 531 | 550 | 618 | 327 | 364 | 416 | 86 | 80 | 80 | 85 | 544 | 559 |
| lines, 1 in 10 kept | 679 | 689 | 676 | 754 | 454 | 423 | 474 | 146 | 128 | 125 | 127 | 691 | 730 |

## AVX2 without BMI2, bytes

| Mask | current | current (again) | by packs | by runs |
|---|---|---|---|---|
| random, half 1s | 709 | 686 | 732 | 3557 |
| 1 in 3 kept | 709 | 693 | 725 | 2226 |
| runs, mean 8 | 711 | 710 | 746 | 1235 |
| runs, mean 32 | 570 | 575 | 738 | 451 |
| runs, mean 128 | 436 | 416 | 711 | 139 |
| runs, mean 512 | 376 | 374 | 710 | 69 |
| runs, mean 4096 | 370 | 359 | 744 | 55 |
| 1 in 100 deleted | 723 | 724 | 750 | 256 |
| 1 in 1000 deleted | 715 | 706 | 726 | 78 |
| 1 in 10000 deleted | 703 | 718 | 735 | 72 |
| 1 in 100 kept | 222 | 206 | 737 | 180 |
| 1 in 1000 kept | 40 | 41 | 754 | 42 |
| lines, 1 in 10 kept | 110 | 110 | 708 | 60 |

# Candidates for the default

Written later on the same day with `--size 4000000 --repeat 11` and only the modes shown.  The
two columns "current" differ by about 5% at most in nearly every row.

## AVX-512, 1 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift stride | copy 8 | stride+copy | stride+copy+runs |
|---|---|---|---|---|---|---|
| random, half 1s | 52 | 52 | 53 | 56 | 57 | 59 |
| 1 in 3 kept | 50 | 51 | 52 | 55 | 58 | 58 |
| runs, mean 8 | 53 | 53 | 56 | 57 | 58 | 61 |
| runs, mean 32 | 54 | 54 | 55 | 58 | 58 | 62 |
| runs, mean 128 | 54 | 54 | 56 | 64 | 65 | 69 |
| runs, mean 512 | 57 | 54 | 55 | 50 | 50 | 55 |
| runs, mean 4096 | 37 | 37 | 32 | 29 | 27 | 26 |
| 1 in 100 deleted | 50 | 52 | 53 | 56 | 58 | 60 |
| 1 in 1000 deleted | 53 | 52 | 50 | 52 | 52 | 51 |
| 1 in 10000 deleted | 41 | 40 | 24 | 35 | 24 | 24 |
| 1 in 100 kept | 49 | 49 | 53 | 53 | 54 | 58 |
| 1 in 1000 kept | 43 | 43 | 49 | 28 | 31 | 29 |
| lines, 1 in 10 kept | 51 | 50 | 50 | 39 | 40 | 40 |

## AVX-512, 8 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift stride | copy 8 | stride+copy | stride+copy+runs |
|---|---|---|---|---|---|---|
| random, half 1s | 165 | 167 | 166 | 172 | 171 | 176 |
| 1 in 3 kept | 153 | 156 | 158 | 169 | 166 | 171 |
| runs, mean 8 | 164 | 165 | 164 | 169 | 173 | 176 |
| runs, mean 32 | 168 | 167 | 169 | 167 | 173 | 173 |
| runs, mean 128 | 161 | 154 | 168 | 161 | 162 | 145 |
| runs, mean 512 | 167 | 162 | 160 | 82 | 81 | 82 |
| runs, mean 4096 | 111 | 107 | 91 | 61 | 55 | 54 |
| 1 in 100 deleted | 171 | 172 | 166 | 174 | 176 | 169 |
| 1 in 1000 deleted | 150 | 147 | 140 | 103 | 104 | 102 |
| 1 in 10000 deleted | 123 | 127 | 69 | 79 | 60 | 59 |
| 1 in 100 kept | 153 | 153 | 155 | 159 | 165 | 156 |
| 1 in 1000 kept | 139 | 136 | 145 | 51 | 53 | 52 |
| lines, 1 in 10 kept | 154 | 151 | 155 | 64 | 66 | 65 |

## AVX-512, 21 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift stride | copy 8 | stride+copy | stride+copy+runs |
|---|---|---|---|---|---|---|
| random, half 1s | 332 | 356 | 395 | 353 | 369 | 362 |
| 1 in 3 kept | 351 | 352 | 393 | 359 | 366 | 375 |
| runs, mean 8 | 366 | 362 | 391 | 379 | 370 | 380 |
| runs, mean 32 | 376 | 373 | 396 | 375 | 377 | 367 |
| runs, mean 128 | 369 | 365 | 394 | 319 | 338 | 309 |
| runs, mean 512 | 345 | 341 | 376 | 144 | 138 | 141 |
| runs, mean 4096 | 217 | 222 | 195 | 85 | 86 | 85 |
| 1 in 100 deleted | 367 | 374 | 429 | 387 | 389 | 384 |
| 1 in 1000 deleted | 312 | 315 | 324 | 186 | 191 | 190 |
| 1 in 10000 deleted | 269 | 270 | 194 | 132 | 137 | 136 |
| 1 in 100 kept | 346 | 341 | 370 | 365 | 356 | 321 |
| 1 in 1000 kept | 295 | 317 | 332 | 74 | 74 | 75 |
| lines, 1 in 10 kept | 338 | 335 | 358 | 109 | 106 | 109 |

## AVX2, 1 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift stride | copy 8 | stride+copy | stride+copy+runs |
|---|---|---|---|---|---|---|
| random, half 1s | 98 | 98 | 99 | 115 | 118 | 116 |
| 1 in 3 kept | 99 | 97 | 96 | 116 | 115 | 119 |
| runs, mean 8 | 97 | 99 | 104 | 117 | 119 | 118 |
| runs, mean 32 | 103 | 102 | 102 | 117 | 120 | 119 |
| runs, mean 128 | 106 | 102 | 104 | 138 | 138 | 141 |
| runs, mean 512 | 98 | 100 | 96 | 83 | 78 | 82 |
| runs, mean 4096 | 59 | 61 | 40 | 53 | 35 | 33 |
| 1 in 100 deleted | 107 | 103 | 104 | 118 | 127 | 125 |
| 1 in 1000 deleted | 94 | 94 | 78 | 97 | 85 | 84 |
| 1 in 10000 deleted | 85 | 85 | 32 | 82 | 33 | 33 |
| 1 in 100 kept | 92 | 92 | 94 | 116 | 123 | 127 |
| 1 in 1000 kept | 64 | 64 | 66 | 44 | 45 | 47 |
| lines, 1 in 10 kept | 80 | 79 | 81 | 63 | 64 | 69 |

## AVX2, 8 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift stride | copy 8 | stride+copy | stride+copy+runs |
|---|---|---|---|---|---|---|
| random, half 1s | 310 | 318 | 315 | 336 | 338 | 354 |
| 1 in 3 kept | 306 | 314 | 316 | 330 | 333 | 349 |
| runs, mean 8 | 313 | 315 | 301 | 336 | 343 | 355 |
| runs, mean 32 | 317 | 319 | 318 | 331 | 331 | 355 |
| runs, mean 128 | 315 | 302 | 318 | 218 | 213 | 217 |
| runs, mean 512 | 281 | 277 | 267 | 133 | 128 | 127 |
| runs, mean 4096 | 153 | 145 | 104 | 92 | 69 | 62 |
| 1 in 100 deleted | 327 | 323 | 325 | 338 | 343 | 362 |
| 1 in 1000 deleted | 245 | 252 | 203 | 184 | 162 | 157 |
| 1 in 10000 deleted | 231 | 231 | 99 | 166 | 91 | 91 |
| 1 in 100 kept | 309 | 306 | 304 | 296 | 293 | 303 |
| 1 in 1000 kept | 205 | 205 | 208 | 67 | 69 | 68 |
| lines, 1 in 10 kept | 247 | 244 | 253 | 91 | 93 | 85 |

## AVX2, 21 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift stride | copy 8 | stride+copy | stride+copy+runs |
|---|---|---|---|---|---|---|
| random, half 1s | 679 | 709 | 676 | 671 | 716 | 702 |
| 1 in 3 kept | 672 | 689 | 725 | 725 | 695 | 737 |
| runs, mean 8 | 709 | 706 | 717 | 701 | 703 | 710 |
| runs, mean 32 | 712 | 715 | 686 | 716 | 731 | 745 |
| runs, mean 128 | 691 | 705 | 721 | 346 | 338 | 352 |
| runs, mean 512 | 601 | 595 | 604 | 187 | 185 | 183 |
| runs, mean 4096 | 323 | 334 | 220 | 128 | 108 | 109 |
| 1 in 100 deleted | 696 | 721 | 724 | 720 | 699 | 728 |
| 1 in 1000 deleted | 550 | 544 | 472 | 268 | 262 | 263 |
| 1 in 10000 deleted | 573 | 467 | 210 | 230 | 168 | 171 |
| 1 in 100 kept | 704 | 696 | 699 | 600 | 600 | 576 |
| 1 in 1000 kept | 455 | 455 | 467 | 81 | 86 | 87 |
| lines, 1 in 10 kept | 553 | 561 | 581 | 123 | 128 | 121 |

## AVX2 without BMI2, 1 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift stride | copy 8 | stride+copy | stride+copy+runs |
|---|---|---|---|---|---|---|
| random, half 1s | 143 | 141 | 141 | 159 | 160 | 161 |
| 1 in 3 kept | 138 | 138 | 140 | 158 | 159 | 160 |
| runs, mean 8 | 141 | 144 | 143 | 164 | 165 | 165 |
| runs, mean 32 | 138 | 145 | 146 | 161 | 162 | 164 |
| runs, mean 128 | 143 | 138 | 140 | 140 | 141 | 143 |
| runs, mean 512 | 123 | 125 | 123 | 85 | 81 | 82 |
| runs, mean 4096 | 67 | 67 | 48 | 57 | 36 | 35 |
| 1 in 100 deleted | 140 | 139 | 149 | 162 | 161 | 163 |
| 1 in 1000 deleted | 106 | 106 | 93 | 94 | 83 | 85 |
| 1 in 10000 deleted | 86 | 86 | 34 | 81 | 33 | 34 |
| 1 in 100 kept | 135 | 136 | 145 | 154 | 157 | 150 |
| 1 in 1000 kept | 96 | 92 | 95 | 45 | 46 | 46 |
| lines, 1 in 10 kept | 113 | 116 | 121 | 63 | 64 | 64 |

## AVX2 without BMI2, 8 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift stride | copy 8 | stride+copy | stride+copy+runs |
|---|---|---|---|---|---|---|
| random, half 1s | 409 | 415 | 397 | 445 | 435 | 439 |
| 1 in 3 kept | 409 | 401 | 406 | 424 | 420 | 445 |
| runs, mean 8 | 401 | 402 | 402 | 432 | 430 | 439 |
| runs, mean 32 | 413 | 399 | 407 | 424 | 432 | 383 |
| runs, mean 128 | 397 | 373 | 401 | 227 | 221 | 221 |
| runs, mean 512 | 340 | 330 | 325 | 130 | 127 | 130 |
| runs, mean 4096 | 170 | 166 | 114 | 94 | 65 | 64 |
| 1 in 100 deleted | 411 | 396 | 411 | 428 | 429 | 410 |
| 1 in 1000 deleted | 276 | 283 | 226 | 183 | 166 | 162 |
| 1 in 10000 deleted | 232 | 232 | 102 | 155 | 90 | 89 |
| 1 in 100 kept | 393 | 404 | 405 | 364 | 367 | 302 |
| 1 in 1000 kept | 268 | 274 | 263 | 65 | 69 | 68 |
| lines, 1 in 10 kept | 330 | 323 | 319 | 86 | 90 | 93 |

## AVX2 without BMI2, 21 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift stride | copy 8 | stride+copy | stride+copy+runs |
|---|---|---|---|---|---|---|
| random, half 1s | 879 | 842 | 872 | 859 | 870 | 890 |
| 1 in 3 kept | 860 | 842 | 834 | 864 | 830 | 870 |
| runs, mean 8 | 860 | 880 | 869 | 863 | 863 | 879 |
| runs, mean 32 | 891 | 856 | 873 | 863 | 870 | 713 |
| runs, mean 128 | 797 | 822 | 830 | 358 | 358 | 346 |
| runs, mean 512 | 701 | 699 | 663 | 185 | 191 | 185 |
| runs, mean 4096 | 368 | 356 | 240 | 132 | 109 | 111 |
| 1 in 100 deleted | 876 | 861 | 845 | 820 | 848 | 745 |
| 1 in 1000 deleted | 583 | 592 | 505 | 283 | 261 | 269 |
| 1 in 10000 deleted | 545 | 494 | 218 | 235 | 173 | 173 |
| 1 in 100 kept | 812 | 839 | 858 | 704 | 712 | 541 |
| 1 in 1000 kept | 559 | 527 | 558 | 82 | 84 | 82 |
| lines, 1 in 10 kept | 659 | 664 | 696 | 125 | 125 | 130 |

## AVX-512, 2 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift stride | stride+copy |
|---|---|---|---|---|
| random, half 1s | 74 | 70 | 72 | 75 |
| runs, mean 8 | 71 | 71 | 72 | 76 |
| 1 in 100 deleted | 70 | 70 | 73 | 76 |
| 1 in 10000 deleted | 54 | 53 | 33 | 31 |
| lines, 1 in 10 kept | 62 | 62 | 62 | 43 |

## AVX-512, 3 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift stride | stride+copy |
|---|---|---|---|---|
| random, half 1s | 81 | 85 | 87 | 87 |
| runs, mean 8 | 83 | 80 | 80 | 86 |
| 1 in 100 deleted | 81 | 80 | 87 | 86 |
| 1 in 10000 deleted | 59 | 60 | 35 | 32 |
| lines, 1 in 10 kept | 77 | 76 | 79 | 46 |

## AVX-512, 4 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift stride | stride+copy |
|---|---|---|---|---|
| random, half 1s | 101 | 100 | 101 | 108 |
| runs, mean 8 | 101 | 102 | 107 | 109 |
| 1 in 100 deleted | 102 | 102 | 102 | 110 |
| 1 in 10000 deleted | 77 | 79 | 47 | 45 |
| lines, 1 in 10 kept | 93 | 98 | 97 | 54 |

## AVX-512, 6 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift stride | stride+copy |
|---|---|---|---|---|
| random, half 1s | 121 | 128 | 131 | 137 |
| runs, mean 8 | 128 | 132 | 134 | 139 |
| 1 in 100 deleted | 136 | 129 | 131 | 135 |
| 1 in 10000 deleted | 98 | 95 | 57 | 50 |
| lines, 1 in 10 kept | 115 | 123 | 120 | 56 |

## AVX2, 2 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift stride | stride+copy |
|---|---|---|---|---|
| random, half 1s | 125 | 124 | 130 | 149 |
| runs, mean 8 | 134 | 131 | 127 | 152 |
| 1 in 100 deleted | 133 | 135 | 138 | 155 |
| 1 in 10000 deleted | 109 | 106 | 46 | 45 |
| lines, 1 in 10 kept | 102 | 102 | 105 | 67 |

## AVX2, 3 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift stride | stride+copy |
|---|---|---|---|---|
| random, half 1s | 159 | 156 | 158 | 174 |
| runs, mean 8 | 158 | 154 | 157 | 178 |
| 1 in 100 deleted | 159 | 154 | 162 | 183 |
| 1 in 10000 deleted | 128 | 121 | 53 | 50 |
| lines, 1 in 10 kept | 126 | 125 | 125 | 71 |

## AVX2, 4 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift stride | stride+copy |
|---|---|---|---|---|
| random, half 1s | 195 | 197 | 195 | 216 |
| runs, mean 8 | 199 | 188 | 194 | 214 |
| 1 in 100 deleted | 197 | 198 | 203 | 228 |
| 1 in 10000 deleted | 149 | 147 | 66 | 61 |
| lines, 1 in 10 kept | 155 | 153 | 162 | 80 |

## AVX2, 6 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift stride | stride+copy |
|---|---|---|---|---|
| random, half 1s | 247 | 240 | 250 | 274 |
| runs, mean 8 | 249 | 245 | 249 | 271 |
| 1 in 100 deleted | 255 | 252 | 256 | 276 |
| 1 in 10000 deleted | 179 | 177 | 75 | 71 |
| lines, 1 in 10 kept | 197 | 193 | 193 | 83 |

## AVX2 without BMI2, 2 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift stride | stride+copy |
|---|---|---|---|---|
| random, half 1s | 217 | 222 | 219 | 238 |
| runs, mean 8 | 204 | 220 | 218 | 232 |
| 1 in 100 deleted | 214 | 219 | 216 | 237 |
| 1 in 10000 deleted | 111 | 111 | 48 | 46 |
| lines, 1 in 10 kept | 173 | 177 | 176 | 71 |

## AVX2 without BMI2, 3 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift stride | stride+copy |
|---|---|---|---|---|
| random, half 1s | 246 | 238 | 235 | 263 |
| runs, mean 8 | 243 | 242 | 249 | 274 |
| 1 in 100 deleted | 247 | 243 | 251 | 260 |
| 1 in 10000 deleted | 125 | 129 | 54 | 48 |
| lines, 1 in 10 kept | 205 | 197 | 208 | 72 |

## AVX2 without BMI2, 4 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift stride | stride+copy |
|---|---|---|---|---|
| random, half 1s | 278 | 273 | 278 | 299 |
| runs, mean 8 | 278 | 280 | 272 | 288 |
| 1 in 100 deleted | 280 | 285 | 283 | 298 |
| 1 in 10000 deleted | 153 | 154 | 69 | 62 |
| lines, 1 in 10 kept | 223 | 233 | 231 | 80 |

## AVX2 without BMI2, 6 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift stride | stride+copy |
|---|---|---|---|---|
| random, half 1s | 327 | 341 | 340 | 358 |
| runs, mean 8 | 339 | 342 | 343 | 344 |
| 1 in 100 deleted | 320 | 336 | 322 | 354 |
| 1 in 10000 deleted | 190 | 184 | 81 | 71 |
| lines, 1 in 10 kept | 275 | 272 | 273 | 82 |
