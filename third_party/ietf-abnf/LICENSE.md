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
https://trustee.ietf.org/documents/trust-legal-provisions/tlp-5/).  Its own
copyright statement says so: "This document is subject to the rights, licenses
and restrictions contained in BCP 78".

| File | RFC | Published | Copyright statement | BCP 78 then |
|---|---|---|---|---|
| `rfc3986.abnf` | 3986 | January 2005 | Copyright (C) The Internet Society (2005) | RFC 3667 |
| `rfc5234.abnf` | 5234 | January 2008 | Copyright (C) The IETF Trust (2008) | RFC 3978, as updated by RFC 4748 |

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
  it in place of the Internet Society.  Each file begins with that notice,
  for an "ABNF grammar", with the year and holder of the RFC's own copyright
  statement.
- **No limitation.**  None of these RFCs carries the derivative-works
  limitation of Section 5.2 (the import stops at one that does).
- **Attribution.**  Each file names its RFC and the sections extracted, and
  `UPSTREAM.md` its source.
- **Later RFCs.**  RFCs published from 10 November 2008 are under the Trust
  Legal Provisions: their Code Components are licensed under the Revised BSD
  License (Section 4.c), and carry the legend of Section 6.d or the licence
  text (Section 4.e).  None is imported yet; the import script stops at one
  until it adds that legend.

## Open point

The grant of Section 3.3(a)(E) is made by the contributors to the ISOC, the
IETF Trust and the IETF; RFC 3667 and RFC 3978 do not state it as a licence
to everyone.  That anyone may use the code rests on the IETF Trust's reading,
in its FAQ (https://trustee.ietf.org/about/faq/, "Can I use code that is
included in IETF Documents in my software?"):

- code of documents published from March 2005 to 10 November 2008 (RFC 5234)
  "can be used, copied, distributed and modified in any manner under the
  license grant contained in 3.3.a.E";
- before March 2005 (RFC 3986), "Code Components and textual portions of IETF
  Documents and Contributions were not differentiated", and there were
  "essentially no restrictions on re-use or modification of Code Components"
  without a derivative-works limitation.  The FAQ does not mention RFC 3667
  (February 2004), whose Section 3.3(a)(E) already made the grant above.

The responsibilities of the IETF Trust have passed to the IETF Intellectual
Property Management Corporation (https://trustee.ietf.org/), which could
confirm this reading.
