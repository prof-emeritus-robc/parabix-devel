#pragma once

#include <kernel/re/regexp_engine.h>

namespace grep {

extern bool UnicodeIndexing;
extern bool UnicodeBasisMode;
extern RE_ForcedMode ForcedREMode;     // --re-mode
extern bool PropertyKernels;
extern bool MultithreadedSimpleRE;
extern int ScanMatchBlocks;
extern int MatchCoordinateBlocks;
extern int FileBatchSegments;
extern unsigned ByteCClimit;
extern bool TraceFiles;
extern bool ShowExternals;
extern bool UseByteFilterByMask;
extern bool UseNestedColourizationPipeline;
extern bool UsePhaseForColourization;
extern bool ColourizeByTemplate;
}

