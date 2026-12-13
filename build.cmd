@echo off
setlocal EnableDelayedExpansion

set "CC=arm-linux-gnueabihf-gcc"
set "AR=arm-linux-gnueabihf-ar"
set "CXX=arm-linux-gnueabihf-g++"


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
if not exist "nbt-aad\.git" (
  git clone --depth 1 --branch v1.9.132 https://github.com/Sq00ky/Supra-iDrive6-Android-Auto nbt-aad
)


REM IMPORTANT: Use -O1 -fno-strict-aliasing for Mbed TLS v3.6.2 on GCC 4.8.3 (Linaro 2013.10).
REM Higher optimization (-O2) with strict-aliasing breaks 64-bit GHASH/AES-GCM shifts on ARMv7,
REM causing BoringSSL on the phone to fail with BAD_DECRYPT / BAD_RECORD_MAC on TLS Finished.
if not exist "libmbed.a" (
  echo Building mbedtls...
  set "MBED_OBJS="
  for %%F in ("mbedtls\library\*.c") do (
    set "OBJ=obj-mbedtls\%%~nF.o"
    %CC% -O1 -fno-strict-aliasing -march=armv7-a -std=gnu99 ^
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


if not exist "libnbtaad.a" (
  echo Building nbt-aad...
  if not exist "obj-nbtaad" mkdir "obj-nbtaad"
  copy /y "..\src\android_auto\aa_cryptor.hpp" "nbt-aad\milestone-7\src\aa_cryptor.hpp" >nul

  set "AAD_CFLAGS=-O2 -march=armv7-a -std=c++11 -w -I..\src\android_auto -Inbt-aad\milestone-7\include -Inbt-aad\milestone-7\src -Imbedtls\include"

  for %%F in (
    "nbt-aad\milestone-7\src\aa_session.cpp"
    "nbt-aad\milestone-7\src\sdr_builder.cpp"
    "nbt-aad\milestone-7\src\usb_accessory.cpp"
    "nbt-aad\milestone-7\src\usb_direct.cpp"
    "nbt-aad\milestone-7\src\compat_stdcxx.cpp"
    "nbt-aad\milestone-7\src\audio\audio_acks.cpp"
    "..\src\android_auto\aa_cryptor_mbedtls.cpp"
  ) do (
    echo Compiling %%~nxF...
    "%CXX%" !AAD_CFLAGS! -c "%%~F" -o "obj-nbtaad\%%~nF.o" || (pause & exit /b 1)
  )

  "%AR%" rcs libnbtaad.a obj-nbtaad\*.o || (pause & exit /b 1)
)


if not exist "libtron_aa.a" (
  echo Building tron_aa...
  if not exist "obj-tron-aa" mkdir "obj-tron-aa"
  "%CXX%" -O2 -march=armv7-a -Wall -std=c++11 ^
    -I"..\src\android_auto" ^
    -I"..\src\carlife_shim" ^
    -I"nbt-aad\milestone-7\include" ^
    -I"nbt-aad\milestone-7\src" ^
    -I"mbedtls\include" ^
    -c "..\src\android_auto\tron_aa.cpp" -o "obj-tron-aa\tron_aa.o" || (pause & exit /b 1)
  "%AR%" rcs libtron_aa.a obj-tron-aa\*.o || (pause & exit /b 1)
)


if not exist "libtron_carplay.a" (
  echo Building tron_carplay...
  if not exist "obj-carplay" mkdir "obj-carplay"
  for %%F in (
    "..\src\carplay\tron_carplay.c"
    "..\src\carplay\cp_acp.c"
    "..\src\carplay\cp_usb.c"
    "..\src\carplay\cp_ncm_stub.c"
    "..\src\carplay\cp_iap2.c"
    "..\src\carplay\cp_airplay.c"
    "..\src\carplay\cp_audio.c"
    "..\src\carplay\cp_bplist.c"
    "..\src\carplay\cp_callplan.c"
    "..\src\carplay\cp_codec.c"
    "..\src\carplay\cp_crypto.c"
    "..\src\carplay\cp_input.c"
    "..\src\carplay\cp_lockdown.c"
    "..\src\carplay\cp_mic.c"
    "..\src\carplay\cp_net_posix.c"
    "..\src\carplay\cp_screen.c"
    "..\src\carplay\cp_tel.c"
    "..\src\carplay\cp_util.c"
  ) do (
    %CC% -O2 -march=armv7-a -Wall -std=gnu99 ^
      -I"..\src\carplay" ^
      -I"..\src\carlife_shim" ^
      -I"mbedtls\include" ^
      -I"faad2\include" ^
      -I"monocypher\src" ^
      -I"monocypher\src\optional" ^
      -I"opus\include" ^
      -c "%%~F" -o "obj-carplay\%%~nF.o" || (pause & exit /b 1)
  )
  %AR% rcs libtron_carplay.a obj-carplay\*.o || (pause & exit /b 1)
)

echo Build carlife_apl...
cd /d "..\src\carlife_shim"
set "DEPS=..\..\deps"
%CC% -O2 -march=armv7-a -Wall -std=gnu99 ^
  -I. ^
  carlife_apl.c ^
  carlife_shim.c ^
  "%DEPS%\libtron_aa.a" ^
  "%DEPS%\libtron_carplay.a" ^
  "%DEPS%\libnbtaad.a" ^
  "%DEPS%\libmbed.a" ^
  "%DEPS%\libfaad.a" ^
  "%DEPS%\libmonocypher.a" ^
  "%DEPS%\libopus.a" ^
  -o ..\..\build\carlife_apl -ldl -lpthread -lrt -lm -lstdc++ || (pause & exit /b 1)
