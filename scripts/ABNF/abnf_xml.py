#
#  abnf_xml.py: the ABNF of an RFC in the v3 XML format (RFC 7991), for
#  import_abnf.py and scan_xml_abnf.py (doc/abnf-grammars.md §1.2).
#
#  The RFC Editor publishes the prepared XML of each RFC it has published in
#  the v3 format (from RFC 8650, December 2019):
#  https://www.rfc-editor.org/rfc/rfcN.xml.  Its code is marked by element:
#  <sourcecode type="abnf"> (and the older <artwork type="abnf">) holds ABNF,
#  as text, entities and CDATA sections resolved by the XML parser, and
#  type="abnf9110" ABNF with the list extension of RFC 9110, Section 5.6.1
#  (1#element), which the grammar parser does not read yet.  So, unlike
#  the plain text, the XML needs no headings: by default all the ABNF of the
#  RFC is taken, or that of the sections given ("3.1.", "Appendix A."; a
#  section includes its subsections).
#
#  Each block is detabbed and dedented, its blank lines at either end removed
#  (and <CODE BEGINS> and <CODE ENDS> lines, should a block carry them in its
#  text), and preceded by a comment naming its section:
#      ; RFC 8941, section 3.1.
#  (with "(ABNF with the list extension of RFC 9110, Section 5.6.1)" after it
#  for a block of type abnf9110).
#  The blocks of an RFC repeat rules: a rule given where it is discussed and
#  again in a collected appendix, or twice in the text.  The grammar parser
#  (re/abnf/abnf_grammar.h) rejects a rule defined twice with =, so:
#  - if one section's ABNF defines every rule that the RFC's ABNF defines or
#    adds alternatives to (a collected ABNF, such as RFC 9110 Appendix A),
#    only that section is taken (one whose title says "Collected", if several
#    do);
#  - otherwise the blocks are taken in order (those of a section whose title
#    says "Collected" first), and a rule defined again is left out: as a
#    comment saying so when its definition is the same as the first one
#    (comments and white space apart), or, when it differs, with its lines
#    kept as comments after a comment saying so.
#  Incremental alternatives (=/) are kept.
#
#  Licence: every RFC of the v3 format was published under the Trust Legal
#  Provisions 5.0; the copyright year is that of the RFC's copyright notice,
#  in its boilerplate.  An RFC whose ipr attribute or boilerplate carries a
#  derivative-works or modification limitation is refused.

import re
import textwrap
import xml.etree.ElementTree as ET

URL = 'https://www.rfc-editor.org/rfc/rfc{}.xml'
# The types of the blocks taken: ABNF, and ABNF with RFC 9110's lists.
TYPES = ('abnf', 'abnf9110')
LIST_NOTE = '(ABNF with the list extension of RFC 9110, Section 5.6.1)'

RULE_START = re.compile(r'^\s*([A-Za-z][A-Za-z0-9-]*)\s*=(/?)')
CODE_MARKER = re.compile(r'^\s*<CODE (BEGINS|ENDS)>')
MONTHS = ['January', 'February', 'March', 'April', 'May', 'June', 'July',
          'August', 'September', 'October', 'November', 'December']


class ExtractError(Exception):
    """An RFC whose XML cannot be imported: not v3 XML, no ABNF, its terms."""


def local(tag):
    return tag.rsplit('}', 1)[-1] if isinstance(tag, str) else ''


def parse(data):
    """The root element of the XML document (bytes or str)."""
    if isinstance(data, bytes):
        text = data.decode('utf-8')
    else:
        text = data
    # The RFC Editor's prepared XML declares no entities; refuse a document
    # that does rather than expand them.
    if re.search(r'<!ENTITY', text):
        raise ExtractError('the document declares entities')
    try:
        root = ET.fromstring(text)
    except ET.ParseError as e:
        raise ExtractError(f'not well-formed XML: {e}')
    if local(root.tag) != 'rfc':
        raise ExtractError(f'the root element is <{local(root.tag)}>, not <rfc>')
    if root.get('version') != '3':
        raise ExtractError(f'not a v3 XML RFC (version="{root.get("version")}")')
    return root


