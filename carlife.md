# Эталонная документация: IPC-протокол и жизненный цикл проекции Honda (Panasonic MN / uiTRON)

> **Платформа:** Honda Display Audio (ALPS ALPINE), SoC Panasonic MN (ARMv7l, Linux 3.14.79 SMP + RTOS uiTRON / Gerda C_PF), физическое разрешение экрана/тача `1280x720`.  
> **Источник спецификации:** реверс-инжиниринг штатных бинарников `/usr/bin/carlife_apl`, `/usr/bin/linkmgr_apl`, `libcarlife_if.so`, `libcplayer.so`.

---

## 1. Очереди System V IPC (`msgget`)

Все очереди открываются с флагами `0666 | IPC_CREAT` (`0x3b6`).  
Размер тела сообщения (`msgsz`) строго **`0x80` (128 байт)**, тип сообщения (`mtype`) = **`1`**.

| Ключ IPC (`key_t`) | Направление | Назначение |
| :--- | :--- | :--- |
| **`0x5543`** | `carlife_apl` → **uiTRON** | Команды управления экраном, аудиомикшером, статусы соединения и UI, выход в меню. |
| **`0x3455`** | **uiTRON** → `carlife_apl` | Запросы включения/выключения экрана и звука, события тачскрина, кнопки руля, `huinfo`. |
| **`0x9527`** | `linkmgr_apl` → `carlife_apl` | События USB-диспетчера (успешное переключение в AOA `0xaf`, отключение `0xb1`). |
| **`0x7259`** | `carlife_apl` → `linkmgr_apl` | Ответы/тесты для `linkmgr_apl` (в работе AA/CP практически не используется). |

---

## 2. Бинарный формат пакета (`TRON_MSG`, 128 байт)

```c
#pragma pack(push, 1)
typedef struct {
    uint16_t magic;        // [0..1]   Всегда 0xA55A (LE: 0x5A, 0xA5)
    uint8_t  group_id;     // [2]      0x0E (14) — CarLife/Projection; 0x11 (17) — LinkMgr
    uint8_t  sub_id;       // [3]      0xFF для ACK-ответов; 0x00 для событий/уведомлений
    uint8_t  event_id;     // [4]      Идентификатор команды или события
    uint8_t  reserved0;    // [5]      Всегда 0x00
    uint16_t msg_full_len; // [6..7]   Полная длина пакета с заголовком (8, 9, 10, 14, 16...)
    uint8_t  payload[120]; // [8..127] Полезная нагрузка (дополняется нулями до 128 байт)
} tron_msg_t;

struct ipc_envelope {
    long mtype;            // Всегда 1
    tron_msg_t msg;
};
#pragma pack(pop)
```

---

## 3. Входящие команды от uiTRON (очередь `0x3455`) и обязательные ответы (в `0x5543`)

