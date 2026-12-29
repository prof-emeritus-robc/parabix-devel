# ReDoS regular expression examples from the literature

Compiled 2026-12-28. Every regular expression that the sources below cite as a ReDoS example (plus the fixed versions and non-vulnerable contrast cases they print beside them), each with where it appears and the attack string the source gives.

- **Unique patterns:** 461 (359 vulnerable, 73 fixed or repaired versions, 29 contrast/illustrative or schematic)
- **Citations:** 520 (a pattern cited by several sources is listed once with every source)
- **Sources:** 41 (papers, advisories, incident reports, tutorials)
- **Machine-readable copies:** `redos-examples.json` (one object per pattern) and `redos-examples.tsv` (one row per citation).

## How to read this file

- Patterns are given as the source prints them, without delimiters or flags (flags are noted). Nothing was corrected except where the note on an entry says so.
- Most sources were read through PDF text extraction, which can drop or insert characters (spaces, `|`, `*`, quotes). Where that happened, the entry's note says so and gives the reading used; such entries should be checked against the original before being relied on byte-for-byte.
- **Role** is `vulnerable` (cited as super-linear), `fixed` (a repair/safe rewrite printed by the source), or `other` (non-vulnerable contrast example or schema).
- Vulnerability kinds use each source's own terms: exponential/polynomial; NQ (nested quantifiers), EOD/QOD (overlapping disjunction), EOA/QOA/POA (overlapping adjacency), SLQ (starting with large quantifier), IDA/EDA (infinite/exponential degree of ambiguity), counting (bounded repetition blow-up in non-backtracking engines).

## Sources

