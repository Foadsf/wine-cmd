@echo off
rem Everyday use of the programs Windows ships beside cmd: find, findstr, xcopy, where, fc, timeout, reg.
md tools
cd tools
> a.txt echo apple
>> a.txt echo Banana
>> a.txt echo cherry pie
>> a.txt echo banana split
> b.txt echo apple
>> b.txt echo Banana
>> b.txt echo cherry tart
>> b.txt echo banana split

echo --- find
find "an" a.txt
find /i /c "banana" a.txt
type a.txt | find "pie"
find "zzz" a.txt
echo find nothing: %errorlevel%
find "an" nothere.txt
echo find missing file: %errorlevel%
find /v "an" a.txt
find /n "an" a.txt

echo --- findstr
findstr an a.txt
findstr /i banana a.txt
findstr /c:"cherry pie" a.txt
findstr "apple cherry" a.txt
findstr /r "^ch.*e$" a.txt
type a.txt | findstr Ban
findstr zzz a.txt
echo findstr nothing: %errorlevel%
findstr pie a.txt b.txt
findstr /v an a.txt
findstr /n an a.txt
findstr /b ch a.txt
findstr /e split a.txt
findstr /m apple a.txt b.txt
findstr /r "[bc]" a.txt

echo --- fc
fc a.txt a.txt
echo fc same: %errorlevel%
fc a.txt b.txt
echo fc different: %errorlevel%
fc /b a.txt b.txt
echo fc binary: %errorlevel%

echo --- xcopy
md src\sub
> src\one.txt echo one
> src\sub\two.txt echo two
xcopy src dst\ /e /i /q
echo xcopy: %errorlevel%
dir /b /s dst
xcopy src\one.txt copy1\ /y
echo xcopy file: %errorlevel%
xcopy nothere\*.* dst2\ /i
echo xcopy missing: %errorlevel%

echo --- where
where cmd.exe >nul
echo where cmd: %errorlevel%
where /q idontexist
echo where missing quiet: %errorlevel%
where idontexist
echo where missing: %errorlevel%

echo --- timeout
timeout /t 0 /nobreak
echo timeout: %errorlevel%
timeout /t abc
echo timeout bad: %errorlevel%

echo --- reg
reg query HKCU\Software\WineCmdTestDoesNotExist
echo reg missing key: %errorlevel%
reg /?  >nul
echo reg help: %errorlevel%

cd ..
rd /s /q tools
