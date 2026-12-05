#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.9"
# dependencies = []
# ///
"""Talk to the timebox firmware over its UART0 link (host commands,
firmware/README.md "Host commands").

    tbx.py [--port PORT] [--baud B] [-v] time-sync
    tbx.py [...] gettime
    tbx.py [...] status
    tbx.py [...] keylog [seconds]       (default 30; 0 stops it)
    tbx.py [...] log [--seconds N]      (default: until Ctrl-C)
    tbx.py [...] files
    tbx.py [...] play FILE N            (FILE: GIF, MOVIE, ALARM, PIC, DIVM)
    tbx.py [...] play voice N [--wait]  (voice prompt N, 0..51)
    tbx.py [...] mode clock|anim|text
    tbx.py [...] settings [reset]
    tbx.py [...] settings dump          (the settings record as hex, plan 21: a backup)
    tbx.py [...] settings load HEX      (load such a record; older versions convert)
    tbx.py [...] tone HZ MS [--rate R]  (20..20000 Hz, 1..60000 ms, rate 4000..48000)
    tbx.py [...] beep N                 (0 click, 1 beep, 2 double, 3 alarm, 4 chime,
                                         5 up, 6 down, 7 error, 8 to 11 the
                                         sound effects)
    tbx.py [...] volume V               (0..100)
    tbx.py [...] audio [stop|dump|pa 17|24]
    tbx.py [...] clock [240|120|boot 240|120]   (read the clock figures; change the run time
                                         clock; set the clock used at boot)
    tbx.py [...] keyclick 0|1
    tbx.py [...] effect on|off|connect|disconnect   (a sound effect, plan 16 D7)
    tbx.py [...] info                   (one line for the app: build, slot, battery, settings,
                                         time, alarms; plan 13)
    tbx.py [...] bright N               (display brightness level 1..15, saved; with the
                                         automatic brightness on, that of the current period)
    tbx.py [...] bright auto [on|off]   (automatic brightness by the time of day, plan 16 D9;
                                         no argument: show it)
    tbx.py [...] bright night N         (the night level 1..15, saved)
    tbx.py [...] bright times HHMM HHMM (the night from (inclusive) to (exclusive), saved)
    tbx.py [...] hour12 0|1             (24 h or 12 h clock, saved)
    tbx.py [...] colour [hour|minute] [auto|RRGGBB|0..6]
                                        (clock colours, saved; N alone: the hour colour preset,
                                         0 auto; no argument: show them)
    tbx.py [...] font [N]               (clock digit font 0..4, saved; no argument: show it)
    tbx.py [...] anim next|prev         (next or previous animation, as the sun key)
    tbx.py [...] power restart|off      (restart or power off the device, 500 ms after the reply)
    tbx.py [...] musicdisp clock|anim|vis   (the display while Bluetooth music plays, saved; plan 21)
    tbx.py [...] vis [N] [rainbow|clock]    (visualiser style 0..11 and colours, saved; no argument: show)
    tbx.py [...] face [N]               (clock face 0..5, saved; no argument: show it)
    tbx.py [...] face night on|off      (the night face at night with automatic brightness, saved)
    tbx.py [...] loudness [on|off]      (loudness compensation, saved; no argument: show it)
    tbx.py [...] autoconn [on|off]      (page the last phone or tablet, saved; plan 23)
    tbx.py [...] slot [setup|swap] [--yes]   (the program slots A and B, plan 11)
    tbx.py [...] alarm                  (every alarm, the ring state, the next alarm)
    tbx.py [...] alarm set N HH:MM DAYS SOUND VOL [SNOOZE TIMES]   (N 1..10 (1|2 before plan 24);
                                         DAYS every|weekdays|weekend|once or a mask 0..127,
                                         bit 0 Monday; SOUND 0 beep, 1..32 the unit's sound
                                         list, see "alarm sounds"; VOL 0..100; plan 24:
                                         SNOOZE minutes 0 (off) or 1..60, TIMES 0 (no limit)
                                         or 1..15; without them the alarm keeps its snooze)
    tbx.py [...] alarm sounds           (the unit's sound list: number, VOICE entry, size, name)
    tbx.py [...] alarm off N | ring N | clear N | stop | snooze   (clear: the alarm free again,
                                         plan 24)
    tbx.py [...] alarm holiday          (show the holiday period; plan 21)
    tbx.py [...] alarm holiday FROM TO [N[,N...]|all|12]   (YYYY-MM-DD, both days included; the
                                         alarms listed (default all; 12: alarms 1 and 2) do not
                                         ring; the period clears itself after TO)
    tbx.py [...] alarm holiday off
    tbx.py [...] alarm rtc [HH:MM [--stock-year] | off]   (RTC alarm registers, plan step 12.1)
    tbx.py [...] mp3bench N [FRAMES]    (FRAMES 1..3000, default 100)
    tbx.py [...] btdump
    tbx.py [...] bt init|off|stats
    tbx.py [...] bt cmd NAME|OPCODE [PARAMS_HEX]   (e.g. reset; read_local_ext_features 1; 0x0c1a 03)
    tbx.py [...] bt preset discoverable|adv
    tbx.py [...] bt peek ADDR NBYTES [--word] | --region ring|ebram|regs|rf|all
                 [--force-rf] [--out FILE] [--note TEXT] [--repeat N --interval S]
    tbx.py [...] bt probe [--out FILE]
    tbx.py [...] bt on|off|status|forget|disconnect|newaddr|erasekeys
    tbx.py [...] bt connect [ADDR]      (aa:bb:cc:dd:ee:ff; default the last phone)
    tbx.py [...] bt reconnect           (page the last phone for 30 s, as at a radio start)
    tbx.py [...] bt pair [SECONDS]      (default 120)
    tbx.py [...] bt trace on|off
    tbx.py [...] bt hold on|off         (display held while A2DP streams; saved setting)
    tbx.py [...] bt avrcp play|pause|next|prev  (a pass through to the phone, as the keys send)
    tbx.py [...] bt le                  (the LE app link of plan 13: link, security, MTU, heap)
    tbx.py [...] own start [--skip ID,ID]|stop|status|steps  (our own controller, CTRL=own builds, plan 20 M2)
    tbx.py [...] own adv MS [2|3]       (advertise every MS ms, 100..10000; type value 3 or 2)
    tbx.py [...] own adv MS --conn [--seconds S]  (connectable, plan 20 M4.1: a central may connect)
    tbx.py [...] own disconnect         (end the link: LL_TERMINATE_IND, classic LMP_detach)
    tbx.py [...] own classic SECONDS [--disc] [--watch W]  (classic page scan, plan 20 M5.1)
    tbx.py [...] own classic-stop       (classic off: the scans, or the link with LMP_detach)
    tbx.py [...] own scan WINDOW INTERVAL [--addr A | --name N] [--seconds S]
                                        (passive scan, plan 20 M3: window 10..1000 ms,
                                         interval WINDOW..10000 ms, S 1..900, default 10)
    tbx.py [...] sbcbench [FRAMES]      (FRAMES 1..10000 per clip, default 200)
    tbx.py [...] sbcplay [SECONDS [PPM]] [--jitter MS] [--clip N]
                                        (1..3600 s, default 10; -1000..1000 ppm;
                                         jitter 0..200 ms, default 10; clip 0..3)
    tbx.py [...] screenslice 0|1
    tbx.py [...] loopgap [reset]

time-sync  sets the RTC to the host's local time: waits for the next
           whole second, sends "@@TBX TIME YYYY-MM-DD HH:MM:SS" so that the
           line ends at that second, and reports the time the device read
           back ("@@TIME ok ...") against the host clock
gettime    "@@TBX GETTIME": RTC time, its raw registers, the software clock
status     "@@TBX STATUS": battery, charger, keys, time, page, brightness;
           before it the Bluetooth stage 0 figures: per IRQ line the count
           and the longest handler run, the stack high water marks, the
           longest time with IRQs off (critical section, flash call)
clock      "@@TBX CLOCK": PLL and flash registers (PLL MHz = 4 * N + 180,
           N = bits 5..0), UART divisors, CPU and flash window loop speed,
           tick, boot setting; "clock 240|120" changes the run time clock
           (the reply may be garbled while the unit rewrites its UART
           divisor: it asks again once; refused while a sound plays or
           the radio is on); "clock boot 240|120" sets the clock used at
           boot (240 only after "clock 240" worked since this boot;
           analysis/bt/09-stage4-plan.md section 4)
keylog     "@@TBX KEYLOG <s>", then prints the device log for that long
           (the key learning lines show the raw ADC value of every button)
log        prints the device log as it comes
files      "@@TBX FILES": the file table as the device read it, the CRC32 of
           the table sector (swapped table 3779be99, golden c245c0e8) and
           the animations it found in each file
play       "@@TBX PLAY FILE N": play animation N (from 0) of FILE; "play
           voice N": "@@TBX PLAY VOICE N", voice prompt N through the MP3
           decoder; --wait polls "@@TBX AUDIO" until it has played and
           prints the decoder and player figures (exit 1 on underruns or
           when the stream did not end at the end of its data)
mode       "@@TBX MODE NAME": display mode clock, anim or text
settings   "@@TBX SETTINGS": the settings and the store state; "reset":
           back to the defaults (the device saves them a few seconds later);
           "dump" (plan 21, a backup): the settings record as hex, version
           byte first ("@@SETTINGS dump=<hex>"); "load HEX": the unit decodes
           it as a stored record (older versions convert), applies it (display,
           volume, brightness, alarms; saved later) and answers "@@SETTINGS ok
           loaded version <n>" or "@@SETTINGS err hex|length|record"; the boot
           clock setting of the unit is kept
tone       "@@TBX TONE HZ MS [RATE]": a sine tone through the speaker (peak
           -12 dBFS before the volume); RATE is the DAC sample rate
           (default 22050)
beep       "@@TBX BEEP N": one of the built in sounds (tone and beep are
           refused while Bluetooth audio streams: they would cut it)
volume     "@@TBX VOLUME V": volume 0..100 (vendor steps, saved)
audio      "@@TBX AUDIO": state, rate, amplifier, DMA blocks, underruns,
           IRQs, and the "@@MP3" line before it (decoder figures of the
           current or last voice prompt) and in Bluetooth builds the
           "@@A2DP" line (the phone stream's sink: packets, lost, queue,
           underruns, rate controller) and the "@@AVRCP" line (stage 5:
           volume from the phone, keys, pass through counters, the phone's
           play status); "stop": stop now; "dump": the
           device logs its audio registers (shown with -v); "pa 17|24":
           amplifier pin
keyclick   "@@TBX KEYCLICK 0|1": click on every key press (saved)
effect     "@@TBX EFFECT ON|OFF|CONNECT|DISCONNECT" (plan 16 D7): plays the
           sound effect as the unit would, through the same rule (key click
           setting on, no alarm, no stream, player free): "@@EFFECT ok
           <name>" or "@@EFFECT err <reason>"
info       "@@TBX INFO" (plan 13): one line with the build, the running slot
           and its trial, battery mV and percent, charger plugged and
           charging, volume, brightness level, 12 h, clock colour, display
           mode, the time, which of the two alarms are on, the hour and
           minute colours and the clock font; the classic Bluetooth address
           (bd=, plan 25: BT=1 builds once the radio ran)
bright     "@@TBX BRIGHT N": brightness level 1..15, as the brightness keys
           (saved in the settings); with the automatic brightness on, the
           level of the current period (night or day). "bright auto [on|off]",
           "bright night N", "bright times HHMM HHMM" (plan 16 D9): the
           automatic brightness by the time of day; each answers "@@BRIGHT
           auto=<0|1> day=<n> night=<n> from=<HHMM> to=<HHMM> now=<n>"
hour12     "@@TBX HOUR12 0|1": 24 h (0) or 12 h (1) clock (saved)
colour     "@@TBX COLOUR [N | HOUR|MINUTE AUTO|RRGGBB]" (plan 16): the clock
           colours; N 0..6 sets the hour colour (0: by the hour); answers
           "@@COLOUR ok hour=<auto|RRGGBB> minute=<auto|RRGGBB>" (saved)
font       "@@TBX FONT [N]": the clock digit font 0..4 (classic, bold, slim,
           rounded, segment); answers "@@FONT font=N name=<name> count=5"
           (saved)
anim       "@@TBX ANIM NEXT|PREV": the next or previous animation, as the
           sun key (display mode anim; the choice is saved)
power      "@@TBX POWER RESTART|OFF": answers "@@POWER restart|off" at once; the
           device restarts or powers off 500 ms later (as the power key; with
           the charger plugged in, off keeps charging with the display dark);
           a second one while the first is pending: "@@ERR busy POWER"
musicdisp  "@@TBX MUSICDISP CLOCK|ANIM|VIS" (plan 21): what the display shows
           while Bluetooth music plays: the clock face, the current mode, or
           the visualiser;
           answers "@@MUSICDISP clock|anim|vis" (saved; "bt hold on|off" is
           clock|anim)
vis        "@@TBX VIS [N] [RAINBOW|CLOCK]" (plan 21): visualiser style 0..11
           (bars, mirror, meter, waterfall, pulse, wave, sunburst, fire,
           sparks, ripples, scope, equaliser) and the colours (a rainbow or
           the clock colour); answers "@@VIS style=<n> name=<name> count=12
           colour=<rainbow|clock>" (saved)
face       "@@TBX FACE [N]" and "@@TBX FACE NIGHT ON|OFF" (plan 21): the clock
           face 0..5 (digits, seconds, date, analogue, binary, night) and the
           night face flag; answers "@@FACE face=<n> name=<name> count=6
           night=<0|1>" (saved)
loudness   "@@TBX LOUDNESS [ON|OFF]" (plan 21): loudness compensation;
           answers "@@LOUDNESS on|off" (saved)
autoconn   "@@TBX AUTOCONN [ON|OFF]" (plan 23): auto connect, the unit pages
           the last phone or tablet after a radio start and for 10 minutes
           after it went out of range; answers "@@AUTOCONN on|off" (saved)
slot       "@@TBX SLOT": which slot runs (A 0x7A0000 or B 0x9E0000), the other
           slot, whether the file table has slot B (PROGB), the trial state of
           the running build (n/3 boots, confirmed, closed, none) and its
           generation, the build id, whether that trial came from an update
           (SWITCH) or a swap by hand. "slot setup --yes": the first file table
           change that adds slot B (flash write, once; refused without --yes).
           "slot swap --yes": the way back: swap the two slots and reboot
           into the other one on trial, as after an update (flash write;
           refused without --yes; also during a trial)
mp3bench   "@@TBX MP3BENCH N [FRAMES]": decode FRAMES frames of voice
           prompt N without output; microseconds per frame (first 3 =
           cold, the rest = warm: min/avg/max), decoder RAM. The device's
           main loop is busy meanwhile (about FRAMES x a few ms)
btdump     "@@TBX BTDUMP": read only dump of the Bluetooth clock, reset,
           PMU, IRQ and baseband / RF registers ("abort": the read took a
           data abort, expected for the BB and RF blocks while their clock
           is off); nothing is written
           The summary shows "gated" registers (BB and RF while the radio is
           off) and the radio state
bt         Bluetooth stage 1 (analysis/bt/06-stage1-plan.md sections 4, 5):
           "bt init" "@@TBX BT INIT" starts the controller library (already
           on: exit 0); "bt off"; "bt stats" the counters; "bt cmd" "@@TBX BT
           CMD <hex>": one HCI command by name or opcode, the events and the
           Command Complete return parameters decoded, exit 0 only for status
           00; "bt preset" the fixed DISCOVERABLE or ADV command list;
           "bt peek" read only look at the baseband registers and the shared
           radio RAM (radio must be on): "bt peek 4F0808 4 --word", or
           "--region ring|ebram|regs|rf|all"; larger ranges are split into
           commands of 512 bytes; the interrupt status block, the command
           register and (without "--force-rf", which hangs the unit unless a
           link is up) the RF registers 0x4F2060..0x4F23FF show as skip;
           "--out FILE" writes a snapshot (tab
           separated, shared with the emulator), "--repeat N --interval S"
           makes N of them and shows how fast the clock 0x4F0808 counts;
           "bt probe" Reset then the gate G1 command list, a markdown table,
           the LE_Encrypt result checked. "@@ERR bt busy" is resent a few
           times; "@@ERR bt off" asks for "bt init"
           Stage 2 (analysis/bt/07-stage2-plan.md sections 4, 5): "bt on"
           starts the radio and the Bluetooth host (takes up to about 2 s);
           "bt status" decodes state, addresses, links, keys, key region,
           counters, heap and ring figures and, when the unit sends them, the A2DP
           state, rate and bitpool, the AVRCP state and absolute volume
           (0..127), the reconnect state (stage 5 D7: off, paging, done,
           failed), the update link (plan 11: off, link, writing = the
           inactive slot changed on it) and the update host (the device
           that sends updates: never the last phone, no audio from it);
           "bt pair" opens pairing for SECONDS; "bt forget" deletes the
           keys and the update host (refused with a link up);
           "bt disconnect"; "bt newaddr" makes new addresses (radio
           off); "bt trace on|off"; "bt erasekeys" erases the whole key
           region (radio off; the recovery from a damaged region: keys,
           bonds and addresses gone, the next start makes new addresses);
           "bt connect [ADDR]" makes a classic link from the unit to ADDR
           or the last phone, authenticated with the stored key and
           encrypted, kept up with an echo every 5 s for 120 s or until
           "bt disconnect". "bt hold on|off": whether an A2DP stream
           holds the display on the clock face (default on; off lets the
           current mode keep running; the choice is saved, so it survives
           power cycles; best set before the stream starts: ending a hold
           builds the animation index, about 240 ms of flash reads, so
           off during a stream only takes effect after it). "bt avrcp
           play|pause|next|prev" (stage 5) queues one pass through to the
           phone as the unit's keys do ("@@BT avrcp <op> rc=<hex>": 00
           queued or sent, 0c AVRCP not connected). "bt reconnect"
           (stage 5 D7) pages the last phone for 30 s as every radio start
           does ("@@BT reconnect rc=<hex>": 00 started, 02 no stored phone,
           0c not now: radio off, a classic link up, paging already, pairing
           mode or bt connect).
           Any "@@ERR" reply prints a plain message and exits 1
own        our own controller (plan 20 M2, README "Own controller (plan 20
           M2)"; only a CTRL=own build answers): "own start" "@@TBX OWN
           START" brings the radio up with our own code (up to about 2 s;
           the reply has the BOARD trim, the ADPLL bit at the first poll,
           the polls, the 11 ADPLL table values and the new random static
           address); "own adv MS [2|3]" sends non connectable advertising
           ("TimeBox-Own") on channels 37, 38, 39 every MS ms (100..10000)
           plus a random 0..10 ms, with the type value 3 (default, as the
           vendor) or 2; "own scan WINDOW INTERVAL" (plan 20 M3) listens
           passively on 37, 38, 39 (windows of WINDOW ms every INTERVAL ms,
           nothing transmitted) and prints each reported packet decoded (PDU
           type, address and its type, RSSI, the AD structures with the
           local name as text) for --seconds (default 10), then sends "own
           stop" (the radio goes fully off) and prints a summary per address;
           without a filter the unit reports each address at most once per
           second, with --addr A or --name N (a local name starting with N)
           every matching packet. Scanning and advertising refuse each other;
           "own stop" switches the radio fully off; "own status" the state,
           the hardware's ring indexes, the interrupt counters per source and
           the scan counters. The radio stops by itself 15 minutes after
           start or the last adv or scan. "own steps" lists the recipe rows
           that can be left out (ID, minimum recipe step, what they write);
           "own start --skip ID,ID" brings the radio up without them (the
           ablation of README "Finding the needed steps"), the set stays in
           force for the following adv and scan until "own stop". "own adv MS
           --conn" (plan 20 M4.1) advertises connectable (ADV_IND): the first
           central that connects gets a link with our own link layer (no host:
           it answers the LL control procedures, counts and shows data PDUs,
           refuses encryption); with --seconds S the link reports (up, down,
           each LL control PDU both ways, data PDUs) are printed decoded for S
           seconds, the radio stays on. "own disconnect" ends the link
           (LL_TERMINATE_IND, reason 0x13) and waits up to 5 s for the end;
           "own status" shows the link (or the last one) as well; the radio
           stops by itself 15 minutes after the last link ended. "own
           classic SECONDS [--disc]" (plan 20 M5.1, CTRL=own builds) page
           scans (and with --disc inquiry scans, discoverable as
           "TimeBox-Own") as the classic test address made at "own start"
           (never the unit's own: the phone's bond must not meet it), for
           SECONDS; a master that pages it gets a link with our own link
           manager (no host: features, version, name, the setup, no
           pairing, no encryption) and an L2CAP responder that echoes data
           on PSM 0x1001 (tools/bench/classic_loop.py); the reports (link up
           and down, every LMP PDU and L2CAP signalling command both ways,
           loopback frames) are printed decoded until classic ends or for
           --watch seconds. "own classic-stop" ends it; "own disconnect"
           ends the classic link with LMP_detach. Non connectable "own adv"
           may run at the same time. Any "@@ERR" reply prints a plain
           message and exits 1
alarm      "@@TBX ALARM [...]" (plan 12, README "Alarms"): no words: one line per
           alarm (on, time, days decoded, sound with its name from the unit's
           sound list, volume; plan 24: the snooze, or "free" for an alarm
           not in use; 10 alarms, 2 on older builds),
           the state (idle, ringing N, paused N until HH:MM) and the next
           alarm; "set" turns the alarm on with those values (saved like any
           setting; plan 24: with SNOOZE TIMES its snooze too); "off", "ring"
           (ring it now), "clear" (plan 24: free again, its defaults), "stop" (a
           ring or its pause; exit 1 when nothing rings), "snooze" (a ringing
           alarm, as the clock key; plan 18; exit 1 when none rings or its snooze
           is off or used up). "rtc" (plan step 12.1, the wake from
           off experiment, never used by the alarms) writes the RTC alarm
           registers 3 to 5 for the next HH:MM (bit 13 set; the year as the
           time registers keep it, minus 2000, or with --stock-year minus 1980
           as the stock writes it), "rtc off" clears them, "rtc" alone reads
           them; the registers are read back and decoded. "holiday" (plan 21):
           one period of days when the alarms do not ring (both days included;
           the alarms stay on and ring again the day after; the period clears
           itself); "holiday FROM TO [N[,N...]|all|12]" sets it for the alarms
           listed (default all; 12 means alarms 1 and 2), "holiday off" clears
           it, "holiday" alone shows it ("@@HOLIDAY from=<date> to=<date>
           alarms=<n>[,<n>...]" or "@@HOLIDAY off"; builds before plan 24 say
           1, 2 or 12); the alarm list says when the holiday pauses an alarm today
sbcbench   "@@TBX SBCBENCH [FRAMES]" (Bluetooth stage 3): decode FRAMES frames
           of each canned SBC clip without output; microseconds per frame
           (cold: first 3, warm: min/avg/max), the share of the frame's play
           time, and the gate G2 reading of the 44.1 kHz bitpool 53 clip
           (analysis/bt/00-plan.md stage 3: warm average at most 20 % of
           the frame time passes; up to 1.2 ms: optimise the synthesis or
           take the 240 MHz step; slower than the frame time fails)
sbcplay    "@@TBX SBCPLAY S PPM JITTER CLIP": the canned clip through the
           A2DP sink pipeline as media packets, the sender's clock offset by
           PPM, each packet up to JITTER ms late; waits until it has played
           (S seconds plus the prefill) and prints the figures: underruns
           (exit 1 if any), sample inserts and drops, queue level min and
           max, the longest main loop pass
screenslice "@@TBX SCREENSLICE 0|1": display packets sent in slices (1, the
           default) or in one blocking write (0, as before stage 3)
loopgap    "@@TBX LOOPGAP [RESET]": the longest main loop pass since the
           last reset and how many passes took over 5, 10, 20, 40 ms

Replies are log lines that start with "@@"; other log lines are shown with
-v (and always by keylog and log). A command is sent up to 3 times if no
reply comes within the timeout (the device drops RX bytes while it is busy
writing a long log line). Exit code 0 on success, 1 on a failure or an
error reply, 2 for bad arguments.

Stdlib only, Linux termios; runs with uv or plain python3 (on the PC, port
"...-if02" of the RP2040-Zero: host writes go to the AK1052 RX0 pad).
"""
import argparse
import datetime
import os
import re
import select
import sys
import termios
import time

