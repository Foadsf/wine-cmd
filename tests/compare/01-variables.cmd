@echo off
set NAME=World
echo Hello %NAME%!
set "QUOTED=a b  c"
echo [%QUOTED%]
set STR=abcdefghij
echo %STR:~2,3% %STR:~-3% %STR:~0,-4% %STR:~4%
echo %STR:cde=XYZ% %STR:*e=% %STR:a=%
set EMPTY=
if "%EMPTY%"=="" echo empty is empty
if defined NAME echo NAME defined
if not defined NOPE echo NOPE undefined
set /a N=7*6+3 ^<^< 1
echo N=%N%
set /a X=10, Y=X/3, Z=X%%3, W=-X
echo %X% %Y% %Z% %W%
set /a H=0x1F + 010
echo H=%H%
set /a "B=5&3|8^1"
echo B=%B%
set WINE_
set NAME