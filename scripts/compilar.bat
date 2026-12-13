@echo off
setlocal
rem Compila o Lafy Music e coloca o resultado em mod\mods\plugins\vise-luau.asi
rem Precisa de: Visual Studio Build Tools 2022 (C++), CMake e Git.
set "RAIZ=%~dp0.."
if not exist "%RAIZ%\vise-sdk\sdk\include\vise_game.hpp" (
  echo Baixando o SDK do VISE...
  git clone --depth 1 https://github.com/letilav0/VISE "%RAIZ%\vise-sdk" || goto erro
)
cmake -S "%RAIZ%" -B "%RAIZ%\build" -G "Visual Studio 17 2022" -A x64 -DVISE_ROOT="%RAIZ%/vise-sdk" || goto erro
cmake --build "%RAIZ%\build" --config Release -j 4 || goto erro
if not exist "%RAIZ%\mod\mods\plugins" mkdir "%RAIZ%\mod\mods\plugins"
copy /Y "%RAIZ%\build\modules\Release\lafy-custom-radio.asi" "%RAIZ%\mod\mods\plugins\vise-luau.asi" || goto erro
echo.
echo Pronto: mod\mods\plugins\vise-luau.asi
exit /b 0
:erro
echo.
echo Algo deu errado na compilacao.
exit /b 1