PORT = "/dev/serial/by-id/usb-TinyUSB_TinyUSB_Device_123456-if02"
ATTEMPTS = 6
# While the unit plays audio its UART0 receiver samples late: back to back
# bytes slip and lines arrive garbled (analysis/uart/rx-loss.md). Command
# lines therefore go out one byte at a time with this gap, and a garbled
# line (an @@ERR reply that differs from the previous one) is sent again.
PACE_S = 0.001


class Fail(Exception):
    pass


class Link:
    def __init__(self, path: str, baud: int, verbose: bool):
        self.fd = os.open(path, os.O_RDWR | os.O_NOCTTY)
        attrs = termios.tcgetattr(self.fd)
        speed = getattr(termios, f"B{baud}", None)
        if speed is None:
            raise Fail(f"unsupported baud rate {baud}")
        attrs[0] = 0                      # iflag
        attrs[1] = 0                      # oflag
        attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
        attrs[3] = 0                      # lflag: raw
        attrs[4] = attrs[5] = speed
        attrs[6][termios.VMIN] = 0
        attrs[6][termios.VTIME] = 0
        termios.tcsetattr(self.fd, termios.TCSANOW, attrs)
        termios.tcflush(self.fd, termios.TCIOFLUSH)
        self.baud = baud
        self.buf = b""
        self.verbose = verbose

    def close(self):
        os.close(self.fd)

    def write(self, data: bytes):
        view = memoryview(data)
        while view:
            n = os.write(self.fd, view)
            view = view[n:]

    def line(self, deadline: float, show: bool = False):
        """Next line without CR/LF, or None at the deadline. Non reply
        lines are printed when show or verbose."""
        while b"\n" not in self.buf:
            left = deadline - time.monotonic()
            if left <= 0:
                return None
            r, _, _ = select.select([self.fd], [], [], left)
            if not r:
                continue
            try:
                data = os.read(self.fd, 4096)
            except OSError:
                data = b""
            if not data:
                time.sleep(0.02)
                continue
            self.buf += data
        raw, _, self.buf = self.buf.partition(b"\n")
        text = raw.replace(b"\0", b"").decode("ascii", "replace").rstrip("\r")
        if not text.startswith("@@") and (show or self.verbose):
            print(f"  | {text}", flush=True)
        return text

    def wire_s(self, nbytes: int) -> float:
        return nbytes * max(10 / self.baud, PACE_S)

    def write_paced(self, data: bytes):
        for b in data:
            self.write(bytes([b]))
            time.sleep(PACE_S)

    def command(self, make_line, prefixes, timeout: float, collect=(), into=None) -> str:
        """Send the line make_line() returns (called again for a retry)
        and return the first reply that starts with one of prefixes or
        with "@@ERR". Lines starting with one of collect that come before
        it are appended to into. An "@@ERR" reply is sent again unless it
        repeats the previous attempt's (a real error, not a garbled line)."""
        last_err = None
        for attempt in range(1, ATTEMPTS + 1):
            if into is not None:
                into.clear()
            text = make_line()
            self.write_paced(text.encode("ascii") + b"\n")
            if self.verbose:
                print(f"  > {text}" + (f" (attempt {attempt})" if attempt > 1 else ""),
                      flush=True)
            deadline = time.monotonic() + timeout
            while True:
                line = self.line(deadline)
                if line is None:
                    break
                if line.startswith("@@ERR"):
                    if line == last_err or attempt == ATTEMPTS:
                        raise Fail(f"device: {line}")
                    last_err = line
                    if self.verbose:
                        print(f"  < {line} (garbled? sending again)", flush=True)
                    break
                if any(line.startswith(p) for p in prefixes):
                    return line
                if into is not None and any(line.startswith(p) for p in collect):
                    into.append(line)
        raise Fail("no reply: is a timebox build with host commands running, GP8 wired "
                   "to RX0 and the port right?")


def fields(reply: str) -> dict:
    out = {}
    for word in reply.split():
        k, eq, v = word.partition("=")
        if eq:
            out[k] = v
    return out


def cmd_time_sync(link: Link, timeout: float) -> int:
    sent = {}

    def make():
        now = time.time()
        target = int(now) + (2 if now % 1 > 0.8 else 1)
        text = "@@TBX TIME " + time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(target))
        # the device takes the time when the line's newline arrives
        time.sleep(max(0.0, target - link.wire_s(len(text) + 1) - time.time()))
        sent["target"] = target
        return text

    reply = link.command(make, ("@@TIME",), timeout)
    host = time.time()
    if not reply.startswith("@@TIME ok "):
        print(reply)
        return 1
    dev = reply[len("@@TIME ok "):].strip()
    try:
        dev_s = time.mktime(time.strptime(dev, "%Y-%m-%d %H:%M:%S"))
    except ValueError:
        print(f"time-sync: reply not understood: {reply}")
        return 1
    print(f"time-sync: set {time.strftime('%Y-%m-%d %H:%M:%S', time.localtime(sent['target']))}"
          f", device read back {dev}, host now {time.strftime('%H:%M:%S', time.localtime(host))}"
          f" (device - host {dev_s - host:+.1f} s; the device shows whole seconds)")
    return 0 if abs(dev_s - host) < 2.5 else 1


def cmd_gettime(link: Link, timeout: float) -> int:
    reply = link.command(lambda: "@@TBX GETTIME", ("@@GETTIME",), timeout)
    host = time.time()
    print(reply)
    parts = reply.split()
    f = fields(reply)
    if len(parts) >= 3 and f.get("rtc") == "ok":
        try:
            dev_s = time.mktime(time.strptime(parts[1] + " " + parts[2], "%Y-%m-%d %H:%M:%S"))
            print(f"gettime: RTC - host local time {dev_s - host:+.1f} s")
        except ValueError:
            pass
    return 0


def cmd_status(link: Link, timeout: float) -> int:
    pre = []
    reply = link.command(lambda: "@@TBX STATUS", ("@@STATUS",), timeout,
                         ("@@IRQ ", "@@DIAG "), pre)
    for p in pre:
        print(p)
    print(reply)
    f = fields(reply)
    if f:
        print("status: battery {bat} ({pct} %), charger {charger}, charging {charging}, "
              "key ladder {adc} (key {key}), ONOFF {onoff}, time {time}, page {page}, "
              "brightness {bright} %".format(**{k: f.get(k, "?") for k in (
                  "bat", "pct", "charger", "charging", "adc", "key", "onoff", "time",
                  "page", "bright")}))
    d = next((fields(p) for p in pre if p.startswith("@@DIAG ")), None)
    if d:
        print("status: stacks svc {svcstk} irq {irqstk} bytes (canaries {canaries}); IRQs off "
              "at most {irqoffmax} (critical section {critmax} ending at {critat}, flash "
              "call {flashmax}); longest handler {isrmax} on line {isrline}, longest IRQ "
              "entry {entrymax}".format(**{k: d.get(k, "?") for k in (
                  "svcstk", "irqstk", "canaries", "irqoffmax", "critmax", "critat",
                  "flashmax", "isrmax", "isrline", "entrymax")}))
    irqs = [(p.split()[1], fields(p)) for p in pre if p.startswith("@@IRQ ") and len(p.split()) > 1]
    if irqs:
        print("status: IRQ line count/longest: " + ", ".join(
            f"{n} {f.get('count', '?')}/{f.get('max', '?')}" for n, f in irqs))
    return 0


def follow(link: Link, seconds):
    end = time.monotonic() + seconds if seconds is not None else None
    while end is None or time.monotonic() < end:
        line = link.line(end if end is not None else time.monotonic() + 3600, show=True)
        if line is not None and line.startswith("@@"):
            print(f"  | {line}", flush=True)


def cmd_keylog(link: Link, timeout: float, seconds: int) -> int:
    reply = link.command(lambda: f"@@TBX KEYLOG {seconds}", ("@@KEYLOG",), timeout)
    print(reply, flush=True)
    if seconds:
        print(f"keylog: device log for {seconds} s; press each button, hold it about "
              "1 s, release", flush=True)
        follow(link, seconds + 1)
    return 0


def cmd_files(link: Link, timeout: float) -> int:
    rows = []
    reply = link.command(lambda: "@@TBX FILES", ("@@FILES ",), timeout,
                         collect=("@@FILE ",), into=rows)
    for r in rows:
        print(r)
    print(reply)
    f = fields(reply)
    n = int(f.get("n", "0"))
    crc = f.get("crc", "?")
    known = {"3779be99": "the swapped table (custom PROG in PROG1)",
             "c245c0e8": "the golden table (stock PROG)"}
    print(f"files: {n} entries, table sector CRC32 {crc}: {known.get(crc, 'NOT a known table')}; "
          f"{f.get('anims', '?')} animations, {f.get('frames', '?')} frames in "
          f"{f.get('streams', '?')} streams, longest frame {f.get('longest', '?')} bytes")
    if len(rows) != n:
        print(f"files: {len(rows)} entry lines received, expected {n}")
        return 1
    return 0 if n and "err=" not in reply else 1


def cmd_play(link: Link, timeout: float, file: str, n: int, wait: bool = False) -> int:
    reply = link.command(lambda: f"@@TBX PLAY {file} {n}", ("@@PLAY",), timeout)
    print(reply)
    if reply.startswith("@@PLAY err streaming"):
        print("play: refused while Bluetooth audio streams (the display shows the clock; "
              "'bt hold off', a saved setting, lets animations run)")
    elif reply.startswith("@@PLAY err noroom"):
        print("play: no heap for the animation index; the clock face shows")
    if not reply.startswith("@@PLAY ok"):
        return 1
    if not wait:
        return 0
    mp3 = []
    while True:
        time.sleep(0.5)
        audio = link.command(lambda: "@@TBX AUDIO", ("@@AUDIO",), timeout, ("@@MP3",), mp3)
        f = fields(audio)
        if f.get("state") not in ("play", "drain"):
            break
    m = fields(mp3[-1]) if mp3 else {}
    print(mp3[-1] if mp3 else "(no @@MP3 line)")
    print(audio)
    print("played: {blocks} blocks, {underruns} underruns; decoder: {frames} frames, {errors} "
          "errors, {resyncs} resyncs, lead {lead} bytes, {samples} samples, decode us cold max "
          "{cold}, warm avg {avg} max {max}, end {end}".format(
              **{k: f.get(k, "?") for k in ("blocks", "underruns")},
              **{k: m.get(k, "?") for k in ("frames", "errors", "resyncs", "lead", "samples",
                                            "cold", "avg", "max", "end")}))
    return 0 if f.get("underruns") == "0" and m.get("end") == "end-of-data" else 1


def cmd_mode(link: Link, timeout: float, name: str) -> int:
    reply = link.command(lambda: f"@@TBX MODE {name}", ("@@MODE",), timeout)
    print(reply)
    return 0 if reply.startswith("@@MODE ok") else 1


def cmd_settings(link: Link, timeout: float, reset: bool) -> int:
    line = "@@TBX SETTINGS RESET" if reset else "@@TBX SETTINGS"
    reply = link.command(lambda: line, ("@@SETTINGS",), timeout)
    print(reply)
    f = fields(reply)
    if f:
        print("settings: brightness level {bright}, mode {mode}, 12 h {hour12}, clock colour "
              "{colour}, animation {anim}, volume {volume}, key click {keyclick}, music display {musicdisp} (clock: the clock face while Bluetooth music plays; anim: the mode keeps running); store: newest "
              "record {seq} at {at}, saved {saved}, writes {writes} erases {erases} failures "
              "{failures}".format(
                  **{k: f.get(k, "?") for k in (
                      "bright", "mode", "hour12", "colour", "anim", "volume", "keyclick", "musicdisp", "seq",
                      "at", "saved", "writes", "erases", "failures")}))
    return 0


def cmd_tone(link: Link, timeout: float, hz: int, ms: int, rate) -> int:
    line = f"@@TBX TONE {hz} {ms}" + (f" {rate}" if rate else "")
    reply = link.command(lambda: line, ("@@TONE",), timeout)
    print(reply)
    if reply.startswith("@@TONE err streaming"):
        print("tone: refused while Bluetooth audio streams (it would cut the stream)")
    return 0 if reply.startswith("@@TONE ok") else 1


def cmd_beep(link: Link, timeout: float, n: int) -> int:
    reply = link.command(lambda: f"@@TBX BEEP {n}", ("@@BEEP",), timeout)
    print(reply)
    if reply.startswith("@@BEEP err streaming"):
        print("beep: refused while Bluetooth audio streams (it would cut the stream)")
    return 0 if reply.startswith("@@BEEP ok") else 1


def cmd_effect(link: Link, timeout: float, name: str) -> int:
    reply = link.command(lambda: f"@@TBX EFFECT {name.upper()}", ("@@EFFECT",), timeout)
    print(reply)
    return 0 if reply.startswith("@@EFFECT ok") else 1


def cmd_volume(link: Link, timeout: float, v: int) -> int:
    reply = link.command(lambda: f"@@TBX VOLUME {v}", ("@@VOLUME",), timeout)
    print(reply)
    return 0 if reply.startswith("@@VOLUME ok") else 1


def cmd_audio(link: Link, timeout: float, what) -> int:
    line = "@@TBX AUDIO" + (" " + " ".join(what).upper() if what else "")
    mp3 = []
    reply = link.command(lambda: line, ("@@AUDIO",), timeout, ("@@MP3", "@@A2DP", "@@AVRCP"), mp3)
    for m in mp3:
        print(m)
    print(reply)
    for m in mp3:
        if m.startswith("@@A2DP"):
            a = fields(m)
            print("a2dp: {a2dp}, {rate} Hz bitpool {bitpool}, sink {sink}, streams {streams}; "
                  "packets {packets} lost {lost} bad {bad} fragmented {frag} bad frames {badin}; "
                  "queue {level} us (min {qmin}, max {qmax}), underruns {underruns}, overruns "
                  "{overruns} (dropped {dropped}); rate controller {ppm} ppm ({ppmmin}..{ppmmax}), "
                  "inserts {inserts} drops {drops}; decode avg {dec} us; longest DMA gap "
                  "{dmagap} us; delay report {delay} (0.1 ms); packets without a sink {nosink}; "
                  "configurations refused {refused}".format(
                      **{k: a.get(k, "?") for k in (
                          "a2dp", "rate", "bitpool", "sink", "streams", "packets", "lost", "bad",
                          "frag", "badin", "level", "qmin", "qmax", "underruns", "overruns",
                          "dropped", "ppm", "ppmmin", "ppmmax", "inserts", "drops", "dec",
                          "dmagap", "delay", "nosink", "refused")}))
        if m.startswith("@@AVRCP"):
            a = fields(m)
            print("avrcp: {avrcp}, volume {vol} of 127, connections {conns}; volume from the phone "
                  "{sets} (not applied: {guard} at connect, {echo} echoes); ours told {keys} "
                  "(changed sent {notes}, resent {kicks}); play status queries {queries}; keys to "
                  "the phone {ptsent} (ok {ptok}, failed {ptfail}, no answer {pttime}); the phone "
                  "is {play}".format(**{k: a.get(k, "?") for k in (
                      "avrcp", "vol", "conns", "sets", "guard", "echo", "keys", "notes", "kicks",
                      "queries", "ptsent", "ptok", "ptfail", "pttime", "play")}))
    f = fields(reply)
    if f:
        print("audio: {state}, source {src}, {rate} Hz (divider gives {setsr}), volume {vol} "
              "(gain {gain}/32768), amplifier {amp} on GPIO{pa}, DAC {dac}; {blocks} blocks, "
              "{underruns} underruns, {queued} queued; line 0 IRQs {irqs} (other {other}), "
              "polled {polled}; starts {starts} stalls {stalls} errors {errors}".format(
                  **{k: f.get(k, "?") for k in (
                      "state", "src", "rate", "setsr", "vol", "gain", "amp", "pa", "dac",
                      "blocks", "underruns", "queued", "irqs", "other", "polled", "starts",
                      "stalls", "errors")}))
    return 0


def cmd_mp3bench(link: Link, timeout: float, n: int, frames) -> int:
    line = f"@@TBX MP3BENCH {n}" + (f" {frames}" if frames else "")
    # the device answers after decoding: allow some ms per frame
    reply = link.command(lambda: line, ("@@MP3BENCH",), max(timeout, 10 + (frames or 100) * 0.02))
    print(reply)
    f = fields(reply)
    if reply.startswith("@@MP3BENCH ok"):
        print("mp3bench: prompt {n}, {frames} frames ({rate} Hz, {ch} ch, {kbps} kbps), "
              "{errors} errors, {resyncs} resyncs, lead {lead} bytes; MP3Decode us "
              "min/avg/max: cold {cold}, warm {warm}; longest flash top up {readmax} us; "
              "{reads} reads, {bytes} bytes; decoder RAM {ram} bytes (heap {heap}); VOICE "
              "checksum {sum}; stopped by {end}".format(
                  **{k: f.get(k, "?") for k in (
                      "n", "frames", "rate", "ch", "kbps", "errors", "resyncs", "lead", "cold",
                      "warm", "readmax", "reads", "bytes", "ram", "heap", "sum", "end")}))
        return 0
    return 1


def cmd_btdump(link: Link, timeout: float) -> int:
    regs = []
    reply = link.command(lambda: "@@TBX BTDUMP", ("@@BTDUMP",), timeout, ("@@BTREG ",), regs)
    for r in regs:
        w = r.split()
        print(f"btdump: {w[1]:<11} 0x{w[2]}  {w[3]}" if len(w) == 4 else r)
    print(reply)
    f = fields(reply)
    if f.get("regs") != str(len(regs)):
        print(f"btdump: {len(regs)} register lines, the device reports {f.get('regs', '?')}")
        return 1
    if "radio" in f:
        print(f"btdump: radio {f['radio']}, {f.get('gated', '?')} register(s) gated, "
              f"{f.get('aborts', '?')} abort(s)")
    return 0


