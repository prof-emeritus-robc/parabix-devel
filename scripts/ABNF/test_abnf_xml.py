#!/usr/bin/env python3
#
#  test_abnf_xml.py [--abnf-re PATH]
#
#  Tests of the extraction of ABNF from v3 XML RFCs (abnf_xml.py, and its use
#  by import_abnf.py and scan_xml_abnf.py), on small documents laid out as the
#  RFC Editor's prepared XML is.  With --abnf-re (ctest abnf_xml_extract_test),
#  the grammars extracted are also parsed by abnf_re.

import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import abnf_xml
import import_abnf

ABNF_RE = None

BOILERPLATE = '''
  <boilerplate>
    <section anchor="status-of-memo" numbered="false" toc="exclude" pn="section-boilerplate.1">
      <name slugifiedName="name-status-of-this-memo">Status of This Memo</name>
      <t indent="0" pn="section-boilerplate.1-1">This is an Internet Standards Track document.</t>
    </section>
    <section anchor="copyright" numbered="false" toc="exclude" pn="section-boilerplate.2">
      <name slugifiedName="name-copyright-notice">Copyright Notice</name>
      <t indent="0" pn="section-boilerplate.2-1">
            Copyright (c) {year} IETF Trust and the persons identified as the
            document authors. All rights reserved.
      </t>
      <t indent="0" pn="section-boilerplate.2-2">
            This document is subject to BCP 78 and the IETF Trust's Legal
            Provisions Relating to IETF Documents (https://trustee.ietf.org/license-info)
            in effect on the date of publication of this document.
      </t>{pre5378}
    </section>
  </boilerplate>'''

PRE5378 = '''
      <t indent="0" pn="section-boilerplate.2-3">
            This document may contain material from IETF Documents or IETF
            Contributions published or made publicly available before November
            10, 2008.</t>'''


def rfc(body, back='', number=9999, year='2023', month='05', ipr='trust200902', version='3', pre5378=False):
    return f'''<?xml version="1.0" encoding="UTF-8"?>
<rfc xmlns:xi="http://www.w3.org/2001/XInclude" version="{version}" category="std" number="{number}"
     ipr="{ipr}" submissionType="IETF" xml:lang="en" prepTime="{year}-{month}-01T00:00:00">
  <front>
    <title abbrev="Test">A Test RFC</title>
    <date month="{month}" year="{year}"/>
    {BOILERPLATE.format(year=year, pre5378=PRE5378 if pre5378 else '')}
  </front>
  <middle>{body}</middle>
  <back>{back}</back>
</rfc>'''


def section(pn, title, content):
    return f'<section pn="{pn}"><name slugifiedName="x">{title}</name>{content}</section>'


def code(text, type='abnf', element='sourcecode', pn='p'):
    return f'<{element} type="{type}" markers="false" pn="{pn}">{text}</{element}>'


def extract(xml, headings=()):
    return abnf_xml.extract(abnf_xml.parse(xml), 9999, headings)


class Headings(unittest.TestCase):
    def test_section_heading(self):
        self.assertEqual(abnf_xml.section_heading('section-3.1'), '3.1.')
        self.assertEqual(abnf_xml.section_heading('section-12'), '12.')
        self.assertEqual(abnf_xml.section_heading('section-appendix.a'), 'Appendix A.')
        self.assertEqual(abnf_xml.section_heading('section-a.1'), 'A.1.')
        self.assertIsNone(abnf_xml.section_heading('section-boilerplate.2'))
        self.assertIsNone(abnf_xml.section_heading('section-3.1-2'.replace('section-', 'figure-')))

    def test_heading_key(self):
        self.assertEqual(abnf_xml.heading_key('Appendix A.'), ('A',))
        self.assertEqual(abnf_xml.heading_key('A.1.'), ('A', '1'))
        self.assertEqual(abnf_xml.heading_key('3.1.'), ('3', '1'))


