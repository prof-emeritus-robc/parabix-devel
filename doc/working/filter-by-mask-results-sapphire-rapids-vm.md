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

# Windows, with a stride of one block

Written on 2026-12-26 with `--size 4000000 --repeat 5`, after the bit-stream kernel was rebuilt on
`MultiStrideKernel`.  All modes from "window+copy" on have shift-copy by window and run copy, here with
at most 4 runs in 512 positions (above, 8 runs in 4 blocks: 4 in 512 on AVX2, and 2 on AVX-512).
"recheck 3" and the columns to its right do not count the runs of 3 windows after one with too many.
The windows are of 2048 positions unless the column says otherwise.  The figures cannot be compared
with those of the tables above, which were made on other days: see the plan for the old and the new
kernel timed together.

## AVX-512, 1 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift window | window+copy | recheck 3 | window 512 | window 1024 | window 4096 |
|---|---|---|---|---|---|---|---|---|
| random, half 1s | 50 | 51 | 54 | 52 | 52 | 55 | 52 | 50 |
| 1 in 3 kept | 50 | 48 | 48 | 51 | 52 | 50 | 54 | 48 |
| runs, mean 8 | 50 | 51 | 49 | 52 | 51 | 54 | 52 | 50 |
| runs, mean 32 | 53 | 51 | 54 | 56 | 52 | 57 | 55 | 54 |
| runs, mean 128 | 51 | 51 | 50 | 95 | 96 | 101 | 105 | 92 |
| runs, mean 512 | 50 | 54 | 50 | 53 | 52 | 59 | 59 | 47 |
| runs, mean 4096 | 35 | 35 | 28 | 26 | 26 | 27 | 28 | 26 |
| 1 in 100 deleted | 49 | 53 | 50 | 60 | 51 | 61 | 56 | 50 |
| 1 in 1000 deleted | 50 | 49 | 48 | 52 | 54 | 54 | 53 | 52 |
| 1 in 10000 deleted | 43 | 42 | 24 | 25 | 24 | 25 | 24 | 26 |
| 1 in 100 kept | 46 | 48 | 46 | 63 | 51 | 61 | 56 | 48 |
| 1 in 1000 kept | 32 | 35 | 32 | 29 | 29 | 39 | 34 | 26 |
| lines, 1 in 10 kept | 45 | 41 | 40 | 40 | 40 | 51 | 47 | 35 |

## AVX-512, 8 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift window | window+copy | recheck 3 | window 512 | window 1024 | window 4096 |
|---|---|---|---|---|---|---|---|---|
| random, half 1s | 146 | 151 | 152 | 149 | 147 | 148 | 148 | 149 |
| 1 in 3 kept | 148 | 145 | 149 | 148 | 151 | 149 | 143 | 148 |
| runs, mean 8 | 146 | 152 | 151 | 152 | 155 | 151 | 149 | 154 |
| runs, mean 32 | 148 | 150 | 150 | 156 | 153 | 149 | 155 | 152 |
| runs, mean 128 | 144 | 146 | 144 | 148 | 149 | 159 | 150 | 141 |
| runs, mean 512 | 131 | 123 | 129 | 79 | 77 | 92 | 90 | 72 |
| runs, mean 4096 | 84 | 86 | 64 | 48 | 44 | 47 | 46 | 49 |
| 1 in 100 deleted | 166 | 164 | 164 | 157 | 164 | 168 | 172 | 158 |
| 1 in 1000 deleted | 141 | 136 | 125 | 98 | 108 | 105 | 102 | 102 |
| 1 in 10000 deleted | 123 | 118 | 75 | 58 | 59 | 63 | 65 | 69 |
| 1 in 100 kept | 138 | 141 | 149 | 153 | 142 | 154 | 146 | 144 |
| 1 in 1000 kept | 84 | 82 | 81 | 49 | 48 | 58 | 59 | 46 |
| lines, 1 in 10 kept | 104 | 102 | 103 | 74 | 65 | 78 | 74 | 61 |

## AVX-512, 21 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift window | window+copy | recheck 3 | window 512 | window 1024 | window 4096 |
|---|---|---|---|---|---|---|---|---|
| random, half 1s | 342 | 323 | 331 | 333 | 325 | 332 | 334 | 330 |
| 1 in 3 kept | 325 | 320 | 317 | 327 | 332 | 327 | 326 | 316 |
| runs, mean 8 | 330 | 321 | 332 | 325 | 337 | 341 | 331 | 331 |
| runs, mean 32 | 336 | 342 | 328 | 328 | 326 | 328 | 338 | 327 |
| runs, mean 128 | 327 | 332 | 344 | 272 | 263 | 284 | 273 | 257 |
| runs, mean 512 | 264 | 257 | 266 | 130 | 133 | 139 | 132 | 126 |
| runs, mean 4096 | 156 | 152 | 117 | 76 | 76 | 75 | 79 | 76 |
| 1 in 100 deleted | 330 | 324 | 345 | 337 | 347 | 341 | 340 | 330 |
| 1 in 1000 deleted | 276 | 275 | 263 | 170 | 174 | 165 | 177 | 167 |
| 1 in 10000 deleted | 255 | 247 | 140 | 123 | 131 | 115 | 129 | 124 |
| 1 in 100 kept | 320 | 319 | 318 | 327 | 323 | 315 | 326 | 320 |
| 1 in 1000 kept | 144 | 146 | 145 | 67 | 66 | 79 | 77 | 72 |
| lines, 1 in 10 kept | 208 | 200 | 204 | 98 | 97 | 112 | 100 | 99 |

## AVX2, 1 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift window | window+copy | recheck 3 | window 512 | window 1024 | window 4096 |
|---|---|---|---|---|---|---|---|---|
| random, half 1s | 108 | 107 | 106 | 120 | 108 | 117 | 108 | 109 |
| 1 in 3 kept | 107 | 105 | 99 | 120 | 113 | 112 | 107 | 109 |
| runs, mean 8 | 120 | 106 | 107 | 131 | 122 | 121 | 119 | 111 |
| runs, mean 32 | 119 | 112 | 113 | 134 | 119 | 118 | 129 | 116 |
| runs, mean 128 | 112 | 113 | 108 | 136 | 144 | 153 | 151 | 142 |
| runs, mean 512 | 96 | 105 | 97 | 87 | 87 | 95 | 88 | 86 |
| runs, mean 4096 | 64 | 65 | 46 | 44 | 42 | 39 | 39 | 50 |
| 1 in 100 deleted | 115 | 102 | 103 | 134 | 116 | 124 | 113 | 119 |
| 1 in 1000 deleted | 107 | 112 | 94 | 101 | 100 | 85 | 90 | 100 |
| 1 in 10000 deleted | 105 | 106 | 44 | 41 | 43 | 43 | 39 | 54 |
| 1 in 100 kept | 100 | 98 | 103 | 135 | 105 | 124 | 115 | 117 |
| 1 in 1000 kept | 49 | 49 | 45 | 51 | 50 | 58 | 52 | 51 |
| lines, 1 in 10 kept | 69 | 69 | 70 | 72 | 76 | 82 | 80 | 65 |