| `event_id` (вх.) | Имя в прошивке | Payload от uiTRON | Действие в `carlife_shim` | Обязательный ACK-ответ в `0x5543` (`group_id=0x0E`) |
| :--- | :--- | :--- | :--- | :--- |
| **`0x5E`** | `case_huinfo_ok` | `uint32_t shm_handle[4]` (16 байт) | Присоединить SHM (`ISC_attach_mem`), прочитать `width` (смещ. `0x200` = `1280`), `height` (`0x204` = `720`), отсоединить и освободить (`ISC_detach_mem`, `ISC_free_mem`). | *Нет (ответ на запрос `0x0D`)* |
| **`0x50`** | `CL_ScreenOn` | `uint8_t mode` (`payload[0]`) | Включить видеовывод (`VideoOutputStart` / разрешить отправку H.264). | `sub_id=0xFF`, `event_id=0x00`, `len=9`, `payload[0]=1` |
| **`0x53`** | `CL_ScreenOff` | — | Остановить/скрыть видеослой (`VideoOutputStop`), но сессию не рвать. | `sub_id=0xFF`, `event_id=0x01`, `len=9`, `payload[0]=1` |
| **`0x58`** | `CL_ScreenMuteOn` | — | Поставить видео на паузу / скрыть слой. | *Нет* |
| **`0x59`** | `CL_ScreenMuteOff` | — | Возобновить показ видео (аналог `CL_ScreenOn(0)`). | *Нет* |
| **`0x51`** | `CL_AudioOn` | `uint8_t ch_mask` (`payload[0]`: `1`=Media, `2`=Navi, `4`=VR) | Разрешить вывод аудио в указанный канал. | Если `ch==1`: `sub_id=0xFF`, `event_id=0x02`, `len=9`, `payload[0]=1`<br>Если `ch==4`: `sub_id=0xFF`, `event_id=0x12`, `len=8`, `payload[0]=1`<br>Если `ch==2`: *ACK не отправляется* |
| **`0x54`** | `CL_AudioOff` | `uint8_t ch_mask` (`payload[0]`: `1`, `2`, `4`) | Остановить аудиоканал (для `ch==4` также остановить запись микрофона). | Если `ch==1`: `sub_id=0xFF`, `event_id=0x03`, `len=9`, `payload[0]=1`<br>Если `ch==4`: `sub_id=0xFF`, `event_id=0x13`, `len=8`, `payload[0]=1`<br>Если `ch==2`: `sub_id=0xFF`, `event_id=0x18`, `len=8`, `payload[0]=1` |
| **`0x5F`** | `CL_SendTouch` | `int32_t x` (`[0..3]`), `int32_t y` (`[4..7]`), `int32_t act` (`[8..11]`) | Передать координаты (`0..1279`, `0..719`) в коллбэк ввода (`carplay_input` / `aa_input`). | *Нет* |
| **`0x52`** | `CL_SendHardkey` | `uint32_t keycode` (`[0..3]`) | Передать нажатие физической кнопки в активный воркер. | *Нет* |
| **`0x55`** | `CL_ControlNavi` | `uint8_t sts` (`payload[0]`) | Управление навигацией со стороны ГУ. | *Нет* |
| **`0x56`** | `CL_ControlVR` | `uint8_t sts` (`payload[0]`: `0`=старт VR, `1`=стоп VR) | Запуск/остановка голосового ассистента со стороны ГУ. | Успех: `sub_id=0x00`, `event_id=0x16`, `len=8`<br>Ошибка: `sub_id=0x00`, `event_id=0x17`, `len=8` |
| **`0x57`** | `CL_ControlMusic` | `uint8_t action` (`payload[0]`: `0`=Play, `1`=Pause) | Пауза/возобновление медиа. | *Нет* |
| **`0x5A`** | `CL_LaunchCarlife` | — | Пользователь нажал иконку проекции на экране ГУ. | *Нет* |
| **`0x5B`** | `CL_Deinit` | — | Принудительное завершение режима проекции со стороны ГУ. | *Нет* |
| **`0x60`** | `CL_RunBackground` | — | Приложение ушло в фон (экран занят штатным меню/камерой заднего вида). | *Нет* |
| **`0x61`** | `CL_SetStartMode` | `uint8_t mode` (`1`=Main, `2`=Phone, `3`=Map, `4`=Music) | Целевой экран при запуске проекции. | *Нет* |

---

## 4. Исходящие уведомления в uiTRON (очередь `0x5543`, `group_id=0x0E`, `sub_id=0x00`)

