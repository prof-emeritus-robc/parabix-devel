//  Part of the Parabix Project, under the Open Software License 3.0.
//  SPDX-License-Identifier: OSL-3.0

//  ICU4JRun: apply transforms with ICU4J, for tools/ldml/xlit_survey.py and
//  icu4j_compare.py: the counterpart of ICU4CRun.cpp, with the same commands.
//
//  java -cp icu4j.jar:<dir> ICU4JRun <commands file>
//
//  Each line of the commands file is a command, its fields separated by tabs:
//      REG    id  reverse(0|1)  rules-file
//          make a transform from the rules (createFromRules) in the direction
//          and register it under the id (registerInstance); a failure is
//          ignored, as xlit ignores it (ICU's own transform of the id applies)
//      RULES  name  reverse(0|1)  rules-file  input  output  [mode]
//          make a transform from the rules and apply it to each line of the
//          input, as a text of its own, writing a line of output for each
//      NAME   name  input  output  [mode]
//          the same with ICU's own transform of a name (getInstance)
//  The mode is "lines" (the default: as above) or "pieces": the input cut
//  into the pieces uconv -x transliterates separately (each ending after a
//  line end or one of the many characters uconv's test takes for one, that
//  character included; see "uconv" in doc/ICU-uconv-CLDR-issues.md), each piece
//  transliterated as a text of its own and the results concatenated; or
//  "paragraphs": the same with the pieces of a uconv with the fix of
//  ICU-22413 (each ending after CR, LF, CR LF, U+0085, U+2028 or U+2029).
//  A transform that cannot be made writes the reason to output + ".err".

import com.ibm.icu.text.Transliterator;

import java.io.BufferedWriter;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.List;

public class ICU4JRun {
    static String read(String path) throws IOException {
        return new String(Files.readAllBytes(Paths.get(path)), StandardCharsets.UTF_8);
    }

    static int dir(String reverse) {
        return reverse.equals("1") ? Transliterator.REVERSE : Transliterator.FORWARD;
    }

    //  Whether uconv -x ends a piece after the UTF-16 code unit c, as its
    //  getChunkLimit (icu4c/source/extra/uconv/uconv.cpp) tests: CR, LF and
    //  NEL, and every code unit with the bits of U+2028 set, (c & 0x2028) ==
    //  0x2028, meant for LS and PS but true of 1/8 of the BMP (U+20AC, U+6028,
    //  U+FF28, ...; never a surrogate); doc/ICU-uconv-CLDR-issues.md, "uconv -x
    //  transliterates the text in pieces".  Not VT or FF.  A CR followed by an
    //  LF ends no piece (see applyPieces).
    static boolean uconvCut(char c) {
        return c == 0x000A || c == 0x000D || c == 0x0085 || (c & 0x2028) == 0x2028;
    }

    //  The ends of the pieces of a uconv with the fix of ICU-22413.
    static boolean paragraphEnd(char c) {
        return c == 0x000A || c == 0x000D || c == 0x0085 || c == 0x2028 || c == 0x2029;
    }

    static void applyPieces(Transliterator t, String input, String output, boolean fixed) throws IOException {
        String text = read(input);
        try (BufferedWriter w = Files.newBufferedWriter(Paths.get(output), StandardCharsets.UTF_8)) {
            int start = 0;
            for (int i = 0; i < text.length(); ) {
                char c = text.charAt(i++);
                //  (CR LF is one line end: the piece ends after the LF.)
                if ((fixed ? paragraphEnd(c) : uconvCut(c)) && !(c == 0x000D && i < text.length() && text.charAt(i) == 0x000A)) {
                    w.write(t.transliterate(text.substring(start, i)));
                    start = i;
                }
            }
            if (start < text.length()) w.write(t.transliterate(text.substring(start)));
        }
    }

    static void apply(Transliterator t, String input, String output, String mode) throws IOException {
        if (mode.equals("pieces") || mode.equals("paragraphs")) {
            applyPieces(t, input, output, mode.equals("paragraphs"));
            return;
        }
        String text = read(input);
        String[] lines = text.split("\n", -1);
        int n = lines.length;
        if (n > 0 && lines[n - 1].isEmpty()) n--;   // (the final line end)
        try (BufferedWriter w = Files.newBufferedWriter(Paths.get(output), StandardCharsets.UTF_8)) {
            for (int i = 0; i < n; i++) {
                w.write(t.transliterate(lines[i]));
                w.write('\n');
            }
        }
    }

    static void fail(String output, Throwable e) throws IOException {
        Files.write(Paths.get(output + ".err"), (e.getClass().getSimpleName() + ": " + e.getMessage() + "\n")
                    .getBytes(StandardCharsets.UTF_8));
    }

    public static void main(String[] args) throws IOException {
        List<String> commands = Files.readAllLines(Paths.get(args[0]), StandardCharsets.UTF_8);
        for (String c : commands) {
            if (c.isEmpty()) continue;
            String[] f = c.split("\t", -1);
            switch (f[0]) {
                case "REG":
                    try {
                        Transliterator.registerInstance(Transliterator.createFromRules(f[1], read(f[3]), dir(f[2])));
                    } catch (RuntimeException e) {
                        // (as xlit: ICU's own transform of the id applies)
                    }
                    break;
                case "RULES":
                    try {
                        apply(Transliterator.createFromRules(f[1], read(f[3]), dir(f[2])), f[4], f[5], f.length > 6 ? f[6] : "lines");
                    } catch (RuntimeException e) {
                        fail(f[5], e);
                    }
                    break;
                case "NAME":
                    try {
                        apply(Transliterator.getInstance(f[1]), f[2], f[3], f.length > 4 ? f[4] : "lines");
                    } catch (RuntimeException e) {
                        fail(f[3], e);
                    }
                    break;
                default:
                    throw new IllegalArgumentException("unknown command " + f[0]);
            }
            System.out.println(f[1]);
            System.out.flush();
        }
    }
}