class Extraction(unittest.TestCase):
    def test_blocks_entities_cdata_dedent(self):
        xml = rfc(section('section-3', 'Syntax',
                          section('section-3.1', 'Lists',
                                  code('\n    sf-list = list-member *( OWS "," OWS list-member )\n'
                                       '    list-member = sf-item / "&lt;" "&amp;" ; a comment\n'
                                       '                / "x"\n')
                                  + code('Example-List: sugar, tea, rum', type='http-message'))
                          + section('section-3.2', 'Items',
                                    code('<![CDATA[\n  sf-item = 1*DIGIT\n  sf-x = "<" %x41\n]]>'))))
        lines, summary = extract(xml)
        self.assertEqual(lines, [
            '; RFC 9999, section 3.1.',
            'sf-list = list-member *( OWS "," OWS list-member )',
            'list-member = sf-item / "<" "&" ; a comment',
            '            / "x"',
            '',
            '; RFC 9999, section 3.2.',
            'sf-item = 1*DIGIT',
            'sf-x = "<" %x41'])
        self.assertEqual(summary['rules'], 4)
        self.assertEqual(summary['blocks'], 2)
        self.assertIsNone(summary['collected'])

    def test_artwork_tabs_and_markers(self):
        xml = rfc(section('section-2', 'Grammar',
                          code('&lt;CODE BEGINS&gt;\n\ta = "x"\n\t    / "y"\n&lt;CODE ENDS&gt;', type='ABNF', element='artwork')))
        lines, _ = extract(xml)
        self.assertEqual(lines, ['; RFC 9999, section 2.', 'a = "x"', '    / "y"'])

    def test_abnf9110_lists(self):
        xml = rfc(section('section-5', 'Fields', code('Vary = #( "*" / field-name )', type='abnf9110')
                          + code('field-name = token')))
        lines, summary = extract(xml)
        self.assertEqual(lines, [
            '; RFC 9999, section 5. (ABNF with the list extension of RFC 9110, Section 5.6.1)',
            'Vary = #( "*" / field-name )', '',
            '; RFC 9999, section 5.', 'field-name = token'])
        self.assertEqual((summary['blocks'], summary['list-blocks']), (2, 1))
        xml = rfc(section('section-5', 'Routing', code('&lt;path&gt; ::= &lt;hop&gt;', type='rbnf')))
        with self.assertRaisesRegex(abnf_xml.ExtractError, 'no ABNF'):
            extract(xml)

    def test_collected_appendix(self):
        xml = rfc(section('section-4', 'Fields', code('a = b ", " b\nb = 1*ALPHA')),
                  back=section('section-appendix.a', 'Collected ABNF',
                               code('a = b *( "," b )\nb = 1*ALPHA\nc = a')))
        lines, summary = extract(xml)
        self.assertEqual(summary['collected'], 'Appendix A.')
        self.assertEqual(lines, ['; RFC 9999, section Appendix A.', 'a = b *( "," b )', 'b = 1*ALPHA', 'c = a'])

    def test_repeated_rules(self):
        xml = rfc(section('section-2', 'One', code('a = "x" ; first\nb = "y"\nc = "1"\ne = "e"'))
                  + section('section-3', 'Two', code('a   =   "x"\nb = "z"\n    / "w"\nd = a b\nc =/ "2"')))
        lines, summary = extract(xml)
        self.assertEqual(lines, [
            '; RFC 9999, section 2.',
            'a = "x" ; first',
            'b = "y"',
            'c = "1"',
            'e = "e"',
            '',
            '; RFC 9999, section 3.',
            '; (a: as defined in section 2., left out)',
            '; (b: defined differently in section 2.; its definition here is left out:)',
            ';   b = "z"',
            ';       / "w"',
            'd = a b',
            'c =/ "2"'])
        self.assertEqual((summary['duplicates'], summary['conflicts']), (1, 1))

    def test_collected_title_first(self):
        # A collected section that does not define every rule still comes first.
        xml = rfc(section('section-2', 'Rules', code('a = "1"\nz = "9"')),
                  back=section('section-appendix.b', 'Collected ABNF', code('a = "1" / "2"\ny = "8"')))
        lines, summary = extract(xml)
        self.assertIsNone(summary['collected'])
        self.assertEqual(lines[:2], ['; RFC 9999, section Appendix B.', 'a = "1" / "2"'])
        self.assertIn('; (a: defined differently in section Appendix B.; its definition here is left out:)', lines)
        self.assertIn('z = "9"', lines)

    def test_sections_given(self):
        xml = rfc(section('section-3', 'Syntax', section('section-3.1', 'A', code('a = "x"')))
                  + section('section-5', 'Examples', code('e = "y"')))
        lines, _ = extract(xml, ['3.'])
        self.assertEqual(lines, ['; RFC 9999, section 3.1.', 'a = "x"'])
        with self.assertRaisesRegex(abnf_xml.ExtractError, 'no ABNF in section "4."'):
            extract(xml, ['4.'])

    def test_no_abnf(self):
        with self.assertRaisesRegex(abnf_xml.ExtractError, 'no ABNF'):
            extract(rfc(section('section-1', 'Intro', code('GET / HTTP/1.1', type='http-message'))))
        with self.assertRaisesRegex(abnf_xml.ExtractError, 'define no rule'):
            extract(rfc(section('section-1', 'Intro', code('; only a comment'))))

    def test_not_v3(self):
        with self.assertRaisesRegex(abnf_xml.ExtractError, 'not a v3 XML RFC'):
            abnf_xml.parse(rfc('', version='2'))
        with self.assertRaisesRegex(abnf_xml.ExtractError, 'declares entities'):
            abnf_xml.parse('<!DOCTYPE rfc [<!ENTITY x "y">]><rfc version="3"/>')