## AVX2, 8 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift window | window+copy | recheck 3 | window 512 | window 1024 | window 4096 |
|---|---|---|---|---|---|---|---|---|
| random, half 1s | 316 | 315 | 310 | 324 | 313 | 314 | 325 | 325 |
| 1 in 3 kept | 307 | 309 | 302 | 318 | 306 | 314 | 309 | 314 |
| runs, mean 8 | 310 | 316 | 312 | 341 | 315 | 318 | 315 | 315 |
| runs, mean 32 | 317 | 314 | 319 | 326 | 311 | 316 | 308 | 307 |
| runs, mean 128 | 288 | 290 | 295 | 222 | 221 | 249 | 240 | 207 |
| runs, mean 512 | 224 | 231 | 228 | 143 | 126 | 138 | 136 | 128 |
| runs, mean 4096 | 141 | 143 | 91 | 76 | 71 | 73 | 69 | 79 |
| 1 in 100 deleted | 333 | 316 | 320 | 338 | 341 | 325 | 323 | 324 |
| 1 in 1000 deleted | 259 | 262 | 244 | 177 | 177 | 178 | 168 | 199 |
| 1 in 10000 deleted | 248 | 247 | 117 | 99 | 104 | 101 | 95 | 118 |
| 1 in 100 kept | 289 | 305 | 289 | 307 | 289 | 299 | 290 | 289 |
| 1 in 1000 kept | 100 | 95 | 102 | 71 | 73 | 78 | 71 | 66 |
| lines, 1 in 10 kept | 155 | 147 | 147 | 91 | 93 | 103 | 95 | 92 |

## AVX2, 21 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift window | window+copy | recheck 3 | window 512 | window 1024 | window 4096 |
|---|---|---|---|---|---|---|---|---|
| random, half 1s | 691 | 695 | 693 | 703 | 697 | 686 | 692 | 693 |
| 1 in 3 kept | 691 | 696 | 692 | 701 | 688 | 674 | 686 | 688 |
| runs, mean 8 | 709 | 696 | 706 | 724 | 732 | 757 | 730 | 752 |
| runs, mean 32 | 701 | 728 | 702 | 727 | 691 | 705 | 712 | 696 |
| runs, mean 128 | 671 | 702 | 666 | 344 | 377 | 424 | 414 | 352 |
| runs, mean 512 | 463 | 461 | 475 | 198 | 196 | 200 | 186 | 192 |
| runs, mean 4096 | 288 | 285 | 216 | 125 | 127 | 120 | 122 | 128 |
| 1 in 100 deleted | 707 | 755 | 713 | 752 | 684 | 691 | 691 | 681 |
| 1 in 1000 deleted | 549 | 512 | 516 | 285 | 264 | 273 | 255 | 281 |
| 1 in 10000 deleted | 481 | 473 | 250 | 193 | 198 | 202 | 193 | 207 |
| 1 in 100 kept | 645 | 634 | 644 | 606 | 619 | 599 | 619 | 646 |
| 1 in 1000 kept | 185 | 194 | 188 | 81 | 84 | 96 | 83 | 83 |
| lines, 1 in 10 kept | 304 | 328 | 304 | 129 | 132 | 139 | 135 | 130 |

## AVX2 without BMI2, 1 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift window | window+copy | recheck 3 | window 512 | window 1024 | window 4096 |
|---|---|---|---|---|---|---|---|---|
| random, half 1s | 158 | 152 | 152 | 163 | 154 | 154 | 153 | 156 |
| 1 in 3 kept | 145 | 138 | 146 | 168 | 142 | 160 | 154 | 142 |
| runs, mean 8 | 142 | 151 | 148 | 164 | 151 | 153 | 160 | 156 |
| runs, mean 32 | 148 | 155 | 149 | 170 | 165 | 156 | 154 | 165 |
| runs, mean 128 | 142 | 141 | 149 | 157 | 150 | 164 | 162 | 141 |
| runs, mean 512 | 114 | 126 | 119 | 89 | 93 | 92 | 94 | 88 |
| runs, mean 4096 | 71 | 70 | 51 | 43 | 44 | 41 | 43 | 52 |
| 1 in 100 deleted | 141 | 157 | 152 | 177 | 155 | 167 | 155 | 167 |
| 1 in 1000 deleted | 121 | 121 | 110 | 96 | 103 | 87 | 96 | 107 |
| 1 in 10000 deleted | 100 | 107 | 45 | 45 | 44 | 41 | 38 | 51 |
| 1 in 100 kept | 134 | 139 | 134 | 154 | 148 | 145 | 140 | 142 |
| 1 in 1000 kept | 54 | 54 | 49 | 49 | 50 | 57 | 50 | 47 |
| lines, 1 in 10 kept | 81 | 82 | 84 | 66 | 68 | 86 | 75 | 63 |

## AVX2 without BMI2, 8 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift window | window+copy | recheck 3 | window 512 | window 1024 | window 4096 |
|---|---|---|---|---|---|---|---|---|
| random, half 1s | 446 | 428 | 430 | 425 | 442 | 460 | 445 | 438 |
| 1 in 3 kept | 439 | 458 | 418 | 452 | 453 | 447 | 461 | 469 |
| runs, mean 8 | 462 | 475 | 463 | 440 | 437 | 439 | 449 | 430 |
| runs, mean 32 | 416 | 457 | 426 | 454 | 436 | 421 | 440 | 446 |
| runs, mean 128 | 405 | 405 | 381 | 218 | 232 | 279 | 255 | 207 |
| runs, mean 512 | 258 | 285 | 276 | 135 | 134 | 150 | 145 | 129 |
| runs, mean 4096 | 156 | 161 | 106 | 75 | 77 | 72 | 74 | 82 |
| 1 in 100 deleted | 439 | 446 | 432 | 467 | 441 | 447 | 454 | 440 |
| 1 in 1000 deleted | 305 | 291 | 270 | 174 | 177 | 182 | 179 | 188 |
| 1 in 10000 deleted | 261 | 269 | 120 | 108 | 106 | 118 | 104 | 118 |
| 1 in 100 kept | 419 | 420 | 411 | 400 | 408 | 392 | 376 | 410 |
| 1 in 1000 kept | 131 | 133 | 131 | 70 | 69 | 79 | 71 | 72 |
| lines, 1 in 10 kept | 203 | 211 | 200 | 106 | 103 | 113 | 105 | 89 |

## AVX2 without BMI2, 21 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift window | window+copy | recheck 3 | window 512 | window 1024 | window 4096 |
|---|---|---|---|---|---|---|---|---|
| random, half 1s | 878 | 905 | 937 | 933 | 872 | 922 | 895 | 930 |
| 1 in 3 kept | 892 | 893 | 929 | 909 | 856 | 838 | 863 | 885 |
| runs, mean 8 | 895 | 944 | 961 | 861 | 915 | 911 | 913 | 895 |
| runs, mean 32 | 858 | 885 | 853 | 877 | 851 | 905 | 850 | 884 |
| runs, mean 128 | 835 | 801 | 776 | 337 | 371 | 458 | 432 | 327 |
| runs, mean 512 | 511 | 526 | 528 | 198 | 196 | 204 | 196 | 188 |
| runs, mean 4096 | 315 | 314 | 213 | 131 | 124 | 135 | 121 | 140 |
| 1 in 100 deleted | 851 | 892 | 902 | 909 | 851 | 850 | 855 | 876 |
| 1 in 1000 deleted | 602 | 569 | 526 | 295 | 284 | 273 | 273 | 293 |
| 1 in 10000 deleted | 468 | 483 | 324 | 210 | 213 | 214 | 200 | 219 |
| 1 in 100 kept | 821 | 814 | 844 | 771 | 795 | 783 | 786 | 822 |
| 1 in 1000 kept | 243 | 214 | 234 | 84 | 87 | 90 | 83 | 83 |
| lines, 1 in 10 kept | 368 | 362 | 368 | 131 | 129 | 139 | 132 | 137 |

