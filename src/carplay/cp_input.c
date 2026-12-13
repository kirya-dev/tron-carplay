/* nbt_carplay: the iDrive controller and the steering wheel keys to CarPlay.
 * SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Valentin Radu
 *
 * nbt_knob writes one line per event into input.fifo, as for Android Auto: "R 65536 <delta>" (turn) and
 * "K <Android key code> <1 down | 0 up>". Here they become HID reports over AirPlay's event connection:
 *   turn -> knob wheel (one report per step, then a rest report); NBT_KNOB_INVERT / --knob-invert turns it around
 *   tilt up / down / left / right (19-22) -> knob y -1 / +1, x -1 / +1 (a nudge: report, then rest)
 *   push (23) -> knob select held while pressed; BACK (4) -> knob back; HOME (3) -> knob home
 *   media keys: PLAY_PAUSE 85, PLAY 126, PAUSE 127, NEXT 87, PREVIOUS 88 -> the media HID (1 play, 2 pause,
 *   3 play/pause, 4 next, 5 previous; then 0); wireless, a pause while music plays also drops the queued music and
 *   ignores what still comes until the iPhone plays again (cp_audio.c), so it stops when pressed; next / previous
 *   likewise for the iPhone's audio lead
 *   voice (84, the long press of the steering wheel button) -> Siri
 *   phone button (79, HEADSETHOOK; Android Auto drops it) -> the telephony HID (then 0): hook switch while a call
 *   rings or is held (answer / resume), drop while one is dialled or active (end); without a call nothing.
 *   Not while the car's own telephone has the call (nbt_knob: /fs/ram3/nbt-aa-call while its call connection is up):
 *   then iDrive answers / ends it over Bluetooth on the same button (car 2026-12-01: a call answered or made over
 *   CarPlay went to CarPlay, whose microphone the car's telephone holds during its call: no sound after ~4 s, no
 *   microphone; answered or made in iDrive, the call stays on Bluetooth and works)
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "cp.h"

#include "..\carlife_shim\carlife_shim.h"

static int g_select, g_back, g_home;

static void knob(int x, int y, int wheel)
{
    unsigned char r[4];
    r[0] = (unsigned char)((g_select ? 1 : 0) | (g_home ? 2 : 0) | (g_back ? 4 : 0));
    r[1] = (unsigned char)(signed char)x;
    r[2] = (unsigned char)(signed char)y;
    r[3] = (unsigned char)(signed char)wheel;
    airplay_hid(HID_KNOB, r, 4);
}

static void touch(int down, int x, int y)
{
    unsigned char r[7];
    r[0] = (unsigned char)(down ? 1 : 0);       /* Tip Switch */
    r[1] = 0;                                   /* Contact ID = 0 */
    r[2] = (unsigned char)(x & 0xff);           /* X low */
    r[3] = (unsigned char)((x >> 8) & 0xff);    /* X high */
    r[4] = (unsigned char)(y & 0xff);           /* Y low */
    r[5] = (unsigned char)((y >> 8) & 0xff);    /* Y high */
    r[6] = (unsigned char)(down ? 1 : 0);       /* Contact Count (1 при касании, 0 при отрыве) */
    airplay_hid(HID_TOUCH, r, 7);
}

static void media(unsigned code)
{
    unsigned char r = (unsigned char)code;
    airplay_hid(HID_MEDIA, &r, 1);
    r = 0;
    airplay_hid(HID_MEDIA, &r, 1);
}

void input_media_key(unsigned code)   /* cp.h: the media HID now, 1 play, 2 pause */
{
    media(code);
}

void carplay_input(const char* l)
{
    int down, x, y;
    if (sscanf(l, "touch %d %d %d", &down, &x, &y) == 3) {
        touch(down, x, y);
        return;
    }

    unsigned code;
    int value;
    if (sscanf(l, "K %u %d", &code, &value) != 2)
        return;
    if (value && (code == 126 || code == 127 || code == 87 || code == 88))
        audio_key_ms = ms_now();   /* the driver's media key: no more play after a call (cp_audio.c) */
    switch (code) {
    case 4:
        g_back = value != 0;
        knob(0, 0, 0);
        break;
    case 126:
        if (value) {
            media(1);
            audio_media_resume();
        }
        break;
    case 127:
        if (value) {
            media(2);
            if (audio_playing)
                audio_media_pause();
        }
        break;
    case 87:
        if (value) {
            media(4);
            if (audio_playing)
                audio_media_skip();
        }
        break;
    case 88:
        if (value) {
            media(5);
            if (audio_playing)
                audio_media_skip();
        }
        break;
    case 231:
        if (value)
            airplay_siri();
        break;

    default:
        break;
    }
}
