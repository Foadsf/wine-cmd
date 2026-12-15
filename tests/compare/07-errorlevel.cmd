@echo off
cmd /c exit 3
echo exit 3 gives %errorlevel%
if errorlevel 3 echo errorlevel 3 or more
if errorlevel 4 (echo wrong) else echo not 4
cmd /c exit /b 0
echo zero %errorlevel%
nonexistentcommand_xyz 2> nul
echo unknown command %errorlevel%
dir nothing_here_xyz > nul 2>&1
echo dir missing %errorlevel%
type nothing.txt > nul 2>&1 || echo or-branch runs
echo ok && echo and-branch runs
ver > nul
echo ver resets %errorlevel%
cmd /c "exit 1" && echo wrong || echo exit 1 is failure