# One stream of elements of 8 to 64 bits

Written on 2026-12-26 with `--size 1000000 --repeat 7 --widths 8,16,32,64`, before
`-filter-elem-small-packs`, whose table follows.  The reference varied from 173 to 221, so small differences mean nothing.

## AVX-512, i8: cycles per 512 positions

| Mask | current | current (again) | by packs | copy blocks | by runs | reference |
|---|---|---|---|---|---|---|
| random, half 1s | 110 | 94 | 95 | 99 | 3818 | 197 |
| 1 in 3 kept | 70 | 68 | 68 | 73 | 2676 | 199 |
| runs, mean 8 | 87 | 81 | 76 | 74 | 1356 | 221 |
| runs, mean 32 | 80 | 82 | 80 | 88 | 508 | 195 |
| runs, mean 128 | 79 | 73 | 67 | 79 | 171 | 187 |
| runs, mean 512 | 69 | 68 | 64 | 74 | 95 | 174 |
| runs, mean 4096 | 60 | 57 | 62 | 55 | 78 | 199 |
| 1 in 100 deleted | 94 | 94 | 92 | 93 | 275 | 183 |
| 1 in 1000 deleted | 91 | 93 | 85 | 88 | 98 | 184 |
| 1 in 10000 deleted | 94 | 94 | 91 | 87 | 101 | 180 |
| 1 in 100 kept | 69 | 72 | 59 | 79 | 200 | 191 |
| 1 in 1000 kept | 38 | 38 | 39 | 38 | 47 | 203 |
| lines, 1 in 10 kept | 65 | 68 | 58 | 68 | 87 | 202 |

## AVX-512, i16: cycles per 512 positions

| Mask | current | current (again) | by packs | copy blocks | reference |
|---|---|---|---|---|---|
| random, half 1s | 126 | 128 | 128 | 123 | 189 |
| 1 in 3 kept | 114 | 113 | 117 | 108 | 173 |
| runs, mean 8 | 136 | 119 | 127 | 126 | 196 |
| runs, mean 32 | 103 | 96 | 108 | 112 | 211 |
| runs, mean 128 | 111 | 102 | 115 | 109 | 189 |
| runs, mean 512 | 93 | 87 | 101 | 89 | 191 |
| runs, mean 4096 | 85 | 81 | 105 | 86 | 192 |
| 1 in 100 deleted | 114 | 128 | 124 | 116 | 200 |
| 1 in 1000 deleted | 114 | 112 | 110 | 115 | 183 |
| 1 in 10000 deleted | 113 | 115 | 111 | 123 | 175 |
| 1 in 100 kept | 51 | 50 | 54 | 52 | 193 |
| 1 in 1000 kept | 32 | 31 | 49 | 31 | 187 |
| lines, 1 in 10 kept | 49 | 47 | 55 | 48 | 197 |

## AVX-512, i32: cycles per 512 positions

| Mask | current | current (again) | by packs | copy blocks | reference |
|---|---|---|---|---|---|
| random, half 1s | 214 | 213 | 235 | 203 | 199 |
| 1 in 3 kept | 153 | 145 | 170 | 154 | 188 |
| runs, mean 8 | 211 | 218 | 216 | 200 | 182 |
| runs, mean 32 | 161 | 152 | 177 | 150 | 195 |
| runs, mean 128 | 152 | 172 | 188 | 155 | 195 |
| runs, mean 512 | 137 | 139 | 170 | 157 | 183 |
| runs, mean 4096 | 129 | 133 | 176 | 138 | 191 |
| 1 in 100 deleted | 205 | 200 | 186 | 189 | 190 |
| 1 in 1000 deleted | 204 | 211 | 202 | 201 | 191 |
| 1 in 10000 deleted | 196 | 205 | 202 | 197 | 188 |
| 1 in 100 kept | 51 | 52 | 101 | 60 | 178 |
| 1 in 1000 kept | 31 | 29 | 92 | 30 | 195 |
| lines, 1 in 10 kept | 58 | 55 | 104 | 52 | 186 |

## AVX-512, i64: cycles per 512 positions

| Mask | current | current (again) | by packs | copy blocks | reference |
|---|---|---|---|---|---|
| random, half 1s | 392 | 380 | 379 | 381 | 192 |
| 1 in 3 kept | 276 | 303 | 302 | 295 | 197 |
| runs, mean 8 | 335 | 319 | 390 | 348 | 178 |
| runs, mean 32 | 255 | 240 | 320 | 242 | 194 |
| runs, mean 128 | 306 | 280 | 348 | 285 | 185 |
| runs, mean 512 | 266 | 265 | 328 | 269 | 194 |
| runs, mean 4096 | 237 | 227 | 354 | 255 | 190 |
| 1 in 100 deleted | 386 | 359 | 385 | 358 | 177 |
| 1 in 1000 deleted | 369 | 383 | 375 | 361 | 203 |
| 1 in 10000 deleted | 371 | 369 | 384 | 359 | 196 |
| 1 in 100 kept | 74 | 72 | 197 | 84 | 193 |
| 1 in 1000 kept | 41 | 40 | 180 | 40 | 189 |
| lines, 1 in 10 kept | 78 | 79 | 200 | 84 | 201 |

## AVX2, i8: cycles per 512 positions

| Mask | current | current (again) | by packs | copy blocks | by runs | reference |
|---|---|---|---|---|---|---|
| random, half 1s | 1052 | 1123 | 1069 | 1080 | 3901 | 190 |
| 1 in 3 kept | 1086 | 1074 | 1053 | 1125 | 2524 | 196 |
| runs, mean 8 | 1054 | 1080 | 1087 | 1055 | 1364 | 193 |
| runs, mean 32 | 787 | 854 | 913 | 840 | 509 | 205 |
| runs, mean 128 | 383 | 358 | 679 | 344 | 185 | 194 |
| runs, mean 512 | 181 | 189 | 583 | 157 | 92 | 187 |
| runs, mean 4096 | 119 | 132 | 521 | 70 | 78 | 187 |
| 1 in 100 deleted | 500 | 522 | 455 | 497 | 297 | 187 |
| 1 in 1000 deleted | 256 | 258 | 220 | 157 | 106 | 186 |
| 1 in 10000 deleted | 232 | 234 | 216 | 106 | 98 | 188 |
| 1 in 100 kept | 360 | 350 | 964 | 349 | 259 | 192 |
| 1 in 1000 kept | 64 | 63 | 819 | 66 | 52 | 198 |
| lines, 1 in 10 kept | 160 | 180 | 760 | 157 | 85 | 188 |

## AVX2, i16: cycles per 512 positions

| Mask | current | current (again) | by packs | copy blocks | reference |
|---|---|---|---|---|---|
| random, half 1s | 1391 | 1364 | 1352 | 1290 | 192 |
| 1 in 3 kept | 1578 | 1525 | 1452 | 1536 | 202 |
| runs, mean 8 | 1216 | 1285 | 1253 | 1184 | 196 |
| runs, mean 32 | 713 | 683 | 966 | 727 | 191 |
| runs, mean 128 | 417 | 434 | 794 | 422 | 173 |
| runs, mean 512 | 312 | 305 | 724 | 202 | 184 |
| runs, mean 4096 | 292 | 286 | 714 | 89 | 184 |
| 1 in 100 deleted | 709 | 711 | 641 | 682 | 186 |
| 1 in 1000 deleted | 577 | 553 | 550 | 219 | 190 |
| 1 in 10000 deleted | 573 | 538 | 518 | 126 | 189 |
| 1 in 100 kept | 251 | 253 | 950 | 253 | 193 |
| 1 in 1000 kept | 54 | 51 | 869 | 49 | 195 |
| lines, 1 in 10 kept | 133 | 132 | 857 | 118 | 190 |