def section_heading(pn):
    """The heading of a section, as the plain text gives it, from its pn
    (section-3.1: "3.1."; section-appendix.a: "Appendix A."; section-a.1:
    "A.1."); None if pn is not a section's."""
    if not pn or not pn.startswith('section-'):
        return None
    s = pn[len('section-'):]
    if s.startswith('boilerplate') or s.startswith('toc'):
        return None
    if s.startswith('appendix.'):
        return 'Appendix ' + s[len('appendix.'):].upper() + '.'
    parts = s.split('.')
    if parts[0].isalpha():
        parts[0] = parts[0].upper()
    return '.'.join(parts) + '.'


def heading_key(heading):
    """A heading as a tuple, for matching a section and its subsections:
    "Appendix A." and "A." are ('A',), "A.1." is ('A', '1')."""
    h = heading.strip()
    if h.lower().startswith('appendix '):
        h = h[len('appendix '):]
    return tuple(p.upper() for p in h.rstrip('.').split('.') if p)


def copyright_terms(root, number, notice_lines):
    """The terms of the RFC (as import_abnf.copyright_terms gives them): the
    date of publication, its copyright statement, the policy, and the notice
    built by notice_lines(year, number)."""
    ipr = (root.get('ipr') or '').lower()
    if 'noderivatives' in ipr or 'nomodification' in ipr:
        raise ExtractError(f'ipr="{root.get("ipr")}": a modification or derivative-works limitation')
    front = next((e for e in root if local(e.tag) == 'front'), None)
    date = None
    if front is not None:
        date = next((e for e in front if local(e.tag) == 'date'), None)
    if date is None or not date.get('year'):
        raise ExtractError('no date of publication found')
    month = date.get('month') or ''
    if month.isdigit() and 1 <= int(month) <= 12:
        month = MONTHS[int(month) - 1]
    published = f'{month} {date.get("year")}'.strip()
    boilerplate = ''
    for e in root.iter():
        if local(e.tag) == 'boilerplate':
            boilerplate = ' '.join(' '.join(e.itertext()).split())
            break
    m = re.search(r'Copyright \(c\) (\d{4}) IETF Trust and the persons identified as the', boilerplate)
    if m is None:
        raise ExtractError('no Trust Legal Provisions copyright notice found')
    if re.search(r'may not be modified,? and derivative works', boilerplate):
        raise ExtractError('a derivative-works limitation')
    year = m.group(1)
    pre5378 = (re.search(r'may contain material from IETF Documents or IETF Contributions '
                         r'published or made publicly available before November 10, 2008', boilerplate)
               is not None) or 'pre5378' in ipr
    return {'published': published, 'statement': f'Copyright (c) {year} IETF Trust and the authors',
            'policy': 'Trust Legal Provisions 5.0' + (' (pre-5378 material disclaimer)' if pre5378 else ''),
            'notice': notice_lines(year, number)}


def blocks(root):
    """The ABNF blocks of the RFC, in document order: (heading, section title,
    lines, type).  heading is that of the innermost section holding the
    block."""
    found = []

    def walk(e, heading, title):
        name = local(e.tag)
        if name == 'section':
            h = section_heading(e.get('pn'))
            if h is not None:
                heading = h
                t = next((c for c in e if local(c.tag) == 'name'), None)
                title = ' '.join(''.join(t.itertext()).split()) if t is not None else ''
        kind = (e.get('type') or '').strip().lower()
        if name in ('sourcecode', 'artwork') and kind in TYPES:
            text = ''.join(e.itertext()).expandtabs(8)
            lines = [l.rstrip() for l in text.split('\n') if not CODE_MARKER.match(l)]
            lines = textwrap.dedent('\n'.join(lines)).split('\n')
            while lines and not lines[0].strip():
                lines.pop(0)
            while lines and not lines[-1].strip():
                lines.pop()
            if lines:
                found.append((heading or '?', title or '', lines, kind))
            return
        if name == 'boilerplate':
            return
        for c in e:
            walk(c, heading, title)

    walk(root, None, None)
    return found


def split_rules(lines):
    """The items of a block: ('rule', name, incremental, lines) for a rule
    and its continuation lines, ('text', None, False, lines) for what comes
    before the first rule (comments, blank lines).  Blank lines and comment
    lines between rules go with the rule before them."""
    items = []
    for line in lines:
        m = RULE_START.match(line)
        if m:
            items.append(['rule', m.group(1), m.group(2) == '/', [line]])
        elif items:
            items[-1][3].append(line)
        else:
            items.append(['text', None, False, [line]])
    return items


