//  Part of the Parabix Project, under the Open Software License 3.0.
//  SPDX-License-Identifier: OSL-3.0

//  ICU4JRun: apply transforms with ICU4J as xlit --use-ICU applies them with
//  ICU4C (tools/ldml/icu_transform.cpp), for tools/ldml/icu4j_compare.py.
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
//  line end or one of the characters uconv takes for one, its line feed
//  included; see "uconv" in doc/ICU-uconv-CLDR-issues.md), each piece
//  transliterated as a text of its own and the results concatenated.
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

    //  Whether uconv -x ends a piece after c (doc/ICU-uconv-CLDR-issues.md, "uconv -x
    //  transliterates the text in pieces"): the line ends (LF, CR, NEL; not VT or FF,
    //  observed with uconv of ICU 77, 78 and 79), and the code points whose bits match
    //  the mask uconv tests.  A CR followed by an LF ends no piece (see applyPieces).
    static final int[] UCONV_CUTS = {
        0x000A, 0x000A, 0x000D, 0x000D, 0x0085, 0x0085, 0x2028, 0x202F, 0x2038, 0x203F, 0x2068, 0x206F,
        0x3028, 0x302F, 0x3038, 0x303F, 0x3068, 0x306F, 0x3078, 0x307F,
        0x30A8, 0x30AF, 0x30B8, 0x30BF, 0x30E8, 0x30EF, 0x30F8, 0x30FF};

    static boolean uconvCut(int c) {
        for (int i = 0; i < UCONV_CUTS.length; i += 2) {
            if (c >= UCONV_CUTS[i] && c <= UCONV_CUTS[i + 1]) return true;
        }
        return false;
    }

    static void applyPieces(Transliterator t, String input, String output) throws IOException {
        String text = read(input);
        try (BufferedWriter w = Files.newBufferedWriter(Paths.get(output), StandardCharsets.UTF_8)) {
            int start = 0;
            for (int i = 0; i < text.length(); ) {
                int c = text.codePointAt(i);
                i += Character.charCount(c);
                //  (CR LF is one line end: the piece ends after the LF.)
                if (uconvCut(c) && !(c == 0x000D && i < text.length() && text.charAt(i) == 0x000A)) {
                    w.write(t.transliterate(text.substring(start, i)));
                    start = i;
                }
            }
            if (start < text.length()) w.write(t.transliterate(text.substring(start)));
        }
    }

    static void apply(Transliterator t, String input, String output, String mode) throws IOException {
        if (mode.equals("pieces")) {
            applyPieces(t, input, output);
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
