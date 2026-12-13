@echo off
setlocal EnableDelayedExpansion

set "CC=arm-linux-gnueabihf-gcc"
set "AR=arm-linux-gnueabihf-ar"


mkdir "deps" 2>nul
mkdir "build" 2>nul
cd /d "deps"

mkdir "obj-mbedtls" 2>nul
mkdir "obj-faad2" 2>nul

if not exist "mbedtls\.git" (
  git clone --depth 1 --branch v3.6.2 https://github.com/Mbed-TLS/mbedtls
)
if not exist "faad2\.git" (
  git clone --depth 1 --branch 2.11.1 https://github.com/knik0/faad2
)
if not exist "monocypher\src\monocypher.h" (
  git clone --depth 1 --branch 4.0.2 https://github.com/LoupVaillant/Monocypher
)
if not exist "opus\include\opus.h" (
  git clone --depth 1 --branch v1.5.2 https://github.com/xiph/opus
)

if not exist "libmbed.a" (
  echo Building mbedtls...
  set "MBED_OBJS="
  for %%F in ("mbedtls\library\*.c") do (
    set "OBJ=obj-mbedtls\%%~nF.o"
    %CC% -O2 -march=armv7-a -std=gnu99 ^
      -I"mbedtls\include" ^
      -I"mbedtls\library" ^
      -c "%%F" -o "!OBJ!"
    set "MBED_OBJS=!MBED_OBJS! "!OBJ!""
  )
  echo "collecting.."
  echo !MBED_OBJS!
  %AR% rcs "libmbed.a" !MBED_OBJS!
)


if not exist "libfaad.a" (
  echo Building faad2...
  set "FAAD_OBJS="
  for %%F in ("faad2\libfaad\*.c") do (
    set "OBJ=obj-faad2\%%~nF.o"
    %CC% -O2 -march=armv7-a -std=gnu99 -DHAVE_INTTYPES_H -DHAVE_STDINT_H -DHAVE_MEMCPY ^
      -DPACKAGE_VERSION=\"2.11.1\" ^
      -DHAVE_STRING_H -DHAVE_STRINGS_H -DHAVE_STDLIB_H -DHAVE_STRCHR ^
      -I"faad2\include" ^
      -I"faad2\libfaad" ^
      -c "%%F" -o "!OBJ!"
    set "FAAD_OBJS=!FAAD_OBJS! "!OBJ!""
  )
  echo "collecting.."
  echo !FAAD_OBJS!
  %AR% rcs "libfaad.a" !FAAD_OBJS!
)


if not exist "libmonocypher.a" (
  echo Building monocypher...
  if not exist "obj-mono" mkdir "obj-mono"
  "%CC%" -O2 -march=armv7-a -std=gnu99 -c "monocypher\src\monocypher.c" -o "obj-mono\monocypher.o" || (pause & exit /b 1)
  if exist "monocypher\src\optional\monocypher-ed25519.c" (
    "%CC%" -O2 -march=armv7-a -std=gnu99 -I"monocypher\src" -c "monocypher\src\optional\monocypher-ed25519.c" -o "obj-mono\monocypher-ed25519.o" || (pause & exit /b 1)
  )
  "%AR%" rcs libmonocypher.a obj-mono\*.o || (pause & exit /b 1)
)


if not exist "libopus.a" (
  echo Building opus...
  if not exist "obj-opus" mkdir "obj-opus"
  for %%D in (opus\src opus\celt opus\silk opus\silk\float) do (
    for %%F in (%%D\*.c) do (
      echo %%~nF | findstr /i "demo test compare" >nul || (
        "%CC%" -O2 -march=armv7-a -std=gnu99 -w ^
          -DOPUS_BUILD -DVAR_ARRAYS -DHAVE_LRINTF -DHAVE_LRINT ^
          -I"opus\include" -I"opus\celt" -I"opus\silk" -I"opus\silk\float" -I"opus\src" ^
          -c "%%F" -o "obj-opus\%%~nD_%%~nF.o" || (pause & exit /b 1)
      )
    )
  )
  del /q opus.rsp 2>nul
  for %%F in (obj-opus\*.o) do echo obj-opus/%%~nxF>> opus.rsp
  "%AR%" rcs libopus.a @opus.rsp || (pause & exit /b 1)
  del /q opus.rsp 2>nul
)



echo Build tron_carplay..
cd /d "..\src\carplay"
set "DEPS=..\..\deps"
%CC% -O2 -march=armv7-a -Wall -std=gnu99 ^
  -I. ^
  -I"%DEPS%\mbedtls\include" ^
  -I"%DEPS%\faad2\include" ^
  -I"%DEPS%\monocypher\src" ^
  -I"%DEPS%\monocypher\src\optional" ^
  -I"%DEPS%\opus\include" ^
  nbt_carplay.c ^
  cp_acp.c ^
  cp_usb.c ^
  cp_ncm_stub.c ^
  cp_iap2.c ^
  cp_airplay.c ^
  cp_audio.c ^
  cp_bplist.c ^
  cp_callplan.c ^
  cp_codec.c ^
  cp_crypto.c ^
  cp_input.c ^
  cp_lockdown.c ^
  cp_mic.c ^
  cp_net_posix.c ^
  cp_screen.c ^
  cp_tel.c ^
  cp_util.c ^
  "%DEPS%\libmbed.a" ^
  "%DEPS%\libfaad.a" ^
  "%DEPS%\libmonocypher.a" ^
  "%DEPS%\libopus.a" ^
  -o ..\..\build\tron_carplay -ldl -lpthread -lrt -lm