class Terms(unittest.TestCase):
    def test_tlp5(self):
        terms = abnf_xml.copyright_terms(abnf_xml.parse(rfc('', year='2022', month='06')), 9999,
                                         import_abnf.tlp5_notice)
        self.assertEqual(terms['published'], 'June 2022')
        self.assertEqual(terms['policy'], 'Trust Legal Provisions 5.0')
        self.assertEqual(terms['notice'][0],
                         '; Copyright (c) 2022 IETF Trust and the persons identified as authors of')
        self.assertIn('; This code was derived from IETF RFC 9999.  Please reproduce this note if',
                      terms['notice'])

    def test_pre5378(self):
        terms = abnf_xml.copyright_terms(abnf_xml.parse(rfc('', pre5378=True)), 9999, import_abnf.tlp5_notice)
        self.assertEqual(terms['policy'], 'Trust Legal Provisions 5.0 (pre-5378 material disclaimer)')

    def test_limitation(self):
        with self.assertRaisesRegex(abnf_xml.ExtractError, 'limitation'):
            abnf_xml.copyright_terms(abnf_xml.parse(rfc('', ipr='noDerivativesTrust200902')), 9999,
                                     import_abnf.tlp5_notice)


class Scan(unittest.TestCase):
    def test_candidates(self):
        index = b'''<?xml version="1.0"?>
<rfc-index xmlns="https://www.rfc-editor.org/rfc-index">
  <rfc-entry><doc-id>RFC8259</doc-id><format><file-format>ASCII</file-format></format></rfc-entry>
  <rfc-entry><doc-id>RFC8650</doc-id><format><file-format>HTML</file-format></format></rfc-entry>
  <rfc-entry><doc-id>RFC8600</doc-id><format><file-format>XML</file-format></format></rfc-entry>
  <rfc-not-issued-entry><doc-id>RFC9000</doc-id></rfc-not-issued-entry>
  <rfc-entry><doc-id>RFC9110</doc-id><format><file-format>XML</file-format></format></rfc-entry>
</rfc-index>'''
        import scan_xml_abnf
        self.assertEqual(scan_xml_abnf.candidates(index, 0, 10 ** 6), [8600, 8650, 9110])
        self.assertEqual(scan_xml_abnf.candidates(index, 8601, 9000), [8650])


class Grammar(unittest.TestCase):
    def test_extract_parses(self):
        if not os.environ.get('ABNF_RE'):
            self.skipTest('abnf_re not given (--abnf-re)')
        xml = rfc(section('section-2', 'One', code('a = "x" ; first\nb = "y"\nc = "1"\ne = "e"'))
                  + section('section-3', 'Two', code('a = "x"\nb = "z"\n    / "w"\nd = a b\nc =/ "2"')))
        root = abnf_xml.parse(xml)
        terms = abnf_xml.copyright_terms(root, 9999, import_abnf.tlp5_notice)
        lines, _ = abnf_xml.extract(root, 9999)
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, 'rfc9999.abnf')
            with open(path, 'w') as f:
                f.write('\n'.join(terms['notice'] + [''] + lines) + '\n')
            r = subprocess.run([os.environ['ABNF_RE'], path], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout.split('\n')
        self.assertTrue(any(l.startswith('b = ') for l in out), r.stdout)
        self.assertTrue(any(l.startswith('d = ') for l in out), r.stdout)
        self.assertFalse(any(' = unavailable' in l for l in out), r.stdout)
        self.assertIn('b = [Yy]', out)


if __name__ == '__main__':
    if len(sys.argv) > 2 and sys.argv[1] == '--abnf-re':
        os.environ['ABNF_RE'] = sys.argv[2]
        del sys.argv[1:3]
    unittest.main()
