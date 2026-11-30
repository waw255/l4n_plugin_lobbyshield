@echo off
rem Ninja matches /showIncludes against the UTF-8 prefix in its build file.
rem Keep Chinese-only MSVC installations from silently losing header dependencies.
chcp 65001 >nul
%*
