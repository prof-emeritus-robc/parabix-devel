# Licence of the ABNF extracted from RFCs

The files `rfcNNNN.abnf` of this directory are extracts of RFCs: their ABNF,
with page breaks, prose and indentation removed (`scripts/ABNF/import_abnf.py`).
Parabix's own licence (OSL-3.0) does not apply to them: their terms are those
of the IETF for code included in its documents, as below.  This file records
the basis on which they are distributed, with its sources; it is not legal
advice.

## ABNF is a Code Component

The IETF's copyright policies distinguish the code included in IETF
documents, which may be extracted and used outside the IETF, from their text.
The IETF Trust's list of Code Components ("Code Components 3.0", 23 April
2009, https://trustee.ietf.org/documents/trust-legal-provisions/code-components-list-3/)
names "ABNF definitions" among them.

## Terms

An RFC remains subject to the copyright policy in force when it was published
(Trust Legal Provisions 5.0, Section 2.c,
https://trustee.ietf.org/documents/trust-legal-provisions/tlp-5/), as its own
copyright notice says ("subject to the rights, licenses and restrictions
contained in BCP 78", or "subject to BCP 78 and the IETF Trust's Legal
Provisions Relating to IETF Documents ... in effect on the date of
publication").  Each file begins with the notice its policy requires.

| File | RFC | Published | Copyright | Policy then |
|---|---|---|---|---|
| `rfc3629.abnf` | 3629 | November 2003 | Copyright (C) The Internet Society (2003) | RFC 2026 |
| `rfc3986.abnf` | 3986 | January 2005 | Copyright (C) The Internet Society (2005) | RFC 3667 |
| `rfc3987.abnf` | 3987 | January 2005 | Copyright (C) The Internet Society (2005) | RFC 3667 |
| `rfc4647.abnf` | 4647 | September 2006 | Copyright (C) The Internet Society (2006) | RFC 3978 |
| `rfc5234.abnf` | 5234 | January 2008 | Copyright (C) The IETF Trust (2008) | RFC 3978, as updated by RFC 4748 |
| `rfc5322.abnf` | 5322 | October 2008 | Copyright (C) The IETF Trust (2008) | RFC 3978, as updated by RFC 4748 |
| `rfc8259.abnf` | 8259 | December 2017 | Copyright (c) 2017 IETF Trust and the authors | Trust Legal Provisions 5.0 (pre-5378 material disclaimer) |
| `rfc9110.abnf` | 9110 | June 2022 | Copyright (c) 2022 IETF Trust and the authors | Trust Legal Provisions 5.0 (pre-5378 material disclaimer) |

### RFC 2026 (October 1996 to January 2004)

Section 10.4(C) of RFC 2026 (BCP 9) puts a Full Copyright Statement in each
RFC, which allows "derivative works that comment on or otherwise explain it
or assist in its implementation" to be "prepared, copied, published and
distributed, in whole or in part, without restriction of any kind, provided
that the above copyright notice and this paragraph are included on all such
copies and derivative works".  A grammar for matching the text it defines
assists in its implementation; the file begins with the RFC's Full Copyright
Statement.

### RFC 3667, RFC 3978 and RFC 4748 (February 2004 to October 2008)

- **The grant.**  Section 3.3(a)(E) of RFC 3667 (BCP 78 from February 2004)
  and of RFC 3978 (from March 2005, updated by RFC 4748 from October 2006)
  grants, for "any executable code or code fragments that are included in any
  IETF Document", the right "to extract, copy, publish, display, distribute,
  modify and incorporate into other works, for any purpose (and not limited
  to use within the IETF Standards Process)", subject to the notices of
  Section 5.  The contributors grant it to the ISOC and the IETF (RFC 3667,
  RFC 3978), and to the IETF Trust and the IETF (RFC 4748, Section 2.2).
- **The notices.**  Section 5.6 of RFC 3667 and RFC 3978 lets "MIB modules,
  PIB modules and similar material commonly extracted from IETF Documents"
  carry an abbreviated notice in place of the full notices of Section 5
  ("For other types of components than 'MIB', substitute 'MIB module' with
  an appropriate identifier"); RFC 4748, Section 2.8, names the IETF Trust in
  it in place of the Internet Society.  The file begins with that notice, for
  an "ABNF grammar", with the year and holder of the RFC's own copyright
  statement.

### Trust Legal Provisions 5.0 (from 25 March 2015)

Section 4.c licenses Code Components under the Revised BSD License (the BSD
License of Section 4.c, compatible with the template
https://opensource.org/licenses/BSD-3-Clause).  Section 4.e requires
redistributions to include the licence text or the legend of Section 6.d;
Section 4.d asks for attribution ("This code was derived from IETF RFC
[number].  Please reproduce this note if possible.").  The file begins with
both.  The copyright notice of RFCs of 2015 to 2021 says "Simplified BSD
License": the Trust corrected the name to "Revised BSD License" in 2021 (TLP
5.0, preamble), the licence text unchanged.

The Trust Legal Provisions 1.0 to 4.0 (November 2008 to March 2015) are not
handled yet: the import stops at an RFC under them.

### Derivative-works limitations

An RFC may carry a notice that forbids modified versions (RFC 3667 and RFC
3978, Section 5.2; Trust Legal Provisions, Section 6.c).  The import stops
at one that does, on its first page.

## Open points

- **Who the grant of RFC 3667 and RFC 3978 is to.**  Their Section 3.3(a)(E)
  grant is made by the contributors to the ISOC, the IETF Trust and the IETF;
  they do not state it as a licence to everyone.  That anyone may use the
  code rests on the IETF Trust's reading, in its FAQ
  (https://trustee.ietf.org/about/faq/, "Can I use code that is included in
  IETF Documents in my software?"): code of documents published from March
  2005 to 10 November 2008 "can be used, copied, distributed and modified in
  any manner under the license grant contained in 3.3.a.E"; before March
  2005, "Code Components and textual portions of IETF Documents and
  Contributions were not differentiated", and there were "essentially no
  restrictions on re-use or modification of Code Components" without a
  derivative-works limitation.  The FAQ does not mention RFC 3667 (February
  2004), whose Section 3.3(a)(E) already made the grant above.
- **Material older than 10 November 2008 in later RFCs.**  An RFC marked
  "(pre-5378 material disclaimer)" in the table says that it "may contain
  material from IETF Documents or IETF Contributions published or made
  publicly available before November 10, 2008", whose owners "may not have
  granted the IETF Trust the right to allow modifications of such material
  outside the IETF Standards Process".  Its ABNF may come from such a
  document (RFC 8259's from RFC 4627, of July 2006).  Code of that period was
  licensed for modification by Section 3.3(a)(E) above, which the
  disclaimer does not mention.
- **Confirmation.**  The responsibilities of the IETF Trust have passed to
  the IETF Intellectual Property Management Corporation
  (https://trustee.ietf.org/), which could confirm these readings.
