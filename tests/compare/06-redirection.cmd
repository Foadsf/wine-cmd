@echo off
echo to file > out.txt
echo append >> out.txt
type out.txt
echo to stderr 1>&2
(echo grouped one & echo grouped two) > grp.txt
type grp.txt
type nothere.txt 2> err.txt
type err.txt
type nothere.txt 2>&1 | find "cannot"
echo piped | find "pip"
(echo c & echo a & echo b) | sort
echo hidden > nul
< out.txt (set /p FIRST=)
echo first line: %FIRST%
echo no newline| more