#pragma once

namespace re {

class RE;

//A regular expression E is in star normal form if, for each starred
//subexpression H * of E, the following SNF-conditions hold:
//1> The follow(H, last(H)) and first(H) are disjoint.
//2> H is not Nullable.
//
//For example: (a + b)* is the star normal form of (a*b*)* .
//Both of them have the same Glushkov NFA.
//
//The conversion also applies to X+ and X{m,}, whose bodies may have nullable
//parts and alternatives such as Y+ too: (a+|b)+ is (a|b)+ and (a*|b*){3,} is
//(a|b)*. Repetitions with captures or references within them are not changed.

RE * convertToStarNormalForm(RE * re);

}