| `event_id` (исх.) | Имя в прошивке | `msg_full_len` | Формат `payload` | Назначение и значения |
| :--- | :--- | :--- | :--- | :--- |
| **`0x04`** | `T_TX_UI_STATUS` | `16` (`0x10`) | `int32_t state` (`[0..3]`)<br>`int32_t percent` (`[4..7]`) | Состояние интерфейса для uiTRON:<br>`1` = `SPLASH`<br>`2` = `NO DEVICE`<br>`4` = `CONNECTING` (прогресс `0..100`)<br>`5` = `CONNECTED`<br>`6` = **`CONNECTED VIDEO` (включает показ видео на экране!)**<br>`7` = `SCREEN LOCK`<br>`8` = `CALLING`<br>`9` = `BACKGROUND`<br>`10` = `ERROR` |
| **`0x05`** | `T_TX_PHONE_STATUS` | `9` | `uint8_t sts` (`0`=IDLE, `1`=IN, `2`=OUT, `3`=CALL) | Статус телефонного звонка. |
| **`0x06`** | `T_TX_MODE_END_REQ` | `9` | любое знач. | **Выход в главное меню Honda** (нажата кнопка возврата в авто внутри AA/CP). |
| **`0x07`** | `T_TX_AUDIO_OUT` | `9` | `uint8_t type` (`payload[0]`) | Запрос/освобождение аудиофокуса в DSP:<br>`0` = `AUDIO_MUSICOUT` (старт медиа)<br>`1` = `AUDIO_MUSICOUTEND` (стоп медиа)<br>`2` = `AUDIO_NAVIOUT` (старт подсказки навигации поверх радио)<br>`3` = `AUDIO_NAVIOUTEND` (стоп навигации)<br>`4` = `AUDIO_VROUT` (старт голоса/микрофона)<br>`5` = `AUDIO_VROUTEND` (стоп голоса/микрофона) |
| **`0x08`** | `T_TX_VR_STATUS` | `9` | `uint8_t sts` (`0`=IDLE, `1`=RUNNING) | Статус голосового ассистента. |
| **`0x09`** | `T_TX_NAVI_STATUS` | `9` | `uint8_t sts` (`0`=IDLE, `1`=ACTIVE) | Статус ведения по маршруту. |
| **`0x0A`** | `T_TX_CONNECT_STATUS` | `9` | `uint8_t sts` (`payload[0]`) | Статус подключения:<br>`0` = Отключено (`NO DEVICE`)<br>`1` = Устройство обнаружено<br>`2` = Авторизация (MFi / AOA)<br>`3` = **Подключено (активная сессия)** |
| **`0x0B`** | `T_TX_MUSIC_STATUS` | `9` | `uint8_t sts` (`0`=PAUSE/STOP, `1`=PLAY) | Статус воспроизведения музыки. |
| **`0x0D`** | `T_TX_HUINFO_REQ` | `8` | `0` | Запрос параметров экрана и UUID ГУ при старте демона. |
| **`0x0F`** | `T_TX_VIDEO_RES` | `16` (`0x10`) | `int32_t width` (`[0..3]`)<br>`int32_t height` (`[4..7]`) | Сообщает разрешение видеопотока (`1280`, `720`). |

---

## 5. Взаимодействие с `linkmgr_apl` (очередь `0x9527`)

`linkmgr_apl` мониторит **порт `USB_PORT_3`** (`/sys/bus/usb/devices/usb3/3-1/`) и управляет переключением Android в AOA:

1. **Входящие от `linkmgr_apl` в очереди `0x9527` (`group_id = 0x11`):**
   * `event_id = 0xAF` (`EVT_CARLIFE_CONNECT_SUCCESS`): пользователь нажал иконку проекции на ШГУ, и Android-телефон успешно переведён в `18d1:2d00..2d05`. Сигнал к запуску `tron_aa_main`.
   * `event_id = 0xB1` (`EVT_CARLIFE_DISCONNECT_SUCCESS`): телефон отключён от `USB_PORT_3`. Сигнал к завершению `tron_aa_main`.
   * `event_id = 0x66`: тестовый пинг от `linkmgr_apl`.
2. **Особенности Apple (`VID 0x05ac`):**
   * `linkmgr_apl` не переводит iPhone в AOA и не шлёт `0xAF` в `0x9527` — iPhone определяется напрямую по `/sys/bus/usb/devices/` (`05ac`).

---

## 6. Коды кнопок руля и панели (`T_RX_HARDKEY`, `event_id = 0x52`)

Из `CL_SendHardkey` (`libcarlife_if.so.c`):

| Код (`uint32_t`) | Назначение в штатной системе | Целевой маппинг для Android Auto / CarPlay |
| :--- | :--- | :--- |
| **`0x1F`** | Play (Воспроизведение) | `KEYCODE_MEDIA_PLAY` / Play |
| **`0x20`** | Pause (Пауза) | `KEYCODE_MEDIA_PAUSE` / Pause |
| **`0x100`** | VR / Голосовой ассистент (кнопка на руле) | `KEYCODE_VOICE_ASSIST` (AA) / Siri (CP) |
| **`0x0E` .. `0x10`** | Кнопки управления вызовом / треками (блокируются во время звонка) | `KEYCODE_MEDIA_NEXT`, `KEYCODE_MEDIA_PREVIOUS`, `KEYCODE_CALL` / `KEYCODE_ENDCALL` |

*(Примечание: точные коды для Next/Prev/Phone можно залогировать в `carlife_shim` при нажатии кнопок на руле, так как все они приходят через `event_id = 0x52`).*

---

## 7. Аудио- и видео-конвейер (`libcplayer.so` / GStreamer 0.10)

* **Логические аудиоканалы `CCarPlayerWrapper`:**
  * `ch = 0` (`MAIN` / Media): основной стереопоток (CarPlay: `44100 Гц / 16 бит / 2 кан.`, Android Auto ch 9: `48000 Гц / 16 бит / 2 кан.`).
  * `ch = 1` (`NAVI` / TTS): голосовые подсказки (Android Auto ch 8 / ch 16: `16000 Гц / 16 бит / 1 кан.`).
  * `ch = 2` (`VR`): голос ассистента (выход) + запись с микрофона (вход).
