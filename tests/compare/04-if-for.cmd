@echo off
if 5 GTR 3 (echo 5 gtr 3) else (echo wrong)
if 10 LSS 9 (echo wrong) else (echo 10 not lss 9)
if /i "ABC"=="abc" echo case-insensitive equal
if "ABC"=="abc" (echo wrong) else echo case-sensitive differ
if 012 EQU 10 echo octal 012 equ 10
if exist nothing.txt (echo wrong) else echo no nothing.txt
for /l %%n in (10,-3,0) do echo l %%n
for %%a in (x y "z w") do echo item %%~a
for /f "tokens=1,3 delims=," %%a in ("one,two,three,four") do echo f %%a %%b
for /f "tokens=2* delims= " %%a in ("a b c d e") do echo rest [%%a] [%%b]
for /f "usebackq delims=" %%l in (`echo first^&echo second`) do echo cmd: %%l
for /f "skip=1 eol=# tokens=*" %%l in ("skipped") do echo should not print
echo a,b;c=d e > list.txt
for /f "delims=" %%l in (list.txt) do echo line: %%l
for /f "tokens=1-4 delims=,;= " %%a in (list.txt) do echo %%d-%%c-%%b-%%a