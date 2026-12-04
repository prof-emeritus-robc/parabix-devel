# csv_col_perf.py

from perf_stat_runner import *

if __name__ == '__main__':
	tester = PerformanceTester("../build16/bin/csv_column")
	tester.addPositionalParameter("colno", ["1", "3"])
	tester.addPositionalParameter("input", ["../QA/csv/TestFiles/global-covid-death-sample.csv"])
	tester.addPerformanceKey("--FilterBasisBits", ["0", "1"])
	tester.addPerformanceKey("--thread-num", ["1"])
	tester.run_tests("csv_column_stats.csv")