## AVX2, i32: cycles per 512 positions

| Mask | current | current (again) | by packs | copy blocks | reference |
|---|---|---|---|---|---|
| random, half 1s | 318 | 307 | 258 | 336 | 204 |
| 1 in 3 kept | 286 | 285 | 269 | 308 | 182 |
| runs, mean 8 | 322 | 322 | 273 | 309 | 196 |
| runs, mean 32 | 245 | 242 | 267 | 233 | 190 |
| runs, mean 128 | 284 | 244 | 296 | 246 | 197 |
| runs, mean 512 | 227 | 223 | 264 | 181 | 193 |
| runs, mean 4096 | 199 | 193 | 273 | 142 | 189 |
| 1 in 100 deleted | 317 | 328 | 248 | 324 | 181 |
| 1 in 1000 deleted | 345 | 325 | 301 | 219 | 206 |
| 1 in 10000 deleted | 321 | 320 | 280 | 199 | 199 |
| 1 in 100 kept | 76 | 86 | 226 | 88 | 186 |
| 1 in 1000 kept | 33 | 33 | 232 | 36 | 175 |
| lines, 1 in 10 kept | 86 | 89 | 221 | 86 | 177 |

## AVX2, i64: cycles per 512 positions

| Mask | current | current (again) | by packs | copy blocks | reference |
|---|---|---|---|---|---|
| random, half 1s | 672 | 696 | 710 | 694 | 194 |
| 1 in 3 kept | 626 | 631 | 653 | 637 | 180 |
| runs, mean 8 | 722 | 685 | 694 | 725 | 186 |
| runs, mean 32 | 669 | 701 | 695 | 661 | 174 |
| runs, mean 128 | 726 | 796 | 746 | 775 | 188 |
| runs, mean 512 | 725 | 755 | 799 | 773 | 189 |
| runs, mean 4096 | 750 | 746 | 731 | 731 | 196 |
| 1 in 100 deleted | 752 | 728 | 770 | 761 | 195 |
| 1 in 1000 deleted | 742 | 736 | 715 | 757 | 193 |
| 1 in 10000 deleted | 747 | 795 | 724 | 740 | 192 |
| 1 in 100 kept | 636 | 627 | 624 | 637 | 185 |
| 1 in 1000 kept | 628 | 658 | 652 | 653 | 183 |
| lines, 1 in 10 kept | 671 | 683 | 667 | 675 | 199 |

## AVX2 without BMI2, i8: cycles per 512 positions

| Mask | current | current (again) | by packs | copy blocks | by runs | reference |
|---|---|---|---|---|---|---|
| random, half 1s | 719 | 745 | 757 | 401 | 3637 | 181 |
| 1 in 3 kept | 729 | 704 | 776 | 360 | 2185 | 182 |
| runs, mean 8 | 750 | 722 | 804 | 367 | 1411 | 188 |
| runs, mean 32 | 639 | 671 | 821 | 349 | 500 | 175 |
| runs, mean 128 | 473 | 466 | 750 | 253 | 168 | 179 |
| runs, mean 512 | 397 | 395 | 759 | 147 | 92 | 189 |
| runs, mean 4096 | 386 | 394 | 785 | 62 | 77 | 184 |
| 1 in 100 deleted | 769 | 802 | 788 | 367 | 299 | 200 |
| 1 in 1000 deleted | 746 | 762 | 832 | 152 | 98 | 196 |
| 1 in 10000 deleted | 763 | 783 | 823 | 96 | 90 | 185 |
| 1 in 100 kept | 243 | 276 | 807 | 152 | 216 | 185 |
| 1 in 1000 kept | 49 | 46 | 843 | 49 | 53 | 207 |
| lines, 1 in 10 kept | 143 | 142 | 784 | 104 | 87 | 186 |

## AVX2 without BMI2, i16: cycles per 512 positions

| Mask | current | current (again) | by packs | copy blocks | reference |
|---|---|---|---|---|---|
| random, half 1s | 599 | 609 | 581 | 609 | 218 |
| 1 in 3 kept | 622 | 594 | 600 | 597 | 212 |
| runs, mean 8 | 593 | 584 | 589 | 601 | 184 |
| runs, mean 32 | 409 | 438 | 569 | 431 | 185 |
| runs, mean 128 | 379 | 379 | 587 | 356 | 185 |
| runs, mean 512 | 335 | 345 | 594 | 202 | 190 |
| runs, mean 4096 | 313 | 324 | 548 | 89 | 190 |
| 1 in 100 deleted | 615 | 637 | 567 | 565 | 188 |
| 1 in 1000 deleted | 596 | 598 | 604 | 201 | 190 |
| 1 in 10000 deleted | 596 | 617 | 584 | 121 | 185 |
| 1 in 100 kept | 132 | 117 | 538 | 118 | 196 |
| 1 in 1000 kept | 36 | 35 | 576 | 36 | 185 |
| lines, 1 in 10 kept | 102 | 98 | 548 | 98 | 188 |

## AVX2 without BMI2, i32: cycles per 512 positions

| Mask | current | current (again) | by packs | copy blocks | reference |
|---|---|---|---|---|---|
| random, half 1s | 745 | 798 | 804 | 805 | 188 |
| 1 in 3 kept | 770 | 782 | 777 | 765 | 189 |
| runs, mean 8 | 657 | 643 | 783 | 638 | 185 |
| runs, mean 32 | 523 | 511 | 808 | 539 | 183 |
| runs, mean 128 | 539 | 510 | 856 | 481 | 200 |
| runs, mean 512 | 448 | 448 | 811 | 266 | 190 |
| runs, mean 4096 | 419 | 403 | 787 | 143 | 176 |
| 1 in 100 deleted | 830 | 805 | 805 | 733 | 184 |
| 1 in 1000 deleted | 786 | 821 | 826 | 286 | 187 |
| 1 in 10000 deleted | 765 | 764 | 754 | 203 | 184 |
| 1 in 100 kept | 103 | 105 | 743 | 102 | 177 |
| 1 in 1000 kept | 37 | 36 | 748 | 41 | 187 |
| lines, 1 in 10 kept | 132 | 124 | 704 | 138 | 186 |

## AVX2 without BMI2, i64: cycles per 512 positions

| Mask | current | current (again) | by packs | copy blocks | reference |
|---|---|---|---|---|---|
| random, half 1s | 1108 | 1067 | 1103 | 1041 | 184 |
| 1 in 3 kept | 1059 | 1056 | 1021 | 1098 | 187 |
| runs, mean 8 | 1135 | 1110 | 1139 | 1122 | 184 |
| runs, mean 32 | 1152 | 1152 | 1127 | 1102 | 187 |
| runs, mean 128 | 1276 | 1205 | 1204 | 1211 | 196 |
| runs, mean 512 | 1224 | 1136 | 1203 | 1222 | 177 |
| runs, mean 4096 | 1145 | 1138 | 1170 | 1157 | 188 |
| 1 in 100 deleted | 1168 | 1140 | 1234 | 1277 | 199 |
| 1 in 1000 deleted | 1162 | 1184 | 1133 | 1241 | 203 |
| 1 in 10000 deleted | 1195 | 1093 | 1153 | 1109 | 204 |
| 1 in 100 kept | 1090 | 1130 | 1083 | 1136 | 208 |
| 1 in 1000 kept | 1055 | 1080 | 1064 | 1083 | 190 |
| lines, 1 in 10 kept | 1123 | 1144 | 1136 | 1122 | 209 |