def normalize(lines):
    """A definition without its comments and with its white space collapsed,
    for comparing two definitions of a rule."""
    out = []
    for line in lines:
        s, q = [], None
        for ch in line:
            if q:
                s.append(ch)
                if ch == q:
                    q = None
            elif ch == '"':
                q = '"'
                s.append(ch)
            elif ch == '<':
                q = '>'
                s.append(ch)
            elif ch == ';':
                break
            else:
                s.append(ch)
        out.append(''.join(s))
    return ' '.join(' '.join(out).split())


def defined(items, incremental=False):
    """The rules defined by the items (with =; or also with =/)."""
    return {it[1].lower() for it in items if it[0] == 'rule' and (incremental or not it[2])}


def extract(root, number, headings=()):
    """The lines of the grammar of the RFC (comments naming the sections,
    then their ABNF), and a summary {'blocks', 'rules', 'sections',
    'collected', 'duplicates', 'conflicts'}.  headings: the sections to take
    (with their subsections), or all."""
    found = blocks(root)
    if headings:
        keys = [heading_key(h) for h in headings]
        chosen = [b for b in found if any(heading_key(b[0])[:len(k)] == k for k in keys)]
        for h, k in zip(headings, keys):
            if not any(heading_key(b[0])[:len(k)] == k for b in found):
                raise ExtractError(f'no ABNF in section "{h}"')
        found = chosen
    if not found:
        raise ExtractError('no ABNF (no <sourcecode> or <artwork> of type abnf or abnf9110)')
    parsed = [(h, t, split_rules(lines), kind) for h, t, lines, kind in found]
    if not any(it[0] == 'rule' for _, _, items, _ in parsed for it in items):
        raise ExtractError('its ABNF blocks define no rule')
    sections = []
    for h, t, _, _ in parsed:
        if (h, t) not in sections:
            sections.append((h, t))
    all_defined = set().union(*(defined(items, True) for _, _, items, _ in parsed))
    collected = None
    if len(sections) > 1:
        whole = [(h, t) for h, t in sections
                 if defined([it for hh, tt, items, _ in parsed if (hh, tt) == (h, t) for it in items],
                            True) >= all_defined]
        # One that says it is collected, else the first.
        whole.sort(key=lambda s: 'collected' not in s[1].lower())
        if whole:
            collected = whole[0][0]
    if collected is not None:
        parsed = [p for p in parsed if p[0] == collected]
    else:
        first = [p for p in parsed if 'collected' in p[1].lower()]
        parsed = first + [p for p in parsed if 'collected' not in p[1].lower()]
    out = []
    seen = {}
    duplicates = conflicts = rules = 0
    last = None
    for h, _, items, kind in parsed:
        if out:
            out.append('')
        if (h, kind) != last:
            out.append(f'; RFC {number}, section {h}' + (' ' + LIST_NOTE if kind == 'abnf9110' else ''))
            last = (h, kind)
        for kind, name, incremental, lines in items:
            if kind == 'rule' and not incremental:
                key = name.lower()
                if key in seen:
                    first_h, first_def = seen[key]
                    body = list(lines)
                    trailing = []
                    while body and (not body[-1].strip() or body[-1].lstrip().startswith(';')):
                        trailing.insert(0, body.pop())
                    if normalize(body) == first_def:
                        duplicates += 1
                        out.append(f'; ({name}: as defined in section {first_h}, left out)')
                    else:
                        conflicts += 1
                        out.append(f'; ({name}: defined differently in section {first_h}; '
                                   'its definition here is left out:)')
                        out.extend(';   ' + l if l.strip() else ';' for l in body)
                    out.extend(trailing)
                    continue
                seen[key] = (h, normalize(lines))
            if kind == 'rule':
                rules += 1
            out.extend(lines)
    while out and not out[-1].strip():
        out.pop()
    # Runs of blank lines become one.
    lines = []
    for l in out:
        if l.strip() or (lines and lines[-1].strip()):
            lines.append(l)
    return lines, {'blocks': len(parsed), 'rules': rules,
                   'list-blocks': sum(1 for p in parsed if p[3] == 'abnf9110'),
                   'sections': [h for h, _ in sections], 'collected': collected,
                   'duplicates': duplicates, 'conflicts': conflicts}
