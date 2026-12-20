// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file SysExProtocol.h
 * @brief CrossPad SysEx protocol constants — single source of truth
 *
 * C-compatible header. Used by ESP-IDF stm32_api component, Arduino,
 * and any other platform that speaks the CrossPad UART protocol.
 */
#pragma once

/* ── SysEx framing ─────────────────────────────────────────────── */
#define CROSSPAD_SYSEX_START        0xF0
#define CROSSPAD_SYSEX_END          0xF7
#define CROSSPAD_SYSEX_MANUFACTURER 0x7D

/* ── Command IDs (byte 2 inside the SysEx frame) ──────────────── */
#define CROSSPAD_CMD_ENCODER_COUNTER    0x10
#define CROSSPAD_CMD_BUTTONS_DIGITAL    0x11
#define CROSSPAD_CMD_BUTTONS_ANALOG     0x12
#define CROSSPAD_CMD_STATUS_REGISTER    0x13
#define CROSSPAD_CMD_ROUTING_MATRIX     0x14
#define CROSSPAD_CMD_POWEROFF           0x15
#define CROSSPAD_CMD_BRIGHTNESS         0x16
#define CROSSPAD_CMD_MIDIOUT            0x17
#define CROSSPAD_CMD_STRING             0x18
#define CROSSPAD_CMD_DFU_REQUEST        0x19
#define CROSSPAD_CMD_KEEP_ALIVE         0x1A
#define CROSSPAD_CMD_USB_MODE           0x1B
#define CROSSPAD_CMD_VERSION_REPLY      0x1C  /* STM->ESP: [pcb_rev, api_ver] */
#define CROSSPAD_CMD_AUDIO_ROUTE        0x1D  /* host->ESP: [sub, args...] audio routing control; ESP replies with same cmd on query */
#define CROSSPAD_CMD_DAW                0x1E  /* host<->ESP: [sub, args...] DAW controller protocol (LED/text/beat/transport); catalog: crosspad-hil knowledge/sysex.yaml `daw` */
#define CROSSPAD_CMD_COMPANION          0x1F  /* host<->ESP: 0x01 <ASCII verb> request; reply chunks 0x02 (more follow) / 0x03 (last); catalog: crosspad-hil knowledge/sysex.yaml `companion` */

#define CROSSPAD_CMD_ADC_VALUES         0x20
#define CROSSPAD_CMD_ADC_BUTTONS        0x21
#define CROSSPAD_CMD_PAD_TOUCH          0x22  /* STM->ESP: [pad, touching] a press window opened (1) or closed without a hit (0); the note-on with its velocity follows a touch that became a hit */
#define CROSSPAD_CMD_MOUSE              0x23  /* STM->ESP: [flags, x hi, x lo, y hi, y lo, steps] a USB mouse on the STM port: flags bit0 attached, bit1 left button, bit2 middle button; x, y screen pixels as 7-bit halves; steps = wheel as encoder steps since the last frame, 7-bit two's complement */
#define CROSSPAD_CMD_USB_HOST_NOTICE    0x24  /* STM->ESP: [code] about the device on a USB port, CROSSPAD_USB_HOST_NOTICE_* */
#define CROSSPAD_CMD_KEY                0x25  /* STM->ESP: [code hi, code lo] a key typed on a USB keyboard on the STM port, on the press and on every auto-repeat; 14-bit code: below 0x80 a printable ASCII character or an LVGL key (LV_KEY_BACKSPACE 8, NEXT 9 = Tab, ENTER 10, PREV 11 = Shift+Tab, UP 17, DOWN 18, RIGHT 19, LEFT 20, HOME 2, END 3, DEL 127), from 0x80 a Unicode code point */
#define CROSSPAD_CMD_KEY_PAD            0x26  /* STM->ESP: [pad, down] a USB keyboard key of the 4x4 block 1-4 / Q-R / A-F / Z-V went down (1) or up (0); pad = index (row 0 = Z X C V); sent besides CROSSPAD_CMD_KEY, the ESP plays it only outside a text field */
#define CROSSPAD_CMD_PEER_TRANSPORT     0x27  /* ESP<->ESP of two CrossPads, one on the other's STM port (PCB r21), which carries it both ways: [what, hi7, lo7], what = CROSSPAD_PEER_*, value = hi7 << 7 | lo7 */
#define CROSSPAD_PEER_TEMPO             0x00  /* follower->leader: set the tempo, value = BPM x 10 */
#define CROSSPAD_PEER_PLAY              0x01  /* follower->leader: PLAY, value 0 */
#define CROSSPAD_PEER_STOP              0x02  /* follower->leader: STOP, value 0 */
#define CROSSPAD_PEER_LEADER            0x03  /* leader->follower, once a second: the clock this board follows comes from a CrossPad that takes the three requests above; value = its BPM x 10 */
#define CROSSPAD_USB_HOST_NOTICE_AUDIO  0x01  /* it streams audio, which the STM port does not carry */
#define CROSSPAD_USB_HOST_NOTICE_ESP_ON  0x02 /* PCB r21: a sink on the ESP port is powered (passthrough from the STM port's source): the ESP is its host now */
#define CROSSPAD_USB_HOST_NOTICE_ESP_OFF 0x03 /* PCB r21: that sink left or lost its power: the ESP is a USB device again */

#define CROSSPAD_CMD_VOLTAGES_MV        0x35
#define CROSSPAD_CMD_CHG_STATUS         0x36
#define CROSSPAD_CMD_CHG_FAULT          0x37