## AVX2, i64, with small packs

| Mask | current | copy blocks | small packs | small packs+copy |
|---|---|---|---|---|
| random, half 1s | 724 | 664 | 614 | 605 |
| runs, mean 512 | 704 | 704 | 415 | 318 |
| 1 in 100 deleted | 745 | 764 | 711 | 688 |
| 1 in 1000 deleted | 752 | 760 | 661 | 417 |
| 1 in 1000 kept | 657 | 625 | 47 | 45 |
| lines, 1 in 10 kept | 630 | 604 | 125 | 127 |

# Masks modelled on those of the tools

Written on 2026-12-26 with `--size 2000000 --repeat 9 --masks tools`.  "full" was then called "parts 4096".

## AVX-512, 1 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift window | runs 1 | runs 2 | full | reference |
|---|---|---|---|---|---|---|---|
| lines, 1 in 10 kept | 46 | 46 | 45 | 42 | 40 | 42 | 168 |
| UTF-8, French | 51 | 54 | 52 | 52 | 56 | 52 | 165 |
| UTF-8, Greek | 51 | 50 | 53 | 56 | 56 | 54 | 162 |
| UTF-8, Chinese | 55 | 52 | 49 | 54 | 52 | 52 | 173 |
| errors, 3 in all | 27 | 27 | 17 | 26 | 24 | 16 | 175 |
| lines, 1 in 100 kept | 18 | 20 | 19 | 19 | 19 | 19 | 167 |
| strings, 1 in 40 deleted | 54 | 51 | 54 | 55 | 54 | 56 | 166 |
| strings, 1 in 400 deleted | 53 | 52 | 55 | 53 | 53 | 86 | 168 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| current (again) | -1 | +2 (UTF-8, French) | -3 (UTF-8, Chinese) |
| shift window | -1 | +2 (strings, 1 in 400 deleted) | -10 (errors, 3 in all) |
| runs 1 | +0 | +5 (UTF-8, Greek) | -4 (lines, 1 in 10 kept) |
| runs 2 | +0 | +6 (UTF-8, Greek) | -6 (lines, 1 in 10 kept) |
| full | +3 | +33 (strings, 1 in 400 deleted) | -11 (errors, 3 in all) |

## AVX-512, 8 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift window | runs 1 | runs 2 | full | reference |
|---|---|---|---|---|---|---|---|
| lines, 1 in 10 kept | 117 | 120 | 117 | 102 | 94 | 74 | 169 |
| UTF-8, French | 154 | 165 | 167 | 164 | 166 | 158 | 174 |
| UTF-8, Greek | 157 | 167 | 161 | 168 | 164 | 152 | 177 |
| UTF-8, Chinese | 162 | 154 | 161 | 152 | 160 | 166 | 165 |
| errors, 3 in all | 90 | 89 | 67 | 90 | 95 | 64 | 169 |
| lines, 1 in 100 kept | 42 | 42 | 41 | 38 | 38 | 35 | 168 |
| strings, 1 in 40 deleted | 161 | 161 | 164 | 170 | 162 | 158 | 170 |
| strings, 1 in 400 deleted | 170 | 177 | 167 | 173 | 163 | 156 | 169 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| current (again) | +3 | +11 (UTF-8, French) | -8 (UTF-8, Chinese) |
| shift window | -1 | +13 (UTF-8, French) | -23 (errors, 3 in all) |
| runs 1 | +1 | +12 (UTF-8, Greek) | -14 (lines, 1 in 10 kept) |
| runs 2 | -1 | +12 (UTF-8, French) | -23 (lines, 1 in 10 kept) |
| full | -11 | +4 (UTF-8, Chinese) | -42 (lines, 1 in 10 kept) |

## AVX-512, 21 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift window | runs 1 | runs 2 | full | reference |
|---|---|---|---|---|---|---|---|
| lines, 1 in 10 kept | 228 | 228 | 218 | 172 | 185 | 109 | 161 |
| UTF-8, French | 357 | 367 | 384 | 371 | 385 | 378 | 166 |
| UTF-8, Greek | 356 | 346 | 352 | 347 | 355 | 363 | 170 |
| UTF-8, Chinese | 330 | 349 | 349 | 352 | 358 | 376 | 164 |
| errors, 3 in all | 169 | 165 | 114 | 159 | 170 | 117 | 175 |
| lines, 1 in 100 kept | 58 | 54 | 56 | 49 | 50 | 36 | 159 |
| strings, 1 in 40 deleted | 345 | 361 | 340 | 359 | 368 | 339 | 168 |
| strings, 1 in 400 deleted | 321 | 334 | 331 | 331 | 312 | 258 | 162 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| current (again) | +5 | +18 (UTF-8, Chinese) | -11 (UTF-8, Greek) |
| shift window | -3 | +27 (UTF-8, French) | -55 (errors, 3 in all) |
| runs 1 | -3 | +21 (UTF-8, Chinese) | -56 (lines, 1 in 10 kept) |
| runs 2 | +2 | +28 (UTF-8, Chinese) | -43 (lines, 1 in 10 kept) |
| full | -24 | +45 (UTF-8, Chinese) | -119 (lines, 1 in 10 kept) |

## AVX2, 1 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift window | runs 1 | runs 2 | full | reference |
|---|---|---|---|---|---|---|---|
| lines, 1 in 10 kept | 71 | 72 | 72 | 79 | 77 | 71 | 167 |
| UTF-8, French | 110 | 110 | 111 | 117 | 117 | 118 | 173 |
| UTF-8, Greek | 102 | 108 | 113 | 121 | 122 | 115 | 171 |
| UTF-8, Chinese | 108 | 106 | 111 | 121 | 113 | 113 | 178 |
| errors, 3 in all | 46 | 49 | 22 | 52 | 51 | 21 | 171 |
| lines, 1 in 100 kept | 25 | 23 | 22 | 22 | 24 | 30 | 173 |
| strings, 1 in 40 deleted | 111 | 113 | 108 | 126 | 134 | 121 | 168 |
| strings, 1 in 400 deleted | 117 | 109 | 114 | 126 | 135 | 130 | 170 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| current (again) | -0 | +6 (UTF-8, Greek) | -8 (strings, 1 in 400 deleted) |
| shift window | -2 | +11 (UTF-8, Greek) | -24 (errors, 3 in all) |
| runs 1 | +9 | +19 (UTF-8, Greek) | -2 (lines, 1 in 100 kept) |
| runs 2 | +10 | +23 (strings, 1 in 40 deleted) | -0 (lines, 1 in 100 kept) |
| full | +4 | +13 (UTF-8, Greek) | -25 (errors, 3 in all) |

