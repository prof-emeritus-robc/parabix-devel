Generating UCD data files.

1. Edit UCD_config.py - set the Unicode version
   Ensure that the Unicode database is placed in the UCD_src_dir
   Make sure that emoji files have been placed in the emoji subdirectory of the UCD_src_dir
   Make sure that IdentifierStatus.txt and IdentifierType.txt (the UTS #39 data, from
   https://www.unicode.org/Public/<version>/security/) have been placed in the security
   subdirectory of the UCD_src_dir.  Their header comments define the properties
   Identifier_Status and Identifier_Type: names, short names, values and defaults.

2. python3 UCD_properties.py
3. python3 UCD_equivalence.py
4, python3 Unihan_parser.py  -- for CJK Radical support (make sure Unihan files
   have been placed in the Unihan subdirectory of the UCD_src_dir) 
5. copy generated include/UCD_Config.h to include/ucd/core
   copy other generated include files to include/ucd/data
   copy generated lib files to lib/ucd/data
   (the output is in UCD-generated-<version>/include and /lib; a new .cpp file,
   such as IdentifierStatus.cpp for a new data file, must also be listed in
   lib/ucd/data/CMakeLists.txt)

6. python3 generate_UCD_tests.py > proptest.xml
   copy proptest.xml to the QA directory

7. python3 generate_name_algorithms.py
   Updates include/ucd/algo/name_algorithms.h and lib/ucd/algo/name_algorithms.cpp
   (the algorithmic name kinds and their codepoints) from extracted/DerivedName.txt,
   Jamo.txt, UnicodeData.txt and PropList.txt.  With --check, it only reports whether
   the files are up to date.  A new name pattern prefix gets a derived NameKind name
   (with a warning); add it to KnownKindNames in the script to choose the name.

8. python3 string_properties.py
   Writes EmojiSequences.cpp (the properties of strings of UTS #51: Basic_Emoji,
   the RGI_Emoji_* sequences) from emoji-sequences.txt and emoji-zwj-sequences.txt,
   which are published in Public/<version>/emoji/ (not in the ucd directory) and
   must be placed in the emoji subdirectory of the UCD_src_dir.  Copy it to lib/ucd/data.