G2_LOAD = 20          # % of the frame time: plan stage 3, gate G2
G2_TUNED_US = 1200    # warm frame time of a tuned decoder at 120 MHz (plan stage 3)


def cmd_sbcbench(link: Link, timeout: float, frames) -> int:
    n = frames or 200
    line = "@@TBX SBCBENCH" + (f" {frames}" if frames else "")
    rows = []
    # the device answers after decoding 4 x FRAMES frames: allow some ms each
    reply = link.command(lambda: line, ("@@SBCBENCH ok", "@@SBCBENCH err"),
                         max(timeout, 10 + 4 * n * 0.01), ("@@SBCBENCH clip=",), rows)
    for r in rows:
        print(r)
    print(reply)
    if not reply.startswith("@@SBCBENCH ok"):
        return 1
    rc = 0
    for r in rows:
        f = fields(r)
        try:
            avg = int(f["warm"].split("/")[1])
            period = int(f["period"])
        except (KeyError, ValueError, IndexError):
            print(f"sbcbench: line not understood: {r}")
            return 1
        load = 100.0 * avg / period
        print("sbcbench: {clip}: {rate} Hz {mode} bitpool {bitpool}, {frames} frames, {errors} "
              "errors; decode us min/avg/max cold {cold}, warm {warm}; {load:.1f} % of the "
              "{period} us frame".format(load=load, **{k: f.get(k, "?") for k in (
                  "clip", "rate", "mode", "bitpool", "frames", "errors", "cold", "warm",
                  "period")}))
        if f.get("errors") != "0" or avg >= period:
            rc = 1
        if f.get("clip") == "a441j53":
            asic = fields(reply).get("asic", "?")
            if load <= G2_LOAD:
                verdict = f"pass ({load:.1f} % <= {G2_LOAD} %)"
            elif avg <= G2_TUNED_US:
                verdict = (f"above {G2_LOAD} % ({load:.1f} %): optimise the synthesis or take "
                           "the 240 MHz step (stage 4a)")
            elif avg < period:
                verdict = (f"{avg} us, above the {G2_TUNED_US} us of a tuned decoder: "
                           "optimise first")
            else:
                verdict = "FAIL: slower than the frame time"
            print(f"sbcbench: gate G2 at asic {asic} Hz, 44.1 kHz joint stereo bitpool 53: "
                  f"warm average {avg} us: {verdict}")
    return rc


def cmd_sbcplay(link: Link, timeout: float, seconds: int, ppm: int, jitter: int,
                clip: int) -> int:
    line = f"@@TBX SBCPLAY {seconds} {ppm} {jitter} {clip}"
    reply = link.command(lambda: line, ("@@SBCPLAY ok", "@@SBCPLAY err"), timeout)
    print(reply, flush=True)
    if not reply.startswith("@@SBCPLAY ok"):
        return 1
    stats = []
    deadline = time.monotonic() + seconds + 30 + seconds * 0.05
    done = None
    while done is None:
        text = link.line(deadline)
        if text is None:
            print("sbcplay: no @@SBCPLAY done line in time")
            return 1
        if text.startswith("@@SBCSTAT"):
            stats.append(text)
        elif text.startswith("@@SBCPLAY done"):
            done = text
    for st in stats:
        print(st)
    print(done)
    f = fields(done)
    for st in stats:
        f.update({k: v for k, v in fields(st).items() if k not in f})
    try:
        qmin, qmax = int(f["qmin"]) / 1000, int(f["qmax"]) / 1000
    except (KeyError, ValueError):
        qmin = qmax = float("nan")
    print("sbcplay: {clip} {s} s at {ppm} ppm, jitter {jitter} ms: end {end}; underruns {u} "
          "(sink) + {pu} (player ring); {inserts} inserts, {drops} drops (controller now "
          "{ctl} ppm, {ctlmin}..{ctlmax}); queue {qmin:.1f}..{qmax:.1f} ms; {lost} packets "
          "lost, {overruns} overruns, {badframes} bad frames; decode us cold max / warm "
          "min/avg/max {dec}; longest main loop pass {gap} us ({gap5} over 5 ms, {gap10} over "
          "10, {gap20} over 20, {gap40} over 40 of {passes})".format(
              qmin=qmin, qmax=qmax, u=f.get("underruns", "?"), pu=f.get("plunderruns", "?"),
              **{k: f.get(k, "?") for k in (
                  "clip", "s", "ppm", "jitter", "end", "inserts", "drops", "ctl", "ctlmin",
                  "ctlmax", "lost", "overruns", "badframes", "dec", "gap", "gap5", "gap10",
                  "gap20", "gap40", "passes")}))
    return 0 if f.get("underruns") == "0" and f.get("plunderruns") == "0" and \
        f.get("end") == "end-of-stream" else 1


def cmd_screenslice(link: Link, timeout: float, on: int) -> int:
    reply = link.command(lambda: f"@@TBX SCREENSLICE {on}", ("@@SCREENSLICE",), timeout)
    print(reply)
    return 0 if reply.startswith("@@SCREENSLICE ok") else 1


def cmd_loopgap(link: Link, timeout: float, reset: bool) -> int:
    reply = link.command(lambda: "@@TBX LOOPGAP" + (" RESET" if reset else ""), ("@@LOOPGAP",),
                         timeout)
    print(reply)
    f = fields(reply)
    if f:
        print("loopgap: longest main loop pass {max} us; {over5} passes over 5 ms, {over10} "
              "over 10, {over20} over 20, {over40} over 40 of {passes}; display sends sliced "
              "{sliced}".format(**{k: f.get(k, "?") for k in (
                  "max", "over5", "over10", "over20", "over40", "passes", "sliced")}))
    return 0


def cmd_keyclick(link: Link, timeout: float, on: int) -> int:
    reply = link.command(lambda: f"@@TBX KEYCLICK {on}", ("@@KEYCLICK",), timeout)
    print(reply)
    return 0 if reply.startswith("@@KEYCLICK ok") else 1


def cmd_info(link: Link, timeout: float) -> int:
    reply = link.command(lambda: "@@TBX INFO", ("@@INFO",), timeout)
    print(reply)
    f = fields(reply)
    try:
        alarms = f["alarms"]
        print(f"info: build {f['build']}, slot {f['slot']} (trial {f['trial']}); battery "
              f"{f['bat']} mV {f['pct']} %, charger {'plugged' if f['chg'] == '1' else 'out'}"
              f"{', charging' if f['charging'] == '1' else ''}; volume {f['vol']}, brightness "
              f"{f['bright']}, {'12' if f['hour12'] == '1' else '24'} h, clock colour "
              f"{f['colour']}, mode {f['mode']}; time {f['time'].replace('T', ' ')}; {len(alarms)} "
              f"alarms, on: {', '.join(str(i + 1) for i, c in enumerate(alarms) if c == '1') or 'none'}; "
              f"hour colour {f['hourc']}, minute colour {f['minc']}, font {f['font']}")
        if "bauto" in f:
            print(f"info: automatic brightness {'on' if f['bauto'] == '1' else 'off'}, night "
                  f"level {f['bnight']} from {f['bfrom'][:2]}:{f['bfrom'][2:]} to "
                  f"{f['bto'][:2]}:{f['bto'][2:]}")
        if "autoconn" in f:
            print(f"info: auto connect {'on' if f['autoconn'] == '1' else 'off'}")
        if "bd" in f:
            print(f"info: Bluetooth address {f['bd']}")
    except KeyError as e:
        print(f"info: field {e} missing", file=sys.stderr)
        return 1
    return 0


def cmd_display(link: Link, timeout: float, word: str, value) -> int:
    """BRIGHT, HOUR12, COLOUR, ANIM: one line, one reply"""
    line = f"@@TBX {word} {value}".upper().rstrip()
    reply = link.command(lambda: line, (f"@@{word}",), timeout)
    print(reply)
    if reply == "@@ANIM err noanim":
        print("anim: the unit found no animations", file=sys.stderr)
    if word == "FONT":
        return 0 if reply.startswith("@@FONT font=") else 1
    if word == "BRIGHT" and reply.startswith("@@BRIGHT auto="):
        return 0
    return 0 if reply.startswith(f"@@{word} ok") else 1


def cmd_line_reply(link: Link, timeout: float, line: str, prefix: str) -> int:
    """one line, its reply printed; exit 0 when the reply starts with prefix"""
    reply = link.command(lambda: line, (prefix,), timeout)
    print(reply)
    return 0 if reply.startswith(prefix) else 1


def vis_args(words: list[str]) -> str | None:
    """the arguments of "@@TBX VIS" for [N] [rainbow|clock], None if bad"""
    w = [x.lower() for x in words]
    out = []
    if w and w[0].isdigit():
        if not 0 <= int(w[0]) <= 11:
            return None
        out.append(str(int(w[0])))
        w = w[1:]
    if w and w[0] in ("rainbow", "clock"):
        out.append(w[0].upper())
        w = w[1:]
    return " ".join(out) if not w else None


def face_args(words: list[str]) -> str | None:
    """the arguments of "@@TBX FACE" for [N] | night on|off, None if bad"""
    w = [x.lower() for x in words]
    if not w:
        return ""
    if len(w) == 1 and w[0].isdigit() and int(w[0]) <= 5:
        return str(int(w[0]))
    if len(w) == 2 and w[0] == "night" and w[1] in ("on", "off"):
        return f"NIGHT {w[1].upper()}"
    return None


def settings_hex_ok(x: str) -> bool:
    """a settings record as hex for "settings load": whole bytes, at most 120 (the longest
    record, version 12 of plan 24)"""
    return bool(re.fullmatch(r"(?:[0-9a-fA-F]{2}){1,120}", x))


def cmd_settings_dump(link: Link, timeout: float) -> int:
    reply = link.command(lambda: "@@TBX SETTINGS DUMP", ("@@SETTINGS dump=",), timeout)
    print(reply)
    h = fields(reply).get("dump", "")
    if not settings_hex_ok(h):
        print("settings dump: the unit's answer is not a settings record", file=sys.stderr)
        return 1
    print(f"settings dump: version {int(h[:2], 16)}, {len(h) // 2} bytes; load it back with "
          f"'settings load {h}'")
    return 0


def cmd_settings_load(link: Link, timeout: float, h: str) -> int:
    line = f"@@TBX SETTINGS LOAD {h.upper()}"
    reply = link.command(lambda: line, ("@@SETTINGS ok", "@@SETTINGS err"), timeout)
    print(reply)
    if reply.startswith("@@SETTINGS err"):
        why = reply.split()[-1]
        print({"hex": "settings load: not hex", "length": "settings load: not a record of any "
               "length", "record": "settings load: the unit does not take that record (another "
               "version or length)"}.get(why, reply), file=sys.stderr)
        return 1
    return 0


def bright_args(words: list[str]) -> str | None:
    """the arguments of "@@TBX BRIGHT" for N | auto [on|off] | night N | times HHMM HHMM, None if bad"""
    w = [x.lower() for x in words]

    def level(x: str) -> bool:
        return x.isdigit() and 1 <= int(x) <= 15

    def hhmm(x: str) -> bool:
        return len(x) == 4 and x.isdigit() and int(x[:2]) <= 23 and int(x[2:]) <= 59

    if len(w) == 1 and level(w[0]):
        return w[0]
    if w and w[0] == "auto" and (len(w) == 1 or (len(w) == 2 and w[1] in ("on", "off"))):
        return " ".join(w)
    if len(w) == 2 and w[0] == "night" and level(w[1]):
        return " ".join(w)
    if len(w) == 3 and w[0] == "times" and hhmm(w[1]) and hhmm(w[2]):
        return " ".join(w)
    return None


COLOUR_PRESETS = ("FFFFFF", "FF0000", "00FF00", "0060FF", "FFC800", "00FFFF")  # presets 1..6


def colour_args(words: list[str]) -> str | None:
    """the arguments of "@@TBX COLOUR" for [hour|minute] [auto|RRGGBB|0..6], None if bad"""
    which = ""
    if words and words[0].lower() in ("hour", "minute"):
        which = words[0].upper() + " "
        words = words[1:]
    if not words:
        return "" if not which else None
    if len(words) > 1:
        return None
    w = words[0]
    if w.lower() == "auto":
        return which + "AUTO" if which else None
    if re.fullmatch(r"[0-6]", w):
        n = int(w)
        if not which:
            return str(n)
        return which + ("AUTO" if n == 0 else COLOUR_PRESETS[n - 1])
    if re.fullmatch(r"[0-9a-fA-F]{6}", w) and which:
        return which + w.upper()
    return None


BT_BUSY_TRIES = 12      # resends after "@@ERR bt busy"
BT_BUSY_WAIT_S = 0.4
BT_CMD_MAX = 41         # opcode 2 + length 1 + up to 38 parameter bytes
LE_ENCRYPT_ZERO = "2e2b34ca59fa4c883b2c8aefd44be966"   # AES 128 of zero, key zero, on the wire

# name: (opcode, default parameters as hex); analysis/bt/06-stage1-plan.md section 5
BT_CMDS = {
    "reset": (0x0C03, ""),
    "read_local_version": (0x1001, ""),
    "read_local_commands": (0x1002, ""),
    "read_local_features": (0x1003, ""),
    "read_local_ext_features": (0x1004, "00"),
    "read_buffer_size": (0x1005, ""),
    "read_bd_addr": (0x1009, ""),
    "set_event_mask": (0x0C01, "ffffffffffffff3f"),
    "write_le_host_supported": (0x0C6D, "0100"),
    "set_controller_to_host_flow_control": (0x0C31, "00"),
    "host_buffer_size": (0x0C33, "800178" "0800" "0600"),
    "le_read_buffer_size": (0x2002, ""),
    "write_simple_pairing_mode": (0x0C56, "01"),
    "write_class_of_device": (0x0C24, "140424"),
    "write_scan_enable": (0x0C1A, "00"),
    "write_inquiry_mode": (0x0C45, "02"),
    "write_inquiry_scan_type": (0x0C43, "01"),
    "write_page_scan_type": (0x0C47, "00"),
    "write_page_scan_activity": (0x0C1C, "00021200"),
    "write_inquiry_scan_activity": (0x0C1E, "00041200"),
    "write_page_timeout": (0x0C18, "803e"),
    "write_default_link_policy_settings": (0x080F, "0100"),
    "le_set_event_mask": (0x2001, "1f00000000000000"),
    "le_read_local_supported_features": (0x2003, ""),
    "le_encrypt": (0x2017, "00" * 32),
    "le_rand": (0x2018, ""),
    "le_read_supported_states": (0x201C, ""),
    "le_set_random_address": (0x2005, "9cc90c0000c2"),   # c2:00:00:0c:c9:9c (plan D1)
    "le_set_advertising_parameters": (0x2006, "90019001" "00" "01" "00" "000000000000" "07" "00"),
    "le_set_advertise_enable": (0x200A, "00"),
    # the stage 2 probe list (analysis/bt/07-stage2-plan.md section 5; its "bt probe --stage2"
    # left with BBLib2 at plan 20 M8.4); 0x0EFF is a made up handle
    "read_local_name": (0x0C14, ""),
    "read_remote_ext_features": (0x041C, "ff0e01"),
    "read_encryption_key_size": (0x1408, "ff0e"),
    "le_read_remote_features": (0x2016, "ff0e"),
    "write_sync_flow_control_enable": (0x0C2F, "00"),
    "write_default_erroneous_data_reporting": (0x0C5B, "00"),
    "set_event_mask_page_2": (0x0C63, "00" * 8),
    "write_secure_connections_host_support": (0x0C7A, "00"),
    "le_write_suggested_default_data_length": (0x2024, "1b004801"),
    "le_read_maximum_data_length": (0x202F, ""),
    "le_set_address_resolution_enable": (0x202D, "00"),
    "le_set_default_phy": (0x2031, "000101"),
    "le_read_buffer_size_v2": (0x2060, ""),
    "le_set_host_feature": (0x2074, "2600"),
    "set_min_encryption_key_size": (0x0C84, "07"),
}
BT_PROBE = ["reset", "read_local_commands", "set_event_mask", "write_le_host_supported",
            "set_controller_to_host_flow_control", "host_buffer_size", "le_read_buffer_size",
            "write_simple_pairing_mode", "write_class_of_device", "write_scan_enable",
            "write_inquiry_mode", "write_inquiry_scan_type", "write_page_scan_type",
            "write_page_scan_activity", "write_inquiry_scan_activity", "write_page_timeout",
            "write_default_link_policy_settings", "le_set_event_mask",
            "le_read_local_supported_features", "le_encrypt", "le_rand",
            "le_read_supported_states", "le_set_random_address",
            "le_set_advertising_parameters", "le_set_advertise_enable"]
BT_OPNAME = {op: name for name, (op, _) in BT_CMDS.items()}
BT_EVENTS = {0x01: "Inquiry Complete", 0x02: "Inquiry Result", 0x03: "Connection Complete",
             0x04: "Connection Request", 0x05: "Disconnection Complete",
             0x06: "Authentication Complete", 0x07: "Remote Name Request Complete",
             0x08: "Encryption Change", 0x0E: "Command Complete", 0x0F: "Command Status",
             0x10: "Hardware Error", 0x13: "Number Of Completed Packets",
             0x1A: "Page Scan Repetition Mode Change", 0x22: "Inquiry Result With RSSI",
             0x2F: "Extended Inquiry Result", 0x3E: "LE Meta Event"}
BT_STATUS = {0x00: "success", 0x01: "unknown command", 0x02: "unknown connection identifier",
             0x0C: "command disallowed",
             0x11: "unsupported feature or parameter", 0x12: "invalid parameters"}


class BtOff(Fail):
    pass


def bt_exchange(link: Link, line: str, is_final, timeout: float, into: list) -> str:
    """Send one BT line and return its final reply line. Lines that come
    before it (@@BTEV, @@BTPRESET) go into `into`. A command that takes
    time (BT CMD up to about 1.5 s) is never resent: the wait restarts with
    every line, and only an attempt that got nothing at all is repeated.
    "@@ERR bt busy" is resent after a short wait (bounded); "@@ERR bt off"
    raises BtOff; "@@ERR bt on" is returned; a garbled line (any other
    @@ERR that differs from the previous one) is sent again as in command()."""
    idle = max(timeout, 1.5) + 1.5
    last_err = None
    busy = 0
    attempt = 0
    while True:
        attempt += 1
        into.clear()
        link.write_paced(line.encode("ascii") + b"\n")
        if link.verbose:
            print(f"  > {line}" + (f" (attempt {attempt})" if attempt > 1 else ""), flush=True)
        deadline = time.monotonic() + idle
        resend = False
        while True:
            text = link.line(deadline)
            if text is None:
                if into:
                    raise Fail("reply incomplete: the unit stopped answering part way")
                break
            if text.startswith("@@ERR"):
                if text == "@@ERR bt busy":
                    busy += 1
                    if busy > BT_BUSY_TRIES:
                        raise Fail("device: @@ERR bt busy (another BT CMD or PRESET is still "
                                   "running)")
                    time.sleep(BT_BUSY_WAIT_S)
                    attempt -= 1
                    resend = True
                    break
                if text == "@@ERR bt off":
                    raise BtOff("device: @@ERR bt off: the radio is off, run "
                                "'tbx.py bt init' first")
                if text == "@@ERR bt on":
                    return text
                if text == last_err or attempt >= ATTEMPTS:
                    raise Fail(f"device: {text}")
                last_err = text
                if link.verbose:
                    print(f"  < {text} (garbled? sending again)", flush=True)
                resend = True
                break
            if is_final(text):
                return text
            if text.startswith("@@BT"):
                into.append(text)
                deadline = time.monotonic() + idle
        if not resend and attempt >= ATTEMPTS:
            raise Fail("no reply: is a timebox build with host commands running, GP8 wired "
                       "to RX0 and the port right?")


def hexbytes(text: str) -> bytes:
    t = text.strip().lower().replace(" ", "").replace("_", "")
    t = t[2:] if t.startswith("0x") else t
    if len(t) % 2 or any(c not in "0123456789abcdef" for c in t):
        raise ValueError(f"not an even length hex string: {text!r}")
    return bytes.fromhex(t)