## AVX2, 8 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift window | runs 1 | runs 2 | full | reference |
|---|---|---|---|---|---|---|---|
| lines, 1 in 10 kept | 173 | 184 | 176 | 153 | 161 | 106 | 169 |
| UTF-8, French | 360 | 353 | 326 | 354 | 364 | 346 | 171 |
| UTF-8, Greek | 336 | 323 | 321 | 333 | 357 | 342 | 166 |
| UTF-8, Chinese | 338 | 339 | 331 | 357 | 340 | 313 | 165 |
| errors, 3 in all | 138 | 142 | 83 | 143 | 141 | 77 | 176 |
| lines, 1 in 100 kept | 48 | 46 | 49 | 44 | 46 | 47 | 162 |
| strings, 1 in 40 deleted | 326 | 332 | 337 | 363 | 366 | 340 | 168 |
| strings, 1 in 400 deleted | 309 | 313 | 323 | 321 | 310 | 240 | 167 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| current (again) | +0 | +11 (lines, 1 in 10 kept) | -14 (UTF-8, Greek) |
| shift window | -10 | +14 (strings, 1 in 400 deleted) | -55 (errors, 3 in all) |
| runs 1 | +5 | +37 (strings, 1 in 40 deleted) | -20 (lines, 1 in 10 kept) |
| runs 2 | +7 | +40 (strings, 1 in 40 deleted) | -12 (lines, 1 in 10 kept) |
| full | -27 | +14 (strings, 1 in 40 deleted) | -69 (strings, 1 in 400 deleted) |

## AVX2, 21 bit streams: cycles per 512 positions

| Mask | current | current (again) | shift window | runs 1 | runs 2 | full | reference |
|---|---|---|---|---|---|---|---|
| lines, 1 in 10 kept | 338 | 347 | 344 | 261 | 284 | 132 | 173 |
| UTF-8, French | 762 | 739 | 785 | 777 | 801 | 784 | 175 |
| UTF-8, Greek | 760 | 769 | 721 | 730 | 772 | 710 | 170 |
| UTF-8, Chinese | 754 | 754 | 752 | 800 | 773 | 703 | 169 |
| errors, 3 in all | 255 | 264 | 145 | 252 | 251 | 155 | 157 |
| lines, 1 in 100 kept | 62 | 62 | 61 | 53 | 58 | 45 | 157 |
| strings, 1 in 40 deleted | 720 | 722 | 728 | 761 | 739 | 715 | 155 |
| strings, 1 in 400 deleted | 629 | 603 | 592 | 606 | 596 | 361 | 163 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| current (again) | -3 | +9 (UTF-8, Greek) | -26 (strings, 1 in 400 deleted) |
| shift window | -19 | +23 (UTF-8, French) | -111 (errors, 3 in all) |
| runs 1 | -5 | +46 (UTF-8, Chinese) | -77 (lines, 1 in 10 kept) |
| runs 2 | -1 | +39 (UTF-8, French) | -54 (lines, 1 in 10 kept) |
| full | -85 | +21 (UTF-8, French) | -269 (strings, 1 in 400 deleted) |

# The join of the fields by words

Written on 2026-12-26 with `--size 2000000 --repeat 7`.  "current" has none of the optional modes and joins the fields
in vectors; the other two are the defaults of that day with one and the other join.  The machine was
not steady: compare the columns of a row, not the rows.

## AVX2, 1 bit streams: cycles per 512 positions

| Mask | current | default vector | default words | reference |
|---|---|---|---|---|
| random, half 1s | 110 | 107 | 65 | 174 |
| runs, mean 32 | 124 | 114 | 70 | 188 |
| runs, mean 128 | 126 | 124 | 100 | 173 |
| runs, mean 512 | 135 | 110 | 85 | 217 |
| 1 in 1000 deleted | 123 | 110 | 61 | 179 |
| 1 in 100 kept | 101 | 108 | 110 | 206 |
| 1 in 1000 kept | 47 | 49 | 49 | 170 |
| lines, 1 in 10 kept | 76 | 75 | 73 | 171 |
| UTF-8, French | 112 | 111 | 58 | 167 |
| UTF-8, Greek | 112 | 108 | 55 | 166 |
| UTF-8, Chinese | 103 | 102 | 54 | 169 |
| errors, 3 in all | 74 | 24 | 26 | 166 |
| strings, 1 in 40 deleted | 104 | 105 | 55 | 173 |
| strings, 1 in 400 deleted | 122 | 109 | 50 | 163 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default vector | -8 | +8 (1 in 100 kept) | -50 (errors, 3 in all) |
| default words | -40 | +9 (1 in 100 kept) | -71 (strings, 1 in 400 deleted) |

## AVX2, 2 bit streams: cycles per 512 positions

| Mask | current | default vector | default words | reference |
|---|---|---|---|---|
| random, half 1s | 142 | 158 | 84 | 167 |
| runs, mean 32 | 157 | 160 | 95 | 165 |
| runs, mean 128 | 152 | 153 | 112 | 173 |
| runs, mean 512 | 128 | 132 | 93 | 161 |
| 1 in 1000 deleted | 149 | 145 | 82 | 171 |
| 1 in 100 kept | 141 | 134 | 116 | 157 |
| 1 in 1000 kept | 50 | 53 | 48 | 160 |
| lines, 1 in 10 kept | 83 | 84 | 72 | 169 |
| UTF-8, French | 165 | 173 | 86 | 170 |
| UTF-8, Greek | 147 | 152 | 85 | 180 |
| UTF-8, Chinese | 145 | 143 | 73 | 166 |
| errors, 3 in all | 110 | 38 | 35 | 180 |
| strings, 1 in 40 deleted | 150 | 152 | 87 | 171 |
| strings, 1 in 400 deleted | 142 | 152 | 78 | 176 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default vector | -2 | +15 (random, half 1s) | -72 (errors, 3 in all) |
| default words | -51 | -1 (1 in 1000 kept) | -80 (UTF-8, French) |

## AVX2, 4 bit streams: cycles per 512 positions

| Mask | current | default vector | default words | reference |
|---|---|---|---|---|
| random, half 1s | 225 | 242 | 146 | 172 |
| runs, mean 32 | 222 | 245 | 149 | 161 |
| runs, mean 128 | 217 | 218 | 140 | 168 |
| runs, mean 512 | 173 | 171 | 119 | 169 |
| 1 in 1000 deleted | 201 | 203 | 127 | 171 |
| 1 in 100 kept | 214 | 203 | 142 | 157 |
| 1 in 1000 kept | 82 | 90 | 67 | 169 |
| lines, 1 in 10 kept | 133 | 124 | 98 | 176 |
| UTF-8, French | 230 | 236 | 128 | 179 |
| UTF-8, Greek | 221 | 234 | 121 | 175 |
| UTF-8, Chinese | 222 | 233 | 141 | 184 |
| errors, 3 in all | 156 | 59 | 61 | 174 |
| strings, 1 in 40 deleted | 237 | 224 | 130 | 176 |
| strings, 1 in 400 deleted | 225 | 205 | 134 | 178 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default vector | -5 | +24 (runs, mean 32) | -97 (errors, 3 in all) |
| default words | -75 | -15 (1 in 1000 kept) | -107 (strings, 1 in 40 deleted) |

## AVX2, 8 bit streams: cycles per 512 positions

| Mask | current | default vector | default words | reference |
|---|---|---|---|---|
| random, half 1s | 348 | 372 | 237 | 199 |
| runs, mean 32 | 344 | 357 | 231 | 208 |
| runs, mean 128 | 361 | 303 | 256 | 189 |
| runs, mean 512 | 251 | 147 | 170 | 197 |
| 1 in 1000 deleted | 371 | 246 | 220 | 244 |
| 1 in 100 kept | 337 | 332 | 229 | 192 |
| 1 in 1000 kept | 118 | 86 | 100 | 197 |
| lines, 1 in 10 kept | 191 | 120 | 109 | 190 |
| UTF-8, French | 367 | 330 | 217 | 193 |
| UTF-8, Greek | 346 | 346 | 216 | 207 |
| UTF-8, Chinese | 360 | 348 | 233 | 172 |
| errors, 3 in all | 225 | 124 | 110 | 181 |
| strings, 1 in 40 deleted | 387 | 441 | 245 | 176 |
| strings, 1 in 400 deleted | 343 | 266 | 270 | 201 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default vector | -38 | +53 (strings, 1 in 40 deleted) | -124 (1 in 1000 deleted) |
| default words | -108 | -18 (1 in 1000 kept) | -151 (1 in 1000 deleted) |