1. Adar Weidman et al., "Regular expression Denial of Service - ReDoS", OWASP Community attack page (undated; read 2026-12-28). https://owasp.org/www-community/attacks/Regular_expression_Denial_of_Service_-_ReDoS
2. Alex Roichman and Adar Weidman, "Regular Expression Denial of Service (ReDoS) Revisited", OWASP Israel conference slides, 2009. https://wiki.owasp.org/images/2/23/OWASP_IL_2009_ReDoS.pdf
3. Wikipedia contributors, "ReDoS", Wikipedia (read 2026-12-28). https://en.wikipedia.org/wiki/ReDoS
4. Masudul Hasan Masud Bhuiyan, Berk Çakar, Ethan H. Burmane, James C. Davis, Cristian-Alexandru Staicu, "SoK: A Literature and Engineering Review of Regular Expression Denial of Service (ReDoS)", arXiv:2406.11618 (v4; ACM AsiaCCS 2025). https://arxiv.org/abs/2406.11618
5. James C. Davis, Christy A. Coghlan, Francisco Servant, Dongyoon Lee, "The Impact of Regular Expression Denial of Service (ReDoS) in Practice: An Empirical Study at the Ecosystem Scale", ESEC/FSE 2018. https://par.nsf.gov/servlets/purl/10105720
6. Cristian-Alexandru Staicu and Michael Pradel, "Freezing the Web: A Study of ReDoS Vulnerabilities in JavaScript-based Web Servers", USENIX Security 2018. https://www.usenix.org/conference/usenixsecurity18/presentation/staicu
7. John Graham-Cumming, "Details of the Cloudflare outage on July 2, 2019", Cloudflare blog, 2019-07-12. https://blog.cloudflare.com/details-of-the-cloudflare-outage-on-july-2-2019
8. Stack Exchange, "Outage Postmortem - July 20, 2016" (stackstatus.net), as quoted by Michael Tsai, "This Regular Expression Has Been Replaced With a Substring Function", 2016-07-21. https://mjtsai.com/blog/2016/07/21/this-regular-expression-has-been-replaced-with-a-substring-function — Original postmortem: http://stackstatus.net/post/147710624694/outage-postmortem-july-20-2016 (not opened)
9. Valentin Wüstholz, Oswaldo Olivo, Marijn J. H. Heule, Isil Dillig, "Static Detection of DoS Vulnerabilities in Programs that Use Regular Expressions" (Rexploiter), TACAS 2017; extended version arXiv:1701.04045. https://arxiv.org/abs/1701.04045
10. Sk Adnan Hassan, Zainab Aamir, Dongyoon Lee, James C. Davis, Francisco Servant, "Improving Developers' Understanding of Regex Denial of Service Tools through Anti-Patterns and Fix Strategies", IEEE S&P 2023 (arXiv:2212.07979). https://arxiv.org/abs/2212.07979
11. James Kirrage, Asiri Rathnayake, Hayo Thielecke, "Static Analysis for Regular Expression Denial-of-Service Attacks" (RXXR), NSS 2013, arXiv:1301.0849. https://arxiv.org/abs/1301.0849
12. N'Zolieh Ismaël Mahassadi, Raphaël Khoury, Justin Vallé, Abdelwahab Hamou-Lhadj, "An Empirical Analysis of ReDoS Vulnerabilities and ReDoS Detection Tools", arXiv:2609.10294, 2026. https://arxiv.org/abs/2609.10294
13. Yichen Liu, Berk Çakar, Aman Agrawal, Minseok Seo, James C. Davis, Dongyoon Lee, "Regular Expression Denial of Service Induced by Backreferences", arXiv:2602.21459, 2026. https://arxiv.org/abs/2602.21459
14. Yeting Li, Zixuan Chen, Jialun Cao, Zhiwu Xu, Qiancheng Peng, Haiming Chen, Liyuan Chen, Shing-Chi Cheung, "ReDoSHunter: A Combined Static and Dynamic Approach for Regular Expression DoS Detection", USENIX Security 2021. https://www.usenix.org/conference/usenixsecurity21/presentation/li-yeting
15. Yinxi Liu, Mingxue Zhang, Wei Meng, "Revealer: Detecting and Exploiting Regular Expression Denial-of-Service Vulnerabilities", IEEE S&P 2021. https://seclab.cse.cuhk.edu.hk/papers/sp21_redos.pdf
16. Robert McLaughlin, Fabio Pagani, Noah Spahn, Christopher Kruegel, Giovanni Vigna, "Regulator: Dynamic Analysis to Detect ReDoS", USENIX Security 2022. https://par.nsf.gov/servlets/purl/10463580
17. Yeting Li, Yecheng Sun, Zhiwu Xu, Jialun Cao, Yuekang Li, Rongchen Li, Haiming Chen, Shing-Chi Cheung, Yang Liu, Yang Xiao, "RegexScalpel: Regular Expression Denial of Service (ReDoS) Defense by Localize-and-Fix", USENIX Security 2022. https://www.usenix.org/conference/usenixsecurity22/presentation/li-yeting
18. Tachio Terauchi, "Notes on a claim made by Li et al. USENIX Security 2022", web note, 2022-08-30. https://terauchi.w.waseda.jp/papers/remedy_note.html
19. Martin Berglund, Frank Drewes, Brink van der Merwe, "Analyzing Catastrophic Backtracking Behavior in Practical Regular Expression Matching", AFL 2014 (EPTCS 151), arXiv:1405.5599. https://arxiv.org/abs/1405.5599
20. Shangzhi Xu, Ziqi Ding, Xiao Cheng, Yuekang Li, Nan Sun, Benjamin Turnbull, Shuangxiang Kan, Siqi Ma, "PUFFERDOS: Efficient and Effective Attack String Generation for Regular Expression Denial of Service Vulnerabilities", arXiv:2606.19654, 2026. https://arxiv.org/abs/2606.19654
21. James C. Davis, Francisco Servant, Dongyoon Lee, "Using Selective Memoization to Defeat Regular Expression Denial of Service (ReDoS)", IEEE S&P 2021. https://www3.cs.stonybrook.edu/~dongyoon/papers/SP-21-Memoization.pdf
22. Efe Barlas, Xin Du, James C. Davis, "Exploiting Input Sanitization for Regex Denial of Service", ICSE 2022, arXiv:2303.01996. https://arxiv.org/abs/2303.01996 — Measured regexes from web services are anonymized; the ~1850 regexes are in the Zenodo artifact (10.5281/zenodo.5916441), not opened.
23. Vickie Li, "Attacking Evil Regex: Understanding Regular Expression Denial of Service Attacks (ReDoS)", Okta Security blog, April 2020. https://sec.okta.com/articles/2020/04/attacking-evil-regex-understanding-regular-expression-denial-service
24. Lenka Turoňová, Lukáš Holík, Ivan Homoliak, Ondřej Lengál, Margus Veanes, Tomáš Vojnar, "Counting in Regexes Considered Harmful: Exposing ReDoS Vulnerability of Nonbacktracking Matchers", USENIX Security 2022. https://www.usenix.org/conference/usenixsecurity22/presentation/turonova — Attacks on non-backtracking (automaton) matchers via bounded repetition (counting). Read from the authors' PDF at ondrik.github.io.
25. Jan Goyvaerts, "Runaway Regular Expressions: Catastrophic Backtracking", Regular-Expressions.info (read 2026-12-28). https://www.regular-expressions.info/catastrophic.html
26. Jan Goyvaerts, "Preventing Regular Expression Denial of Service (ReDoS)", Regular-Expressions.info (read 2026-12-28). https://www.regular-expressions.info/redos.html
27. Ilya Kantor, "Catastrophic backtracking", The Modern JavaScript Tutorial (javascript.info) (read 2026-12-28). https://javascript.info/regexp-catastrophic-backtracking
28. MITRE, "CWE-1333: Inefficient Regular Expression Complexity", Common Weakness Enumeration (read 2026-12-28). https://cwe.mitre.org/data/definitions/1333.html — Observed Examples list CVE-2020-5243, CVE-2021-21317, CVE-2019-16215, CVE-2019-6785, CVE-2019-12041, CVE-2015-8315, CVE-2015-8854, CVE-2017-16021 without regex text.
29. Tim Kadlec, "ReDoS and Catastrophic Backtracking", Snyk blog, 2017-01-17. https://snyk.io/blog/redos-and-catastrophic-backtracking/
30. James C. Davis, Louis G. Michael IV, Christy A. Coghlan, Francisco Servant, Dongyoon Lee, "Why Aren't Regular Expressions a Lingua Franca? An Empirical Study on the Re-use and Portability of Regular Expressions", ESEC/FSE 2019, arXiv:2105.04397. https://arxiv.org/abs/2105.04397 — Only the ReDoS examples (§7.2) are listed; the semantic-portability examples of Table 4 are not ReDoS and are left out.
31. Nariyoshi Chida and Tachio Terauchi, "Repairing DoS Vulnerability of Real-World Regexes" (REMEDY), IEEE S&P 2022, arXiv:2010.12450. https://arxiv.org/abs/2010.12450 — The paper writes · for any character, ∗ for star, ˆ for negation, and subscripts on capture groups; converted here to standard regex syntax.
32. Xinyi Wang, Cen Zhang, Yeting Li, Zhiwu Xu, Shuailin Huang, Yi Liu, Yican Yao, Yang Xiao, Yanyan Zou, Yang Liu, Wei Huo, "Effective ReDoS Detection by Principled Vulnerability Modeling and Exploit Generation" (RENGAR), IEEE S&P 2023. https://cenzhang.github.io/files/pubs/2023-ieeesp-rengar.pdf
33. Sicheol Sung, Joonghyuk Hahn, Yo-Sub Han, "Repairing Regex Vulnerabilities via Localization-Guided Instructions", arXiv:2510.09037, 2025. https://arxiv.org/abs/2510.09037
34. Weihao Su, Hong Huang, Rongchen Li, Haiming Chen, Tingjian Ge, "Towards an Effective Method of ReDoS Detection for Non-backtracking Engines" (EvilStrGen), USENIX Security 2024. https://www.usenix.org/system/files/usenixsecurity24-su-weihao.pdf — Targets non-backtracking engines (RE2, Go, Rust, .NET NonBacktracking, Hyperscan).
35. Randy Smith, Cristian Estan, Somesh Jha, "Backtracking Algorithmic Complexity Attacks Against a NIDS", ACSAC 2006 (UW-Madison TR #1561). https://research.cs.wisc.edu/techreports/2006/TR1561.pdf — Attacks backtracking over Snort rule predicates (content + pcre), not a single regex. Also discusses rule sid:2087 (SMTP From comment overflow): content:"From|3A|"; content:"<><>...<>",relative; content:"|28|",relative; content:"|29|",relative — 1,500x slowdown with a 'blocked' payload.
36. Asiri Rathnayake and Hayo Thielecke, "Static Analysis for Regular Expression Exponential Runtime via Substructural Logics" (RXXR2), arXiv:1405.7058, 2014. https://arxiv.org/abs/1405.7058
37. Francesco Parolini and Antoine Miné, "Sound Static Analysis of Regular Expressions for Vulnerabilities to Denial of Service Attacks", TASE 2022 (extended preprint). https://parof.github.io/assets/pdfs/Parolini_ReDoS_Static_Analysis_Preprint_Extended.pdf
38. Mohammed Latif Siddiq, Jiahao Zhang, Joanna C. S. Santos, "Understanding Regular Expression Denial of Service (ReDoS): Insights from LLM-Generated Regexes and Developer Forums", ICPC 2024. https://lsiddiqsunny.github.io/public/ReDOS_Study.pdf — The paper prints no individual LLM-generated or forum regexes; only the illustrative examples below.
39. Zhihao Bai, Ke Wang, Hang Zhu, Yinzhi Cao, Xin Jin, "Runtime Recovery of Web Applications under Zero-Day ReDoS Attacks" (RegexNet), IEEE S&P 2021. https://hzhu1.github.io/files/SP21_RegexNet.pdf
40. Russ Cox, "Regular Expression Matching Can Be Simple And Fast (but is slow in Java, Perl, PHP, Python, Ruby, ...)", January 2007. https://swtch.com/~rsc/regexp/regexp1.html
41. Scott A. Crosby, "Denial of Service through Regular Expressions", work-in-progress talk, 12th USENIX Security Symposium, 2003. https://www.usenix.org/conference/12th-usenix-security-symposium/denial-service-through-regular-expressions — Earliest academic mention of ReDoS; the abstract page gives no regex examples.

## Sources searched but not read

- Shen et al., "ReScue: Crafting Regular Expression DoS Attacks", ASE 2018: no open copy found (ReScue-generated attack strings appear via RegexNet).
- Weideman et al., "Analyzing Matching Time Behavior of Backtracking Regular Expression Matchers by Using Ambiguity of NFA", CIAA 2016, and N. Weideman, "Static Analysis of Regular Expressions", MSc thesis, Stellenbosch 2017: paywalled / no direct PDF link reached.
- van der Merwe, Weideman, Berglund, "Turning Evil Regexes Harmless", SAICSIT 2017: no open copy reached (the NSF repository copy could not be fetched).
- Kluban et al. (exploitable JavaScript functions, 2022/2024): no open copy found.
- Stack Exchange's own July 20, 2016 postmortem on stackstatus.net: the site did not respond; the regex is taken from a page that quotes it.
- J. C. Davis, "On the Impact and Defeat of Regular Expression Denial of Service", PhD dissertation, Virginia Tech 2020: not read (it collects his papers, which are included).
- Barlas et al.'s ~1,850 measured web-service regexes and the Davis et al. ecosystem ReDoS datasets are in Zenodo artifacts and were not downloaded; only the regexes printed in the papers are listed.
- CVE/Snyk/GitHub advisories were not opened one by one; their regexes appear where a paper prints them (CWE-1333 lists eight CVEs without regex text).

## Patterns

### R001 · vulnerable · JavaScript

```
^(a+)+$
```

- [1] The problematic Regex naive algorithm; kind: exponential, nested quantifier; attack: `aaaaX, aaaaaaaaaaaaaaaaX`
- [2] Client-side ReDoS (browser JavaScript); kind: exponential; attack: `aaaaaaaaaaaaaaaaaaaaab`; note: Written as new RegExp(/^(a+)+$/)
- [3] Rust regex crate code sample; kind: exponential; attack: `aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa!`
- [23] Evil Regexes; kind: exponential; attack: `aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa!`
- [38] §2.1 (NQ); kind: NQ, exponential; attack: `aaaaX (16 paths), aaaaaaaaaaaaaaaaX (65,536 paths)`

### R002 · vulnerable

```
(a+)+$
```

- [1] Evil Regex (examples); kind: exponential; attack: `aaaaaaaaaaaaaaaaaaaaaaaa!`
- [3] RE2 / Rust regex / .NET timeout code samples; kind: exponential; attack: `aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa! ; aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaX`
- [30] §7.2.1; kind: exponential

### R003 · vulnerable

```
([a-zA-Z]+)*$
```

- [1] Evil Regex (examples); kind: exponential; attack: `aaaaaaaaaaaaaaaaaaaaaaaa!`

### R004 · vulnerable

```
(a|aa)+$
```

- [1] Evil Regex (examples); kind: exponential; attack: `aaaaaaaaaaaaaaaaaaaaaaaa!`

### R005 · vulnerable

```
(a|a?)+$
```

- [1] Evil Regex (examples); kind: exponential; attack: `aaaaaaaaaaaaaaaaaaaaaaaa!`

### R006 · vulnerable

```
^([a-zA-Z0-9])(([\-.]|[_]+)?([a-zA-Z0-9]+))*(@){1}[a-z0-9]+[.]{1}(([a-z]{2,3})|([a-z]{2,3}[.]{1}[a-z]{2,3}))$
```

- [1] Vulnerable Regex in online repositories (RegExLib id=1757, email validation); kind: exponential; attack: `aaaaaaaaaaaaaaaaaaaaaaaa!`; note: Origin: RegExLib id=1757
- [3] Evil regexes (RegExLib id=1757, email); kind: exponential; attack: `aaaaaaaaaaaaaaaaaaaaaaaa!`

### R007 · vulnerable

```
^(([a-z])+.)+[A-Z]([a-z])+$
```

- [1] Vulnerable Regex in online repositories (OWASP Validation Regex Repository, Java Classname); kind: exponential; attack: `aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa!`; note: Origin: OWASP Validation Regex Repository; also used as the injected pattern in the 'ReDoS via Regex Injection' example
- [2] Real examples of ReDoS - OWASP Validation Regex Repository, Java Classname; kind: exponential; attack: `aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa!`
- [3] Evil regexes (OWASP Validation Regex Repository, Java classname); kind: exponential; attack: `aaaaaaaaaaaaaaaaaaaaaaaa!`

### R008 · other

```
a[ab]
```

- [2] Regex Complexity Example - Linear; kind: linear (contrast example); attack: `aaX`

### R009 · vulnerable

```
a*[ab]*
```

- [2] Regex Complexity Example - Quadratic; kind: polynomial (quadratic); attack: `aaX`

### R010 · vulnerable

```
a*[ab]*[ac]*
```

- [2] Regex Complexity Example - Cubic; kind: polynomial (cubic); attack: `aaX`

### R011 · vulnerable

```
(a*)*
```

- [2] Regex Complexity Example - Exponential; kind: exponential; attack: `aaX`
- [2] Evil Regex Patterns; kind: exponential; attack: `aaaaaaaaaaaX`
- [10] Theorem 3 example; kind: exponential; attack: `aaa...a`
- [19] §4.1 E1 example; kind: exponential (Thompson-style); none in Java-style construction; attack: `a^n b`
- [21] §X-A Perl super-linear cache; kind: exponential (protected by Perl's cache)
- [31] Example III.1 / IV.1 / §IV-A; kind: vulnerable, Ω(n!) per the paper's backtracking semantics; attack: `a^n b`
- [37] Example 2; §6.1; kind: exponential (missed by Rexploiter via Glushkov automaton); attack: `aa`
- [38] §3.2.1; kind: exponential

### R012 · vulnerable

```
(a+)+
```

- [2] Evil Regex Patterns; kind: exponential; attack: `aaaaaaaaaaaX`
- [5] §5.1.1 (star height example); kind: exponential, star height 2; attack: `pump a, mismatching suffix`
- [9] §1 Introduction; kind: exponential
- [10] Table 3, Star height > 1; kind: exponential (star height)

### R013 · vulnerable

```
(a|aa)+
```

- [2] Evil Regex Patterns; kind: exponential; attack: `aaaaaaaaaaaX`

### R014 · vulnerable

```
(a|a?)+
```

- [2] Evil Regex Patterns; kind: exponential; attack: `aaaaaaaaaaaX`

### R015 · vulnerable

```
(.*a){x}
```

- [2] Evil Regex Patterns; kind: exponential; attack: `aaaaaaaaaaaX`; note: Slide gives '(.*a){x} | for x > 10'; {x} is a placeholder

### R016 · vulnerable

```
^[a-zA-Z]+(([\'\,\.\- ][a-zA-Z ])?[a-zA-Z]*)*$
```

- [2] Real examples of ReDoS - OWASP Validation Regex Repository, Person Name; kind: exponential; attack: `aaaaaaaaaaaaaaaaaaaaaaaaaaaa!`

### R017 · vulnerable · Python

```
^([0-9a-zA-Z]([-.\w]*[0-9a-zA-Z])*@(([0-9a-zA-Z])+([-\w]*[0-9a-zA-Z])*\.)+[a-zA-Z]{2,9})$
```

- [2] Real examples of ReDoS - Regex Library, Email Validation; kind: exponential; attack: `a@aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa!`
- [37] Figure 1, §2.2 (Python email regex from RegExLib); kind: exponential; attack: `'a' * 50 (no @), over 24 h`; note: Reconstructed: the PDF's extracted text inserts spaces/drops characters; spacing normalized, check against the paper.

### R018 · vulnerable

```
^[a-zA-Z]+(([\'\,\.\- ][a-zA-Z ])?[a-zA-Z]*)*\s+<(\w[-._\w]*\w@\w[-._\w]*\w\.\w{2,3})>$|^(\w[-._\w]*\w@\w[-._\w]*\w\.\w{2,3})$
```

- [2] Real examples of ReDoS - Regex Library, Multiple Email address validation; kind: exponential; attack: `aaaaaaaaaaaaaaaaaaaaaaaa!`

### R019 · vulnerable

```
^\d*[0-9](|.\d*[0-9]|)*$
```

- [2] Real examples of ReDoS - Regex Library, Decimal validator; kind: exponential; attack: `1111111111111111111111111!`

### R020 · vulnerable

```
^([a-z0-9]+([\-a-z0-9]*[a-z0-9]+)?\.){0,}([a-z0-9]+([\-a-z0-9]*[a-z0-9]+)?){1,63}(\.[a-z0-9]{2,7})+$
```

- [2] Real examples of ReDoS - Regex Library, Pattern Matcher; kind: exponential; attack: `aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa!`

### R021 · vulnerable

```
(a+)+X
```

- [2] Exploiting ReDoS: How (regex injection); kind: exponential; attack: `aaaaaaa`; note: Injected pattern

### R022 · vulnerable

```
^\[(,.*)*\]$
```

- [2] Web application ReDoS Example - DataVault; kind: exponential; attack: `[,,,,,,,,,,,,,,,,,,,,,,,,,,,,,`

### R023 · vulnerable

```
\A([A-Z,a-z]*\s?[0-9]*[A-Z,a-z]*)*\Z
```

- [2] Web application ReDoS Example - WinFormsAdvansed; kind: exponential; attack: `aaaaaaaaaaaaaaaaaa!`

### R024 · vulnerable

```
^([^\"]+)(?:\\([^\"]+))*$
```

- [2] Web application ReDoS Example - EntLib; kind: exponential; attack: `a long run of backslashes followed by a double quote`

### R025 · vulnerable

```
(a+)+\u0001
```

- [2] Web application ReDoS (attack vector 2: regex injection); kind: exponential; note: Submitted as injected pattern

### R026 · vulnerable

```
(a|a)+$
```

- [3] Backtracking explanation; kind: exponential; attack: `aaaaaaaaaaaaaaaaaaaaaaaax`

### R027 · vulnerable

```
(a+)*$
```

- [3] Backtracking explanation; kind: exponential; attack: `a...ax`

### R028 · vulnerable

```
(a|aa)*c
```

- [3] Backtracking explanation; kind: exponential; attack: `a...ax`

### R029 · vulnerable

```
a*b?a*c
```

- [3] Polynomial backtracking; kind: polynomial; attack: `long run of a`

### R030 · vulnerable

```
(.*a)+
```

- [3] Mitigation (rewrite example); kind: exponential; note: Given with its safe rewrite ([^a]*a)+

### R031 · fixed

```
([^a]*a)+
```

- [3] Mitigation (safe rewrite); kind: linear (fixed version of (.*a)+)

### R032 · vulnerable

```
a*a*
```

- [4] §2.2, Figure 2(a); kind: polynomial (quadratic); attack: `aa...ab (pump a)`
- [10] §2 Background; kind: polynomial; attack: `aa...a (length N) + mismatch`
- [13] §2.2.2, Figure 2(3); kind: polynomial
- [21] §III-B / §X-A; kind: polynomial (quadratic)

### R033 · vulnerable

```
(aa*)*
```

- [4] §2.2, Figure 2(b); kind: exponential; attack: `aa...ab (pump a)`

### R034 · other

```
a*b*a*
```

- [4] §3.1.1 heuristic-based detection (infinite repeats); kind: polynomial (heuristic flag: repeated quantifiers)

### R035 · vulnerable · Python

```
\s*#?\s*$
```

- [5] Figure 1, §2.2 (Python difflib, CVE-2018-1061); kind: polynomial (quadratic), QOA; attack: `pump: whitespace; suffix: any non-whitespace`

### R036 · vulnerable

```
\s*\.#\s*$
```

- [5] §5.1.1 (QOA example); kind: polynomial, Quantified Overlapping Adjacency; note: Printed this way in §5.1.1; differs from the Figure 1 difflib regex

### R037 · vulnerable

```
(\w|\d)+
```

- [5] §5.1.1 (QOD example); kind: exponential, Quantified Overlapping Disjunction; attack: `pump a digit, mismatching suffix`
- [10] Table 3, QOD; kind: exponential (QOD); note: Pipe restored

### R038 · vulnerable

```
no such file '.+[/\\](.+)'
```

- [5] Table 3, 'Error messages' row (example SL regex by meaning, npm/pypi); kind: super-linear (SL), category example

### R039 · vulnerable

```
[a-zA-Z-0-9_\/-]+\.json
```

- [5] Table 3, 'File names' row (example SL regex by meaning, npm/pypi); kind: super-linear (SL), category example

### R040 · vulnerable

```
href="(.+\.css)(\?v=.+?)?"
```

- [5] Table 3, 'HTML' row (example SL regex by meaning, npm/pypi); kind: super-linear (SL), category example

### R041 · vulnerable

```
^.+:\/\/[^\n\\]+$
```

- [5] Table 3, 'URL' row (example SL regex by meaning, npm/pypi); kind: super-linear (SL), category example

### R042 · vulnerable

```
^[$_a-z]+[$_a-z0-9-]*$
```

- [5] Table 3, 'Naming convention' row (example SL regex by meaning, npm/pypi); kind: super-linear (SL), category example

### R043 · vulnerable

```
function.*?\(.*?\)\s*\{\s*
```

- [5] Table 3, 'Source code' row (example SL regex by meaning, npm/pypi); kind: super-linear (SL), category example

### R044 · vulnerable

```
Chrome\/([\w\W]*?)\.
```

- [5] Table 3, 'User-agent strings' row (example SL regex by meaning, npm/pypi); kind: super-linear (SL), category example

### R045 · vulnerable

```
(\n\s*)+$
```

- [5] Table 3, 'Whitespace' row (example SL regex by meaning, npm/pypi); kind: super-linear (SL), category example

### R046 · vulnerable

```
^(\d+|(\d*\.\d+))+$
```

- [5] Table 3, 'Number' row (example SL regex by meaning, npm/pypi); kind: super-linear (SL), category example

### R047 · vulnerable

```
^\S+@\S+\.\w+$
```

- [5] Table 3, 'Email' row (example SL regex by meaning, npm/pypi); kind: super-linear (SL), category example

### R048 · vulnerable · Python

```
^\S+@\S+\.\S+$
```

- [5] Table 5, Original (Django, CVE-2018-7536); kind: super-linear (SL); note: Django email detection

### R049 · fixed · Python

```
^[^@]+@([^\.@]+\.)+$
```

- [5] Table 5, Revised fix (Django, CVE-2018-7536); kind: fixed version (not flagged SL)

### R050 · vulnerable · JavaScript

```
(a+)+b
```

- [6] §1 Introduction; kind: exponential; attack: `30 a's ~15 s; 35 a's > 8 min`

### R051 · other · JavaScript

```
^(a+b)?$
```

- [6] §2.1, Figure 1; kind: not vulnerable (backtracking illustration)

### R052 · vulnerable · JavaScript

```
^a*a*b$
```

- [6] §2.2, Figure 2; kind: polynomial (quadratic); attack: `aaa (no b)`

### R053 · vulnerable · JavaScript

```
^(a*)*b$
```

- [6] §2.2; kind: exponential

### R054 · other · JavaScript

```
[^=]+=
```

- [6] §3.2 heuristic (negated class repetition); kind: polynomial (flagged by the paper's heuristic as a likely vulnerable construct)

### R055 · vulnerable · JavaScript

```
ab[^=]+=
```

- [6] §3.2 example; kind: polynomial; attack: `abababab...`

### R056 · vulnerable · JavaScript

```
(?:charset|encoding)\s*=\s*['\"]? *([\w\-]+)
```

- [6] Figure 6, module charset (Content-Type header); kind: polynomial; note: Reconstructed: the PDF's extracted text inserts spaces/drops characters; spacing normalized, check against the paper. Flag /i.
- [39] Fig. 1(a) / Table I, charset (<1.0.0); kind: polynomial O(n^2); attack: `content-type:charset= + n spaces + x`; note: PDF text uses ˆ for ^ and typographic quotes; converted. Flag /i.

### R057 · vulnerable · JavaScript

```
^([^\/ ]+\/[^\s;]+)(?:(?:\s*;\s*boundary=(?:"([^"]+)"|([^;"]+)))|(?:\s*;\s*[^=]+=(?:(?:"(?:[^"]+)")|(?:[^;"]+))))*$
```

- [6] Figure 6, module content (Content-Type header); kind: polynomial; note: Reconstructed: the PDF's extracted text inserts spaces/drops characters; spacing normalized, check against the paper. Flag /i.

### R058 · vulnerable · JavaScript

```
 *, *
```

- [6] Figure 6, modules fresh (If-None-Match) and forwarded (X-Forwarded-For); kind: polynomial; note: Used by both fresh and forwarded
- [39] Table I, fresh (<0.5.0) and forwarded (<0.1.0); kind: polynomial (quadratic); attack: `If-None-Match: x + ~30,000 spaces + x`

### R059 · vulnerable · JavaScript

```
new RegExp("Dell.*Streak|Dell.*Aero|Dell.*Venue|DELL.*Venue Pro|Dell Flash|Dell Smoke|Dell Mini 3iX|XCD28|XCD35|\\b001DL\\b|\\b101DL\\b|\\bGS01\\b")
```

- [6] Figure 6, module mobile-detect (User-Agent); kind: polynomial; note: Reconstructed: the PDF's extracted text inserts spaces/drops characters; spacing normalized, check against the paper. Given as a JavaScript RegExp constructor string.

### R060 · vulnerable · JavaScript

```
^ +| +$
```

- [6] Figure 6, module platform (User-Agent); kind: polynomial; note: Flag /g
- [39] Table I, platform (<1.3.4); kind: polynomial; note: PDF text uses ˆ for ^ and typographic quotes; converted. Flag /g.

### R061 · vulnerable · JavaScript

```
ip[honead]+(?:.*os\s([\w]+)*\slike\smac|;\sopera)
```

- [6] Figure 6, module ua-parser-js (User-Agent); kind: exponential (per payload sizes in Fig. 10); note: Reconstructed: the PDF's extracted text inserts spaces/drops characters; spacing normalized, check against the paper.
- [39] Table I, ua-parser-js (<0.7.14); kind: exponential; attack: `User-Agent beginning ipaosvWipvWipv... (generated by ReScue)`

### R062 · vulnerable · JavaScript

```
((?:[A-z0-9]+|[A-z\-]+ ?)?(?: the )?(?:[Ss][Pp][Ii][Dd][Ee][Rr]|[Ss]crape|[A-Za-z0-9-]*(?:[^C][^Uu])[Bb]ot|[Cc][Rr][Aa][Ww][Ll])[A-z0-9]*)(?:(?:[ \/]| v)(\d+)(?:\.(\d+)(?:\.(\d+))?)?)?
```

- [6] Figure 6, module useragent (User-Agent); kind: exponential; note: Reconstructed: the PDF's extracted text inserts spaces/drops characters; spacing normalized, check against the paper. Same regex is CVE-2018-20164 (useragent).

### R063 · vulnerable · JavaScript

```
(?=.*\bAndroid\b)(?=.*\bMobile\b)
```

- [6] §5.2, module ismobilejs (lookahead); kind: super-linear; uses lookahead; note: Reconstructed: the PDF's extracted text inserts spaces/drops characters; spacing normalized, check against the paper. Flag /i.

### R064 · vulnerable · PCRE

```
(?:(?:\"|'|\]|\}|\\|\d|(?:nan|infinity|true|false|null|undefined|symbol|math)|\`|\-|\+)+[)]*;?((?:\s|-|~|!|{}|\|\||\+)*.*(?:.*=.*)))
```

- [7] The events of July 2 (WAF rule that caused the outage); kind: polynomial (super-linear .*.*=.*); note: Production WAF rule, PCRE

### R065 · vulnerable · PCRE

```
.*(?:.*=.*)
```

- [7] Appendix: critical part; kind: polynomial; attack: `x=xxxxxxxxxxxxxxxxxxxx`

### R066 · vulnerable · PCRE

```
.*.*=.*
```

- [7] Appendix: About Regular Expression Backtracking; kind: polynomial; attack: `x=x, x=xx, x=xxx, x=xxxxxxxxxxxxxxxxxxxx, xxxxxxxxxxxxxxxxxxxx (20 x's)`

### R067 · vulnerable · PCRE

```
.*.*=.*;
```

- [7] Appendix: About Regular Expression Backtracking; kind: polynomial; attack: `x=x, x=xx, x=xxx, x=xxxxxxxxxxxxxxxxxxxx, xxxxxxxxxxxxxxxxxxxx (20 x's)`

### R068 · vulnerable · PCRE

```
.*?.*?=.*?
```

- [7] Appendix: About Regular Expression Backtracking; kind: polynomial; attack: `x=x, x=xx, x=xxx, x=xxxxxxxxxxxxxxxxxxxx, xxxxxxxxxxxxxxxxxxxx (20 x's)`

### R069 · vulnerable · PCRE

```
.*?.*?=.*?;
```

- [7] Appendix: About Regular Expression Backtracking; kind: polynomial; attack: `x=x, x=xx, x=xxx, x=xxxxxxxxxxxxxxxxxxxx, xxxxxxxxxxxxxxxxxxxx (20 x's)`

### R070 · vulnerable · .NET

```
^[\s\u200c]+|[\s\u200c]+$
```

- [8] Postmortem (whitespace trim regex); kind: polynomial (quadratic); attack: `a malformed post with a long run of whitespace (the quoting page gives no count; Davis et al. S&P 2021 give 20,507 tab characters)`; note: Caused the Stack Overflow outage of 2016-07-20

### R071 · vulnerable · Java

```
.+@.+\.[a-z]+
```

- [9] Figure 1, line 2 (validEmail); kind: super-linear; note: Java string literal ".+@.+\\.[a-z]+"

### R072 · vulnerable · Java

```
(\p{Blank}*(\r?\n)\p{Blank}*)+
```

- [9] Figure 1, line 4 (validComment); kind: exponential (hyper-vulnerable); attack: `\n\t\n\t (\t\n\t)^k a`; note: Java string literal "(\\p{Blank}*(\\r?\\n)\\p{Blank}*)+"

### R073 · other · Java

```
([^\/<>])+
```

- [9] Figure 1, line 5 (safeComment); kind: linear (not vulnerable)

### R074 · vulnerable · Java

```
www\.shoppers\.com/.+/.+/.+/.+/
```

- [9] Figure 1, line 7 (validUrl); kind: super-linear (polynomial); attack: `www.shoppers.com · /^b · /+ · x  (b >> 5)`

### R075 · vulnerable

```
(a|b)*(a|c)*
```

- [9] §1 Introduction; kind: polynomial (quadratic)

### R076 · vulnerable · Java

```
(a|a)*
```

- [10] §2 Background / Theorem 4; kind: exponential (IDA); attack: `a...a (length N) + mismatch`
- [13] §2.2.2, Figure 2(5); kind: exponential
- [19] §3 additional example; kind: exponential; attack: `a^n b (a^35 b ~1 hour in Java)`
- [21] §III-B infinite ambiguity; kind: exponential
- [37] Examples 1, 3; Fig. 3(b); kind: exponential; attack: `a^n b`
- [38] §3.2.1; kind: exponential

### R077 · vulnerable

```
(a*a)(aa*)
```

- [10] Theorem 2 example; kind: polynomial (IDA-free, EDA); attack: `aa...a`

### R078 · vulnerable

```
((a|ab)(c|bc))*
```

- [10] §4 limitation (Star 1 gap); kind: possibly exponential

### R079 · vulnerable

```
\w*\d*
```

- [10] Table 1, anti-pattern Concat 1 (example); kind: polynomial (anti-pattern Concat 1)

### R080 · vulnerable

```
\w*0\d*
```

- [10] Table 1, anti-pattern Concat 2 (example); kind: polynomial (anti-pattern Concat 2)

### R081 · vulnerable

```
\w*:*\d*
```

- [10] Table 1, anti-pattern Concat 3 (example); kind: polynomial (anti-pattern Concat 3)

### R082 · vulnerable

```
(\w|\d)*
```

- [10] Table 1, anti-pattern Star 1 (example); kind: exponential (anti-pattern Star 1)

### R083 · vulnerable

```
(a|b|ab)*
```

- [10] Table 1, anti-pattern Star 2 (example); kind: exponential (anti-pattern Star 2)
- [10] §7.2 false-negative examples; kind: IA (exponential), missed by SOA rules

### R084 · vulnerable

```
(0?\w*)*
```

- [10] Table 1, anti-pattern Star 3 (example); kind: exponential (anti-pattern Star 3)

### R085 · schema

```
P*Q*
```

- [10] Table 1, Concat 1 schema; kind: anti-pattern schema (P, Q, S stand for sub-expressions)

### R086 · schema

```
P*SQ*
```

- [10] Table 1, Concat 2 schema; kind: anti-pattern schema (P, Q, S stand for sub-expressions)

### R087 · schema

```
P*S*Q*
```

- [10] Table 1, Concat 3 schema; kind: anti-pattern schema (P, Q, S stand for sub-expressions)

### R088 · schema

```
(P|Q|...)*
```

- [10] Table 1, Star 1 schema; kind: anti-pattern schema (P, Q, S stand for sub-expressions)

### R089 · schema

```
(P*)*
```

- [10] Table 1, Star 3 schema; kind: anti-pattern schema (P, Q, S stand for sub-expressions)

### R090 · fixed

```
\w*:\d*
```

- [10] Table 2, fix strategy F1 applied to Concat 1; kind: fixed version; note: Pipes restored: the PDF text extraction dropped '|' characters.

### R091 · fixed

```
\w*:0\d*
```

- [10] Table 2, fix strategy F1 applied to Concat 2; kind: fixed version; note: Pipes restored: the PDF text extraction dropped '|' characters.

### R092 · fixed

```
\w*:+\d*
```

- [10] Table 2, fix strategy F1 applied to Concat 3; kind: fixed version; note: Pipes restored: the PDF text extraction dropped '|' characters.

### R093 · fixed

```
(\w*:\d)*
```

- [10] Table 2, fix strategy F1 applied to Star 1; kind: fixed version; note: Pipes restored: the PDF text extraction dropped '|' characters.

### R094 · fixed

```
(a:|b|ab)*
```

- [10] Table 2, fix strategy F1 applied to Star 2; kind: fixed version; note: Pipes restored: the PDF text extraction dropped '|' characters.

### R095 · fixed

```
(:0?\w*)*
```

- [10] Table 2, fix strategy F1 applied to Star 3; kind: fixed version; note: Pipes restored: the PDF text extraction dropped '|' characters.

### R096 · fixed

```
[a-zA-Z_]*\d*
```

- [10] Table 2, fix strategy F2 applied to Concat 1; kind: fixed version; note: Pipes restored: the PDF text extraction dropped '|' characters.

### R097 · fixed

```
[a-zA-Z_]*0\d*
```

- [10] Table 2, fix strategy F2 applied to Concat 2; kind: fixed version; note: Pipes restored: the PDF text extraction dropped '|' characters.

### R098 · fixed

```
[a-zA-Z_]*:*\d*
```

- [10] Table 2, fix strategy F2 applied to Concat 3; kind: fixed version; note: Pipes restored: the PDF text extraction dropped '|' characters.

### R099 · fixed

```
([a-zA-Z_]|\d)*
```

- [10] Table 2, fix strategy F2 applied to Star 1; kind: fixed version; note: Pipes restored: the PDF text extraction dropped '|' characters.

### R100 · fixed

```
(b|ab)*
```

- [10] Table 2, fix strategy F2 applied to Star 2; kind: fixed version; note: Pipes restored: the PDF text extraction dropped '|' characters.

### R101 · fixed

```
(0?[a-zA-Z_])*
```

- [10] Table 2, fix strategy F2 applied to Star 3; kind: fixed version; note: Pipes restored: the PDF text extraction dropped '|' characters.

### R102 · fixed

```
\w*
```

- [10] Table 2, fix strategy F3 applied to Concat 1; kind: fixed version; note: Pipes restored: the PDF text extraction dropped '|' characters.
- [10] Table 2, fix strategy F3 applied to Star 1; kind: fixed version; note: Pipes restored: the PDF text extraction dropped '|' characters.
- [10] Table 2, fix strategy F3 applied to Star 3; kind: fixed version; note: Pipes restored: the PDF text extraction dropped '|' characters.

### R103 · fixed

```
(a|b)*
```

- [10] Table 2, fix strategy F3 applied to Star 2; kind: fixed version; note: Pipes restored: the PDF text extraction dropped '|' characters.

### R104 · fixed

```
\w{,10}\d{,10}
```

- [10] Table 2, fix strategy F4 applied to Concat 1; kind: fixed version; note: Pipes restored: the PDF text extraction dropped '|' characters.

### R105 · fixed

```
\w{,10}0\d{,10}
```

- [10] Table 2, fix strategy F4 applied to Concat 2; kind: fixed version; note: Pipes restored: the PDF text extraction dropped '|' characters.

### R106 · fixed

```
\w{,10}:*\d{,10}
```

- [10] Table 2, fix strategy F4 applied to Concat 3; kind: fixed version; note: Pipes restored: the PDF text extraction dropped '|' characters.

### R107 · fixed

```
(\w|\d){,10}
```

- [10] Table 2, fix strategy F4 applied to Star 1; kind: fixed version; note: Pipes restored: the PDF text extraction dropped '|' characters.

### R108 · fixed

```
(a|b|ab){,10}
```

- [10] Table 2, fix strategy F4 applied to Star 2; kind: fixed version; note: Pipes restored: the PDF text extraction dropped '|' characters.

### R109 · fixed

```
(0?\w{,10}){,10}
```

- [10] Table 2, fix strategy F4 applied to Star 3; kind: fixed version; note: Pipes restored: the PDF text extraction dropped '|' characters.

### R110 · fixed

```
\w*|\d*
```

- [10] §5 Star 1 / Table 2 F5; kind: fixed version of (\w|\d)*

### R111 · vulnerable

```
\w*#?\w*
```

- [10] Table 3, QOA (SOA tool anti-pattern); kind: polynomial (QOA)

### R112 · other

```
(b*c)*
```

- [10] §7.2 false-positive example for star height; kind: not ambiguous (false positive of star-height rule)

### R113 · vulnerable

```
(a|b)*(ab)*
```

- [10] §7.2 false-negative examples; kind: IA, missed by SOA rules

### R114 · other

```
b+c
```

- [10] Table 6, experiment 2 Task 1; kind: not IA

### R115 · other

```
(b+c)+
```

- [10] Table 6, experiment 2 Task 2; kind: not IA

### R116 · vulnerable

```
(a|b)+(ab)+
```

- [10] Table 6, experiment 2 Task 3; kind: IA (polynomial); note: Pipes restored where the PDF text lost them

### R117 · vulnerable

```
(a|b|ab)+
```

- [10] Table 6, experiment 2 Task 4; kind: IA (exponential); note: Pipes restored where the PDF text lost them

### R118 · vulnerable

```
(a+b?a+)
```

- [10] Table 6, experiment 2 Task 5; kind: IA (polynomial)

### R119 · vulnerable

```
a**
```

- [11] §1 Introduction (contrived example); kind: exponential; attack: `a...a b (n a's)`; note: As printed (star of a star)

### R120 · other

```
(a|b)*c
```

- [11] §2 AST/NFA illustration; kind: illustration (not vulnerable)

### R121 · vulnerable

```
((?:[A-z0-9]+|[A-z-]+ ?)?(?: the )?(?:[Ss][Pp][Ii][Dd][Ee][Rr]|[Ss]crape|[A-Za-z0-9-](?:[^C][^Uu])[Bb]ot|[Cc][Rr][Aa][Ww][Ll])[A-z0-9])(?:(?:[ /]| v)(\d+)(?:.(\d+)(?:.(\d+))?)?)?
```

- [12] §5.3, CVE-2018-20164 case study (useragent); kind: evil pattern, juxtaposed quantifiers; note: As extracted from the PDF; compared with the useragent original, some '*' and '\' appear to be lost.

### R122 · vulnerable

```
[A-z0-9]+|[A-z-]+
```

- [12] §5.3, juxtaposed-quantifier fragment of CVE-2018-20164; kind: juxtaposed quantifiers

### R123 · vulnerable

```
%(\s*)(?:=+ +)+=+(?:(?:\r?\n|\r)\1.+)+(?:\r?\n|\r)\1(?:=+ +)+=+(?=(?:\r?\n|\r){2}|\s*$)
```

- [12] §5.3, CVE-2021-23341 case study (prismjs); kind: backreference + nested quantifiers; note: Leading '%' is as printed (likely a delimiter in the paper's listing).

### R124 · vulnerable

```
^(.*)-iPad/(\d+)(?:\.(\d+)|)(?:\.(\d+)|)...CFNetwork
```

- [12] §5.3, 'Case' example (user-agent style, abridged with ...); kind: anchor + greedy quantifier, overlapping optional groups; note: Abridged in the paper ('...')

### R125 · vulnerable

```
(1470\.net crawler|...|ZyBorg)(?:[ /]v?(\d+)(?:\.(\d+)(?:\.(\d+)|)|)|)
```

- [12] §5.3, capturing-group example (abridged); kind: flagged by dynamic tools only; note: Abridged in the paper ('...')

### R126 · vulnerable

```
(\w+[\.\_\-]*)*\w+@[\w]+(.)*\w+$
```

- [12] §5.3, example flagged by all five tools; kind: overlapping quantifiers (exponential)

### R127 · vulnerable

```
[a-z]*[\W]*
```

- [12] §5.2, juxtaposed quantifiers example; kind: juxtaposed quantifiers

### R128 · other

```
(a*)b\1
```

- [13] §2.1; kind: backreference example

### R129 · vulnerable

```
(a*)\1b
```

- [13] §3.1; kind: backreference-induced super-linear

### R130 · vulnerable · PCRE

```
<object[^>]*?id\s*=\s*[\x22\x27](\w+)[^>]*?classid\s*\=\s*[\x22\x27][^\x22\x27]*?09F68A41-2FBE-11D3-8C9D-0008C7D901B6.*?\1\.ChooseFilePath
```

- [13] §3.1, Figure 3 (Snort rule); kind: backreference-induced ReDoS; note: Snort rule

### R131 · vulnerable · PCRE

```
([A-Z\d_]+)\.write\x28.*?\1\.getCosObj\x28
```

- [13] §7.4, Exploit 1 (Snort SIDs 20156, 20494); kind: backreference-induced ReDoS (performance degradation); attack: `.write(.getCosObj(%PDF-Z.write(Z with the first Z repeated 1000 times and the second 2000 times`; note: Reconstructed: the PDF's extracted text inserts spaces/drops characters; spacing normalized, check against the paper.

### R132 · vulnerable · PCRE

```
(\w+)\s*?\x3D\s*?document\x2Ecreateelement.*?\1\x2EsetAttribute.*?BD96C556-65A3-11D0-983A-00C04FC29E36.*?\1\x2EcreateObject\x28[\x22\x27]Shell\x2EApplication
```

- [13] §7.4, Exploit 2 (Snort SID 21081); kind: backreference-induced ReDoS; attack: `Shell.ApplicationZ=document.createelementZ.setAttributeBD96C556-65A3-11D0-983A-00C04FC29E36 (first Z x1000, second Z x2000)`; note: Reconstructed: the PDF's extracted text inserts spaces/drops characters; spacing normalized, check against the paper.

### R133 · vulnerable · PCRE

```
xmlns:(\S+)=[\x27\x22]http:\/\/xml\.apache\.org\/(xalan|xslt)[\x27\x22].*\1:(entities|content-handler)=([\x27\x22]((http|ftp).*?|(\S+\$\S+))[\x27\x22])
```

- [13] §7.4, Exploit 4 (Snort SID 51184); kind: backreference + IDA; alert bypass via matching limit; attack: `<!--xmlns:B="http://xml.apache.org/xalan"B:entities="$-->... with $ repeated 2000 times`; note: Reconstructed: the PDF's extracted text inserts spaces/drops characters; spacing normalized, check against the paper.

### R134 · vulnerable

```
(\w|\d)+$
```

- [14] §1 Introduction; kind: EOD (exponential)

### R135 · vulnerable · Java

```
([0-9]*)+(\.[0-9]+)+
```

- [14] §2 Preliminaries (regex Ξ, Java 8); kind: exponential; attack: `'0' × n`

### R136 · vulnerable · JavaScript

```
\[(\d+;)?(\d+)*m
```

- [14] Table 1 #1 (NQ), CVE-2015-9239 ansi2html; kind: NQ (nested quantifiers), exponential; attack: `'[' + '0' × 20 + '!'`
- [17] Table 1 NQ1, CVE-2015-9239; kind: NQ

### R137 · vulnerable · JavaScript

```
"((?:\\[\x00-\x7f]|[^\x00-\x08\x0a-\x1f\x7f"])*)"
```

- [14] Table 1 #2 (EOD), CVE-2020-7662 websocket-extensions; kind: EOD (exponentially overlapping disjunction); attack: `'"' + '\\\x7e' × 30 + '!'`

### R138 · vulnerable · JavaScript

```
^(?:\.?[a-zA-Z_][a-zA-Z_0-9]*)+$
```

- [14] Table 1 #3 (EOA), CVE-2018-3738 protobuf.js; kind: EOA (exponentially overlapping adjacency); attack: `'a' × 30 + '!'`

### R139 · vulnerable · JavaScript

```
^([a-z0-9-]+)[ \t]+([a-zA-Z0-9+\/]+[=]*)([\n \t]+([^\n]+))?$
```

- [14] Table 1 #4 (POA), CVE-2018-3737 sshpk; kind: POA (polynomially overlapping adjacency); attack: `'0\t0' + '\t' × 10000 + '\n'`

### R140 · vulnerable · JavaScript

```
[a-z][A-Z]|[A-Z]{2,}[a-z]|[0-9][a-zA-Z]|[a-zA-Z][0-9]|[^a-zA-Z0-9 ]
```

- [14] Table 1 #5 (SLQ), CVE-2019-1010266 lodash; kind: SLQ (starting with large quantifier); attack: `'A' × 10000 + '!'`; note: Reconstructed: the PDF's extracted text inserts spaces/drops characters; spacing normalized, check against the paper. The table splits it over two lines.

### R141 · vulnerable

```
\s+(?=\t)\s+
```

- [14] §3.2.2 lookaround rewrite (Table 6 #4 POA); kind: POA; attack: `'a' + '\t\t' × 10000 + '!'`

### R142 · vulnerable

```
(a+|b)♦1\s+\s+(a+|b)1(\d+)+(\s|\t)+(a*b+a*)+d
```

- [14] §3.2.2 running example β (composite); kind: composite of NQ, EOD, EOA, POA, SLQ; note: ♦ is the paper's placeholder symbol, as printed

### R143 · vulnerable

```
(\d+)+
```

- [14] §3.3.1 / Table 6 (NQ); kind: NQ; attack: `'a\n\ta' + '1' × 30 + '!'`

### R144 · vulnerable

```
(\s|\t)+
```

- [14] §3.3.2 / Table 6 (EOD); kind: EOD; attack: `'a\n\ta1' + '\t' × 30 + '!'`

### R145 · vulnerable

```
(a*b+a*)+
```

- [14] §3.3.3 / Table 6 (EOA); kind: EOA; attack: `'a\n\ta1\t' + 'ba' × 30 + '!'`

### R146 · vulnerable

```
(ab*b*)+
```

- [14] §3.3.3 EOA illustrative examples; kind: EOA (exponential)

### R147 · vulnerable

```
(a+b+a+)+
```

- [14] §3.3.3 EOA illustrative examples; kind: EOA (exponential)

### R148 · vulnerable

```
(a*a*)*
```

- [14] §3.3.3 EOA illustrative examples; kind: EOA (exponential)

### R149 · vulnerable

```
\d+\.?\d+$
```

- [14] §3.3.4 POA illustrative example; kind: POA (polynomial)

### R150 · vulnerable · JavaScript

```
\s+$
```

- [14] §3.3.5 SLQ illustrative example (cf. Stack Overflow outage); kind: SLQ (polynomial); attack: `'\t' × 10000 + '!'`
- [16] §1 Introduction; kind: super-linear (catastrophic backtracking)

### R151 · vulnerable

```
a+?
```

- [14] §3.3.5 / Table 6 (SLQ); kind: SLQ; attack: `'a' × 10000 + '!'`

### R152 · other

```
ab*bc
```

- [14] §3.4 dynamic validation (false positive example); kind: POA candidate, false positive; attack: `'a' + 'b' × n + '!'`

### R153 · vulnerable

```
^("(\\["\\]|[^"])*"|[^\n])*$
```

- [14] §4.2.5, RegExLib regex where RXXR2's attack string failed; kind: exponential; attack: `RXXR2 attack '""' × n (failed)`; note: Origin: RegExLib

### R154 · vulnerable · JavaScript

```
^\b_((?:__|[\s\S])+?)_\b|^\*((?:\*\*|[\s\S])+?)\*(?!\*)
```

- [14] Figure 10, marked CVE-2015-8854 (em inline rule); kind: EOD (exponential); attack: `'_' + '__' × 100 + '!' ; '*' + '**' × 100 + '!'`; note: Sub-expressions (?:__|[\s\S])+ and (?:\*\*|[\s\S])+
- [39] Table I, marked (<0.3.4), CVE-2015-8854; kind: super-linear; note: PDF text uses ˆ for ^ and typographic quotes; converted.

### R155 · vulnerable

```
^'(a+)*'$
```

- [15] §II-A background; kind: exponential, nested quantifier; attack: `a...a followed by a mismatch`; note: Quotes are typographic (’) in the PDF

### R156 · vulnerable · Java

```
^(.|[^"])*"
```

- [15] §III-A, Figure 1 (Java 8); kind: Branch in Loop, exponential; attack: `e.g. aa...`

### R157 · vulnerable

```
.*?tn=.*id=.*
```

- [15] §V-F limitations; kind: polynomial; attack: `core tn=id= (too long to validate)`

### R158 · vulnerable

```
(<[^>]*?tag[^>]*?(?:identify_-by)[^>]*>)((?:.*?(?:<[ \r\t]*tag[^>]*>?.*?(?:<.*?/.*?tag.*?>)?)*)*)
```

- [15] §VI-C3 prefix generation example; kind: exponential (nested); attack: `prefix <tagidentify_by>`

### R159 · vulnerable

```
^(\S+\.{1})*([^\.]\s+)?$
```

- [15] §VI-C3 suffix generation example; kind: vulnerable (structure not stated); attack: `core '.', suffix '\t'`

### R160 · vulnerable

```
a*([a-z])a*(\1)a*
```

- [15] §VI-C1 backreference examples; kind: polynomial (with backreference); attack: `core a`

### R161 · vulnerable

```
(ab|a|b)*
```

- [15] Appendix A1 (from prior work); kind: exponential (hyper-vulnerable); attack: `core ab`

### R162 · vulnerable · JavaScript

```
[/][*](\s|.)+?[*][/]
```

- [15] §VI-E Listing 1, cytoscape.js (used by OmniDB); kind: Branch in Loop, exponential; attack: `'/*' + '\t' × n (abridged)`; note: >24 h with a 128-character attack string

### R163 · vulnerable · Python

```
(?:.*,)*\s*Negotiate\s*([^,]*),?
```

- [15] §VI-E Listing 2, urllib2-kerberos / requests-kerberos (used by hue); kind: Loop in Loop, exponential; attack: `run of ',' ending in '\b' (abridged)`; note: Reconstructed: the PDF's extracted text inserts spaces/drops characters; spacing normalized, check against the paper. Compiled with re.I.

### R164 · vulnerable · JavaScript

```
^[\_$a-z][\_$a-z0-9]*(\[.*?\])*(\.[\_$a-z][\_$a-z0-9]*(\[.*?\])*)*$
```

- [15] §VI-E Listing 3, kendo-ui-core dropdownlist; kind: Loop after Loop, polynomial; attack: `_[._[]._[]._[]... ._[]\b (abridged)`; note: Reconstructed: the PDF's extracted text inserts spaces/drops characters; spacing normalized, check against the paper. 71.92 s with 128 characters.

### R165 · vulnerable · JavaScript

```
\d+1\d+2
```

- [16] §1 Introduction; kind: super-linear

### R166 · vulnerable · JavaScript

```
(a*)a(a*)b
```

- [16] §2.3, Figure 1b; kind: polynomial O(n^2); attack: `a^n c`

### R167 · vulnerable · JavaScript

```
(a|a*)*
```

- [16] §2.3, Figure 1c; kind: exponential O(2^n); attack: `a^n b`

### R168 · vulnerable · JavaScript

```
abcd(x|\w)*y
```

- [16] §3.1 fuzzer example; kind: exponential; attack: `must start with abcd`

### R169 · vulnerable · JavaScript

```
abc(123|\d)*x
```

- [16] §3.2 slowdown pumper example; kind: exponential; attack: `prefix abc, pump 123, suffix a (witness abc123123123a)`

### R170 · vulnerable · JavaScript

```
a*b
```

- [16] §5.2 partial vs full match; kind: O(n) full match, O(n^2) partial match

### R171 · vulnerable · JavaScript

```
%module(\s*\(.*\))?\s+(\"?)(.+)\2
```

- [16] §5.2.1 base dataset, selected results; kind: backreference ReDoS

### R172 · vulnerable · JavaScript

```
(?:\b\w*(\w\w?)\1{2,}\w*\b)
```

- [16] §5.2.1 base dataset, selected results; kind: quantified backreference, O(n^2)

### R173 · vulnerable · JavaScript

```
dir\s*=\s*[\x22\x27]?a((?!^--).)*?\x2e\x2e[\x2f\x5c]
```

- [16] §5.2.1 base dataset, selected results; kind: ReDoS only with the m (multiline) flag

### R174 · vulnerable · JavaScript

```
<<-?(\w+\b)[\s\S]*?^[ \t]*\1
```

- [16] §5.2.2 npm dataset, selected results; kind: ReDoS with the m flag (backreference)

### R175 · vulnerable · JavaScript

```
.*rst$|
```

- [16] §5.2.2 npm dataset, selected results; kind: partial-match super-linear

### R176 · vulnerable · JavaScript

```
^['\"]+|['\"]+$
```

- [16] §5.2.2 npm dataset, selected results; kind: super-linear (anchors inside a disjunction); note: Quotes typographic in PDF

### R177 · vulnerable · JavaScript

```
^(?:\r\n|\n|\r)+|(?:\r\n|\n|\r)+$
```

- [16] §5.4, CVE-2021-23425 (trim-newlines); kind: super-linear (paper: O(2^n)); attack: `prefix a, pump \r\n, suffix a (25 pumps ~14 s)`

### R178 · vulnerable · JavaScript

```
ab*\w{1024}c
```

- [16] §5.5 limitations; kind: O(n^2) up to n=1024

### R179 · vulnerable

```
<span [^>]*font-style:italic[^>]*>
```

- [17] §1 Introduction (Chida & Terauchi example, original); kind: SLQ (claimed); note: As extracted; the space after 'span' may be a PDF artifact

### R180 · vulnerable

```
<span([^\".1-8B-Y\[\\\]^b-dfh-y]*)font-style:italic([^>]*)>
```

- [17] §1 Introduction (Chida & Terauchi repair, claimed still vulnerable); kind: claimed SLQ; disputed by Terauchi (see terauchi22); attack: `'<spannfont-style:italic'.repeat(10000)`
- [18] Regex 1 (Chida & Terauchi repair, claimed vulnerable by Li et al.); kind: author argues NOT vulnerable (RWS1U); disputed claim; attack: `'<spannfont-style:italic'.repeat(10000)`
- [31] §VI-E REMEDY repair; kind: repaired version (later disputed by RegexScalpel; see terauchi22); note: Converted from the paper's notation (· = ., subscripted group numbers dropped).

### R181 · vulnerable

```
(a|a)+b
```

- [17] §2.2 ReDoS example; kind: exponential; attack: `a × k`

### R182 · vulnerable · JavaScript

```
{([\s\S]+?)}
```

- [17] §3 Example 1 / Table 4 SLQ3, nodejs-tmpl CVE-2021-3777; kind: SLQ3; attack: `'{'.repeat(50000)+'answer'`

### R183 · fixed · JavaScript

```
^{([\s\S]+?)}
```

- [17] §3 Example 1, candidate patches for CVE-2021-3777; kind: fixed version

### R184 · fixed · JavaScript

```
{([\s\S]{1,500}?)}
```

- [17] §3 Example 1, candidate patches for CVE-2021-3777; kind: fixed version

### R185 · fixed · JavaScript

```
{((?:(?!{)[\s\S])+?)}
```

- [17] §3 Example 1, candidate patches for CVE-2021-3777; kind: fixed version

### R186 · fixed · JavaScript

```
{([^{]+?)}
```

- [17] §3 Example 1, candidate patches for CVE-2021-3777; kind: fixed version

### R187 · vulnerable

```
^(https?|ftp):\/\/(-\.)?([^\s\/?\.#]+\.?)+(\/[^\s]*)?[^\s\.,]$
```

- [17] Table 1 NQ2, CVE-2021-26272; kind: NQ; note: Reconstructed: the PDF's extracted text inserts spaces/drops characters; spacing normalized, check against the paper.

### R188 · vulnerable · JavaScript

```
D[oD]?(\[[^\[\]]*\]|\s+)+MMMM?
```

- [17] Table 1 NQ3, moment; kind: NQ
- [29] moment.js MONTHS_IN_FORMAT (< 2.15.2; Snyk npm:moment:20161019); kind: exponential (nested quantifier); attack: `D + ~31 spaces + MMN MMMM (~21 s)`

### R189 · vulnerable

```
^(\d\.|\.\d|\d)+$
```

- [17] Table 2 QOD1 (from ref [14]); kind: QOD

### R190 · vulnerable · JavaScript

```
(?:[\w-]|\$[-\w]+|#\{\$[-\w]+\})+(?=\s*:)
```

- [17] Table 2 QOD2, CVE-2021-23341 (prismjs); kind: QOD

### R191 · vulnerable · Python

```
^__[^\W_]+\w+__$
```

- [17] Table 3 QOA1, pylint; kind: QOA
- [17] §4.2 repair examples; kind: vulnerable (repair input); note: Repaired to ^__[^\W_]+(?![^\W_])\w+__$
- [17] §4.2 repair examples; kind: vulnerable (repair input); note: Repaired to ^__[^\W_]{1,500}\w{1,500}__$
- [17] §4.2 repair examples; kind: vulnerable (repair input); note: Repaired to ^__[^\W_]+_+__$

### R192 · vulnerable · JavaScript

```
^(>=?|<=?)\s*(\d*\.?\d+)%$
```

- [17] Table 3 QOA2, CVE-2021-23364 (browserslist); kind: QOA

### R193 · vulnerable

```
@([\w\-]+\.[\w\-:]+)+[:/]
```

- [17] Table 3 QOA3; kind: QOA

### R194 · vulnerable

```
^([ab]+d[ac]+e?)+$
```

- [17] Table 3 QOA4; kind: QOA

### R195 · vulnerable

```
^(;(([ \t]*[0-9a-zA-Z]+=[\x21-\x7E]*)*)[ \t]*)?$
```

- [17] Table 3 QOA5; kind: QOA; note: Reconstructed: the PDF's extracted text inserts spaces/drops characters; spacing normalized, check against the paper.

### R196 · vulnerable

```
([A-Z]+)([A-Z][a-z])
```

- [17] Table 4 SLQ1, CVE-2021-3820; kind: SLQ

### R197 · vulnerable · JavaScript

```
\$?[A-Z]+
```

- [17] Table 4 SLQ2, PrismJS; kind: SLQ

### R198 · vulnerable

```
[ab](ca+)+d
```

- [17] Table 4 SLQ4; kind: SLQ

### R199 · vulnerable

```
[ab](ca{1,2}da)+e
```

- [17] Table 4 SLQ5; kind: SLQ

### R200 · vulnerable

```
^(ab|a|b)+$
```

- [17] §4.2 repair examples; kind: vulnerable (repair input); note: Repaired to (a|b)+
- [32] Table 1 motivating examples (C1: equivalent-looking regexes, some exponential, some benign); kind: exponential or benign (table pairs not recoverable from text)
- [32] Table 3, EOLS example; kind: EOLS (exponential overlapping loop)

### R201 · fixed

```
(a|b)+
```

- [17] §4.2 repair examples; kind: fixed version; note: Repair of ^(ab|a|b)+$

### R202 · vulnerable

```
(ab|a|b)+
```

- [17] §4.2 repair examples; kind: vulnerable (repair input); note: Repaired to (ab|a(?!b)|b)+
- [17] §4.2 repair examples; kind: vulnerable (repair input); note: Repaired to (ab|(?!ab)a|b)+
- [17] §4.2 repair examples; kind: vulnerable (repair input); note: Repaired to ((?!a)ab|a|b)+
- [20] §4.2.1 Pattern 1 (EOL) example; kind: EOL (exponential overlapping loop); note: Printed with hat/overline notation in the paper

### R203 · fixed

```
(ab|a(?!b)|b)+
```

- [17] §4.2 repair examples; kind: fixed version; note: Repair of (ab|a|b)+

### R204 · fixed

```
(ab|(?!ab)a|b)+
```

- [17] §4.2 repair examples; kind: fixed version; note: Repair of (ab|a|b)+

### R205 · fixed

```
((?!a)ab|a|b)+
```

- [17] §4.2 repair examples; kind: fixed version; note: Repair of (ab|a|b)+

### R206 · vulnerable

```
([ab]|[ac])+
```

- [17] §4.2 repair examples; kind: vulnerable (repair input); note: Repaired to ^([b]|[ac])+$
- [17] §4.2 repair examples; kind: vulnerable (repair input); note: Repaired to ^([ab]|[c])+$

### R207 · fixed

```
^([b]|[ac])+$
```

- [17] §4.2 repair examples; kind: fixed version; note: Repair of ([ab]|[ac])+

### R208 · fixed

```
^([ab]|[c])+$
```

- [17] §4.2 repair examples; kind: fixed version; note: Repair of ([ab]|[ac])+

### R209 · vulnerable

```
^a+a+b$
```

- [17] §4.2 repair examples; kind: vulnerable (repair input); note: Repaired to ^a{2,}b$

### R210 · fixed

```
^a{2,}b$
```

- [17] §4.2 repair examples; kind: fixed version; note: Repair of ^a+a+b$

### R211 · fixed

```
^__[^\W_]+(?![^\W_])\w+__$
```

- [17] §4.2 repair examples; kind: fixed version; note: Repair of ^__[^\W_]+\w+__$

### R212 · fixed

```
^__[^\W_]{1,500}\w{1,500}__$
```

- [17] §4.2 repair examples; kind: fixed version; note: Repair of ^__[^\W_]+\w+__$

### R213 · fixed

```
^__[^\W_]+_+__$
```

- [17] §4.2 repair examples; kind: fixed version; note: Repair of ^__[^\W_]+\w+__$

### R214 · vulnerable · Python

```
(?:.*,)*[ \t]*([^ \t]+)[ \t]+realm=([\"']?)([^\"']*)\2
```

- [17] §5.4, Python urllib CVE-2021-3733 (original); kind: exponential (nested .* in loop)

### R215 · fixed · Python

```
(?:^|,)[ \t]*([^ \t]+)[ \t]+realm=([\"']?)([^\"'\n]*)\2
```

- [17] §5.4, CVE-2021-3733 maintainers' patch; kind: fixed version

### R216 · fixed · Python

```
^(?:[^,]*,)*[ \t]*([^ \t]+)[ \t]+realm=([\"']?)([^\"']*)\2
```

- [17] §5.4, CVE-2021-3733 RegexScalpel repair; kind: fixed version

### R217 · vulnerable

```
a(b*|b*)c
```

- [17] §6 Related work; kind: ambiguous (polynomial)

### R218 · other

```
a+b
```

- [18] Regex 2 (claimed vulnerable by Li et al.); kind: author argues not vulnerable under full match

### R219 · other

```
ab*
```

- [19] §3 Figure 1; kind: illustration

### R220 · vulnerable · Python

```
<(.+?)(\s.*?)?>.*?</.+?>
```

- [20] Figure 1(a), tag_re (syntax-highlighting library, name obfuscated); kind: super-linear (ReDoS); attack: `static tools: '<></' * n ; PufferDoS: '<'*n+' '*n+'>'*n+'</'*n`; note: Python re.compile(r'...')

### R221 · vulnerable

```
.*a.*b
```

- [20] §2.1 Definitions 3-4; kind: polynomial; attack: `aa...ac (pump a, suffix c)`

### R222 · vulnerable

```
a+.*(cd|e)+f
```

- [20] §3 Figure 2 running example; kind: super-linear; attack: `pump units a, b, cd/e`

### R223 · vulnerable

```
.*a.*
```

- [20] §4.2.1 Pattern 2 (LIL) example; kind: LIL (polynomial)

### R224 · vulnerable

```
.*\s+
```

- [21] §II-C (Stack Overflow outage, July 2016); kind: polynomial (quadratic); attack: `post with 20,507 tab characters (as stated in the paper)`; note: Simplified K-regex form as printed in the paper, not the production regex

### R225 · vulnerable

```
a*b?c?a*a*a*
```

- [21] §II-C (Cloudflare outage, July 2019); kind: polynomial (|w|^4); attack: `typical traffic`; note: Simplified K-regex form as printed in the paper, not the production regex

### R226 · vulnerable

```
(a|a)+
```

- [21] §III-A Figure 2 / §VII-C; kind: exponential (infinitely ambiguous); attack: `a^k b`

### R227 · vulnerable

```
(a|aa)*
```

- [21] Figure 8 (appendix); kind: exponential ambiguity example

### R228 · vulnerable

```
.*.*
```

- [21] §X-A Perl analysis (repetition not cached); kind: polynomial

### R229 · other

```
(?=a+)\w+(?<=z+)
```

- [21] §IX-B.1 lookaround example (REWZWA); kind: lookaround

### R230 · vulnerable

```
<([a-z]+)>(a|a)+</\1>
```

- [21] §IX-C backreference with exponential sub-pattern (REWBR); kind: exponential with backreference; note: Extracted text shows '<[a-z]+)>' (opening parenthesis lost); reading used restores it

### R231 · vulnerable

```
('|\")\w+\1
```

- [21] §IX-E typical fixed-width backreference; kind: low polynomial

### R232 · vulnerable

```
(a|a)*b
```

- [22] §2.2, Figure 2; kind: exponential; attack: `aa...a (length k), no b`
- [36] §7.2.1 (avoided by Python and .NET); kind: exponential in other backtracking engines

### R233 · vulnerable

```
^(a+)+[a-zA-Z]$
```

- [23] Evil Regexes (variant); kind: exponential; attack: `aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa!`

### R234 · vulnerable

```
(ab){100}
```

- [24] §1 Introduction; kind: counting (illustrative)

### R235 · vulnerable · Snort/PCRE

```
%[^\x0d\x0a]{1000}
```

- [24] §1 Introduction (Snort); kind: counting blow-up for DFA-simulation matchers (RE2, grep, Rust, SRM)

### R236 · vulnerable

```
((a{10}){10}){10}
```

- [24] §1 footnote 3; kind: nested counting

### R237 · vulnerable

```
(a|b|ab)*bc
```

- [24] §2 backtracking example (from Rathnayake's thesis); kind: exponential (backtracking matchers: Java, Python, .NET); attack: `(ab)^n ac, n=50`
- [36] §1 Introduction; kind: exponential; attack: `(ab)^n ac`

### R238 · vulnerable

```
.*a.{k}
```

- [24] §4.1; kind: counting: NFA/DFA blow-up (k is a parameter)

### R239 · vulnerable

```
.*a.{100}
```

- [24] §5, Figure 1a; kind: counting

### R240 · vulnerable · Snort/PCRE

```
^HOST\x09*[^\x20]{1000}
```

- [24] §5 Example 5.1 (simplified Snort regex); kind: counting, attacks RE2; attack: `COUNTING text: lines HOSTaaa...a, HOST\x09bbb...b, HOST\x09\x09ccc...c (RE2 23x slower)`

### R241 · vulnerable

```
\^.{20}\$
```

- [24] §6.4 R2 (grep >100 s); kind: counting, attacks grep; note: As printed

### R242 · vulnerable

```
\^_.{19}\$
```

- [24] §6.4 R2 (grep >100 s); kind: counting, attacks grep; note: As printed

### R243 · vulnerable · Snort/PCRE

```
Oid=[^\0D\x0A]{1000}
```

- [24] Appendix A Example 1 (Snort); kind: counting; attack: `lines (Oid=)^250 Oid, (Oid=)^249 OidOid=, ... ; RE2 228 s, Rust 96.7 s on 50 MB`; note: \0D is a typo in the source

### R244 · vulnerable · Snort/PCRE

```
<[^>\x20]{500}
```

- [24] Appendix A Example 2 (Snort); kind: counting; attack: `(<)^500, (<)^99 Q (<)^400, ... ; RE2 and SRM time out`

### R245 · vulnerable · Snort/PCRE

```
[?&]u=[^&\s]{35}
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 46310 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3

### R246 · vulnerable · Snort/PCRE

```
<hostname>.{0,250}[\x60\x3b\x7c\x24\x28\x26]
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 31068 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3

### R247 · vulnerable · Snort/PCRE

```
\(\s*TIMESTAMP\s*(\s*(\x27[^\x27]+’|\x22[^\x22]+\x22)\s*,)\s*((\x27[^\x27]{1000,})|(\x22[^\x22]{1000,}))
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 2644 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3; note: As printed in the PDF text; ’ is probably ' or \x27 in the original Snort rule.

### R248 · vulnerable · Snort/PCRE

```
src\s*\x3D(3D)?\s*[’\"][^’\"]{244}
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 13364 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3; note: As printed in the PDF text; ’ is probably ' or \x27 in the original Snort rule.

### R249 · vulnerable · Snort/PCRE

```
value\s*=\s*[\x27\x22][^\x27\x22]{257}
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 19925 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3

### R250 · vulnerable · Snort/PCRE

```
TIME_ZONE\s*=\s*((\x27[^\x27]{1000,})|(\x22[^\x22]{1000,}))
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 2102614 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3

### R251 · vulnerable · Snort/PCRE

```
\s*\x28(\x27[^\x27]{64}|\x27[^\x27]*\x27\s*,\s*\x27[^\x27]{64})
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 17659 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3

### R252 · vulnerable · Snort/PCRE

```
USING\s*((\x27[^\x27]{1000})|(\x22[^\x22]{1000}))
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 2611 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3

### R253 · vulnerable · Snort/PCRE

```
[?&]p=[^&\s]{260}
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 46309 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3

### R254 · vulnerable · Snort/PCRE

```
[?&]sn=[^&]{129}
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 39982 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3

### R255 · vulnerable · Snort/PCRE

```
NUMTO(DS|YM)INTERVAL\s*\(\s*\d+\s*,\s*((\x27[^\x27]{1000,})|(\x22[^\x22]{1000,}))
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 2651 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3

### R256 · vulnerable · Snort/PCRE

```
TO_CHAR\s*\(\s*SYSTIMESTAMP\s*,\s*(\x27[^\x27]{256}|\x22[^\x22]{256})
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 2102699 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3

### R257 · vulnerable · Snort/PCRE

```
SET\s*EXPLAIN\s*FILE\s*TO\s*[\x22\x27][^\x22\x27]{927}
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 19121 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3

### R258 · vulnerable · Snort/PCRE

```
\(\s*(\x27[^\x27]*’|\x22[^\x22]+\x22)\s*,\s*(true|false)\s*,\s*((\x27[^\x27]{1000,})|(\x22[^\x22]{1000,}))
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 2640 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3; note: As printed in the PDF text; ’ is probably ' or \x27 in the original Snort rule.

### R259 · vulnerable · Snort/PCRE

```
embed src=\s*(\x27[^\x27]{1000}|\x22[^\x22]{1000}|[^\s\x22\x27]{1000})
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 15114 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3

### R260 · vulnerable · Snort/PCRE

```
document\.execCommand \(\s*[\x22\x27]InsertUnorderedList[\x22\x27]\s*\)\s*\x3B.{0,250}\s*\w+\.swapNode
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 29679 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3

### R261 · vulnerable · Snort/PCRE

```
\(\s*[A-Za-z\(\)\"\’\.\=\]{1,75}\s*\)\s*document\.execCommand\(\s*[\x22\x27]Undo[\x22\x27]\s*\)\s*\x3B
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 39707 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3; note: As printed in the PDF text; ’ is probably ' or \x27 in the original Snort rule.

### R262 · vulnerable · Snort/PCRE

```
folder\s*name\s*=\s*[\x22][^\x22]{200}
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 39709 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3

### R263 · vulnerable · Snort/PCRE

```
folder\s*name\s*=\s*[\x27][^\x27]{200}
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 27805 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3

### R264 · vulnerable · Snort/PCRE

```
\/3001[0-9A-F]{262,304}
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 20889 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3

### R265 · vulnerable · Snort/PCRE

```
<\s*valitem[^>]*\s(value|name)\s*=\s*([\x22\x27])[^\x22\x27]{104}
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 16516 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3
- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R266 · vulnerable · Snort/PCRE

```
sys\x2eolapimpl\x5ft\x2eodcitablestart\x28[^\x2c]+\x2c[^\x2c]+\x2c\s*\x27?[^\x2c\x27]{303}
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 29184 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3

### R267 · vulnerable · Snort/PCRE

```
encoding\x3D[\x22\x27][^\x22\x27]{1024}
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 14991 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3

### R268 · vulnerable · Snort/PCRE

```
select\s+xmlquery\s*\x28\s*(\x27|\x22)[^\x27\x22]{512}
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 43005 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3

### R269 · vulnerable · Snort/PCRE

```
[?&]psk=[^&]{256}
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 29185 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3

### R270 · vulnerable · Snort/PCRE

```
version\x3D[\x22\x27][^\x22\x27]{1024}
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 33310 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3

### R271 · vulnerable · Snort/PCRE

```
\x3C\x21ENTITY\s+.*\s+\x22\x26[^\x22]{700}
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 27808 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3
- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R272 · vulnerable · Snort/PCRE

```
\x2f\?[a-f0-9]{60,66}
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 42078 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3

### R273 · vulnerable · Snort/PCRE

```
[?&](cmd|pwd|usr)=[^&]{64}
```

- [24] Table 4 (Snort 3 + Hyperscan), SID 2488 (SID mapping by row order; check); kind: counting, slows Hyperscan in Snort 3

### R274 · vulnerable · Snort/PCRE

```
name=\s*[^\r\n\x3b\s\x2c]{300}
```

- [24] Table 4 (Snort 3 + Hyperscan), last row; kind: counting, slows Hyperscan in Snort 3

### R275 · vulnerable · Snort/PCRE

```
\sPARTIAL.*BODY\.PEEK\[[^\]]\1024
```

- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine; note: \1024 (missing braces) is as printed in the source

### R276 · vulnerable · Snort/PCRE

```
Subject\x3a\x20[^\n]*\x3fQ\x3f[^\n]{512}
```

- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R277 · vulnerable · Snort/PCRE

```
\d{3}\s+[^\n]{1019}
```

- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R278 · vulnerable · Snort/PCRE

```
\x2fnds[^\r\n]{1000}
```

- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R279 · vulnerable · Snort/PCRE

```
\s{230,}\.htr
```

- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R280 · vulnerable · Snort/PCRE

```
Oid\x3D[^\x0D\x0A]{1000}
```

- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R281 · vulnerable · Snort/PCRE

```
\x3cimg[^\x3e]*src\x3d(\x22|\x27)?[^\x22\x27\s]{300}
```

- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R282 · vulnerable · Snort/PCRE

```
php.*\x3f[^\n]{256}
```

- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R283 · vulnerable · Snort/PCRE

```
host=[^&]{1024}
```

- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R284 · vulnerable · Snort/PCRE

```
GET\s\x2f[^\r\n]{900}
```

- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R285 · vulnerable · Snort/PCRE

```
\x28\x3f\x3d[^)]{300}
```

- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R286 · vulnerable · Snort/PCRE

```
object\s[^>]*type\s*=\s*[\x22\x27][^\x22\x27]*\x2f{32}
```

- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R287 · vulnerable · Snort/PCRE

```
\w{3}\x25\x30\x30[^\r\n]{2000}
```

- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R288 · vulnerable · Snort/PCRE

```
\x2fnds\x2f[^&\r\n\x3b]{500}
```

- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R289 · vulnerable · Snort/PCRE

```
akey=[^&]{500}
```

- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R290 · vulnerable · Snort/PCRE

```
https?\x3a\x2f\x2f[^\n\r]{1000}
```

- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R291 · vulnerable · Snort/PCRE

```
-group[^\r\n\s]{1280}
```

- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R292 · vulnerable · Snort/PCRE

```
sid=[^&\x3b\r\n]{255}
```

- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R293 · vulnerable · Snort/PCRE

```
\sCREATE\s[^\n]{1024}
```

- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R294 · vulnerable · Snort/PCRE

```
(Context|Action)\x3D[^\x26\x3b]{1024}
```

- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R295 · vulnerable · Snort/PCRE

```
(\(\s*(\x27[^\x27]*\x27|\x22[^\x22]+\x22)\s*,\s*(\x27[^\x27]{1075,}|\x22[^\x22]{1075,})|\(\s*(\x27[^\x27]{1075,}|\x22[^\x22]{1075,})|\(\s*((\x27[^\x27]*\x27|\x22[^\x22]+\x22)\s*,\s*){2}(\x27[^\x27]{1075,}|\x22[^\x22]{1075,}))
```

- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R296 · vulnerable · Snort/PCRE

```
zip\x3a\x2f\x2f[^\x0A\x20\x09\x0B\x0C\x85\x3E\x3C]{400}
```

- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R297 · vulnerable · Snort/PCRE

```
Template\x3D[^\x0D\x0A]{1000}
```

- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R298 · vulnerable · Snort/PCRE

```
password=[^\x26]{1024}
```

- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R299 · vulnerable · Snort/PCRE

```
\sFETCH\s[^\n]{500}
```

- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R300 · vulnerable · Snort/PCRE

```
actserver=[^&]{982}
```

- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R301 · vulnerable · Snort/PCRE

```
actserver=[^&]{987}
```

- [24] Table 5 (NVIDIA BlueField-2 hardware regex engine, Snort subset); kind: counting, slows BlueField-2 engine

### R302 · vulnerable

```
(x+x+)+y
```

- [25] Nested quantifiers; kind: exponential; attack: `xxxxxxxxxxy; then without y, 10-19 x's`

### R303 · fixed

```
xx+y
```

- [25] Rewrite removing nesting; kind: fixed version of (x+x+)+y

### R304 · fixed

```
x{2,}y
```

- [25] Rewrite removing nesting; kind: fixed version of (x+x+)+y

### R305 · other

```
(a+b+|c+d+)+y
```

- [25] Mutually exclusive alternatives (safe); kind: safe (alternatives cannot overlap); attack: `aaaabbbbccccdddd`

### R306 · fixed

```
(x+x+)++y
```

- [25] Possessive quantifier fix; kind: fixed version; attack: `21 x's, no y`

### R307 · fixed

```
(?>(x+x+)+)y
```

- [25] Atomic group fix; kind: fixed version; attack: `21 x's, no y`

### R308 · vulnerable

```
^(.*?,){11}P
```

- [25] CSV record example; kind: exponential-ish (lazy dot under bounded repetition); attack: `1,2,3,4,5,6,7,8,9,10,11,12,13`

### R309 · fixed

```
^([^,\r\n]*,){11}P
```

- [25] CSV record fixes; kind: fixed version; attack: `1,2,3,4,5,6,7,8,9,10,11,12,13`

### R310 · fixed

```
^(?>(.*?,){11})P
```

- [25] CSV record fixes; kind: fixed version; attack: `1,2,3,4,5,6,7,8,9,10,11,12,13`

### R311 · fixed

```
^(?>((?>[^,\r\n]*),){11})P
```

- [25] CSV record fixes; kind: fixed version; attack: `1,2,3,4,5,6,7,8,9,10,11,12,13`

### R312 · fixed

```
^(?>([^,\r\n]*+,){11})P
```

- [25] CSV record fixes; kind: fixed version; attack: `1,2,3,4,5,6,7,8,9,10,11,12,13`

### R313 · vulnerable

```
<html>.*?<head>.*?<title>.*?</title>.*?</head>.*?<body[^>]*>.*?</body>.*?</html>
```

- [25] HTML file without </html>; kind: polynomial (high degree); attack: `HTML file missing </html>`

### R314 · fixed

```
<html>(?>.*?<head>)(?>.*?<title>)(?>.*?</title>)(?>.*?</head>)(?>.*?<body[^>]*>)(?>.*?</body>).*?</html>
```

- [25] HTML fix with atomic groups; kind: fixed version; note: Page shows a space after '<body[^>]*>)', removed here

### R315 · vulnerable

```
(x\w{1,10})+y
```

- [26] Nested quantifiers; kind: exponential; attack: `long run of x, no y`

### R316 · fixed

```
(x[\w-[x]]{1,10})+y
```

- [26] Fixes for (x\w{1,10})+y (character class subtraction / intersection); kind: fixed version; note: Uses .NET / Java class subtraction or intersection syntax

### R317 · fixed

```
(x[\w&&[^x]]{1,10})+y
```

- [26] Fixes for (x\w{1,10})+y (character class subtraction / intersection); kind: fixed version; note: Uses .NET / Java class subtraction or intersection syntax

### R318 · fixed

```
(x[a-wyz0-9_]{1,10})+y
```

- [26] Fixes for (x\w{1,10})+y (character class subtraction / intersection); kind: fixed version; note: Uses .NET / Java class subtraction or intersection syntax

### R319 · vulnerable

```
(.|\s)*
```

- [26] Overlapping alternation; kind: exponential; attack: `run of spaces`

### R320 · fixed

```
(.|\n)*
```

- [26] Fixes for (.|\s)*; kind: fixed version

### R321 · fixed

```
[\r\n\t\x20-\x7E]*
```

- [26] Fixes for (.|\s)*; kind: fixed version

### R322 · other

```
[0-9]*\.[0-9]+|[0-9]+
```

- [26] Overlapping alternation that is acceptable; kind: acceptable (linear-ish); attack: `digits only`

### R323 · vulnerable

```
a.*?b.*?c
```

- [26] Sequential lazy quantifiers; kind: polynomial; attack: `input where c cannot match`

### R324 · fixed

```
a[^b]*b[^c]*c
```

- [26] Fixes for a.*?b.*?c; kind: fixed version

### R325 · fixed

```
a[^b]*+b[^c]*+c
```

- [26] Fixes for a.*?b.*?c; kind: fixed version

### R326 · vulnerable · JavaScript, JavaScript / Perl

```
^(\w+\s?)*$
```

- [27] Example (hangs); kind: exponential; attack: `An input string that takes a long time or even makes this regexp hang!`; note: Page notes V8 8.8+ handles this case
- [28] Demonstrative Examples 1 (JavaScript) and 2 (Perl), bad code; kind: exponential; attack: `Bad characters: $@# (benign test string)`; note: Flag /i

### R327 · vulnerable · JavaScript

```
^(\d+)*$
```

- [27] Example (hangs); kind: exponential; attack: `012345678901234567890123456789z`

### R328 · fixed · JavaScript

```
^(\w+\s)*\w*$
```

- [27] Fix (fewer combinations); kind: fixed version

### R329 · fixed · JavaScript, JavaScript / Perl

```
^((?=(\w+))\2\s?)*$
```

- [27] Fix (lookahead emulating possessive); kind: fixed version
- [28] Demonstrative Examples 1 and 2, good code; kind: fixed version; note: Flag /i

### R330 · fixed · JavaScript

```
^((?=(?<word>\w+))\k<word>\s?)*$
```

- [27] Fix (named-group lookahead); kind: fixed version

### R331 · vulnerable · JavaScript

```
A(B|C+)+D
```

- [29] Introductory example; kind: exponential; attack: `ACCCCCCCCCCCCCCCCCCCCCCCCCCCCX (~1.8 s)`

### R332 · fixed · JavaScript

```
D[oD]?(\[[^\[\]]*\]|\s)+MMMM?
```

- [29] moment.js fix; kind: fixed version

### R333 · fixed · JavaScript

```
D[oD]?(\[[^\[\]]*\]|\s+){0,10}MMMM?
```

- [29] Suggested bounded-quantifier mitigation; kind: mitigated version

### R334 · fixed · Ruby

```
A(?>B|C+)+D
```

- [29] Atomic group fix (Ruby syntax); kind: fixed version

### R335 · fixed · JavaScript

```
A(?=(B|C+))\1+D
```

- [29] Lookahead workaround for JavaScript; kind: fixed version; attack: `ACCCCCCCCCCCCCCCCCCCCCCCCCCCCCX (~94 ms)`

### R336 · vulnerable

```
a+$
```

- [30] §7.2.1; kind: polynomial (quadratic) under partial-match APIs in many languages
- [32] Table 3, POLS / PTLS examples; kind: polynomial

### R337 · vulnerable

```
^[\s\S]*?a+$
```

- [30] §7.2.1 (full-match variant used to query detectors); kind: polynomial

### R338 · vulnerable

```
(a{1,1000}){1,1000}$
```

- [30] §7.2.1; kind: exponential (detectors time out)

### R339 · vulnerable

```
<(.*)>.*</\1>
```

- [31] §II Overview (inspired by a blog regex); kind: polynomial (quadratic), backreference; attack: `<><>< ... ></>  (pump ><)`; note: Converted from the paper's notation (· = ., subscripted group numbers dropped).

### R340 · fixed

```
<([^>]*)>[^<]*</\1>
```

- [31] §II Overview, REMEDY repair; kind: repaired version; note: Converted from the paper's notation (· = ., subscripted group numbers dropped).

### R341 · other

```
((?=a)*)*
```

- [31] Example III.2; kind: invulnerable, O(n); attack: `a^n b`

### R342 · vulnerable

```
(a*)\1
```

- [31] Example III.3 / IV.2; kind: vulnerable, Ω(n²), backreference; attack: `a^n b`; note: Converted from the paper's notation (· = ., subscripted group numbers dropped).

### R343 · other

```
((?=.*).)*
```

- [31] Example IV.3 (violates RWS1U: repetition in lookahead); kind: not RWS1U; note: Converted from the paper's notation (· = ., subscripted group numbers dropped).

### R344 · vulnerable

```
.*(?=[ ]*[;]).*
```

- [31] §VI RQ2 quality example (from Davis et al. ecosystem dataset); kind: vulnerable; note: Converted from the paper's notation (· = ., subscripted group numbers dropped).

### R345 · fixed

```
[^;]*[;].*
```

- [31] §VI RQ2 repair (edit distance 7); kind: repaired version; note: Converted from the paper's notation (· = ., subscripted group numbers dropped).

### R346 · vulnerable

```
(?=[^,]).*,(?=[^,]).*,(?=[^,]).*,(?=[^,]).*,.+
```

- [31] §VI RQ3 optimization example; kind: vulnerable (violates RWS1U in many places); note: Converted from the paper's notation (· = ., subscripted group numbers dropped).

### R347 · vulnerable

```
.*.*=
```

- [31] §VI-E (from Davis et al. ecosystem dataset); kind: vulnerable (polynomial); note: Converted from the paper's notation (· = ., subscripted group numbers dropped).

### R348 · fixed

```
..*(?<=[=])
```

- [31] §VI-E REMEDY repair of .*.*=; kind: repaired version; note: Converted from the paper's notation (· = ., subscripted group numbers dropped).

### R349 · fixed

```
[^=]*[=]([=]|[^=][^=]*[=])*
```

- [31] §VI-E DFA-based repair of .*.*= (prior work [41]); kind: repaired version; note: Converted from the paper's notation (· = ., subscripted group numbers dropped).

### R350 · vulnerable

```
<span[^>]*font-style:italic[^>]*>
```

- [31] §VI-E (from Davis et al. ecosystem dataset); kind: vulnerable (polynomial); note: Converted from the paper's notation (· = ., subscripted group numbers dropped).

### R351 · vulnerable

```
(?=(.*)[ ]([0-9][:]\1[:][:])*).*
```

- [31] §VI RQ1 scalability example (Davis et al. dataset); kind: vulnerable (violates RWS1U condition 2); note: Converted from the paper's notation (· = ., subscripted group numbers dropped).

### R352 · other

```
aa(a*|bc)+
```

- [32] §2.1 loop sub-regex example; kind: exponential (loop with overlapping branch)

### R353 · vulnerable

```
^(a|b|ab)+$
```

- [32] Table 1 motivating examples (C1: equivalent-looking regexes, some exponential, some benign); kind: exponential or benign (table pairs not recoverable from text)

### R354 · vulnerable

```
^(a|ab)+$
```

- [32] Table 1 motivating examples (C1: equivalent-looking regexes, some exponential, some benign); kind: exponential or benign (table pairs not recoverable from text)

### R355 · vulnerable

```
^(b|ab|a)+$
```

- [32] Table 1 motivating examples (C1: equivalent-looking regexes, some exponential, some benign); kind: exponential or benign (table pairs not recoverable from text)

### R356 · vulnerable

```
^(a(b|b)c)+$
```

- [32] Table 1 motivating examples (C1: equivalent-looking regexes, some exponential, some benign); kind: exponential or benign (table pairs not recoverable from text)

### R357 · vulnerable

```
^(ab+)+a(\w+)$
```

- [32] Table 3, PTLS example; kind: PTLS (polynomial)

### R358 · vulnerable

```
a(ba*)+$
```

- [32] Table 3, POLS / PTLS examples; kind: polynomial

### R359 · vulnerable

```
a+a+
```

- [32] Table 3, POLS / PTLS examples; kind: polynomial

### R360 · vulnerable

```
a|[ab](c+)+d
```

- [32] Table 4, disturbance cases 1-5; kind: exponential, attack disturbed by surrounding sub-regex; attack: `successful: x=b, y=c (x prefix, y pump, z suffix)`

### R361 · vulnerable

```
ab|a([bc]+)+d
```

- [32] Table 4, disturbance cases 1-5; kind: exponential, attack disturbed by surrounding sub-regex; attack: `successful: x=a, y=c (x prefix, y pump, z suffix)`

### R362 · vulnerable

```
ab*c|a(b+)+[^cd]
```

- [32] Table 4, disturbance cases 1-5; kind: exponential, attack disturbed by surrounding sub-regex; attack: `successful: x=a, y=b, z=d (x prefix, y pump, z suffix)`

### R363 · vulnerable

```
a(a|((a[bc])+)+)b
```

- [32] Table 4, disturbance cases 1-5; kind: exponential, attack disturbed by surrounding sub-regex; attack: `successful: x=a, y=ac (x prefix, y pump, z suffix)`

### R364 · vulnerable

```
a([^a]|[^b])+[^d]
```

- [32] Table 4, disturbance cases 1-5; kind: exponential, attack disturbed by surrounding sub-regex; attack: `successful: x=a, y=d (x prefix, y pump, z suffix)`

### R365 · other

```
(a+b)+c*
```

- [32] §3.1 footnote 1; kind: nested loop example

### R366 · vulnerable · JavaScript

```
\"(?:\\.|[^\"\\\r\n])*\"|'(?:\\.|[^'\\\r\n])*'
```

- [32] §4.4 Case Study #5, prismjs CVE-2021-3801 (string sub-pattern); kind: POLS (polynomial); attack: `'"' + '\\"' × 15000`; note: Part of a larger regex assembled with .source/.replace

### R367 · vulnerable · JavaScript

```
^[\s\uFEFF\xA0]+|[\s\uFEFF\xA0]+$
```

- [32] §4.4 Case Study #9, node-emoji (trim); kind: polynomial (disturbance case 2); attack: `'a' + '\t' × 15000 + '!'`; note: Flag /g

### R368 · vulnerable

```
<\?(=|php)(.+?)\?>
```

- [33] §6.5 case study (vulnerable); kind: vulnerable; note: Repaired to <\?(=|php)([^\?>]+?)\?>

### R369 · fixed

```
<\?(=|php)([^\?>]+?)\?>
```

- [33] §6.5 case study (repaired); kind: repaired version

### R370 · vulnerable

```
<a href=\"https://([^\"]+)\">(.+?)</a>
```

- [33] §6.5 case study (vulnerable); kind: vulnerable; note: Repaired to <a href=\"https://([^\"]+)\">([^<]+)</a>

### R371 · fixed

```
<a href=\"https://([^\"]+)\">([^<]+)</a>
```

- [33] §6.5 case study (repaired); kind: repaired version

### R372 · vulnerable

```
@@ \-(\d+),?(\d+)? \+(\d+),?(\d+)? @@
```

- [33] §6.5 case study (git diff header, vulnerable); kind: vulnerable

### R373 · vulnerable

```
<(named-content.*?)>
```

- [33] Appendix C.1 (RegexScalpel failure example); kind: vulnerable

### R374 · vulnerable

```
^\n*(.*?)\s*$
```

- [33] Appendix E pair 1 (vulnerable); kind: vulnerable

### R375 · vulnerable

```
image:: (.*\.png)
```

- [33] Appendix E pair 2 (vulnerable); kind: vulnerable

### R376 · vulnerable

```
/i18n/(.+)\.json$
```

- [33] Appendix E pair 3 (vulnerable); kind: vulnerable

### R377 · fixed

```
^\n{0,1000}(.{0,1000})\s{0,1000}$
```

- [33] Appendix E LLM repairs; kind: repaired version

### R378 · fixed

```
^\n*[\s\S]*\s*$
```

- [33] Appendix E LLM repairs; kind: repaired version

### R379 · fixed

```
image:: (.{0,500}\.png)
```

- [33] Appendix E LLM repairs; kind: repaired version

### R380 · fixed

```
/i18n/(.{0,500})\.json$
```

- [33] Appendix E LLM repairs; kind: repaired version

### R381 · vulnerable · Snort/PCRE

```
classid=\s*[\x22\x27]\s*[A-Za-z\:\{-]{0,42}((\x26\x23\d{2,3}\x3B){2}[^\x22\x27]{0,25}){5}
```

- [34] Example 1 / Table 2 #4 (Snort); kind: nested counting; slows RE2 (1,612 ms partial match); attack: `EvilStrGen 100 kB string`; note: PDF text uses ∗ and ˆ; converted to * and ^.

### R382 · vulnerable

```
.*cc.*(cor.*ang.*|heart.*|icd.*|pace.*|cardi.*|lhc.*|aortic.*|.rhc.*|dual.*lead.*|cabg.*|trans.*).*echo
```

- [34] Example 2 / Table 2 #6 (Regex101); kind: nondeterminism, no counting; slows RE2 (~2.2 s); attack: `EvilStrGen 100 kB string`; note: PDF text uses ∗ and ˆ; converted to * and ^.

### R383 · vulnerable

```
.*a.{300}
```

- [34] Table 2 #1 (NuGet) / Example 3; kind: DFA blow-up + counting; slows RE2 (6,273 ms); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R384 · vulnerable · Zeek

```
^.*[aA][pP][oO][pP][^\x0a]{256}
```

- [34] Table 2 #2 (Zeek); kind: DFA blow-up + counting; slows RE2; note: PDF text uses ∗ and ˆ; converted to * and ^.

### R385 · vulnerable

```
\A(\".{60,}\"\n){2}\Z
```

- [34] Table 2 #3; kind: nested + unbounded counting; slows RE2 (7.3 s); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R386 · vulnerable · Snort/PCRE

```
filename\x3d[^\r\n]*(\x2e[^\x22\x27\r\n]{18,}[\x22\x27])
```

- [34] Table 2 #5 (Snort); kind: unbounded counting; slows RE2 (5.4 s); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R387 · vulnerable

```
t[\d|\w]{32}
```

- [34] Table 2 #7 (NuGet); kind: counting; slows RE2 partial match (3.7 s); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R388 · vulnerable

```
[\p{L}\p{N}- ]{1,25}$
```

- [34] Table 2 #8; kind: Unicode classes + counting; slows RE2 partial match; note: PDF text uses ∗ and ˆ; converted to * and ^.

### R389 · vulnerable

```
(\W\D){5}$
```

- [34] Table 2 #9 (synthetic running example); kind: counting unfolding + partial-match nondeterminism; slows RE2 (5.8 s); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R390 · vulnerable

```
.*\W\D\W\D\W\D\W\D\W\D$
```

- [34] §5 running example (unfolded form); kind: same as .*(\W\D){5}$; note: PDF text uses ∗ and ˆ; converted to * and ^.

### R391 · vulnerable

```
.*(aa){100}
```

- [34] §1 examples outside GadgetCA's supported class; kind: counting; note: PDF text uses ∗ and ˆ; converted to * and ^.

### R392 · vulnerable

```
.*a{0,100}a{200}1
```

- [34] §1 examples outside GadgetCA's supported class; kind: counting; note: PDF text uses ∗ and ˆ; converted to * and ^.

### R393 · vulnerable

```
(a|b)*a(a|b){2^n}
```

- [34] §4.2 Gelade example (n is a parameter); kind: doubly-exponential minimal DFA; note: PDF text uses ∗ and ˆ; converted to * and ^. 2^n is a parameter, not literal syntax.

### R394 · vulnerable · Go

```
(?s)<(?:style|script)[^<>]*>.*?</(?:style|script)>|</?[a-z][a-z0-9]*[^<>]*>|<!--.*?-->
```

- [34] Figure 7 / Example 7 (unknwon/com, Go; 54 projects incl. seccome/Ehoney); kind: super-linear in Go's engine; attack: `10 MB PoC starting <!--\x04+\x05\x16\x0B<!--<!--X\x1A?... took 769 s`; note: PDF text uses ∗ and ˆ; converted to * and ^. Figure 7 prints the comment branch with en dashes; Table 8 row 2 prints '<!--.*?-->'.

### R395 · vulnerable · Go / Rust

```
\x1bPtmux;\x1b\x1b.*?[^\x1b]\x1b\\|\x1b(_G|P[0-9;]*q).*?\x1b\\\r?|\x1b]1337;.*?\a
```

- [34] Table 8 real-world vulnerable regex (junegunn/fzf); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R396 · vulnerable · Go / Rust

```
\$(?:\{([^}]+)\}|([a-zA-Z\d_]+))
```

- [34] Table 8 real-world vulnerable regex (sxyazi/yazi); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R397 · vulnerable · Go / Rust

```
(?:[^”])*[^,]”|“(?:[^”])*[^,]”
```

- [34] Table 8 real-world vulnerable regex (jdkato/prose and 4 others); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^. Typographic quotes (” ’ “) are as printed; the source code probably uses straight quotes.

### R398 · vulnerable · Go / Rust

```
<[^>]*>|&#?\w+;|[gl]t;
```

- [34] Table 8 real-world vulnerable regex (ajour/ajour); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^.
- [34] Table 8 real-world vulnerable regex (mimblewimble/grin-gui); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R399 · vulnerable · Go / Rust

```
\$(\$|[a-zA-Z0-9_]+|\([^)]+\)|\{[^}]+\})
```

- [34] Table 8 real-world vulnerable regex (getsentry/sentry-cli); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R400 · vulnerable · Go / Rust

```
(\([^)]*\)|♪[^♪]*♪|[A-Z]{2,} ?:)
```

- [34] Table 8 real-world vulnerable regex (emk/subtitles-rs); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R401 · vulnerable · Go / Rust

```
^([a-zA-Z0-9-_./]+) m\\|([^|]+)\\|([is]{0,2})(?: (.*))?$
```

- [34] Table 8 real-world vulnerable regex (qiwentaidi/Slack); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R402 · vulnerable · Go / Rust

```
(?i)X-Amz-Signature|File|Policy|X-Ignore-.+
```

- [34] Table 8 real-world vulnerable regex (sodafoundation/strato); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R403 · vulnerable · Go / Rust

```
\r\n|\r|\n+|\<[\S\s]+?\>
```

- [34] Table 8 real-world vulnerable regex (Away0x/gin_bbs); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R404 · vulnerable · Go / Rust

```
(\[\”(.*?)\”\])|(\[\’(.*?)\’\])
```

- [34] Table 8 real-world vulnerable regex (TIBCOSoftware/mashling); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^. Typographic quotes (” ’ “) are as printed; the source code probably uses straight quotes.

### R405 · vulnerable · Go / Rust

```
(\(.*\))|([., ]+(com|inc)[ ,.]*$)|( )|(^@)|([&@].*)$
```

- [34] Table 8 real-world vulnerable regex (istio-ecosystem/istio-coredns-plugin); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R406 · vulnerable · Go / Rust

```
\$(\w+)|\[\[([\s\S]+?)(?::(\w+))?\]\]|\${(\w+)(?:\.([^:^\}]+))?(?::(\w+))?}
```

- [34] Table 8 real-world vulnerable regex (paveldanilin/grafana-csv-plugin); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R407 · vulnerable · Go / Rust

```
<([^>]|\n)*>|\t|\r
```

- [34] Table 8 real-world vulnerable regex (kevinwatt/ed2kcrawler); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R408 · vulnerable · Go / Rust

```
(\x1b[^m]*m|\x1b\[\d+C)
```

- [34] Table 8 real-world vulnerable regex (roosta/oozz); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R409 · vulnerable · Go / Rust

```
\x1B(?:\[[0-?]*[- /]*[@-~]|_[^\\]*;[^\\]*\\)
```

- [34] Table 8 real-world vulnerable regex (Notarin/hayabusa); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R410 · vulnerable · Go / Rust

```
\s*impl(<.*?>)?\s+(\w+)(<.*?>)?(\s+for\s+(\w+))?
```

- [34] Table 8 real-world vulnerable regex (colin353/universe); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R411 · vulnerable · Go / Rust

```
^\\|(\\d+)\\|\\W+?(.+)$
```

- [34] Table 8 real-world vulnerable regex (psaia/allwrite-docs); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R412 · vulnerable · Go / Rust

```
!\[.*?\]\((.*?)\)|<img.*?src=[\’\”](.*?)[\’\”].*?>
```

- [34] Table 8 real-world vulnerable regex (cnych/sinaimgmover); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^. Typographic quotes (” ’ “) are as printed; the source code probably uses straight quotes.

### R413 · vulnerable · Go / Rust

```
\$\$|\$(\w+)|\$\{(\w+)(?::-([^}]+)?)?\}
```

- [34] Table 8 real-world vulnerable regex (f1shl3gs/vertex); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R414 · vulnerable · Go / Rust

```
(?ims).+?src=\s*?”(.+?)”|’(.+?)’
```

- [34] Table 8 real-world vulnerable regex (crawlerclub/ce); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^. Typographic quotes (” ’ “) are as printed; the source code probably uses straight quotes.

### R415 · vulnerable · Go / Rust

```
<[^>]*>|\\n|\\t| +
```

- [34] Table 8 real-world vulnerable regex (emiruz/textextract); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R416 · vulnerable · Go / Rust

```
\$\d+|\$\{\d+:.+}
```

- [34] Table 8 real-world vulnerable regex (Universal-Variability-Language/uvl-lsp); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R417 · vulnerable · Go / Rust

```
(\[http[\S]+)(\{\{)|(\}\})|(\[\[)|(\]\])|(==)|:|\||\*
```

- [34] Table 8 real-world vulnerable regex (aryamancodes/xkcd-search); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R418 · vulnerable · Go / Rust

```
##.*?##|\{#.*?#\}
```

- [34] Table 8 real-world vulnerable regex (enginestein/aksarantara.ruby; ubcsanskrit/sanscript.rb); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R419 · vulnerable · Go / Rust

```
\*\*/|\*|[^[?*{]+|{[^}]+}|\?
```

- [34] Table 8 real-world vulnerable regex (alecthomas/bit); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R420 · vulnerable · Go / Rust

```
/\*{1,2}[\s\S]*?\*/|//[\s\S]*?\n
```

- [34] Table 8 real-world vulnerable regex (sjqzhang/gdi); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R421 · vulnerable · Go / Rust

```
\*|\[([^\]]*)\]
```

- [34] Table 8 real-world vulnerable regex (subdgtl/WFC); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R422 · vulnerable · Go / Rust

```
(,|#[^\n]*\n)
```

- [34] Table 8 real-world vulnerable regex (mrshoe/sol); kind: super-linear on non-backtracking engines (found by EvilStrGen); note: PDF text uses ∗ and ˆ; converted to * and ^.

### R423 · vulnerable · Snort/PCRE

```
^(mp3|ogg)
```

- [35] Figure 1, fictional rule sid:5678 (AudioPlayer jukebox), pcre predicate; kind: backtracking across rule predicates; attack: `fmt=mp3fmt=mp3fmt=mp3player=player=player=.exe.exe.exe (Figure 4)`; note: Used with content:"fmt=" ... relative

### R424 · vulnerable · Snort/PCRE

```
.exe|.com
```

- [35] Figure 1, fictional rule sid:5678, pcre predicate; kind: backtracking across rule predicates; attack: `same payload`

### R425 · vulnerable

```
(a|b|ab)*c
```

- [36] §1 Introduction; kind: exponential; attack: `(ab)^n`

### R426 · other

```
.*|(a|b|ab)*c
```

- [36] §4.1 (no attack: earlier .* alternative matches); kind: not vulnerable (left branch always succeeds)

### R427 · vulnerable

```
(a|b|ab)*c|.*
```

- [36] §4.2-4.3 examples; kind: exponential; attack: `x=ε, y=ab, z=ε (prefix x, pump y, suffix z)`

### R428 · vulnerable

```
c.*|(c|d)(a|b|ab)*e
```

- [36] §4.2-4.3 examples; kind: exponential; attack: `x=d, y=ab, z=ε (prefix x, pump y, suffix z)`

### R429 · vulnerable

```
(a|b).*|c*(a|ab|b)*d
```

- [36] §4.2-4.3 examples; kind: exponential; attack: `x=c, y=ab, z=ε (prefix x, pump y, suffix z)`

### R430 · vulnerable

```
(c|a|b)(a|b).*|c*(a|b|ab)*d
```

- [36] §4.2-4.3 examples; kind: exponential; attack: `x=cc, y=ab, z=ε (prefix x, pump y, suffix z)`

### R431 · vulnerable

```
(a|a|b|b)*(a.*|c)
```

- [36] §4.2-4.3 examples; kind: exponential; attack: `x=ε, y=b, z=ε (prefix x, pump y, suffix z)`

### R432 · vulnerable

```
d.*|((c|d)(a|a))*b
```

- [36] §4.2-4.3 examples; kind: exponential; attack: `x=ε, y=ca or x=ca, y=da (prefix x, pump y, suffix z)`

### R433 · vulnerable

```
a.*|(c*a(b|b))*d
```

- [36] §4.2-4.3 examples; kind: exponential; attack: `x=ε, y=cab or x=cab, y=ab (prefix x, pump y, suffix z)`

### R434 · vulnerable

```
([a-z]*)*
```

- [36] §4.3 (Python defect example); kind: exponential

### R435 · vulnerable

```
([a-c]|b)*d
```

- [36] §7.2.1 (avoided by Python and .NET); kind: exponential in other backtracking engines

### R436 · vulnerable

```
([^a]*b)*[^c]{1000}
```

- [36] §7.2 pruning example; kind: exponential; attack: `pumps bb, bab`

### R437 · vulnerable

```
([a-zA-z]:(((([-*\.*\w+\s+\d+]+)|(w+)\)+)(w+.zip)|(w+.ZIP))
```

- [36] §7.2.2 RegExLib (as printed; garbled); kind: exponential; attack: `prefix z:\, pump \zzz\`; note: As printed in the extracted text; parentheses unbalanced, likely garbled

### R438 · vulnerable

```
^(([a-zA-Z0-9_\-\.]+)@([a-zA-Z0-9_\-\.]+)\.([a-zA-Z]{2,5}){1,25})+([;.](([a-zA-Z0-9_\-\.]+)@([a-zA-Z0-9_\-\.]+)\.([a-zA-Z]{2,5}){1,25})+)*$
```

- [36] §7.2.2 RegExLib (email list); kind: exponential; note: Changing {1,25} to {1,5} makes the analyser return immediately

### R439 · vulnerable

```
(a|b|ab)*c$
```

- [36] §7.3 comparison with SDL Regex Fuzzer; kind: exponential (SDL fuzzer slow to find)

### R440 · other

```
^.*|(a|b|ab)*c$
```

- [36] §7.3 comparison with SDL Regex Fuzzer; kind: SDL fuzzer reports safe

### R441 · vulnerable

```
^(a|b|ab)*c|.*$
```

- [36] §7.3 comparison with SDL Regex Fuzzer; kind: exponential

### R442 · vulnerable

```
(a|b|c|ab|bc)*a.*
```

- [36] §7.3 comparison with SDL Regex Fuzzer; kind: exponential (only pump bc works)

### R443 · vulnerable

```
(a|b)*[^c].*|(c)*(a|b|ab)*d
```

- [36] §7.3 comparison with SDL Regex Fuzzer; kind: exponential

### R444 · vulnerable · Python

```
([-.\w]*[0-9a-zA-Z])*
```

- [37] §2.2 culprit sub-expression; kind: exponential; attack: `a^50`

### R445 · vulnerable

```
a*(a*)*
```

- [37] Example 2 intermediate; kind: exponential

### R446 · other

```
(a*)*.*
```

- [37] §6.3 (safe-regex false positive); kind: not vulnerable (no failing suffix)

### R447 · vulnerable

```
<project(.|\s)*?>
```

- [37] §6.3 (missed by safe-regex and regexploit); kind: exponential; attack: `<project followed by spaces`

### R448 · other

```
.*|(a|a)*
```

- [37] §4 precision-loss example; kind: not vulnerable (flagged: false positive)

### R449 · vulnerable

```
(a)*\1
```

- [37] §4 backreference over-approximation; kind: backreference (over-approximated by a*a*)

### R450 · vulnerable

```
^(a+|a?)+$
```

- [38] §2.1 (EOD); kind: EOD, exponential

### R451 · vulnerable

```
^(a+)+b$
```

- [38] §2.1 (EOA); kind: EOA, exponential (as labeled in the paper)

### R452 · vulnerable

```
^(a?)+a{100}$
```

- [38] §2.1 (POA); kind: POA, polynomial

### R453 · vulnerable

```
^a{100,}b
```

- [38] §2.1 (SLQ); kind: SLQ

### R454 · vulnerable

```
abc.*def.*
```

- [38] §3.2.1; kind: polynomial (concatenated quantifiers)

### R455 · fixed · JavaScript

```
(?:charset|encoding)\s*=(\s*['\"] *|\s*)([\w\-]+)
```

- [39] Fig. 1(c), semantically equivalent safe version; kind: fixed version; note: PDF text uses ˆ for ^ and typographic quotes; converted. Extracted text has a space after '='; removed.

### R456 · vulnerable · JavaScript

```
^(([^=;]+))\s*=\s*([^\n\r\0]*)
```

- [39] Table I, tough-cookie (<2.3.3), CVE-2017-15010; kind: polynomial; note: PDF text uses ˆ for ^ and typographic quotes; converted.

### R457 · vulnerable · JavaScript

```
(\-)?(?:(\d*)[. ])?(\d+)\:(\d+)(?:\:(\d+)\.?(\d{3})?)?
```

- [39] Table I, moment (<2.11.2), CVE-2016-4055; kind: polynomial; note: PDF text uses ˆ for ^ and typographic quotes; converted.

### R458 · vulnerable · JavaScript

```
^\d*\.?\d*(?:e[+-]?\d*(?:\d\.?|\.?\d)\d*)?$
```

- [39] Table I, uglify-js (<2.6.0), CVE-2015-8858; kind: polynomial; note: PDF text uses ˆ for ^ and typographic quotes; converted. Flag /i.

### R459 · vulnerable · JavaScript

```
^((?:\d+)?\.?\d+) *(milliseconds?|msecs?|ms|seconds?|secs?|s|minutes?|mins?|m|hours?|hrs?|h|days?|d|years?|yrs?|y)?$
```

- [39] Table I, ms (<0.7.1), CVE-2015-8315; kind: polynomial; note: PDF text uses ˆ for ^ and typographic quotes; converted.

### R460 · vulnerable · JavaScript

```
^([^\/]+\/[^\s;]+)(?:(?:\s*;\s*boundary=(?:"([^"]+)"|([^;"]+)))|(?:\s*;\s*[^=]+=(?:(?:"(?:[^"]+)")|(?:[^;"]+))))*$
```

- [39] Table I, content (<3.0.5); kind: polynomial; note: PDF text uses ˆ for ^ and typographic quotes; converted. Flag /i.

### R461 · vulnerable

```
a?ⁿaⁿ
```

- [40] Performance (pathological example; n is a parameter); kind: exponential in backtracking engines; attack: `a^n (Perl > 60 s at n=29)`; note: Written a?ⁿaⁿ: n copies of a? followed by n copies of a, e.g. n=3 is a?a?a?aaa