def bt_parse_cmd(words):
    """(name or None, opcode, parameter bytes, the BT CMD hex) from the
    command words; ValueError on bad input."""
    if not words:
        raise ValueError("a command name or an opcode is needed")
    key = words[0].lower().replace("-", "_")
    rest = words[1:]
    if key in BT_CMDS:
        name = key
        op, default = BT_CMDS[key]
        if name == "read_local_ext_features":
            if len(rest) > 1:
                raise ValueError("read_local_ext_features takes one page number")
            page = int(rest[0], 0) if rest else 0
            if not 0 <= page <= 255:
                raise ValueError("page number 0..255")
            params = bytes([page])
        elif rest:
            params = hexbytes("".join(rest))
        else:
            params = bytes.fromhex(default)
    else:
        name = None
        try:
            op = int(key, 16)
        except ValueError:
            raise ValueError(f"unknown command {words[0]!r}: not in the name table (see "
                             "'bt cmd --help') and not a hex opcode") from None
        if not 0 <= op <= 0xFFFF:
            raise ValueError("opcode must fit 16 bits")
        name = BT_OPNAME.get(op)
        params = hexbytes("".join(rest)) if rest else b""
    total = 3 + len(params)
    if total > BT_CMD_MAX:
        raise ValueError(f"command is {total} bytes, the line takes at most {BT_CMD_MAX} "
                         f"(parameters at most {BT_CMD_MAX - 3} bytes)")
    return name, op, params, (bytes([op & 255, op >> 8, len(params)]) + params).hex()


def mac(b: bytes) -> str:
    return ":".join(f"{x:02x}" for x in reversed(b))


def u16(b, i):
    return b[i] | b[i + 1] << 8


def status_text(st: int) -> str:
    return f"{st:02x}" + (f" ({BT_STATUS[st]})" if st in BT_STATUS else "")


def decode_return(op: int, ret: bytes) -> str:
    """Return parameters of a Command Complete (status first) as text."""
    if not ret:
        return "no return parameters"
    parts = [f"status {status_text(ret[0])}"]
    r = ret[1:]
    if ret[0] != 0:
        return parts[0]
    try:
        if op == 0x1009 and len(r) == 6:
            parts.append(f"BD_ADDR {mac(r)}")
        elif op == 0x1005 and len(r) == 7:
            parts.append(f"ACL {u16(r, 0)} bytes x {u16(r, 3)}, SCO {r[2]} bytes x {u16(r, 5)}")
        elif op == 0x1001 and len(r) == 8:
            parts.append(f"HCI version {r[0]}, HCI revision 0x{u16(r, 1):04x}, LMP version "
                         f"{r[3]}, manufacturer {u16(r, 4)} (0x{u16(r, 4):04x}), LMP subversion "
                         f"0x{u16(r, 6):04x}")
        elif op == 0x1003 and len(r) == 8:
            parts.append(f"features {r.hex()}")
        elif op == 0x1004 and len(r) == 10:
            parts.append(f"page {r[0]} of max {r[1]}, features {r[2:].hex()}")
        elif op == 0x0C14:
            parts.append("name " + repr(r.split(b"\0")[0].decode("ascii", "replace")))
        elif op == 0x1002:
            parts.append(f"supported commands {r.hex()}")
        elif op == 0x2017 and len(r) == 16:
            parts.append(f"encrypted data {r.hex()}")
        elif op == 0x2018 and len(r) == 8:
            parts.append(f"random {r.hex()}")
        elif op == 0x2002 and len(r) == 3:
            parts.append(f"LE ACL {u16(r, 0)} bytes x {r[2]}")
        elif op in (0x2003, 0x201C) and len(r) == 8:
            parts.append(("LE features " if op == 0x2003 else "LE states ") + r.hex())
        elif r:
            parts.append(f"return parameters {r.hex()}")
    except IndexError:
        parts.append(f"return parameters {r.hex()}")
    return ", ".join(parts)


def decode_event(h: str):
    """(event code or None, text) for the hex of one @@BTEV line."""
    try:
        b = bytes.fromhex(h)
    except ValueError:
        return None, f"garbled event {h}"
    if len(b) < 2:
        return None, f"short event {h}"
    code, plen, p = b[0], b[1], b[2:]
    if plen != len(p):
        return code, f"event 0x{code:02x} with a bad length byte: {h}"
    if code == 0x0E and len(p) >= 3:
        op = u16(p, 1)
        return code, (f"Command Complete, {BT_OPNAME.get(op, 'opcode')} 0x{op:04x}, "
                      f"{p[0]} command slot(s): " + decode_return(op, p[3:]))
    if code == 0x0F and len(p) == 4:
        op = u16(p, 2)
        return code, (f"Command Status, {BT_OPNAME.get(op, 'opcode')} 0x{op:04x}: status "
                      f"{status_text(p[0])} ({'pending' if p[0] == 0 else 'refused'})")
    return code, f"{BT_EVENTS.get(code, f'event 0x{code:02x}')} ({code:02x}): {p.hex() or '-'}"


def bt_events(lines):
    return [l.split(None, 1)[1] if l.startswith("@@BTEV ") and " " in l else ""
            for l in lines if l.startswith("@@BTEV")]


def completion(op: int, lines):
    """Return parameters of the Command Complete for op, or None."""
    for h in bt_events(lines):
        try:
            b = bytes.fromhex(h)
        except ValueError:
            continue
        if len(b) >= 5 and b[0] == 0x0E and u16(b, 3) == op:
            return b[5:]
    return None


def bt_run(link: Link, timeout: float, op: int, params: bytes, hexline: str = None):
    """One BT CMD: (events lines, final @@BTCMD line, its fields)."""
    hx = hexline or (bytes([op & 255, op >> 8, len(params)]) + params).hex()
    evs = []
    final = bt_exchange(link, f"@@TBX BT CMD {hx}", lambda t: t.startswith("@@BTCMD"),
                        timeout, evs)
    if final.startswith("@@ERR"):
        raise Fail(f"device: {final}")
    return evs, final, fields(final)


def bt_ok(f) -> bool:
    return f.get("rc") == "00" and f.get("status") == "00"


def cmd_bt_cmd(link: Link, timeout: float, words) -> int:
    name, op, params, hx = bt_parse_cmd(words)
    evs, final, f = bt_run(link, timeout, op, params, hx)
    for h in bt_events(evs):
        print(f"  event {h}")
        print(f"    {decode_event(h)[1]}")
    print(final)
    ok = bt_ok(f)
    rc, st = f.get("rc", "?"), f.get("status", "?")
    extra = ""
    if rc != "00":
        extra = " (the send was refused: rc 0c refused or same opcode pending, 07 queue " \
                "full, 12 length, f1 not initialised)"
    elif st == "none":
        extra = " (no Command Complete or Status within the unit's wait)"
    print(f"bt cmd: {name or 'opcode'} 0x{op:04x}: rc {rc}, status {st}, {f.get('events', '?')} "
          f"event(s), {f.get('ms', '?')} ms: {'ok' if ok else 'FAILED'}{extra}")
    return 0 if ok else 1


def cmd_bt_init(link: Link, timeout: float) -> int:
    reply = bt_exchange(link, "@@TBX BT INIT", lambda t: t.startswith("@@BT init"),
                        max(timeout, 5.0), [])
    print(reply)
    if reply == "@@ERR bt on":
        print("bt init: the radio is already on")
        return 0
    f = fields(reply)
    if f.get("rc") == "1":
        print("bt init: ok in {ms} ms; trim {trim}, 0x4000C8 {c8}, analog F {anaf}, heap {heap} "
              "bytes, controller {ver}".format(**{k: f.get(k, "?") for k in (
                  "ms", "trim", "c8", "anaf", "heap", "ver")}))
        return 0
    print(f"bt init: FAILED at step {f.get('step', '?')} after {f.get('ms', '?')} ms "
          "(radio left off)")
    return 1


def cmd_bt_off(link: Link, timeout: float) -> int:
    try:
        reply = bt_exchange(link, "@@TBX BT OFF", lambda t: t.startswith("@@BT off"),
                            max(timeout, 5.0), [])
    except BtOff:
        print("bt off: the radio is already off")
        return 0
    print(reply)
    f = fields(reply)
    print(f"bt off: radio off in {f.get('ms', '?')} ms"
          + (f", {f['links']} link(s) dropped" if "links" in f else ""))
    return 0


def cmd_bt_stats(link: Link, timeout: float) -> int:
    reply = bt_exchange(link, "@@TBX BT STATS", lambda t: t.startswith("@@BTSTATS"), timeout, [])
    print(reply)
    f = fields(reply)
    g = lambda k: f.get(k, "?")
    print(f"bt stats: radio {'on' if f.get('on') == '1' else 'off'}; IRQ {g('irq')} runs, "
          f"longest {g('irqmax')} us; process {g('proc')} runs, longest {g('procmax')} us; "
          f"event ring {g('ring')}, {g('ringdrops')} "
          f"drops; callbacks cb0 {g('cb0')}, cb2 {g('cb2')}, cb11 {g('cb11')}; IRQ stack "
          f"{g('irqstk')}; command pending {g('pending')}; unbalanced critical sections "
          f"{g('criterr')}")
    return 0 if reply.startswith("@@BTSTATS") else 1


# bt peek: read only look at the baseband registers and the shared radio RAM
# (firmware: "@@TBX BT PEEK <addr> <nbytes> [W]"). The areas the unit accepts,
# one command each at most 512 bytes inside one area.
PEEK_AREAS = [(0x4F0000, 0x1000), (0x4F1000, 0xC00), (0x4F2000, 0x400)]
PEEK_REGIONS = {
    "ring": [(0x4F0000, 8), (0x4F1100, 0xA0)],
    "ebram": [(0x4F1000, 0xC00)],
    "regs": [(0x4F0000, 0x1000)],
    "rf": [(0x4F2000, 0x400)],
}
PEEK_REGIONS["all"] = PEEK_REGIONS["regs"] + PEEK_REGIONS["ebram"] + PEEK_REGIONS["rf"]
PEEK_MAX = 512


def peek_chunks(addr: int, n: int, width: int):
    """(addr, nbytes) commands for a range: at most 512 bytes each, none
    across the border of an area. ValueError if the range is outside them."""
    if n < width or addr % width or n % width:
        raise ValueError(f"address and length must be multiples of {width} (length at least {width})")
    for lo, size in PEEK_AREAS:
        if lo <= addr and addr + n <= lo + size:
            break
    else:
        raise ValueError(f"0x{addr:X}+{n} is not inside one of 0x4F0000..0x4F0FFF, "
                         "0x4F1000..0x4F1BFF, 0x4F2000..0x4F23FF")
    return [(a, min(PEEK_MAX, addr + n - a)) for a in range(addr, addr + n, PEEK_MAX)]


def peek_parse_line(text: str, width: int):
    """[(addr, width, value)] from one "@@BTPEEK <addr> <v>..." line; value
    is an int, "skip" or "abort"."""
    w = text.split()
    base = int(w[1], 16)
    rows = []
    for i, tok in enumerate(w[2:]):
        if tok in ("----", "--------"):
            v = "skip"
        elif tok in ("abrt", "abrtabrt"):
            v = "abort"
        else:
            if len(tok) != width * 2:
                raise Fail(f"bt peek: unexpected value {tok!r} in {text!r}")
            v = int(tok, 16)
        rows.append((base + i * width, width, v))
    return rows


def peek_read(link: Link, timeout: float, ranges, width: int, force: bool = False):
    """Read the ranges; returns (rows sorted by address, the first
    @@BTPEEKEND fields). Garbled lines fail the check on the line count and
    are asked again by bt_exchange."""
    rows = {}
    first = None
    flag = (" W" if width == 4 else "") + (" FORCE" if force else "")
    for addr, n in ranges:
        for a, k in peek_chunks(addr, n, width):
            into = []
            end = bt_exchange(link, f"@@TBX BT PEEK {a:X} {k}{flag}",
                              lambda t: t.startswith("@@BTPEEKEND"), timeout, into)
            f = fields(end)
            got = [r for t in into if t.startswith("@@BTPEEK ")
                   for r in peek_parse_line(t, width)]
            if len(got) != k // width or f.get("n") != str(k):
                raise Fail(f"bt peek: {len(got)} units for {k} bytes at 0x{a:X}; the reply is "
                           "incomplete or garbled")
            for r in got:
                rows[r[0]] = r
            if first is None:
                first = f
    return [rows[a] for a in sorted(rows)], first


def peek_value(v, width: int) -> str:
    if isinstance(v, int):
        return f"0x{v:0{width * 2}X}"
    return v


def peek_snapshot(rows, first: dict, note: str) -> str:
    clk = first.get("clk", "-")
    clk = f"0x{int(clk, 16):08X}" if clk != "abort" and clk != "-" else "-"
    out = ["# bt snapshot v1",
           f"# source=unit scenario=- clk_unit_us=- t_us={first.get('us', '-')} clk={clk} "
           f"note={note or '-'}",
           "addr\twidth\tvalue"]
    for a, w, v in rows:
        out.append(f"0x{a:06X}\t{w}\t{peek_value(v, w)}")
    return "\n".join(out) + "\n"


