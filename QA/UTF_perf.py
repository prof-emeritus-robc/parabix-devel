# UTF_perf.py

from perf_stat_runner import *

if __name__ == '__main__':
	tester = PerformanceTester("../build16/bin/ucount", ["-c"])
	tester.addPositionalParameter("RE", 
		[
		 #"^\\X\\X\\X$",
		 #"^\\X\\X\\X\\X$",
		 "\\p{Greek}",
		 #"[\\u{120}-\\u{333}]",
		 "[\\u{1234}]",
		 "\\p{Han}",
		 "\\p{Old_Uyghur}",
		 "\\p{letter}",
		 "\\p{lu}",
		 "\\p{unassigned}",
		 "\\p{Arabic}",
		 #"[\\u{1000}-\\u{2000}]",
		 "[\\u{12}-\\u{10FF85}]",
		 "\\p{digit}",
		 #"\\b(\\p{Letter})(\\p{Letter})\\p{Letter}\\2\\1\\b",
		 "虫"
		 ])
	tester.addPositionalParameter("input", ["/home/cameron/Wikibooks/wiki-books-all.xml"])
	#tester.addPerformanceKey("--lookahead", ["0", "1"])
	#tester.addPerformanceKey("--InitialTest", ["PrefixCC", "RangeCC", "NonASCII"])
	#tester.addPerformanceKey("--Partitioning", ["Linear", "Geometric", "Logarithmic"])
	tester.addPerformanceKey("--Partitioning", ["Linear", "Logarithmic"])
	tester.addPerformanceKey("--PartitioningFactor", ["2", "3", "4", "5"])
	#tester.addPerformanceKey("--CCmode", ["BixNumCCs", "SyntheticBasis", "TruncatedBasis"])
	tester.addPerformanceKey("--RangeMaskFactor", ["0", "2", "4", "6"])
	tester.addPerformanceKey("--u21", ["1"])
	#tester.addPerformanceKey("--SuffixOptimization", ["0", "1"])
	#tester.addPerformanceKey("--PartitioningRevision", ["0", "1"])
	tester.addPerformanceKey("--thread-num", ["1"])
	tester.run_tests("ucount-stats.csv")
