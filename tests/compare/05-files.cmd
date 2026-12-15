@echo off
mkdir sub\deep
echo first> sub\a.txt
echo second>> sub\a.txt
echo other> sub\b.log
type sub\a.txt
copy sub\a.txt sub\deep\c.txt > nul
dir /b sub
dir /b /s sub | find /c "\"
dir /b /a:d sub
ren sub\b.log b.txt
move sub\b.txt sub\deep\ > nul
dir /b sub\deep
for %%f in (sub\*.txt) do echo %%~nxf %%~zf %%~xf
for /r sub %%f in (*.txt) do echo r %%~nxf
del sub\deep\*.txt
dir /b sub\deep
if exist sub\deep echo deep still there
rd /s /q sub
if not exist sub echo sub gone