## AVX2, 21 bit streams: cycles per 512 positions

| Mask | current | default vector | default words | reference |
|---|---|---|---|---|
| random, half 1s | 801 | 820 | 730 | 195 |
| runs, mean 32 | 762 | 763 | 570 | 199 |
| runs, mean 128 | 740 | 365 | 342 | 186 |
| runs, mean 512 | 564 | 211 | 235 | 174 |
| 1 in 1000 deleted | 700 | 370 | 322 | 222 |
| 1 in 100 kept | 714 | 685 | 441 | 180 |
| 1 in 1000 kept | 210 | 109 | 108 | 167 |
| lines, 1 in 10 kept | 348 | 141 | 148 | 191 |
| UTF-8, French | 843 | 821 | 741 | 214 |
| UTF-8, Greek | 819 | 857 | 576 | 194 |
| UTF-8, Chinese | 788 | 761 | 496 | 171 |
| errors, 3 in all | 418 | 194 | 194 | 192 |
| strings, 1 in 40 deleted | 755 | 777 | 524 | 173 |
| strings, 1 in 400 deleted | 627 | 376 | 372 | 176 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default vector | -131 | +38 (UTF-8, Greek) | -376 (runs, mean 128) |
| default words | -235 | -71 (random, half 1s) | -399 (runs, mean 128) |

## AVX-512, 1 bit streams: cycles per 512 positions

| Mask | current | default vector | default words | reference |
|---|---|---|---|---|
| random, half 1s | 56 | 58 | 70 | 177 |
| runs, mean 32 | 75 | 69 | 93 | 206 |
| runs, mean 128 | 76 | 82 | 115 | 221 |
| runs, mean 512 | 66 | 60 | 94 | 210 |
| 1 in 1000 deleted | 71 | 64 | 66 | 187 |
| 1 in 100 kept | 55 | 57 | 135 | 176 |
| 1 in 1000 kept | 47 | 44 | 47 | 193 |
| lines, 1 in 10 kept | 59 | 46 | 68 | 225 |
| UTF-8, French | 57 | 57 | 61 | 182 |
| UTF-8, Greek | 61 | 68 | 52 | 175 |
| UTF-8, Chinese | 56 | 53 | 59 | 174 |
| errors, 3 in all | 36 | 17 | 18 | 173 |
| strings, 1 in 40 deleted | 55 | 58 | 53 | 175 |
| strings, 1 in 400 deleted | 52 | 59 | 49 | 164 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default vector | -2 | +7 (UTF-8, Greek) | -19 (errors, 3 in all) |
| default words | +11 | +80 (1 in 100 kept) | -19 (errors, 3 in all) |

## AVX-512, 2 bit streams: cycles per 512 positions

| Mask | current | default vector | default words | reference |
|---|---|---|---|---|
| random, half 1s | 76 | 77 | 80 | 157 |
| runs, mean 32 | 85 | 79 | 89 | 169 |
| runs, mean 128 | 78 | 79 | 114 | 170 |
| runs, mean 512 | 75 | 78 | 92 | 167 |
| 1 in 1000 deleted | 75 | 73 | 73 | 172 |
| 1 in 100 kept | 66 | 66 | 128 | 160 |
| 1 in 1000 kept | 48 | 45 | 47 | 177 |
| lines, 1 in 10 kept | 55 | 54 | 70 | 172 |
| UTF-8, French | 73 | 82 | 87 | 183 |
| UTF-8, Greek | 76 | 82 | 80 | 174 |
| UTF-8, Chinese | 67 | 69 | 72 | 179 |
| errors, 3 in all | 53 | 28 | 25 | 164 |
| strings, 1 in 40 deleted | 78 | 78 | 78 | 169 |
| strings, 1 in 400 deleted | 72 | 80 | 71 | 173 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default vector | -1 | +9 (strings, 1 in 400 deleted) | -25 (errors, 3 in all) |
| default words | +9 | +62 (1 in 100 kept) | -27 (errors, 3 in all) |

## AVX-512, 4 bit streams: cycles per 512 positions

| Mask | current | default vector | default words | reference |
|---|---|---|---|---|
| random, half 1s | 114 | 110 | 117 | 167 |
| runs, mean 32 | 118 | 116 | 138 | 171 |
| runs, mean 128 | 115 | 108 | 144 | 169 |
| runs, mean 512 | 98 | 95 | 122 | 171 |
| 1 in 1000 deleted | 118 | 101 | 109 | 173 |
| 1 in 100 kept | 102 | 100 | 148 | 162 |
| 1 in 1000 kept | 62 | 69 | 62 | 171 |
| lines, 1 in 10 kept | 80 | 79 | 83 | 158 |
| UTF-8, French | 103 | 97 | 106 | 162 |
| UTF-8, Greek | 103 | 98 | 111 | 176 |
| UTF-8, Chinese | 103 | 103 | 114 | 169 |
| errors, 3 in all | 79 | 42 | 41 | 167 |
| strings, 1 in 40 deleted | 102 | 102 | 111 | 164 |
| strings, 1 in 400 deleted | 101 | 110 | 123 | 161 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default vector | -5 | +9 (strings, 1 in 400 deleted) | -37 (errors, 3 in all) |
| default words | +9 | +46 (1 in 100 kept) | -37 (errors, 3 in all) |

## AVX-512, 8 bit streams: cycles per 512 positions

| Mask | current | default vector | default words | reference |
|---|---|---|---|---|
| random, half 1s | 166 | 159 | 174 | 171 |
| runs, mean 32 | 165 | 173 | 181 | 155 |
| runs, mean 128 | 162 | 170 | 162 | 159 |
| runs, mean 512 | 128 | 89 | 90 | 164 |
| 1 in 1000 deleted | 149 | 117 | 113 | 170 |
| 1 in 100 kept | 146 | 145 | 198 | 154 |
| 1 in 1000 kept | 81 | 51 | 48 | 161 |
| lines, 1 in 10 kept | 115 | 78 | 72 | 159 |
| UTF-8, French | 159 | 163 | 177 | 159 |
| UTF-8, Greek | 159 | 150 | 168 | 164 |
| UTF-8, Chinese | 164 | 153 | 157 | 166 |
| errors, 3 in all | 107 | 60 | 63 | 157 |
| strings, 1 in 40 deleted | 152 | 151 | 177 | 166 |
| strings, 1 in 400 deleted | 155 | 153 | 150 | 158 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| default vector | -14 | +9 (runs, mean 32) | -48 (errors, 3 in all) |
| default words | -6 | +52 (1 in 100 kept) | -45 (errors, 3 in all) |

# Elements of 8 and 16 bits by a table

Written on 2026-12-26 with `--size 1000000 --repeat 7 --widths 8,16`.  "table" also copies blocks of all 1s.
The reference varied from 173 to 234.

## AVX-512, i8: cycles per 512 positions

