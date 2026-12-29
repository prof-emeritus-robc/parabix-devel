/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#include <string>
#include <vector>

//  CLDR locale data for the fallback of transform names (UTS #35 Part 2,
//  Inheritance), from the supplemental data and the English names of
//  third_party/cldr (common/main/en.xml): generated
//  into lib/ldml/locale_data.cpp by scripts/CLDR/gen_locale_data.py.
//  Locale IDs are written with _ and in canonical case (az_Arab_IR).

namespace ldml {

// The CLDR data the tables come from, as "release-49-12-g267bae66b (...)".
extern const char * const localeDataRelease;

// The likely subtags of a locale ID exactly as likelySubtags.xml lists it
// ("az_IR" -> "az_Arab_IR", "und_RU" -> "ru_Cyrl_RU"); "" if it is not listed.
std::string likelySubtags(const std::string & locale);

// The parent of a locale ID in parentLocales ("es_MX" -> "es_419", "az_Arab" ->
// "root"); "" if it has none there (its parent is then by truncation).
std::string parentLocale(const std::string & locale);

// The locale ID that an English name of a language stands for, in any case
// ("Russian" -> "ru", "british english" -> "en_GB"); "" if it is none.
std::string englishLanguageName(const std::string & name);

// The scripts of a language in languageData: the primary ones, then the
// secondary ones ("az" -> Latn, Arab, Cyrl).  Empty if none are listed.
std::vector<std::string> languageScripts(const std::string & language);

}
