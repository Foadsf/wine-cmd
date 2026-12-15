@echo off
setlocal EnableDelayedExpansion
set COUNT=0
for %%i in (a b c d) do (
  set /a COUNT+=1
  echo %%i !COUNT! %COUNT%
)
set LIST=
for %%x in (one two three) do set "LIST=!LIST!%%x,"
echo !LIST:~0,-1!
set V=outer
(
  set V=inner
  echo percent=%V% bang=!V!
)
echo !NOT_SET! end
endlocal
echo after endlocal COUNT=%COUNT%