* **Захват микрофона (`recorderThread`):**
  * Пайплайн GStreamer 0.10: `alsasrc blocksize=1024 ! tsbecnrtx (аппаратное шумо/эхоподавление) ! audioconvert ! appsink`.
  * Формат выходных данных: `audio/x-raw-int, channels=1, rate=16000, signed=true, width=16, depth=16`.

---

## 8. Эталонная последовательность состояний (State Machine для `carlife_shim`)

```text
[1. Старт демона]
  ├── Открыть очереди 0x5543, 0x3455, 0x9527
  ├── Отправить 0x0D (huinfo_req) -> принять 0x5E (ISC_attach_mem -> 1280x720)
  └── Отправить 0x0A(0) [Disconnect] + 0x04(2, 0) [UI: NO DEVICE]

[2. Обнаружение телефона]
├── iPhone (05ac) ИЛИ (Android 18d1:2d0x + получено 0xAF из 0x9527)
├── Отправить 0x0A(1) [Detected] + 0x04(4, 50) [UI: CONNECTING]
└── fork() -> запуск tron_carplay_main или tron_aa_main
[3. Старт проекции (после TLS / AirPlay setup)]
├── Отправить 0x0F(1280, 720) [Video Resolution]
├── Отправить 0x0A(3) [Connected] + 0x04(6, 100) [UI: CONNECTED VIDEO]
└── При получении 0x50 (ScreenOn) от uiTRON -> ответить ACK 0x00 (sub_id=0xFF)
[4. Работа со звуком]
├── Старт медиа -> отправить 0x07(0) -> принять 0x51(1) -> ответить ACK 0x02 (sub_id=0xFF)
├── Старт навигации -> отправить 0x07(2) -> принять 0x51(2) -> играть поверх радио
└── Стоп медиа/навигации -> отправить 0x07(1) / 0x07(3) -> принять 0x54 -> ответить ACK
[5. Выход в меню Honda / Отключение]
├── Нажата иконка Honda в AA/CP -> отправить 0x06 (ModeEndRequest) -> принять 0x53 -> ACK 0x01
└── Кабель выдернут / воркер завершён (waitpid) -> отправить 0x07(1,3,5) + 0x0A(0) + 0x04(2, 0)
```

## 9. Архитектура проксирования IPC через `funcmng`

На практике пользовательский демон `carlife_apl` взаимодействует с микроядром `uiTRON` не напрямую, а через системный Linux-демон **`/usr/bin/funcmng`**, который выступает прокси-шлюзом между очередями System V IPC и межъядерным транспортом (ISC / разделяемая память).

```text
carlife_apl  ──[0x5543]──▶  funcmng (Linux)  ──[ISC / SHM]──▶  uiTRON (RTOS)
carlife_apl  ◀──[0x3455]──  funcmng (Linux)  ◀──[ISC / SHM]──  uiTRON (RTOS)
```

### Как проходит обмен сообщениями
1. **Приём команд от проекции (`0x5543`):** `funcmng` в неблокирующем цикле вычитывает 128-байтные пакеты из очереди `0x5543` (`msgrcv(..., 0x80, 1, IPC_NOWAIT)`), логирует входящий `event_id` в системную консоль строкой `[carlife]oh my god EVTID:<hex>` / `[carlife] EvtID:<hex>` и транслирует команду в RTOS `uiTRON`.
2. **Доставка событий и приказов в Linux (`0x3455`):** все ответы и команды от `uiTRON` (`0x50` ScreenOn, `0x51` AudioOn, `0x5F` Touch, `0x52` Hardkey и др.) сначала поступают в `funcmng`, который упаковывает их в стандартный 128-байтный пакет `TRON_MSG` и кладёт в очередь `0x3455` для `carlife_apl`.
3. **Устойчивость при перезапуске воркера:** поскольку очереди `0x5543` и `0x3455` принадлежат уровню Linux и обслуживаются постоянно работающим `funcmng`, супервизор `carlife_apl` может без разрыва связи с `uiTRON` перезапускать дочерние воркеры (`tron_carplay_main` / `tron_aa_main`) и гарантированно возвращать штатный экран `NO DEVICE` (`0x0A(0)` + `0x04(2, 0)`) после завершения сессии.
