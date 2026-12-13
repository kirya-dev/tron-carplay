# tron-carplay

Проводной **Apple CarPlay** (и порт **Android Auto** в разработке) для штатного ШГУ **Honda** производства **ALPS ALPINE** (процессор **Panasonic MN**, `armv7l`, Linux `3.14.79` SMP, графическая система `uiTRON` + `Gerda C_PF`). Проект основан на [JayJay3071/nbt-android-auto](https://github.com) и форке Валентина Раду (`valinet/nbt-android-auto`).

## Платформа

- **Бренд автомобиля:** Honda
- **Производитель ШГУ:** ALPS ALPINE
- **Процессор:** Panasonic MN (`armv7l`, Linux `3.14.79` SMP)
- **Графическая система:** `uiTRON` + `Gerda C_PF`

## Статус

Рабочий прототип, запущенный на реальном железе:

| Компонент | Статус | Примечания |
| :--- | :--- | :--- |
| Переключение USB и gadget | Работает | `funcmng` пропатчен под `05ac:*`; `USBDEVFS_CONTROL` (`0x40`/`0x51`), мультиплексор (`gpio86=0`, `gpio87=0`), `dwc3-gerdacd.ko dwc3_host=0`, `g_carplay.ko` |
| Авторизация Apple MFi | Работает | `cp_acp.c` использует `/usr/lib/libiauth-i2c.so` с резервным доступом через `/dev/i2c-4` (MFi 3.0, сертификат 607 байт, подпись challenge ~423 мс) |
| iAP2 и старт сессии | Работает | Прямой ввод-вывод через `/dev/iap2` (запись чанками <= 512 байт), ядерный `f_ncm` (`usb0` IPv6 link-local), `CarPlayStartSession` (`4301`) |
| Видео и картинка | Работает | `1280x720 @ 60 fps` через GStreamer `0.10` (`appsrc` -> `h264parse` -> `omx_h264dec` -> `omx_videosink`) |
| Тач и крутилка (knob) | Работает (частично) | На железе проверены тач-ввод и часть событий крутилки/кнопок |
| Статус подключения и аудиофокус | В работе | Перевод `test_cp_player.c` с безусловного статуса подключения на маску ресурсов (`CONNECTED`, `SCREEN`, `MEDIA`, `ALT_AUDIO`, `CALL`, `SPEECH`) для корректного скрытия экрана и прерывания радио при звонках |
| Звук и микрофон | В планах | `alsasink` (`hw:0,1`), фокус звонков и Siri, приглушение радио (ducking) для навигации |
| Android Auto | В планах | Интеграция поверх того же моста видео, звука и ввода |

## Среда сборки (кросс-компиляция на Windows)

- **Тулчейн:** `arm-linux-gnueabihf-gcc` (`gcc-linaro-arm-linux-gnueabihf-4.8-2013.10_win32`)
- **Флаги:** `-O2 -march=armv7-a -Wall -std=gnu99`, линковка с `-ldl -lpthread -lrt -lm`
- **Статические библиотеки (`deps\`):**
  - Mbed TLS `v3.6.2` (`libmbed.a`)
  - FAAD2 `2.11.1` (`libfaad.a`)
  - Monocypher `4.0.2` (`libmonocypher.a`)
  - Opus `v1.5.2` (`libopus.a`)
- **Исключённые файлы апстрима:** исходники под QNX/lwIP (`cp_ncm.c`, `cp_net_lwip.c`, `lwip_port`, `nbt_a2i_shim.c`, `nbt_carplay_probe.c`, `test_*_host.c`)

## Размещение на ШГУ и параметры запуска

- **Бинарник:** `tron_carplay`
- **Постоянное состояние (AirPlay identity и ключи):** `/data1/carplay`
- **USB gadget и устройство iAP2:** `g_carplay.ko` (`04da:1234`, `bcdDevice=0x0250`), `/dev/iap2` (`major` из `/proc/devices`, `minor 0`), ядерный `usb0` IPv6 link-local
- **Переменные окружения GStreamer `0.10` (выставлять до `gst_init()`):**

```sh
export GST_REGISTRY=/usr/lib/gstreamer/registry.arm.bin
export GST_REGISTRY_UPDATE=no
```

- **Видеопайплайн:**

```text
appsrc is-live=true do-timestamp=true format=time !
  video/x-h264 !
  h264parse !
  omx_h264dec reorder-disable=1 use-timestamps=false !
  video/x-raw-yuv,format=(fourcc)UYVY !
  omx_videosink sync=false async=false enable-last-buffer=false
```

- **Целевой вывод звука:** `alsasink device=hw:0,1 sync=false async=false` (в реестре также доступны `audioconvert`, `aacparse`, `aacdec`, `alacdec`)

## Благодарности

- **Valentin Radu** (`valinet/nbt-android-auto`) — основная реализация CarPlay (`src/carplay/`), обработка звука/звонков и документация.
- **[JayJay3071](https://github.com)** — апстрим-репозиторий NBT Android Auto и CarPlay.
- **[NBT-AAD](https://github.com)** (`nanaisu` и контрибьюторы) — ядро протокола Android Auto.

## Лицензия и отказ от ответственности

Форк сохраняет разделение лицензий апстрима (`GPL-3.0-only` для `src/carplay/` и GPL-компонентов; `PolyForm-Noncommercial-1.0.0` для остальных файлов апстрима — подробности в `LICENSE.md` и `NOTICE.md`).

Неофициальный хобби-проект, не связанный с Honda, ALPS ALPINE, Panasonic, Apple или Google. Любые изменения ПО и прошивки ШГУ выполняются на ваш собственный риск.