| Mask | current | by packs | copy blocks | table | reference |
|---|---|---|---|---|---|
| random, half 1s | 88 | 93 | 87 | 133 | 190 |
| runs, mean 8 | 75 | 76 | 77 | 116 | 211 |
| runs, mean 128 | 87 | 79 | 92 | 141 | 195 |
| 1 in 100 kept | 72 | 56 | 75 | 125 | 186 |
| 1 in 1000 kept | 37 | 37 | 37 | 70 | 184 |
| lines, 1 in 10 kept | 61 | 53 | 60 | 106 | 185 |
| UTF-8, French | 66 | 67 | 66 | 126 | 176 |
| UTF-8, Greek | 76 | 73 | 74 | 120 | 181 |
| errors, 3 in all | 89 | 90 | 83 | 90 | 180 |
| strings, 1 in 40 deleted | 65 | 64 | 63 | 108 | 177 |
| strings, 1 in 400 deleted | 82 | 81 | 85 | 119 | 173 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| by packs | -2 | +5 (random, half 1s) | -16 (1 in 100 kept) |
| copy blocks | +0 | +5 (runs, mean 128) | -6 (errors, 3 in all) |
| table | +42 | +60 (UTF-8, French) | +1 (errors, 3 in all) |

## AVX-512, i16: cycles per 512 positions

| Mask | current | by packs | copy blocks | table | reference |
|---|---|---|---|---|---|
| random, half 1s | 119 | 120 | 116 | 130 | 183 |
| runs, mean 8 | 121 | 123 | 122 | 147 | 181 |
| runs, mean 128 | 82 | 100 | 84 | 129 | 180 |
| 1 in 100 kept | 49 | 51 | 48 | 107 | 202 |
| 1 in 1000 kept | 30 | 47 | 31 | 66 | 187 |
| lines, 1 in 10 kept | 43 | 52 | 45 | 84 | 176 |
| UTF-8, French | 116 | 114 | 113 | 146 | 179 |
| UTF-8, Greek | 119 | 127 | 120 | 137 | 175 |
| errors, 3 in all | 110 | 111 | 112 | 109 | 190 |
| strings, 1 in 40 deleted | 109 | 112 | 107 | 145 | 189 |
| strings, 1 in 400 deleted | 105 | 122 | 113 | 142 | 188 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| by packs | +7 | +18 (runs, mean 128) | -2 (UTF-8, French) |
| copy blocks | +1 | +8 (strings, 1 in 400 deleted) | -3 (UTF-8, French) |
| table | +31 | +58 (1 in 100 kept) | -2 (errors, 3 in all) |

## AVX2, i8: cycles per 512 positions

| Mask | current | by packs | copy blocks | table | reference |
|---|---|---|---|---|---|
| random, half 1s | 1045 | 1017 | 1077 | 131 | 190 |
| runs, mean 8 | 1076 | 1077 | 1127 | 127 | 199 |
| runs, mean 128 | 347 | 601 | 333 | 114 | 192 |
| 1 in 100 kept | 338 | 895 | 350 | 108 | 184 |
| 1 in 1000 kept | 65 | 802 | 64 | 58 | 195 |
| lines, 1 in 10 kept | 144 | 767 | 151 | 89 | 193 |
| UTF-8, French | 801 | 769 | 800 | 117 | 179 |
| UTF-8, Greek | 1040 | 986 | 1070 | 115 | 191 |
| errors, 3 in all | 218 | 233 | 95 | 87 | 186 |
| strings, 1 in 40 deleted | 770 | 735 | 771 | 117 | 204 |
| strings, 1 in 400 deleted | 331 | 280 | 244 | 133 | 188 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| by packs | +181 | +737 (1 in 1000 kept) | -54 (UTF-8, Greek) |
| copy blocks | -8 | +51 (runs, mean 8) | -122 (errors, 3 in all) |
| table | -452 | -6 (1 in 1000 kept) | -949 (runs, mean 8) |

## AVX2, i16: cycles per 512 positions

| Mask | current | by packs | copy blocks | table | reference |
|---|---|---|---|---|---|
| random, half 1s | 1252 | 1292 | 1273 | 141 | 181 |
| runs, mean 8 | 1297 | 1264 | 1230 | 141 | 213 |
| runs, mean 128 | 446 | 744 | 467 | 167 | 202 |
| 1 in 100 kept | 264 | 945 | 272 | 113 | 183 |
| 1 in 1000 kept | 52 | 892 | 55 | 51 | 192 |
| lines, 1 in 10 kept | 131 | 851 | 134 | 79 | 194 |
| UTF-8, French | 1040 | 982 | 1012 | 144 | 208 |
| UTF-8, Greek | 1274 | 1276 | 1296 | 150 | 200 |
| errors, 3 in all | 556 | 563 | 119 | 114 | 213 |
| strings, 1 in 40 deleted | 891 | 893 | 948 | 177 | 229 |
| strings, 1 in 400 deleted | 598 | 603 | 369 | 137 | 198 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| by packs | +228 | +840 (1 in 1000 kept) | -58 (UTF-8, French) |
| copy blocks | -57 | +57 (strings, 1 in 40 deleted) | -438 (errors, 3 in all) |
| table | -581 | -1 (1 in 1000 kept) | -1156 (runs, mean 8) |

## AVX2 without BMI2, i8: cycles per 512 positions

| Mask | current | by packs | copy blocks | table | reference |
|---|---|---|---|---|---|
| random, half 1s | 777 | 806 | 444 | 131 | 184 |
| runs, mean 8 | 765 | 799 | 385 | 165 | 197 |
| runs, mean 128 | 489 | 751 | 255 | 144 | 206 |
| 1 in 100 kept | 249 | 790 | 159 | 143 | 204 |
| 1 in 1000 kept | 48 | 809 | 47 | 59 | 234 |
| lines, 1 in 10 kept | 143 | 764 | 120 | 116 | 205 |
| UTF-8, French | 776 | 796 | 378 | 153 | 208 |
| UTF-8, Greek | 734 | 794 | 404 | 117 | 209 |
| errors, 3 in all | 811 | 837 | 109 | 96 | 196 |
| strings, 1 in 40 deleted | 774 | 807 | 387 | 120 | 193 |
| strings, 1 in 400 deleted | 788 | 814 | 257 | 133 | 198 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| by packs | +219 | +761 (1 in 1000 kept) | +20 (UTF-8, French) |
| copy blocks | -310 | -1 (1 in 1000 kept) | -702 (errors, 3 in all) |
| table | -453 | +11 (1 in 1000 kept) | -715 (errors, 3 in all) |

## AVX2 without BMI2, i16: cycles per 512 positions

| Mask | current | by packs | copy blocks | table | reference |
|---|---|---|---|---|---|
| random, half 1s | 648 | 571 | 598 | 141 | 210 |
| runs, mean 8 | 545 | 599 | 549 | 155 | 190 |
| runs, mean 128 | 368 | 540 | 348 | 138 | 188 |
| 1 in 100 kept | 125 | 601 | 120 | 125 | 198 |
| 1 in 1000 kept | 39 | 558 | 38 | 52 | 195 |
| lines, 1 in 10 kept | 104 | 576 | 124 | 76 | 211 |
| UTF-8, French | 618 | 616 | 616 | 144 | 197 |
| UTF-8, Greek | 628 | 579 | 619 | 143 | 188 |
| errors, 3 in all | 642 | 572 | 121 | 119 | 184 |
| strings, 1 in 40 deleted | 615 | 583 | 608 | 146 | 195 |
| strings, 1 in 400 deleted | 606 | 585 | 336 | 137 | 195 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| by packs | +131 | +519 (1 in 1000 kept) | -77 (random, half 1s) |
| copy blocks | -78 | +20 (lines, 1 in 10 kept) | -522 (errors, 3 in all) |
| table | -324 | +13 (1 in 1000 kept) | -523 (errors, 3 in all) |