def peek_dump(rows) -> str:
    out = []
    for a, w, v in rows:
        if not out or out[-1][0] != a // 16 or out[-1][2] != w:
            out.append([a // 16, [], w, a])
        out[-1][1].append(peek_value(v, w)[2:] if isinstance(v, int) else
                          ("----" if v == "skip" else "abrt") * (w // 2))
    return "\n".join(f"{first:06X}: " + " ".join(vals) for _, vals, _, first in out)


def peek_rate(prev, cur):
    """counts per second of the clock between two (clk, us) readings, or None"""
    if prev is None or prev[0] is None or cur[0] is None or cur[1] == prev[1]:
        return None
    wrap = 1 << 26 if prev[0] < (1 << 26) and cur[0] < (1 << 26) else 1 << 32
    dt = (cur[1] - prev[1]) % (1 << 32)
    return ((cur[0] - prev[0]) % wrap) * 1e6 / dt if dt else None


def cmd_bt_peek(link: Link, timeout: float, a) -> int:
    width = 4 if a.word else 2
    try:
        if a.region:
            if a.addr is not None or a.nbytes is not None:
                raise ValueError("--region replaces the address and length")
            ranges = PEEK_REGIONS[a.region]
        else:
            if a.addr is None or a.nbytes is None:
                raise ValueError("an address and a length, or --region NAME, are needed")
            ranges = [(int(a.addr, 16), int(a.nbytes, 0))]
        for addr, n in ranges:
            peek_chunks(addr, n, width)
        if a.repeat < 1 or (a.repeat > 1 and a.interval < 0):
            raise ValueError("--repeat needs 1 or more and a positive --interval")
    except ValueError as e:
        print(f"bt peek: {e}", file=sys.stderr)
        return 2
    if a.force_rf:
        print("bt peek: --force-rf reads the RF registers 0x4F2060..0x4F23FF: this hangs the unit "
              "(watchdog reset) unless a link is up", file=sys.stderr)
    prev = None
    for i in range(a.repeat):
        if i:
            time.sleep(a.interval)
        rows, first = peek_read(link, timeout, ranges, width, a.force_rf)
        try:
            cur = (int(first["clk"], 16), int(first["us"]))
        except (KeyError, ValueError):
            cur = (None, int(first.get("us", 0)))
        if a.out:
            root, ext = os.path.splitext(a.out)
            path = f"{root}-{i + 1}{ext}" if a.repeat > 1 else a.out
            with open(path, "w") as fh:
                fh.write(peek_snapshot(rows, first, a.note))
            print(f"bt peek: {len(rows)} units written to {path}")
        else:
            print(peek_dump(rows))
        print(f"bt peek: clk={first.get('clk')} us={first.get('us')} aborts={first.get('aborts')} "
              f"skips={first.get('skips')}")
        rate = peek_rate(prev, cur)
        if rate is not None:
            print(f"bt peek: clock 0x4F0808 counts {rate:,.0f} per second since the last read")
        prev = cur
    return 0


def cmd_bt_preset(link: Link, timeout: float, which: str) -> int:
    evs = []

    def final(t):
        return t.startswith("@@BTPRESET ") and " done " in t + " "

    reply = bt_exchange(link, f"@@TBX BT PRESET {which.upper()}", final, timeout, evs)
    if reply.startswith("@@ERR"):
        raise Fail(f"device: {reply}")
    for l in evs:
        if l.startswith("@@BTEV "):
            print(f"  event {decode_event(l.split(None, 1)[1])[1]}")
        else:
            w = l.split()
            f = fields(l)
            name = w[1] if len(w) > 1 else "?"
            op = int(f["op"], 16) if "op" in f and f["op"] else 0
            print(f"{l}\n  {name}: opcode 0x{op:04x} rc {f.get('rc', '?')} status "
                  f"{f.get('status', '?')}")
    print(reply)
    f = fields(reply)
    ok, fail = f.get("ok", "?"), f.get("fail", "?")
    print(f"bt preset {which}: {ok} command(s) ok, {fail} failed")
    return 0 if fail == "0" and ok not in ("0", "?") else 1


def short_decode(name: str, op: int, evs, f) -> str:
    ret = completion(op, evs)
    if f.get("rc") != "00":
        # rc 0c with a Command Complete status 0c: no Reset sent yet
        return "send refused (rc " + f.get("rc", "?") + ")" + (
            ": " + decode_return(op, ret) if ret else "")
    if ret is None:
        if f.get("status") == "none":
            return "no completion within the wait"
        for h in bt_events(evs):
            b = bytes.fromhex(h) if h else b""
            if len(b) == 6 and b[0] == 0x0F and u16(b, 4) == op:
                return f"Command Status {status_text(b[2])}"
        return "no Command Complete"
    text = decode_return(op, ret)
    if op == 0x2017 and ret[:1] == b"\0":
        hexv = ret[1:17].hex()
        text += ": MATCHES the AES zero vector" if hexv == LE_ENCRYPT_ZERO \
            else f": MISMATCH (expected {LE_ENCRYPT_ZERO})"
    return text


def cmd_bt_probe(link: Link, timeout: float, out) -> int:
    rows = []
    allok = True
    for name in BT_PROBE:
        op, default = BT_CMDS[name]
        params = bytes.fromhex(default)
        try:
            evs, final, f = bt_run(link, timeout, op, params)
        except BtOff:
            raise
        except Fail as e:
            rows.append((f"0x{op:04x}", name, "--", "--", f"no result: {e}"))
            allok = False
            print(f"probe: {name} 0x{op:04x}: {e}", flush=True)
            continue
        dec = short_decode(name, op, evs, f)
        good = bt_ok(f) and "MISMATCH" not in dec
        allok = allok and good
        rows.append((f"0x{op:04x}", name, f.get("rc", "?"), f.get("status", "?"), dec))
        print(f"probe: {name} 0x{op:04x}: rc {f.get('rc', '?')} status "
              f"{f.get('status', '?')}: {dec}", flush=True)
    lines = ["| opcode | name | rc | status | decode |", "|---|---|---|---|---|"]
    lines += ["| " + " | ".join(c.replace("|", "/") for c in r) + " |" for r in rows]
    table = "\n".join(lines)
    print()
    print(table)
    if out:
        with open(out, "w") as fh:
            fh.write(table + "\n")
        print(f"\nbt probe: table written to {out}")
    print(f"bt probe: {sum(1 for r in rows if r[3] == '00')} of {len(rows)} commands with "
          f"status 00; {'all passed' if allok else 'NOT all passed'}")
    return 0 if allok else 1


STAGE2_ERRORS = {
    "@@ERR bt host": "the Bluetooth host is running (raw HCI commands need the raw mode: "
                     "'bt off' first)",
    "@@ERR bt link": {"forget": "a link is up: 'bt disconnect' first",
                      "connect": "a classic link is up already"},
    "@@ERR bt on": {"on": "the radio is already on",
                    "newaddr": "the radio is on: 'bt off' first",
                    "erasekeys": "the radio is on: 'bt off' first"},
    "@@ERR bt off": "the Bluetooth host is not running: 'bt on' first",
    "@@ERR bt nokey": "no paired phone is stored: give its address",
    "@@ERR bt keys": "the key region is not usable: 'bt erasekeys' (radio off) clears it",
}


def int_or(text, base=10):
    try:
        return int(text, base)
    except (TypeError, ValueError):
        return None


def clock_text(f: dict) -> list:
    """Readable lines for the fields of an @@CLOCK reply."""
    out = []
    pll = int_or(f.get("pll", "").removeprefix("0x"), 16)
    if pll is not None:
        n = pll & 0x3F
        out.append(f"  PLL register 0x400004 = 0x{pll:08x}: N {n} (PLL {4 * n + 180} MHz), "
                   f"divider A {(pll >> 17) & 15}, CPU divider {(pll >> 27) & 15}, "
                   f"mode bit 15 {(pll >> 15) & 1}")
    if "flash" in f:
        out.append(f"  flash register 0x400018 = {f['flash']}")
    if "u0" in f or "u2" in f:
        out.append(f"  UART divisors: UART0 {f.get('u0', '?')}, UART2 {f.get('u2', '?')}")
    if "cpu" in f or "xip" in f:
        out.append(f"  speed of a fixed loop: {f.get('cpu', '?')} MHz from RAM, "
                   f"{f.get('xip', '?')} MHz from the flash window")
    if "tick" in f:
        out.append(f"  tick {f['tick']} Hz")
    if "boot" in f:
        out.append(f"  boot setting {f['boot']} (clock used after a power cycle)")
    return out


def cmd_slot(link: Link, timeout: float, what, yes: bool) -> int:
    if what and not yes:
        print(f"tbx: slot {what} writes the unit's flash "
              + ("(the file table sector: slot B is added)" if what == "setup" else
                 "(the file table sector: the two slots swap names, then the unit reboots)")
              + "; add --yes to do it", file=sys.stderr)
        return 1
    line = "@@TBX SLOT" + (f" {what.upper()}" if what else "")
    reply = link.command(lambda: line, ("@@SLOT",), max(timeout, 5.0) if what else timeout)
    print(reply)
    f = fields(reply)
    if not what:
        by = {"hand": ", by hand", "update": ", by an update"}.get(f.get("by", ""), "")
        print("slot: running {running} ({off}), other slot {other}, slot B in the file table: "
              "{progb}, trial {trial} (generation {gen}{by}), build {build}".format(
                  by=by, **{k: f.get(k, "?") for k in ("running", "off", "other", "progb",
                                                       "trial", "gen", "build")}))
        return 0
    ok = reply.startswith(f"@@SLOT {what} ok")
    if ok and what == "swap":
        print("slot: the file table is swapped, the unit reboots into the other slot")
    elif ok:
        print("slot: slot B is in the file table now (PROGB); the next update over Bluetooth "
              "goes there")
    else:
        print(f"slot: {what} refused: {reply.partition('err=')[2] or reply}", file=sys.stderr)
    return 0 if ok else 1


ALARM_SOUNDS_MAX = 32       # the unit's own list (plan 15) says how many there are
ALARMS_MAX = 10             # plan 24 (2 before: such a unit refuses 3..10 with "bad arguments")
ALARM_SNOOZE_MAX = 60       # plan 24: snooze minutes 0 (off) .. 60
ALARM_TIMES_MAX = 15        # plan 24: snoozes per ring sequence 0 (no limit) .. 15
ALARM_DAYS = {"every": 0x7F, "weekdays": 0x1F, "weekend": 0x60, "once": 0}
DAY_NAMES = ["Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"]


def alarm_n_ok(n: str) -> bool:
    return n.isdigit() and 1 <= int(n) <= ALARMS_MAX


def holiday_list_ok(w: str) -> bool:
    """the alarms of "alarm holiday": all, 12 (alarms 1 and 2), or N[,N...] (1..10)"""
    return w in ("all", "12") or all(alarm_n_ok(x) for x in w.split(","))


def holiday_alarms_text(a: str) -> str:
    """the alarms= of an @@HOLIDAY line: "1,3,10" (plan 24) or 1, 2, 12 (older builds)"""
    nums = [1, 2] if a == "12" else [int(x) for x in a.split(",") if x.isdigit()]
    if nums == list(range(1, ALARMS_MAX + 1)):
        return "every alarm"
    return ("alarm " if len(nums) == 1 else "alarms ") + " and ".join(
        [", ".join(str(x) for x in nums[:-1])] + [str(nums[-1])] if len(nums) > 1 else [str(x) for x in nums])


def snooze_text(f: dict) -> str:
    """the snooze of an @@ALARM n= line (plan 24), "" for an older build's line"""
    if "snooze" not in f:
        return ""
    if f["snooze"] == "0":
        return ", snooze off"
    return f", snooze {f['snooze']} min, " + ("no limit" if f.get("times", "0") == "0" else
                                             f"at most {f['times']} times")


def days_text(mask: int) -> str:
    for name, m in (("every day", 0x7F), ("Monday to Friday", 0x1F),
                    ("Saturday and Sunday", 0x60), ("once", 0)):
        if mask == m:
            return name
    return " ".join(d for i, d in enumerate(DAY_NAMES) if mask >> i & 1)


def sound_text(snd: int, names=None) -> str:
    """names: the rows of read_sounds ({n: (entry, bytes, name)}), or None."""
    if snd == 0:
        return "sound 0 (the beep)"
    if names and snd in names:
        return f"sound {snd} ({names[snd][2]})"
    return f"sound {snd}"


def read_sounds(link: Link, timeout: float):
    """Ask "@@TBX ALARM SOUNDS": (count, default, list kind, {n: (entry, bytes,
    name)}), or None when the unit gives no usable list (an older build)."""
    try:
        head = link.command(lambda: "@@TBX ALARM SOUNDS", ("@@SOUNDS ",), timeout)
    except Fail:
        return None
    f = fields(head)
    try:
        count, default, kind = int(f["count"]), int(f["default"]), f["list"]
    except (KeyError, ValueError):
        return None
    rows = {}
    deadline = time.monotonic() + timeout
    while len(rows) < count:
        line = link.line(deadline)
        if line is None:
            return None
        if not line.startswith("@@SOUND "):
            continue
        m = re.fullmatch(r"@@SOUND n=(\d+) entry=(\d+) bytes=(\d+) name=(.*)", line)
        if not m:
            return None
        rows[int(m.group(1))] = (int(m.group(2)), int(m.group(3)), m.group(4))
    return count, default, kind, rows


def alarm_words(words) -> str:
    """The words after "@@TBX ALARM" for the arguments; raises ValueError."""
    if not words:
        return ""
    w = words[0]
    if w == "set" and len(words) in (6, 8):
        n, hhmm, days, snd, vol = words[1:6]
        snz = words[6:]
        m = re.fullmatch(r"(\d{1,2}):(\d{2})", hhmm)
        d = ALARM_DAYS.get(days, None)
        if d is None and days.isdigit():
            d = int(days)
        if not (alarm_n_ok(n) and m and int(m.group(1)) < 24 and int(m.group(2)) < 60 and
                d is not None and 0 <= d <= 127 and snd.isdigit() and int(snd) <= ALARM_SOUNDS_MAX and
                vol.isdigit() and int(vol) <= 100 and
                (not snz or (snz[0].isdigit() and int(snz[0]) <= ALARM_SNOOZE_MAX and
                             snz[1].isdigit() and int(snz[1]) <= ALARM_TIMES_MAX))):
            raise ValueError
        return (f"SET {int(n)} {int(m.group(1)):02d}:{m.group(2)} {d} {int(snd)} {int(vol)}" +
                (f" {int(snz[0])} {int(snz[1])}" if snz else ""))
    if w in ("off", "ring", "clear") and len(words) == 2 and alarm_n_ok(words[1]):
        return f"{w.upper()} {int(words[1])}"
    if w in ("stop", "snooze") and len(words) == 1:
        return w.upper()
    if w == "sounds" and len(words) == 1:
        return "SOUNDS"
    if w == "holiday":
        rest = words[1:]
        if not rest:
            return "HOLIDAY"
        if rest == ["off"]:
            return "HOLIDAY OFF"
        if len(rest) in (2, 3) and (len(rest) == 2 or holiday_list_ok(rest[2])):
            if all(re.fullmatch(r"\d{4}-\d{2}-\d{2}", x) for x in rest[:2]):
                a, b = (datetime.date.fromisoformat(x) for x in rest[:2])   # ValueError: not a date
                if a <= b:
                    return "HOLIDAY " + " ".join(rest)
        raise ValueError
    if w == "rtc":
        rest = words[1:]
        if not rest:
            return "RTC"
        if rest == ["off"]:
            return "RTC OFF"
        stock = "--stock-year" in rest
        rest = [x for x in rest if x != "--stock-year"]
        m = re.fullmatch(r"(\d{1,2}):(\d{2})", rest[0]) if len(rest) == 1 else None
        if m and int(m.group(1)) < 24 and int(m.group(2)) < 60:
            return f"RTC {int(m.group(1)):02d}:{m.group(2)}" + (" 1980" if stock else "")
    raise ValueError


def cmd_alarm_sounds(link: Link, timeout: float) -> int:
    got = read_sounds(link, timeout)
    if not got:
        print("alarm sounds: the unit gave no sound list (a build before plan 15?)",
              file=sys.stderr)
        return 1
    count, default, kind, rows = got
    print(f"alarm sounds: {count} sounds, default {default}, list {kind}"
          + (" (no list in the VOICE file: the stock tunes)" if kind == "stock" else ""))
    print("  0  the beep")
    for n in sorted(rows):
        entry, size, name = rows[n]
        print(f"  {n:<2} {name}  (VOICE entry {entry}, {size} bytes)"
              + ("  [default]" if n == default else ""))
    return 0 if len(rows) == count else 1


def cmd_alarm(link: Link, timeout: float, words) -> int:
    rest = alarm_words(words)
    if rest == "SOUNDS":
        return cmd_alarm_sounds(link, timeout)
    line = "@@TBX ALARM" + (f" {rest}" if rest else "")
    if rest.startswith("HOLIDAY"):
        reply = link.command(lambda: line, ("@@HOLIDAY", "@@ALARM err"), timeout)
        print(reply)
        if reply.startswith("@@ALARM err"):
            why = reply.split()[-1]
            print({"args": "alarm holiday: bad arguments", "date": "alarm holiday: not a date",
                   "order": "alarm holiday: the first day is after the last",
                   "past": "alarm holiday: the period is over already"}.get(why, reply), file=sys.stderr)
            return 1
        f = fields(reply)
        if "from" in f:
            print(f"alarm holiday: {f['from']} to {f['to']} (both included), "
                  f"{holiday_alarms_text(f['alarms'])}")
        else:
            print("alarm holiday: none")
        return 0
    if rest:
        reply = link.command(lambda: line, ("@@ALARM ok", "@@ALARM err", "@@ALARM rtc"), timeout)
        print(reply)
        if reply.startswith("@@ALARM rtc"):
            f = fields(reply)
            print(f"alarm rtc: registers 3..5 {f.get('regs', '?')}, enable bit {f.get('on', '?')}, "
                  f"time {reply.partition('at=')[2] or '?'}")
            return 0 if reply.startswith("@@ALARM rtc ok") else 1
        if reply.startswith("@@ALARM err"):
            why = reply.split()[-1]
            print({"idle": "alarm: nothing rings", "notringing": "alarm: no alarm rings (nothing to snooze)",
                   "nosnooze": "alarm: the ringing alarm's snooze is off or used up (it rings on; stop "
                   "it, or the clock key stops it)",
                   "notime": "alarm: the unit has no valid time "
                   "(tbx.py time-sync)", "args": "alarm: bad arguments"}.get(why, reply),
                  file=sys.stderr)
            return 1
        return 0
    rows = []
    reply = link.command(lambda: line, ("@@ALARM state",), timeout, collect=("@@ALARM n=",),
                         into=rows)
    for r in rows:
        print(r)
    print(reply)
    got = read_sounds(link, timeout)
    names = got[3] if got else None
    nums = []
    for r in rows:
        f = fields(r)
        try:
            nums.append(int(f["n"]))
            if f.get("set") == "0":     # plan 24: not in use (the app does not list it)
                print(f"alarm {f['n']}: free")
                continue
            print(f"alarm {f['n']}: {'on ' if f['on'] == '1' else 'off'} {f['time']}, "
                  f"{days_text(int(f['days']))}, {sound_text(int(f['sound']), names)}, volume {f['vol']}"
                  + snooze_text(f)
                  + (f", paused by the holiday until {f['holiday']}" if "holiday" in f else ""))
        except (KeyError, ValueError):
            print(f"alarm: cannot read {r}", file=sys.stderr)
            return 1
    m = re.fullmatch(r"@@ALARM state=(.*?) next=(none|\d+ \S+ \S+)(?: holiday=(\S+))?(?: snoozed=(\d+))?",
                     reply)
    if not m:
        return 1
    nxt = m.group(2)
    print(f"alarm: {m.group(1)}; next: " +
          ("none (no alarm on, or no valid time)" if nxt == "none" else
           f"alarm {nxt.split()[0]} at {' '.join(nxt.split()[1:])}") +
          (f"; the holiday pauses alarms until {m.group(3)}" if m.group(3) else "") +
          (f"; snoozes so far: {m.group(4)}" if m.group(4) and m.group(4) != "0" else ""))
    # every alarm once, in number order (10 since plan 24, 2 before)
    return 0 if nums and nums == list(range(1, len(nums) + 1)) else 1


def cmd_clock(link: Link, timeout: float, words) -> int:
    boot = words[:1] == ["boot"]
    if boot:
        try:
            reply = link.command(lambda: f"@@TBX CLOCK BOOT {words[1]}", ("@@CLOCK",), timeout)
        except Fail as e:
            if "@@ERR clock boot" not in str(e):
                raise
            print(f"clock boot {words[1]}: the unit answered @@ERR clock boot: refused, "
                  "240 at boot is accepted only after 'clock 240' worked since this boot "
                  "(run 'clock 240' first)", file=sys.stderr)
            return 1
    elif words:
        reply = clock_change(link, timeout, words[0])
        if reply is None:
            return 1
    else:
        reply = link.command(lambda: "@@TBX CLOCK", ("@@CLOCK",), timeout)
    print(reply)
    f = fields(reply)
    if boot:
        print(f"clock: boot setting {f.get('boot', '?')} (used after the next power cycle)")
        return 0
    print("clock:")
    for l in clock_text(f):
        print(l)
    return 0


def clock_change(link: Link, timeout: float, mhz: str):
    """Send CLOCK 240|120 once: the unit rewrites its UART divisor, so the
    reply may be garbled or missing. Then ask with a plain CLOCK. Returns
    the reply line, or None after an @@ERR clock."""
    line = f"@@TBX CLOCK {mhz}"
    link.write_paced(line.encode("ascii") + b"\n")
    if link.verbose:
        print(f"  > {line}", flush=True)
    deadline = time.monotonic() + max(timeout, 3.0)
    while True:
        l = link.line(deadline)
        if l is None:
            break
        if l.startswith("@@ERR clock"):
            if l.startswith("@@ERR clock busy"):
                why = ("a busy bit never cleared and the change stopped half way: the clock "
                       "may be anywhere between the old and the new state; power cycle the unit "
                       "(it returns to the boot setting)")
            elif l.startswith("@@ERR clock 120"):
                why = ("there is no way back to 120 MHz at run time (the stock firmware has "
                       "none); power cycle the unit, or set 'clock boot 120'")
            elif l.startswith("@@ERR clock radio"):
                why = "refused while the radio is on ('bt off' first, then try again)"
            elif l.startswith("@@ERR clock audio"):
                why = "refused while a sound plays (the asic clock dips during the ramp); try again"
            elif l.startswith("@@ERR clock state"):
                why = ("refused: the clock register is not in a state the stock 240 MHz path "
                       "starts from; nothing was changed")
            else:
                why = "the clock was not changed"
            print(f"clock {mhz}: the unit answered {l}: {why}", file=sys.stderr)
            return None
        if l.startswith("@@CLOCK ") and "pll=" in l and "cpu=" in l:
            return l
        if l.startswith("@@CLOCK ") or l.startswith("@@ERR"):
            break
    print(f"clock {mhz}: reply garbled or missing (the divisor was rewritten); "
          "asking again with CLOCK", flush=True)
    return link.command(lambda: "@@TBX CLOCK", ("@@CLOCK",), timeout)


def bt2(link: Link, label: str, line: str, prefix: str, timeout: float):
    """One stage 2 line: the final reply (starting with prefix), or None
    after an "@@ERR" reply, which is printed as a plain message."""
    try:
        reply = bt_exchange(link, line, lambda t: t.startswith(prefix), timeout, [])
    except BtOff:
        reply = "@@ERR bt off"
    except Fail as e:
        if not str(e).startswith("device: @@ERR bt "):
            raise
        reply = str(e)[len("device: "):]
    if not reply.startswith("@@ERR"):
        return reply
    why = STAGE2_ERRORS.get(reply, "")
    if isinstance(why, dict):
        why = why.get(label, "")
    print(f"bt {label}: the unit answered {reply}" + (f": {why}" if why else ""),
          file=sys.stderr)
    return None


def cmd_bt_on(link: Link, timeout: float) -> int:
    reply = bt2(link, "on", "@@TBX BT ON", "@@BT on ", max(timeout, 4.0))
    if reply is None:
        return 1
    print(reply)
    f = fields(reply)
    if f.get("rc") == "1":
        bb, _, host = f.get("heap", "?/?").partition("/")
        print(f"bt on: ok in {f.get('ms', '?')} ms (radio {f.get('hw', '?')} ms, host "
              f"{f.get('host', '?')} ms); heap BB {bb} bytes, host {host or '?'} bytes")
        return 0
    print(f"bt on: FAILED at step {f.get('step', '?')} (radio left off)")
    return 1


def cmd_bt_pair(link: Link, timeout: float, seconds) -> int:
    line = "@@TBX BT PAIR" + (f" {seconds}" if seconds is not None else "")
    reply = bt2(link, "pair", line, "@@BT pair ", timeout)
    if reply is None:
        return 1
    print(reply)
    print(f"bt pair: pairing open for {fields(reply).get('s', '?')} s")
    return 0


def cmd_bt_forget(link: Link, timeout: float) -> int:
    reply = bt2(link, "forget", "@@TBX BT FORGET", "@@BT forget ", timeout)
    if reply is None:
        return 1
    print(reply)
    c, _, le = fields(reply).get("keys", "?/?").partition("/")
    print(f"bt forget: keys deleted: classic {c}, LE {le or '?'}")
    return 0


def cmd_bt_disconnect(link: Link, timeout: float) -> int:
    reply = bt2(link, "disconnect", "@@TBX BT DISCONNECT", "@@BT disconnect ", timeout)
    if reply is None:
        return 1
    print(reply)
    print(f"bt disconnect: {fields(reply).get('n', '?')} link(s) disconnected")
    return 0


def cmd_bt_newaddr(link: Link, timeout: float) -> int:
    reply = bt2(link, "newaddr", "@@TBX BT NEWADDR", "@@BT newaddr ", timeout)
    if reply is None:
        return 1
    print(reply)
    f = fields(reply)
    c, _, le = f.get("keys", "?/?").partition("/")
    print(f"bt newaddr: address {f.get('addr', '?')}, LE address {f.get('le', '?')}; keys "
          f"deleted: classic {c}, LE {le or '?'}")
    return 0


def cmd_bt_erasekeys(link: Link, timeout: float) -> int:
    reply = bt2(link, "erasekeys", "@@TBX BT ERASEKEYS", "@@BT erasekeys ", max(timeout, 3.0))
    if reply is None:
        return 1
    print(reply)
    n = fields(reply).get("ok", "?")
    ok = n == "4"
    print(f"bt erasekeys: {n} of 4 sectors erased: "
          + ("keys, bonds and addresses gone; the next 'bt on' makes new addresses" if ok
             else "FAILED, the key region stays unused"))
    return 0 if ok else 1


def cmd_bt_connect(link: Link, timeout: float, addr) -> int:
    line = "@@TBX BT CONNECT" + (f" {addr}" if addr else "")
    reply = bt2(link, "connect", line, "@@BT connect ", max(timeout, 25.0))
    if reply is None:
        return 1
    print(reply)
    f = fields(reply)
    ok = f.get("rc") == "00" and f.get("enc") == "1"
    if ok:
        print(f"bt connect: {f.get('peer', '?')} connected and encrypted in {f.get('ms', '?')} ms; "
              "kept up for 120 s or until 'bt disconnect'")
    else:
        rc = f.get("rc", "?")
        print(f"bt connect: {f.get('peer', '?')} FAILED, status {rc}"
              + (" (no result within 20 s)" if rc == "ff" else ""))
    return 0 if ok else 1


def cmd_bt_hold(link: Link, timeout: float, on: str) -> int:
    reply = bt2(link, "hold", f"@@TBX BT HOLD {on.upper()}", "@@BT hold ", timeout)
    if reply is None:
        return 1
    print(reply)
    print(f"bt hold: {reply.split()[-1]} (on: an A2DP stream holds the display on the clock face; saved)")
    return 0


def cmd_bt_avrcp(link: Link, timeout: float, op: str) -> int:
    reply = bt2(link, "avrcp", f"@@TBX BT AVRCP {op.upper()}", "@@BT avrcp ", timeout)
    if reply is None:
        return 1
    print(reply)
    rc = fields(reply).get("rc", "?")
    if rc == "00":
        print(f"bt avrcp: {op} queued for the phone")
        return 0
    print(f"bt avrcp: {op} not sent, status {rc}"
          + (" (AVRCP is not connected)" if rc == "0c" else ""))
    return 1


RECONNECT_RC = {"02": "no paired phone is stored",
                "0c": "not now: the radio is off, a classic link is up, it pages already, "
                      "pairing mode or bt connect runs"}


def cmd_bt_reconnect(link: Link, timeout: float) -> int:
    reply = bt2(link, "reconnect", "@@TBX BT RECONNECT", "@@BT reconnect ", timeout)
    if reply is None:
        return 1
    print(reply)
    rc = fields(reply).get("rc", "?")
    if rc == "00":
        print("bt reconnect: paging the last phone for 30 s ('bt status' shows recon=)")
        return 0
    print(f"bt reconnect: not started, status {rc}"
          + (f" ({RECONNECT_RC[rc]})" if rc in RECONNECT_RC else ""))
    return 1


def cmd_bt_trace(link: Link, timeout: float, on: str) -> int:
    reply = bt2(link, "trace", f"@@TBX BT TRACE {on.upper()}", "@@BT trace ", timeout)
    if reply is None:
        return 1
    print(reply)
    print(f"bt trace: {reply.split()[-1]}")
    return 0


def cmd_bt_status(link: Link, timeout: float) -> int:
    reply = bt2(link, "status", "@@TBX BT STATUS", "@@BTSTATUS ", timeout)
    if reply is None:
        return 1
    # the name may hold spaces, so it is cut out before the fields are split
    m = re.search(r" name=(.*?) disc=", reply)
    name = m.group(1) if m else "?"
    f = fields(reply[:m.start()] + " disc=" + reply[m.end():] if m else reply)
    n_links = int(f["links"]) if f.get("links", "").isdigit() else 0
    n_nz = int(f["nz"]) if f.get("nz", "").isdigit() else 0
    extra = []
    # one @@BTLINK per link, then up to nz @@BTNZ lines (fewer when the unit
    # remembers fewer): read until the links are in and the line goes quiet
    while True:
        want_links = sum(1 for l in extra if l.startswith("@@BTLINK")) < n_links
        quiet = 0.4 if not want_links else max(timeout, 1.5)
        l = link.line(time.monotonic() + quiet)
        if l is None:
            break
        if l.startswith(("@@BTLINK", "@@BTNZ")):
            extra.append(l)
        if len(extra) >= n_links + n_nz:
            break
    print(reply)
    for l in extra:
        print(l)
    g = lambda k: f.get(k, "?")
    pair = f"{g('pair')} s left" if g("pair") not in ("0", "?") else "closed"
    split = lambda k: (f.get(k, "?/?").split("/") + ["?"])[:2]
    kc, kl = split("keys")
    hb, hh = split("heap")
    rp, rs = split("ring")
    print(f"bt status: state {g('state')}")
    print(f"  address {g('addr')}, LE address {g('le')}, name {name!r}")
    print(f"  discoverable {'yes' if g('disc') == '1' else 'no'}, pairing {pair}")
    print(f"  links: {n_links}")
    for l in extra:
        if l.startswith("@@BTLINK"):
            lf = fields(l)
            print(f"    handle 0x{lf.get('handle', '?')}, {lf.get('type', '?')}, peer "
                  f"{lf.get('peer', '?')}, {lf.get('role', '?')}, encrypted "
                  f"{'yes' if lf.get('enc') == '1' else 'no'}")
    print(f"  keys: classic {kc}, LE {kl}")
    print(f"  key region: bank {g('bank')}, {g('used')} bytes used, {g('erases')} erases "
          f"({g('erasel')} with a link up)")
    print(f"  shim answers {g('shim')}; non-zero statuses {g('nz')}")
    for l in extra:
        if l.startswith("@@BTNZ"):
            nf = fields(l)
            try:
                op = int(nf.get("op", ""), 16)
                st = int(nf.get("status", ""), 16)
                print(f"    {BT_OPNAME.get(op, 'opcode')} 0x{op:04x}: status {status_text(st)}")
            except ValueError:
                print(f"    {l}")
    print(f"  Number_Of_Completed_Packets events {g('nocp')}; ACL packets sent {g('acltx')}, "
          f"received {g('aclrx')}")
    print(f"  heap peaks: controller {hb} bytes, host {hh} bytes")
    print(f"  event ring: peak {rp} of {rs}, {g('drops')} drops")
    if "a2dp" in f:
        print(f"  A2DP: {g('a2dp')}, rate {g('rate')} Hz, bitpool {g('bitpool')}")
    if "avrcp" in f:
        print(f"  AVRCP: {g('avrcp')}, volume {g('vol')} of 127")
    if "recon" in f:
        print(f"  reconnect at power on: {g('recon')}")
    if "upd" in f:
        upd = {"off": "closed", "link": "open",
               "writing": "open, the inactive slot changed"}.get(g("upd"), g("upd"))
        print(f"  update link (plan 11): {upd}")
    if "uhost" in f:
        print(f"  update host (plan 11 R8, never the last phone, no audio from it): {g('uhost')}")
    return 0


def cmd_bt_le(link: Link, timeout: float) -> int:
    reply = bt2(link, "le", "@@TBX BT LE", "@@BTLE ", timeout)
    if reply is None:
        return 1
    print(reply)
    f = fields(reply)
    g = lambda k: f.get(k, "?")
    num = lambda k: int(f[k]) if f.get(k, "").isdigit() else None
    yes = lambda k: "yes" if g(k) == "1" else "no"
    now, peak, size = (g("bts").split("/") + ["?", "?", "?"])[:3]
    print(f"bt le: advertising {g('adv')}; classic links {g('classic')}, A2DP {g('a2dp')}")
    if g("link") == "up":
        iv, to = num("interval"), num("timeout")
        ivs = f" ({iv * 1.25:g} ms)" if iv is not None else ""
        tos = f" ({to * 10} ms)" if to is not None else ""
        print(f"  LE link: handle 0x{g('handle')}, peer {g('peer')} ({g('ptype')} address)")
        print(f"  encrypted {yes('enc')}, bonded {yes('bonded')}, key size {g('keysize')}; "
              f"reply notifications {'on' if g('sub') == '1' else 'off'}")
        print(f"  ATT MTU {g('mtu')}; connection interval {g('interval')}{ivs}, latency "
              f"{g('latency')}, supervision timeout {g('timeout')}{tos}; data length "
              f"{g('dlen') if g('dlen') != 'none' else 'not reported'}")
    else:
        print("  no LE link")
    print(f"  BTstack heap: {now} bytes in use, peak {peak} of {size}; global heap free {g('heap')}")
    print(f"  since the boot: LE pairings {g('pairs')}, re-encryptions with a stored key "
          f"{g('reenc')}, notifications {g('notes')}, replies dropped {g('drops')}")
    return 0


OWN_ERRORS = {
    "@@ERR own on": "the radio is already on ('own stop' first)",
    "@@ERR own off": "the radio is off ('own start' first)",
    "@@ERR own adv": "already advertising ('own stop', 'own start', then 'own adv')",
    "@@ERR own scan": "scanning ('own stop', then 'own start' again)",
    "@@ERR args OWN": "the unit refused the arguments",
    "@@ERR own skip": "not a skippable recipe row ('own steps' lists them)",
    "@@ERR own link": "a link is up ('own disconnect' first)",
    "@@ERR own nolink": "no link is up",
    "@@ERR unknown OWN": "not a CTRL=own build (plan 20 M2): it has no OWN commands",
    "@@ERR own host": "BTstack has the radio (CTRL=own HOST=1 build, plan 20 M4.2): 'bt off' first",
    "@@ERR own classic": "classic runs ('own classic-stop' or 'own stop' first; no LE scan or LE "
                         "link with it in M5.1)",
    "@@ERR own noclassic": "classic is not on",
    "@@ERR own nomem": "no heap (for the classic state, the scan's packet ring or ENTROPY's state)",
}


def own_line(link: Link, label: str, line: str, prefix: str, timeout: float, collect=(),
             into=None):
    """One OWN line: the reply starting with prefix, or None after an
    "@@ERR" reply, which is printed as a plain message. Lines starting with
    one of collect before the reply go into into."""
    try:
        return link.command(lambda: line, (prefix,), timeout, collect, into)
    except Fail as e:
        msg = str(e)
        if not msg.startswith("device: @@ERR"):
            raise
        reply = msg[len("device: "):]
        why = OWN_ERRORS.get(reply, OWN_ERRORS.get(" ".join(reply.split()[:3]), ""))
        print(f"own {label}: the unit answered {reply}" + (f": {why}" if why else ""),
              file=sys.stderr)
        return None


OWN_PDU = {0: "ADV_IND", 1: "ADV_DIRECT_IND", 2: "ADV_NONCONN_IND", 3: "SCAN_REQ",
           4: "SCAN_RSP", 5: "CONNECT_IND", 6: "ADV_SCAN_IND", 7: "ADV_EXT_IND"}
# AD types of the Bluetooth Core Specification Supplement (Part A, 1) that we name
OWN_AD = {0x01: "Flags", 0x02: "16 bit UUIDs (incomplete)", 0x03: "16 bit UUIDs",
          0x04: "32 bit UUIDs (incomplete)", 0x05: "32 bit UUIDs", 0x06: "128 bit UUIDs (incomplete)",
          0x07: "128 bit UUIDs", 0x08: "Shortened Local Name", 0x09: "Complete Local Name",
          0x0A: "TX Power Level", 0x16: "Service Data", 0x19: "Appearance",
          0xFF: "Manufacturer Specific Data"}
OWN_ADDR_RE = re.compile(r"^[0-9A-Fa-f]{2}(:[0-9A-Fa-f]{2}){5}$")


def own_ad(data: bytes):
    """The AD structures of AdvData as text, and the local name (or None)."""
    out, name, i = [], None, 0
    while i < len(data):
        n = data[i]
        if n == 0:
            break
        if i + 1 + n > len(data):
            out.append(f"malformed {data[i:].hex()}")
            break
        t, v = data[i + 1], data[i + 2:i + 1 + n]
        label = OWN_AD.get(t, f"AD 0x{t:02x}")
        if t in (0x08, 0x09):
            text = v.decode("ascii", "replace")
            out.append(f'{label} "{text}"')
            if t == 0x09 or name is None:
                name = text
        elif t == 0x0A and len(v) == 1:
            out.append(f"{label} {v[0] - 256 if v[0] > 127 else v[0]} dBm")
        else:
            out.append(f"{label} {v.hex()}")
        i += 1 + n
    return ", ".join(out) or "no data", name


def own_rx(line: str, seen: dict):
    """Print one "@@OWNRX" line decoded and count it in seen."""
    f = fields(line)
    try:
        t, typ, at = int(f["t"]), int(f["type"]), int(f["at"])
        rssi, addr, data = int(f["rssi"]), f["addr"], bytes.fromhex(f.get("data", ""))
    except (KeyError, ValueError):
        print(f"own scan: line not understood: {line}")
        return
    if typ == 1 and len(data) == 6:
        text, name = "TargetA " + ":".join(f"{b:02x}" for b in reversed(data)), None
    else:
        text, name = own_ad(data)
    pdu = OWN_PDU.get(typ, f"type {typ}")
    kind = "random" if at else "public"
    print(f"{t / 1000:9.3f} s  {pdu:<15} {kind:<6} {addr}  {rssi:4d} dBm  {text}", flush=True)
    e = seen.setdefault((addr, kind), {"n": 0, "pdu": set(), "rssi": [], "name": None})
    e["n"] += 1
    e["pdu"].add(pdu)
    e["rssi"].append(rssi)
    if name is not None:
        e["name"] = name


def own_scan_counters(f: dict) -> str:
    g = lambda k: f.get(k, "?")
    types = g("types").split(",")
    names = [OWN_PDU[i] for i in range(8)] + ["types 8..15"]
    per = ", ".join(f"{n} {c}" for n, c in zip(names, types) if c not in ("0", "?"))
    return (f"received {g('received')}, bad length {g('bad')}, dropped {g('dropped')}, filtered "
            f"{g('filtered')}, reported {g('reported')}; per PDU type: {per or 'none'}")


def cmd_own_scan(link: Link, timeout: float, a) -> int:
    line = f"@@TBX OWN SCAN {a.window} {a.interval}"
    if a.addr:
        line += f" addr={a.addr.lower()}"
    elif a.name:
        line += f" name={a.name}"
    reply = own_line(link, "scan", line, "@@OWN scan ", max(timeout, 2.0))
    if reply is None:
        return 1
    print(reply)
    f = fields(reply)
    if f.get("rc") != "1":
        print(f"own scan: FAILED at step {f.get('step', '?')}")
        return 1
    filt = reply.split(" filter=", 1)[1] if " filter=" in reply else "?"
    print(f"own scan: passive (nothing transmitted), windows of {f.get('window', '?')} ms every "
          f"{f.get('interval', '?')} ms on channels 37, 38, 39 in turn, filter {filt}; "
          f"{a.seconds} s", flush=True)
    seen = {}
    deadline = time.monotonic() + a.seconds
    while True:
        ln = link.line(deadline)
        if ln is None:
            break
        if ln.startswith("@@OWNRX "):
            own_rx(ln, seen)
    rows = []
    reply = own_line(link, "stop", "@@TBX OWN STOP", "@@OWN stop ", max(timeout, 2.0),
                     ("@@OWNRX ",), rows)
    for ln in rows:
        own_rx(ln, seen)
    if reply is None:
        return 1
    print(reply)
    f = fields(reply)
    for (addr, kind), e in sorted(seen.items(), key=lambda kv: -kv[1]["n"]):
        name = f' "{e["name"]}"' if e["name"] is not None else ""
        print(f"own scan: {addr} {kind} {'/'.join(sorted(e['pdu']))}{name}: {e['n']} reports, RSSI "
              f"{min(e['rssi'])}..{max(e['rssi'])} dBm")
    print(f"own scan: {len(seen)} addresses; the unit received {f.get('received', '?')} packets and "
          f"reported {f.get('reported', '?')}; radio off ('own start' for a new scan)")
    return 0


LL_NAMES = {0x00: "LL_CONNECTION_UPDATE_IND", 0x01: "LL_CHANNEL_MAP_IND", 0x02: "LL_TERMINATE_IND",
            0x03: "LL_ENC_REQ", 0x04: "LL_ENC_RSP", 0x05: "LL_START_ENC_REQ", 0x06: "LL_START_ENC_RSP",
            0x07: "LL_UNKNOWN_RSP", 0x08: "LL_FEATURE_REQ", 0x09: "LL_FEATURE_RSP",
            0x0A: "LL_PAUSE_ENC_REQ", 0x0B: "LL_PAUSE_ENC_RSP", 0x0C: "LL_VERSION_IND",
            0x0D: "LL_REJECT_IND", 0x0E: "LL_PERIPHERAL_FEATURE_REQ", 0x0F: "LL_CONNECTION_PARAM_REQ",
            0x10: "LL_CONNECTION_PARAM_RSP", 0x11: "LL_REJECT_EXT_IND", 0x12: "LL_PING_REQ",
            0x13: "LL_PING_RSP", 0x14: "LL_LENGTH_REQ", 0x15: "LL_LENGTH_RSP", 0x16: "LL_PHY_REQ",
            0x17: "LL_PHY_RSP", 0x18: "LL_PHY_UPDATE_IND", 0x19: "LL_MIN_USED_CHANNELS_IND"}
# Core spec error codes a link can end with
LL_REASONS = {0x00: "radio stopped", 0x08: "Connection Timeout",
              0x13: "Remote User Terminated Connection",
              0x16: "Connection Terminated By Local Host", 0x28: "Instant Passed",
              0x3E: "Connection Failed to be Established"}
LINK_WHY = {"peer": "the central ended it", "local": "we ended it ('own disconnect')",
            "sup_hw": "the hardware supervision count ran out",
            "sup_sw": "no packet for the supervision timeout", "est": "never established",
            "instant": "an instant already passed", "widen": "the receive window grew too wide",
            "stop": "the radio was stopped", "plan": "events could not be planned"}


def own_link_text(line: str):
    """One link report line decoded, or None when it is not one."""
    f = fields(line)
    try:
        t = int(f.get("t", "0")) / 1000
    except ValueError:
        t = 0.0
    if line.startswith("@@OWNCONN up "):
        g = lambda k: int(f.get(k, "0"))
        return (f"{t:9.3f} s  link up with {f.get('peer', '?')} "
                f"({'random' if f.get('pt') == '1' else 'public'}), interval "
                f"{g('interval') * 1.25:g} ms, latency {g('latency')}, timeout {g('timeout') * 10} ms, "
                f"transmit window {g('win') * 1.25:g} ms at {g('offset') * 1.25:g} ms, hop "
                f"{g('hop')}, SCA {g('sca')}, {g('chans')} channels")
    if line.startswith("@@OWNCONN down "):
        r = int(f.get("reason", "0"), 16)
        return (f"{t:9.3f} s  link down: reason 0x{r:02x} ({LL_REASONS.get(r, 'other')}), "
                f"{LINK_WHY.get(f.get('why', ''), f.get('why', '?'))}; {f.get('events', '?')} events, "
                f"{f.get('anchors', '?')} heard, {f.get('missed', '?')} missed, {f.get('rx', '?')} "
                f"received, {f.get('tx', '?')} sent, {f.get('procs', '?')} procedures")
    if line.startswith("@@OWNCONN refused "):
        return f"{t:9.3f} s  CONNECT_IND refused: {f.get('field', '?')} out of range"
    if line.startswith("@@OWNLL "):
        pdu = bytes.fromhex(f.get("pdu", ""))
        name = LL_NAMES.get(pdu[0], f"LL opcode 0x{pdu[0]:02x}") if pdu else "empty control PDU"
        arrow = "central ->" if f.get("dir") == "rx" else "-> central"
        return f"{t:9.3f} s  event {f.get('ev', '?'):>5} {arrow} {name} {pdu[1:].hex()}".rstrip()
    if line.startswith("@@OWNDATA "):
        return (f"{t:9.3f} s  event {f.get('ev', '?'):>5} central -> data LLID {f.get('llid', '?')}, "
                f"{f.get('len', '?')} bytes: {f.get('data', '')}")
    return None


def own_link_watch(link: Link, seconds: float, until=None) -> str:
    """Print the link reports (LE and classic) for seconds; stop early at a
    line starting with until (a prefix or a tuple of them; returned)."""
    deadline = time.monotonic() + seconds
    while True:
        ln = link.line(deadline)
        if ln is None:
            return ""
        text = own_link_text(ln)
        if text is None:
            text = own_cl_text(ln)
        if text is not None:
            print(text, flush=True)
        if until and ln.startswith(until):
            return ln


def own_link_summary(f: dict) -> str:
    g = lambda k: f.get(k, "?")
    head = (f"link up with {g('peer')}" if f.get("up") == "1" else
            f"last link with {g('peer')}" if f.get("links", "0") != "0" else "no link yet")
    if f.get("links", "0") == "0":
        return head + (" (connectable advertising on)" if f.get("conn") == "1" else "")
    end = ""
    if f.get("up") != "1" and f.get("reason", "-") != "-":
        r = int(f["reason"], 16)
        end = (f"; ended: reason 0x{r:02x} ({LL_REASONS.get(r, 'other')}), "
               f"{LINK_WHY.get(g('why'), g('why'))}")
    return (f"{head}: interval {g('interval')} x 1.25 ms, timeout {g('timeout')} x 10 ms, "
            f"{g('chans')} channels; events {g('events')}, heard {g('anchors')}, missed {g('missed')}, "
            f"skipped {g('skipped')}; received {g('rx')} ({g('rxctrl')} control, {g('rxdata')} data), "
            f"sent {g('tx')}, procedures {g('procs')}, max payload {g('maxtx')}/{g('maxrx')}; "
            f"{g('links')} link(s), {g('refused')} refused{end}")


# classic (plan 20 M5.1): LMP opcodes (Core spec Vol 2 Part C 5.2), extended
# opcodes after escape 127, error codes, L2CAP signalling codes (Vol 3 Part A 4)
LMP_NAMES = {1: "name_req", 2: "name_res", 3: "accepted", 4: "not_accepted", 5: "clkoffset_req",
             6: "clkoffset_res", 7: "detach", 8: "in_rand", 9: "comb_key", 10: "unit_key",
             11: "au_rand", 12: "sres", 13: "temp_rand", 14: "temp_key", 15: "encryption_mode_req",
             16: "encryption_key_size_req", 17: "start_encryption_req", 18: "stop_encryption_req",
             19: "switch_req", 20: "hold", 21: "hold_req", 23: "sniff_req", 24: "unsniff_req",
             25: "park_req", 31: "incr_power_req", 32: "decr_power_req", 35: "auto_rate",
             36: "preferred_rate", 37: "version_req", 38: "version_res", 39: "features_req",
             40: "features_res", 41: "quality_of_service", 42: "quality_of_service_req",
             43: "SCO_link_req", 44: "remove_SCO_link_req", 45: "max_slot", 46: "max_slot_req",
             47: "timing_accuracy_req", 48: "timing_accuracy_res", 49: "setup_complete",
             50: "use_semi_permanent_key", 51: "host_connection_req", 52: "slot_offset",
             53: "page_mode_req", 54: "page_scan_mode_req", 55: "supervision_timeout",
             56: "test_activate", 57: "test_control", 60: "set_AFH", 63: "simple_pairing_confirm",
             64: "simple_pairing_number", 65: "DHkey_check"}
LMP_EXT_NAMES = {1: "accepted_ext", 2: "not_accepted_ext", 3: "features_req_ext",
                 4: "features_res_ext", 11: "packet_type_table_req", 12: "eSCO_link_req",
                 16: "channel_classification_req", 17: "channel_classification",
                 21: "sniff_subrating_req", 22: "sniff_subrating_res", 23: "pause_encryption_req",
                 24: "resume_encryption_req", 25: "IO_capability_req", 26: "IO_capability_res",
                 31: "power_control_req", 32: "power_control_res", 33: "ping_req", 34: "ping_res"}
CL_REASONS = {0x00: "radio stopped", 0x05: "Authentication Failure", 0x06: "PIN or Key Missing",
              0x08: "Connection Timeout", 0x13: "Remote User Terminated Connection",
              0x16: "Connection Terminated By Local Host", 0x18: "Pairing Not Allowed",
              0x19: "Unknown LMP PDU", 0x1A: "Unsupported LMP Feature",
              0x1E: "Invalid LMP Parameters", 0x24: "LMP PDU Not Allowed"}
CL_WHY = {"peer": "the master ended it (LMP_detach)", "local": "we ended it ('own disconnect')",
          "sup_hw": "the hardware's no receive counter ran out",
          "sup_sw": "no packet for the supervision timeout (our backstop)",
          "est": "the master never sent after its FHS",
          "guard": "LMP_au_rand: we detached instead of 'key missing' (bond safety guard)",
          "stop": "the radio was stopped", "detach_to": "our LMP_detach was never acknowledged"}
L2_CODES = {1: "Command Reject", 2: "Connection Request", 3: "Connection Response",
            4: "Configuration Request", 5: "Configuration Response", 6: "Disconnection Request",
            7: "Disconnection Response", 8: "Echo Request", 9: "Echo Response",
            10: "Information Request", 11: "Information Response"}


def own_cl_text(line: str):
    """One "@@OWNCL" line decoded, or None when it is not one."""
    if not line.startswith("@@OWNCL "):
        return None
    f = fields(line)
    kind = line.split()[1]
    try:
        t = int(f.get("t", "0")) / 1000
    except ValueError:
        t = 0.0
    if kind == "up":
        return (f"{t:9.3f} s  classic link up with {f.get('peer', '?')}: LT_ADDR {f.get('lt', '?')}, "
                f"piconet {f.get('p', '?')}, SR {f.get('sr', '?')}, class of device "
                f"0x{f.get('cod', '?')}, master's clock 0x{f.get('clk', '?')}, clock offset 0x"
                f"{f.get('clkofs', '?')}, FHS flags 0x{f.get('flags', '?')}")
    if kind == "lmp":
        pdu = bytes.fromhex(f.get("pdu", ""))
        op = f.get("op", "?")
        if "/" in op:
            esc, ext = op.split("/")
            name = LMP_EXT_NAMES.get(int(ext), f"extended opcode {ext}")
        else:
            name = LMP_NAMES.get(int(op), f"opcode {op}") if op.isdigit() else op
        par = pdu[2:] if "/" in op else pdu[1:]
        if name.startswith("not_accepted") and par:
            r = par[-1]
            name += f" (0x{r:02x} {CL_REASONS.get(r, 'other')})"
        arrow = "master ->" if f.get("dir") == "rx" else "-> master"
        return f"{t:9.3f} s  {arrow} LMP_{name} TID {f.get('tid', '?')} {par.hex()}".rstrip()
    if kind == "l2":
        code = int(f.get("code", "0"), 16)
        arrow = "master ->" if f.get("dir") == "rx" else "-> master"
        return (f"{t:9.3f} s  {arrow} L2CAP {L2_CODES.get(code, f'code 0x{code:02x}')} id "
                f"{f.get('id', '?')}, {f.get('len', '?')} bytes {f.get('data', '')}").rstrip()
    if kind == "down":
        r = int(f.get("reason", "0"), 16)
        return (f"{t:9.3f} s  classic link down: reason 0x{r:02x} ({CL_REASONS.get(r, 'other')}), "
                f"{CL_WHY.get(f.get('why', ''), f.get('why', '?'))}; {f.get('rx', '?')} packets in, "
                f"{f.get('tx', '?')} out, LMP {f.get('lmprx', '?')} in {f.get('lmptx', '?')} out, "
                f"{f.get('echoed', '?')} frames echoed ({f.get('bytes', '?')} bytes)")
    if kind == "end":
        return f"{t:9.3f} s  classic over ({f.get('why', '?')})"
    if kind == "setup":
        return (f"{t:9.3f} s  setup complete both ways; supervision {f.get('supto', '?')} slots "
                f"(no receive limit {f.get('limit', '?')} counts)")
    if kind == "supto":
        return (f"{t:9.3f} s  LMP_supervision_timeout {f.get('slots', '?')} slots (limit "
                f"{f.get('limit', '?')} counts)")
    if kind == "chan":
        return (f"{t:9.3f} s  L2CAP channel {f.get('state', '?')}: ours 0x{f.get('lcid', '?')}, the "
                f"master's 0x{f.get('rcid', '?')}, its MTU {f.get('mtu', '?')}")
    if kind == "data":
        return (f"{t:9.3f} s  loopback frame {f.get('n', '?')}: {f.get('len', '?')} bytes, "
                f"{'echoed' if f.get('sent') == '1' else 'DROPPED'}")
    if kind == "inq":
        return f"{t:9.3f} s  inquiry response sent ({f.get('n', '?')} so far)"
    return f"{t:9.3f} s  {line[len('@@OWNCL '):]}"


def own_cl_summary(f: dict) -> str:
    g = lambda k: f.get(k, "?")
    head = (f"classic {g('state')} as {g('addr')}" + (" (discoverable)" if f.get("disc") == "1" else "")
            + f": {g('links')} link(s), {g('inq')} inquiry responses")
    if f.get("links", "0") == "0":
        return head
    end = ""
    if f.get("reason", "-") != "-":
        r = int(f["reason"], 16)
        end = f"; ended: 0x{r:02x} ({CL_REASONS.get(r, 'other')}), {CL_WHY.get(g('why'), g('why'))}"
    return (f"{head}; peer {g('peer')} LT_ADDR {g('lt')}: packets {g('rx')} in ({g('rxempty')} empty, "
            f"{g('rxbad')} bad, {g('rxlong')} too long, held {g('held')}), {g('tx')} out; LMP "
            f"{g('lmprx')} in {g('lmptx')} out; L2CAP {g('l2')} frames, {g('echoed')} echoed "
            f"({g('bytes')} bytes), {g('drop')} dropped; no receive limit {g('limit')}, piconet "
            f"events {g('pico')}, shifts {g('shifts')}{end}")


def cmd_own_classic(link: Link, timeout: float, a) -> int:
    line = f"@@TBX OWN CLASSIC {a.seconds}" + (" disc" if a.disc else "")
    reply = own_line(link, "classic", line, "@@OWN classic ", max(timeout, 2.0))
    if reply is None:
        return 1
    print(reply)
    f = fields(reply)
    if f.get("rc") != "1":
        print(f"own classic: FAILED at step {f.get('step', '?')} (radio left off)")
        return 1
    print(f"own classic: page scan{' and inquiry scan' if a.disc else ''} as {f.get('addr', '?')} "
          f"(\"{f.get('name', '?')}\", class of device 0x{f.get('cod', '?')}) for {a.seconds} s; a "
          "link holds until it ends", flush=True)
    if not a.watch:
        return 0
    deadline = time.monotonic() + a.watch
    while True:
        ln = link.line(deadline)
        if ln is None:
            print(f"own classic: {a.watch} s of reports shown; classic goes on ('own status')")
            return 0
        text = own_cl_text(ln)
        if text is not None:
            print(text, flush=True)
        if ln.startswith("@@OWNCL end "):
            return 0


def cmd_own(link: Link, timeout: float, a) -> int:
    if a.own_cmd == "scan":
        return cmd_own_scan(link, timeout, a)
    if a.own_cmd == "classic":
        return cmd_own_classic(link, timeout, a)
    if a.own_cmd == "classic-stop":
        reply = own_line(link, "classic-stop", "@@TBX OWN CLASSIC STOP", "@@OWN classic stop ",
                         max(timeout, 2.0))
        if reply is None:
            return 1
        print(reply)
        deadline = time.monotonic() + 5.0
        while True:
            ln = link.line(deadline)
            if ln is None:
                print("own classic-stop: classic did not end within 5 s ('own status' shows it)")
                return 1
            text = own_cl_text(ln)
            if text is not None:
                print(text, flush=True)
            if ln.startswith("@@OWNCL end "):
                return 0
    if a.own_cmd == "disconnect":
        reply = own_line(link, "disconnect", "@@TBX OWN DISCONNECT", "@@OWN disconnect ",
                         max(timeout, 2.0))
        if reply is None:
            return 1
        print(reply)
        down = own_link_watch(link, 5.0, ("@@OWNCONN down ", "@@OWNCL down "))
        if not down:
            print("own disconnect: the link did not end within 5 s ('own status' shows it)")
            return 1
        return 0
    if a.own_cmd == "start":
        line = "@@TBX OWN START" + (f" skip={a.skip}" if a.skip else "")
        reply = own_line(link, "start", line, "@@OWN start ", max(timeout, 6.0))
        if reply is None:
            return 1
        print(reply)
        f = fields(reply)
        skip = f.get("skip", "-")
        if skip != "-":
            print(f"own start: ablation, these recipe rows are skipped until 'own stop': {skip}")
        if f.get("rc") != "1":
            print(f"own start: FAILED at step {f.get('step', '?')} after {f.get('ms', '?')} ms "
                  "(radio left off)")
            return 1
        busy = int(f.get("adpll", "0"), 16) & 4
        print(f"own start: up in {f.get('ms', '?')} ms; RF trim {f.get('trim', '?')}, 0x4000C8 "
              f"{f.get('c8', '?')}, analog F {f.get('anaf', '?')}; ADPLL bit 2 "
              f"{'set' if busy else 'clear'} at the first poll, locked after "
              f"{f.get('tries', '?')} poll(s), table {f.get('tab', '?').replace(',', ' ')}; "
              f"address {f.get('addr', '?')} (random static)")
        return 0
    if a.own_cmd == "steps":
        rows = []
        reply = own_line(link, "steps", "@@TBX OWN STEPS", "@@OWN steps ", max(timeout, 4.0),
                         ("@@OWNSTEP ",), rows)
        if reply is None:
            return 1
        print(f"{'ID':<5}{'step':<5}what it writes")
        for ln in rows:
            g = ln.split(" what=", 1)
            f = fields(g[0])
            print(f"{f.get('id', '?'):<5}{f.get('step', '?'):<5}{g[1] if len(g) > 1 else ''}")
        print(f"own steps: {len(rows)} rows can be skipped (own start --skip ID,ID,...)")
        return 0
    if a.own_cmd == "adv":
        line = f"@@TBX OWN ADV {a.ms}" + (f" {a.type}" if a.type is not None else "") + \
            (" conn" if a.conn else "")
        reply = own_line(link, "adv", line, "@@OWN adv ", max(timeout, 2.0))
        if reply is None:
            return 1
        print(reply)
        f = fields(reply)
        if f.get("rc") != "1":
            print(f"own adv: FAILED at step {f.get('step', '?')} (radio left off)")
            return 1
        kind = "connectable" if f.get("conn") == "1" else "non connectable"
        print(f"own adv: advertising as {f.get('addr', '?')} (\"TimeBox-Own\", {kind}) "
              f"every {f.get('interval', '?')} ms ({f.get('ticks', '?')} ticks) plus 0..10 ms on "
              f"channels 37, 38, 39, type value {f.get('type', '?')}", flush=True)
        if a.conn and a.seconds:
            own_link_watch(link, a.seconds)
            print(f"own adv: {a.seconds} s of link reports shown; the radio stays on")
        return 0
    if a.own_cmd == "stop":
        reply = own_line(link, "stop", "@@TBX OWN STOP", "@@OWN stop ", max(timeout, 2.0))
        if reply is None:
            return 1
        print(reply)
        f = fields(reply)
        print(f"own stop: radio off in {f.get('ms', '?')} ms after {f.get('irq', '?')} interrupts, "
              f"{f.get('refills', '?')} refills, {f.get('events', '?')} events")
        return 0
    if a.own_cmd == "mute":
        reply = own_line(link, "mute", f"@@TBX OWN MUTE {a.seconds}", "@@OWN mute ", timeout)
        if reply is None:
            return 1
        print(reply)
        print(f"own mute: the classic link's counts idle for {a.seconds} s (neither side hears the "
              "other); the log shows \"@@OWNCL mute ... end\" if the link lasted, else its end "
              "(reason 08, why sup_hw or sup_sw)")
        return 0
    if a.own_cmd == "misses":
        rows = []
        reply = own_line(link, "misses", "@@TBX OWN MISSES", "@@OWNMISSES", timeout,
                         ("@@OWNMISS ",), rows)
        if reply is None:
            return 1
        for ln in rows:
            print(ln)
        print(reply)
        f = fields(reply)
        print(f"own misses: {f.get('n', '?')} missed anchors since the link setup, the last "
              f"{f.get('kept', '?')} listed (event:channel:ms) on {f.get('chans', '?')} channels: "
              "few channels point to interference, all of them to timing")
        return 0
    rows = []
    reply = own_line(link, "status", "@@TBX OWN STATUS", "@@OWNSTATUS", timeout,
                     ("@@OWNSCAN ", "@@OWNLINK ", "@@OWNCLASSIC "), rows)
    if reply is None:
        return 1
    for ln in rows:
        print(ln)
    print(reply)
    scans = [ln for ln in rows if ln.startswith("@@OWNSCAN ")]
    links = [fields(ln) for ln in rows if ln.startswith("@@OWNLINK ")]
    classic = [fields(ln) for ln in rows if ln.startswith("@@OWNCLASSIC ")]
    rows = scans
    sc = fields(rows[-1]) if rows else {}
    if links:
        print(f"own status: {own_link_summary(links[-1])}")
    if classic and classic[-1].get("runs", "0") != "0":
        print(f"own status: {own_cl_summary(classic[-1])}")
    f = fields(reply)
    g = lambda k: f.get(k, "?")
    if f.get("on") != "1":
        print(f"own status: radio off (last stop: {g('stop')}); last session: {g('irq')} "
              f"interrupts, {g('refills')} refills, {g('events')} events, {g('late')} late")
        if sc.get("received", "0") != "0" or sc.get("bad", "0") != "0":
            print(f"own status: last scan: {own_scan_counters(sc)}")
        return 0
    if sc.get("scan") == "1":
        filt = rows[-1].split(" filter=", 1)[1].split(" ")[0]
        adv = (f"scanning, windows of {sc.get('window', '?')} ms every {sc.get('interval', '?')} "
               f"ms, filter {filt}")
    elif f.get("adv") == "1":
        adv = f"advertising as {g('addr')} every {g('interval')} ms, type {g('type')}"
    elif links and links[-1].get("up") == "1":
        adv = "link up"
    else:
        adv = "on, not advertising"
    print(f"own status: {adv}; up {g('up')} s, stops by itself in {g('left')} s; clock "
          f"{g('clk')}, ring read {g('rd')} write {g('wr')} lead {g('lead')}")
    print(f"own status: interrupts {g('irq')} (longest {g('irqmax')} us): timer {g('timer')}, ring "
          f"{g('ring')}, LE {g('le')}, LE links {g('lec')}, sequencer end {g('seq')}, none "
          f"{g('none')}; {g('refills')} refills, {g('late')} late, {g('events')} events; statuses "
          f"seen 0x4F0160 {g('st160')}, 0x4F0164 {g('st164')}, 0x4F0154.. {g('st154')}; data slot "
          f"{g('slot')} (0x4F0142 {g('st142')}); IRQ stack {g('irqstk')}")
    if sc.get("scan") == "1":
        print(f"own status: scan: {own_scan_counters(sc)}")
    return 0


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--port", default=PORT)
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--timeout", type=float, default=1.5, help="reply timeout per attempt, s")
    ap.add_argument("-v", "--verbose", action="store_true")
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("time-sync")
    sub.add_parser("gettime")
    sub.add_parser("status")
    k = sub.add_parser("keylog")
    k.add_argument("seconds", nargs="?", type=int, default=30)
    lg = sub.add_parser("log")
    lg.add_argument("--seconds", type=float, default=None)
    sub.add_parser("files")
    pl = sub.add_parser("play")
    pl.add_argument("file", type=str.upper,
                    choices=["GIF", "MOVIE", "ALARM", "PIC", "DIVM", "VOICE"])
    pl.add_argument("n", type=int)
    pl.add_argument("--wait", action="store_true",
                    help="voice: wait until it has played, print the figures")
    md = sub.add_parser("mode")
    md.add_argument("name", choices=["clock", "anim", "text"])
    st = sub.add_parser("settings", help="the settings; reset; dump (a backup as hex); load HEX")
    st.add_argument("action", nargs="?", choices=["reset", "dump", "load"])
    st.add_argument("hex", nargs="?", metavar="HEX", help="load: the record as hex (from dump)")
    tn = sub.add_parser("tone")
    tn.add_argument("hz", type=int)
    tn.add_argument("ms", type=int)
    tn.add_argument("--rate", type=int, default=None)
    bp = sub.add_parser("beep")
    bp.add_argument("n", type=int)
    vo = sub.add_parser("volume")
    vo.add_argument("v", type=int)
    au = sub.add_parser("audio")
    au.add_argument("what", nargs="*")
    ck = sub.add_parser("clock", help="clock figures (no argument); 240 or 120 changes the run "
                        "time clock; boot 240|120 sets the clock used at boot")
    ck.add_argument("words", nargs="*", metavar="[240|120|boot 240|120]")
    kc = sub.add_parser("keyclick")
    kc.add_argument("on", type=int, choices=[0, 1])
    ef = sub.add_parser("effect", help="play a sound effect through its gate (plan 16 D7; needs "
                        "keyclick 1)")
    ef.add_argument("name", choices=["on", "off", "connect", "disconnect"])
    sub.add_parser("info", help="one line for the app (plan 13): build, slot, battery, "
                   "settings, time, alarms")
    br = sub.add_parser("bright", help="display brightness level 1..15, or: auto [on|off], "
                        "night N, times HHMM HHMM (automatic brightness; saved)")
    br.add_argument("words", nargs="+", metavar="N | auto [on|off] | night N | times HHMM HHMM")
    h12 = sub.add_parser("hour12", help="24 h (0) or 12 h (1) clock (saved)")
    h12.add_argument("on", type=int, choices=[0, 1])
    co = sub.add_parser("colour", help="clock colours: [hour|minute] [auto|RRGGBB|0..6], "
                        "no argument shows them (saved)")
    co.add_argument("words", nargs="*", metavar="[hour|minute] [auto|RRGGBB|0..6]")
    fo = sub.add_parser("font", help="clock digit font 0..4 (no argument: show it; saved)")
    fo.add_argument("n", type=int, nargs="?", choices=range(5))
    an = sub.add_parser("anim", help="next or previous animation, as the sun key")
    an.add_argument("dir", choices=["next", "prev"])
    po = sub.add_parser("power", help="restart or power off the device (500 ms after the reply)")
    po.add_argument("what", choices=["restart", "off"])
    md2 = sub.add_parser("musicdisp", help="the display while Bluetooth music plays: clock, anim "
                         "or vis (saved; no argument: show)")
    md2.add_argument("what", nargs="?", choices=["clock", "anim", "vis"])
    vi = sub.add_parser("vis", help="visualiser style 0..11 and colours: [N] [rainbow|clock] "
                        "(saved; no argument: show)")
    vi.add_argument("words", nargs="*", metavar="[N] [rainbow|clock]")
    fa = sub.add_parser("face", help="clock face 0..5, or: night on|off (saved; no argument: show)")
    fa.add_argument("words", nargs="*", metavar="[N | night on|off]")
    lo = sub.add_parser("loudness", help="loudness compensation on or off (saved; no argument: "
                        "show)")
    lo.add_argument("what", nargs="?", choices=["on", "off"])
    ac = sub.add_parser("autoconn", help="auto connect on or off: page the last phone or tablet "
                        "(saved; no argument: show)")
    ac.add_argument("what", nargs="?", choices=["on", "off"])
    al = sub.add_parser("alarm", help="the alarms (plan 12): list; set N HH:MM DAYS SOUND VOL "
                        "[SNOOZE TIMES]; off N; ring N; clear N; stop; snooze; sounds; holiday; "
                        "rtc [HH:MM [--stock-year] | off]")
    al.add_argument("words", nargs="*")
    al.add_argument("--stock-year", action="store_true",
                    help="rtc: the year minus 1980, as the stock firmware writes it")
    sl = sub.add_parser("slot", help="program slots A and B (plan 11)")
    sl.add_argument("what", nargs="?", choices=["setup", "swap"])
    sl.add_argument("--yes", action="store_true", help="setup and swap write the flash")
    mb = sub.add_parser("mp3bench")
    mb.add_argument("n", type=int)
    mb.add_argument("frames", type=int, nargs="?", default=None)
    sub.add_parser("btdump")
    sb = sub.add_parser("sbcbench")
    sb.add_argument("frames", type=int, nargs="?", default=None)
    sp = sub.add_parser("sbcplay")
    sp.add_argument("seconds", type=int, nargs="?", default=10)
    sp.add_argument("ppm", type=int, nargs="?", default=0)
    sp.add_argument("--jitter", type=int, default=10, help="ms, 0..200")
    sp.add_argument("--clip", type=int, default=0, help="0..3")
    ss = sub.add_parser("screenslice")
    ss.add_argument("on", type=int, choices=[0, 1])
    lgp = sub.add_parser("loopgap")
    lgp.add_argument("reset", nargs="?", choices=["reset"])
    bt = sub.add_parser("bt", help="Bluetooth: raw HCI (stage 1) and the host (stage 2)")
    bsub = bt.add_subparsers(dest="bt_cmd", required=True)
    bsub.add_parser("init", help="start the controller library (raw HCI mode, stage 1)")
    bsub.add_parser("off", help="stop it (stage 2: also drops the links)")
    bsub.add_parser("stats", help="counters (also with the radio off)")
    bc = bsub.add_parser(
        "cmd", help="one HCI command: NAME [PARAMS_HEX...] or OPCODE [PARAMS_HEX...]",
        description="Send one HCI command and decode the replies. NAME is one of: "
        + ", ".join(BT_CMDS) + ". Examples: bt cmd reset; bt cmd read_local_ext_features 1; "
        "bt cmd 0x0c1a 03. A name uses its default parameters unless hex is given "
        "(read_local_ext_features takes a page number).")
    bc.add_argument("words", nargs="+", metavar="NAME_OR_OPCODE [PARAMS_HEX]")
    bpe = bsub.add_parser(
        "peek", help="read only look at the baseband registers and shared radio RAM",
        description="Read 0x4F0000..0x4F0FFF (registers), 0x4F1000..0x4F1BFF (shared RAM) or "
        "0x4F2000..0x4F23FF (RF registers) with the radio on. The interrupt status block "
        "0x4F0140..0x4F017F and the command register 0x4F08A0..0x4F08A3 are never read "
        "(skip); the RF registers 0x4F2060..0x4F23FF only with --force-rf (a read there hangs "
        "the unit until the watchdog resets it unless a link is up). A data abort shows as abort.")
    bpe.add_argument("addr", nargs="?", help="hex address, 2 byte aligned (4 with --word)")
    bpe.add_argument("nbytes", nargs="?", help="length, decimal or 0x hex")
    bpe.add_argument("--region", choices=sorted(PEEK_REGIONS), help="a named range instead")
    bpe.add_argument("--word", action="store_true", help="32 bit reads (default 16 bit)")
    bpe.add_argument("--force-rf", action="store_true",
                     help="also read the RF registers 0x4F2060..0x4F23FF (skipped by default: a "
                     "read there hangs the unit unless a link is up)")
    bpe.add_argument("--out", metavar="FILE", help="write a snapshot (bt snapshot v1)")
    bpe.add_argument("--note", default="", help="free text for the snapshot header")
    bpe.add_argument("--repeat", type=int, default=1, help="number of snapshots")
    bpe.add_argument("--interval", type=float, default=1.0, help="seconds between them")
    bpr = bsub.add_parser("preset", help="a fixed command list kept in the firmware")
    bpr.add_argument("which", choices=["discoverable", "adv"])
    bpb = bsub.add_parser("probe", help="Reset, then the probe list one command at a time")
    bpb.add_argument("--out", metavar="FILE", help="also write the markdown table here")
    bsub.add_parser("on", help="start the radio and the Bluetooth host (takes up to about 2 s)")
    bsub.add_parser("status", help="state, addresses, links, keys, key region, counters, "
                    "heap and ring figures, A2DP state, AVRCP state and volume, reconnect "
                    "state (when sent)")
    bsub.add_parser("reconnect", help="page the last phone for 30 s, as at a radio start "
                    "(stage 5 D7)")
    bpa = bsub.add_parser("pair", help="open pairing for SECONDS (default 120; on the unit: the "
                          "clock key held 6 s)")
    bpa.add_argument("seconds", type=int, nargs="?", default=None)
    bsub.add_parser("forget", help="delete the stored keys and the update host (refused with a link up)")
    bsub.add_parser("disconnect", help="drop all links")
    bsub.add_parser("newaddr", help="make new addresses and delete the keys (radio off)")
    bsub.add_parser("erasekeys", help="erase the whole key region (radio off): the recovery "
                    "from a damaged region; keys, bonds and addresses are gone")
    bco = bsub.add_parser("connect", help="classic link from the unit to ADDR (default: the "
                          "last phone), with the stored key, kept up 120 s")
    bco.add_argument("addr", nargs="?", default=None, help="aa:bb:cc:dd:ee:ff")
    btr = bsub.add_parser("trace", help="host trace lines on or off")
    btr.add_argument("on", choices=["on", "off"])
    bho = bsub.add_parser("hold", help="whether an A2DP stream holds the display on the clock "
                          "face (default on; off for step 4.4)")
    bho.add_argument("on", choices=["on", "off"])
    bav = bsub.add_parser("avrcp", help="one pass through to the phone (AVRCP up), as the unit's "
                          "keys send it")
    bav.add_argument("op", choices=["play", "pause", "next", "prev"])
    bsub.add_parser("le", help="the LE app link (plan 13): link, peer, encryption and bond, "
                    "MTU, connection interval, advertising, heap, counters")
    ow = sub.add_parser("own", help="our own controller (CTRL=own builds, plan 20 M2)")
    osub = ow.add_subparsers(dest="own_cmd", required=True)
    ost = osub.add_parser("start", help="bring the radio up with our own code (up to about 2 s); a "
                          "new random static address")
    ost.add_argument("--skip", metavar="ID,ID", help="ablation: leave these recipe rows out (IDs "
                     "of 'own steps', e.g. B4,C11); in force for the following adv and scan, "
                     "until 'own stop'")
    osub.add_parser("steps", help="the recipe rows that can be skipped, with what they write")
    oad = osub.add_parser("adv", help="advertising \"TimeBox-Own\" on 37, 38, 39: non connectable, "
                          "or connectable with --conn")
    oad.add_argument("ms", type=int, help="interval, 100..10000 ms (plus a random 0..10 ms)")
    oad.add_argument("type", type=int, nargs="?", choices=[2, 3], default=None,
                     help="the type value at 0x4F0A01: 3 (default, as the vendor) or 2")
    oad.add_argument("--conn", action="store_true", help="connectable (ADV_IND, plan 20 M4.1): a "
                     "central may connect to our own link layer")
    oad.add_argument("--seconds", type=int, default=0, help="with --conn: print the link reports "
                     "decoded for this long, 0..900 s (default 0)")
    osub.add_parser("disconnect", help="end the link (LL_TERMINATE_IND), wait up to 5 s for it")
    osc = osub.add_parser("scan", help="passive LE scan on 37, 38, 39 (plan 20 M3): prints each "
                          "reported packet decoded, then stops the radio")
    osc.add_argument("window", type=int, help="scan window, 10..1000 ms")
    osc.add_argument("interval", type=int, help="scan interval, WINDOW..10000 ms")
    ofl = osc.add_mutually_exclusive_group()
    ofl.add_argument("--addr", metavar="A", help="only this advertiser address (aa:bb:cc:dd:ee:ff), "
                     "every packet")
    ofl.add_argument("--name", metavar="N", help="only advertisers whose local name starts with N "
                     "(1..29 characters, no spaces), every packet")
    osc.add_argument("--seconds", type=int, default=10, help="how long, 1..900 s (default 10)")
    ocl = osub.add_parser("classic", help="classic Bluetooth without a host (plan 20 M5.1): page "
                          "scan (and inquiry scan with --disc) as the classic test address; prints "
                          "the reports decoded")
    ocl.add_argument("seconds", type=int, help="how long to scan, 1..900 s; a link that comes up "
                     "holds until it ends")
    ocl.add_argument("--disc", action="store_true", help="also inquiry scan with the EIR "
                     "(\"TimeBox-Own\", class of device 0x240414): discoverable")
    ocl.add_argument("--watch", type=int, default=None, help="print the reports for at most this "
                     "long, 0..3600 s (default SECONDS + 10; 0: none); stops early when classic ends")
    osub.add_parser("classic-stop", help="classic off: the scans, or the link with LMP_detach")
    osub.add_parser("stop", help="radio fully off")
    osub.add_parser("misses", help="the last 32 missed anchors of the link (event:channel:ms, "
                    "plan 20 M4.2)")
    omu = osub.add_parser("mute", help="the classic link silent for SECONDS (1..60): a link loss "
                          "without a detach (plan 20 M6.1; both CTRL=own builds)")
    omu.add_argument("seconds", type=int)
    osub.add_parser("status", help="state, ring indexes, interrupt counters per source, scan "
                    "and link counters")
    a = ap.parse_args(argv)
    if a.cmd == "own" and a.own_cmd == "start" and a.skip is not None and \
            not re.fullmatch(r"[A-Za-z0-9]{1,6}(,[A-Za-z0-9]{1,6})*", a.skip):
        ap.error("own start: --skip ID,ID,... (IDs from 'own steps')")
    if a.cmd == "own" and a.own_cmd == "adv" and not 100 <= a.ms <= 10000:
        ap.error("own adv: MS 100..10000")
    if a.cmd == "own" and a.own_cmd == "adv" and a.conn and a.type is not None:
        ap.error("own adv: --conn has no type value (it is 0)")
    if a.cmd == "own" and a.own_cmd == "adv" and (not 0 <= a.seconds <= 900 or
                                                  (a.seconds and not a.conn)):
        ap.error("own adv: --seconds 0..900, with --conn only")
    if a.cmd == "own" and a.own_cmd == "classic":
        if not 1 <= a.seconds <= 900:
            ap.error("own classic: SECONDS 1..900")
        if a.watch is None:
            a.watch = a.seconds + 10
        if not 0 <= a.watch <= 3600:
            ap.error("own classic: --watch 0..3600")
    if a.cmd == "own" and a.own_cmd == "mute" and not 1 <= a.seconds <= 60:
        ap.error("own mute: SECONDS is 1..60")
    if a.cmd == "own" and a.own_cmd == "scan":
        if not 10 <= a.window <= 1000 or not a.window <= a.interval <= 10000:
            ap.error("own scan: WINDOW 10..1000, INTERVAL WINDOW..10000")
        if not 1 <= a.seconds <= 900:
            ap.error("own scan: --seconds 1..900")
        if a.addr is not None and not OWN_ADDR_RE.match(a.addr):
            ap.error("own scan: --addr aa:bb:cc:dd:ee:ff")
        if a.name is not None and not (1 <= len(a.name) <= 29 and
                                       all(0x20 < ord(c) < 0x7F for c in a.name)):
            ap.error("own scan: --name 1..29 printable characters, no spaces")
    if a.cmd == "bt" and a.bt_cmd == "cmd":
        try:
            bt_parse_cmd(a.words)
        except ValueError as e:
            ap.error(f"bt cmd: {e}")
    if a.cmd == "bt" and a.bt_cmd == "pair" and a.seconds is not None \
            and not 1 <= a.seconds <= 3600:
        ap.error("bt pair: SECONDS 1..3600")
    if a.cmd == "bt" and a.bt_cmd == "connect" and a.addr is not None and \
            not re.fullmatch(r"[0-9a-fA-F]{2}(:[0-9a-fA-F]{2}){5}", a.addr):
        ap.error("bt connect: ADDR as aa:bb:cc:dd:ee:ff")
    if a.cmd == "play" and not 0 <= a.n <= 99999:
        ap.error("play: N must be 0..99999")
    if a.cmd == "play" and a.wait and a.file != "VOICE":
        ap.error("play: --wait only with voice")
    if a.cmd == "mp3bench" and not (0 <= a.n <= 99999 and
                                    (a.frames is None or 1 <= a.frames <= 3000)):
        ap.error("mp3bench: N 0..99999, FRAMES 1..3000")
    if a.cmd == "sbcbench" and not (a.frames is None or 1 <= a.frames <= 10000):
        ap.error("sbcbench: FRAMES 1..10000")
    if a.cmd == "sbcplay" and not (1 <= a.seconds <= 3600 and -1000 <= a.ppm <= 1000 and
                                   0 <= a.jitter <= 200 and 0 <= a.clip <= 9):
        ap.error("sbcplay: 1..3600 s, -1000..1000 ppm, jitter 0..200 ms, clip 0..9")
    if a.cmd == "keylog" and not 0 <= a.seconds <= 3600:
        ap.error("keylog seconds: 0..3600")
    if a.cmd == "tone" and not (20 <= a.hz <= 20000 and 1 <= a.ms <= 60000 and
                                (a.rate is None or 4000 <= a.rate <= 48000)):
        ap.error("tone: 20..20000 Hz, 1..60000 ms, rate 4000..48000")
    if a.cmd == "beep" and not 0 <= a.n <= 99:
        ap.error("beep: N 0..99")
    if a.cmd == "volume" and not 0 <= a.v <= 100:
        ap.error("volume: 0..100")
    if a.cmd == "bright" and bright_args(a.words) is None:
        ap.error("bright: 1..15, auto [on|off], night 1..15 or times HHMM HHMM")
    if a.cmd == "colour" and colour_args(a.words) is None:
        ap.error("colour: [hour|minute] auto|RRGGBB|0..6 (a number alone sets the hour)")
    if a.cmd == "settings" and (a.action == "load") != (a.hex is not None):
        ap.error("settings: load needs the record as hex (from 'settings dump'); the others "
                 "take no more words")
    if a.cmd == "settings" and a.hex is not None and not settings_hex_ok(a.hex):
        ap.error("settings load: HEX is whole bytes of hex digits, at most 120 bytes")
    if a.cmd == "vis" and vis_args(a.words) is None:
        ap.error("vis: [0..11] [rainbow|clock]")
    if a.cmd == "face" and face_args(a.words) is None:
        ap.error("face: nothing, 0..5, or night on|off")
    if a.cmd == "audio" and a.what not in ([], ["stop"], ["dump"], ["pa", "17"], ["pa", "24"]):
        ap.error("audio: nothing, stop, dump, pa 17 or pa 24")
    if a.cmd == "clock" and a.words not in ([], ["240"], ["120"], ["boot", "240"],
                                            ["boot", "120"]):
        ap.error("clock: nothing, 240, 120, boot 240 or boot 120")
    if a.cmd == "alarm":
        try:
            alarm_words(a.words + (["--stock-year"] if a.stock_year else []))
        except (ValueError, IndexError):
            ap.error("alarm: nothing; set N HH:MM DAYS SOUND VOL [SNOOZE TIMES] (N 1..10, DAYS "
                     "every|weekdays|weekend|once|0..127, SOUND 0..32, VOL 0..100, SNOOZE 0..60, "
                     "TIMES 0..15); off N; ring N; clear N; stop; snooze; sounds; holiday "
                     "[YYYY-MM-DD YYYY-MM-DD [N[,N...]|all|12] | off]; rtc [HH:MM [--stock-year] | off]")
    try:
        link = Link(a.port, a.baud, a.verbose)
    except (OSError, Fail) as e:
        print(f"tbx: {e}", file=sys.stderr)
        return 1
    try:
        if a.cmd == "time-sync":
            return cmd_time_sync(link, a.timeout)
        if a.cmd == "gettime":
            return cmd_gettime(link, a.timeout)
        if a.cmd == "status":
            return cmd_status(link, a.timeout)
        if a.cmd == "keylog":
            return cmd_keylog(link, a.timeout, a.seconds)
        if a.cmd == "files":
            return cmd_files(link, a.timeout)
        if a.cmd == "play":
            return cmd_play(link, a.timeout, a.file, a.n, a.wait)
        if a.cmd == "mode":
            return cmd_mode(link, a.timeout, a.name)
        if a.cmd == "settings":
            if a.action == "dump":
                return cmd_settings_dump(link, a.timeout)
            if a.action == "load":
                return cmd_settings_load(link, a.timeout, a.hex)
            return cmd_settings(link, a.timeout, a.action == "reset")
        if a.cmd == "musicdisp":
            return cmd_line_reply(link, a.timeout, ("@@TBX MUSICDISP " + (a.what or "").upper()).rstrip(),
                                  "@@MUSICDISP")
        if a.cmd == "vis":
            return cmd_line_reply(link, a.timeout, ("@@TBX VIS " + vis_args(a.words)).rstrip(), "@@VIS")
        if a.cmd == "face":
            return cmd_line_reply(link, a.timeout, ("@@TBX FACE " + face_args(a.words)).rstrip(), "@@FACE")
        if a.cmd == "loudness":
            return cmd_line_reply(link, a.timeout, ("@@TBX LOUDNESS " + (a.what or "").upper()).rstrip(),
                                  "@@LOUDNESS")
        if a.cmd == "autoconn":
            return cmd_line_reply(link, a.timeout, ("@@TBX AUTOCONN " + (a.what or "").upper()).rstrip(),
                                  "@@AUTOCONN")
        if a.cmd == "tone":
            return cmd_tone(link, a.timeout, a.hz, a.ms, a.rate)
        if a.cmd == "beep":
            return cmd_beep(link, a.timeout, a.n)
        if a.cmd == "volume":
            return cmd_volume(link, a.timeout, a.v)
        if a.cmd == "audio":
            return cmd_audio(link, a.timeout, a.what)
        if a.cmd == "clock":
            return cmd_clock(link, a.timeout, a.words)
        if a.cmd == "keyclick":
            return cmd_keyclick(link, a.timeout, a.on)
        if a.cmd == "effect":
            return cmd_effect(link, a.timeout, a.name)
        if a.cmd == "info":
            return cmd_info(link, a.timeout)
        if a.cmd == "bright":
            return cmd_display(link, a.timeout, "BRIGHT", bright_args(a.words))
        if a.cmd == "hour12":
            return cmd_display(link, a.timeout, "HOUR12", a.on)
        if a.cmd == "colour":
            return cmd_display(link, a.timeout, "COLOUR", colour_args(a.words))
        if a.cmd == "font":
            return cmd_display(link, a.timeout, "FONT", "" if a.n is None else a.n)
        if a.cmd == "anim":
            return cmd_display(link, a.timeout, "ANIM", a.dir)
        if a.cmd == "power":
            return cmd_line_reply(link, a.timeout, "@@TBX POWER " + a.what.upper(), "@@POWER")
        if a.cmd == "slot":
            return cmd_slot(link, a.timeout, a.what, a.yes)
        if a.cmd == "alarm":
            return cmd_alarm(link, a.timeout, a.words + (["--stock-year"] if a.stock_year else []))
        if a.cmd == "mp3bench":
            return cmd_mp3bench(link, a.timeout, a.n, a.frames)
        if a.cmd == "btdump":
            return cmd_btdump(link, a.timeout)
        if a.cmd == "sbcbench":
            return cmd_sbcbench(link, a.timeout, a.frames)
        if a.cmd == "sbcplay":
            return cmd_sbcplay(link, a.timeout, a.seconds, a.ppm, a.jitter, a.clip)
        if a.cmd == "screenslice":
            return cmd_screenslice(link, a.timeout, a.on)
        if a.cmd == "loopgap":
            return cmd_loopgap(link, a.timeout, a.reset == "reset")
        if a.cmd == "own":
            return cmd_own(link, a.timeout, a)
        if a.cmd == "bt":
            if a.bt_cmd == "init":
                return cmd_bt_init(link, a.timeout)
            if a.bt_cmd == "off":
                return cmd_bt_off(link, a.timeout)
            if a.bt_cmd == "stats":
                return cmd_bt_stats(link, a.timeout)
            if a.bt_cmd == "cmd":
                return cmd_bt_cmd(link, a.timeout, a.words)
            if a.bt_cmd == "peek":
                return cmd_bt_peek(link, a.timeout, a)
            if a.bt_cmd == "preset":
                return cmd_bt_preset(link, a.timeout, a.which)
            if a.bt_cmd == "on":
                return cmd_bt_on(link, a.timeout)
            if a.bt_cmd == "status":
                return cmd_bt_status(link, a.timeout)
            if a.bt_cmd == "pair":
                return cmd_bt_pair(link, a.timeout, a.seconds)
            if a.bt_cmd == "forget":
                return cmd_bt_forget(link, a.timeout)
            if a.bt_cmd == "disconnect":
                return cmd_bt_disconnect(link, a.timeout)
            if a.bt_cmd == "newaddr":
                return cmd_bt_newaddr(link, a.timeout)
            if a.bt_cmd == "erasekeys":
                return cmd_bt_erasekeys(link, a.timeout)
            if a.bt_cmd == "connect":
                return cmd_bt_connect(link, a.timeout, a.addr)
            if a.bt_cmd == "trace":
                return cmd_bt_trace(link, a.timeout, a.on)
            if a.bt_cmd == "hold":
                return cmd_bt_hold(link, a.timeout, a.on)
            if a.bt_cmd == "avrcp":
                return cmd_bt_avrcp(link, a.timeout, a.op)
            if a.bt_cmd == "reconnect":
                return cmd_bt_reconnect(link, a.timeout)
            if a.bt_cmd == "le":
                return cmd_bt_le(link, a.timeout)
            return cmd_bt_probe(link, a.timeout, a.out)
        follow(link, a.seconds)
        return 0
    except Fail as e:
        print(f"tbx: {e}", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        return 0
    finally:
        link.close()


if __name__ == "__main__":
    sys.exit(main())
