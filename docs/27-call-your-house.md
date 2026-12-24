# 27. Call your house: ring the SIM number, hear how it's doing, restart the modem

When the house drops off the internet while you're out, the router's web page, ssh and the mails all
need the internet. A phone call doesn't. So you ring the house, and the house answers.

> **About this copy:** the settings box (House → Settings, doc 21) and `house-notify` (doc 20:
> the state checks the voice reads, the mails and the texts) are the owner's own and aren't
> published. With only the published parts the menu should still answer (not tried), but people are
> added over ssh with `housecall admin set` (it reads the lines `id=` (empty for a new person), `name=`,
> `phones=` (commas between), `restart=` (0 or 1) and `pin=` from standard input), the voice can't read the fibre or 4G state, and
> no mail or text goes out.
>
> A SIM caller reaches the menu only if their number is on the mobile line's family list
> (7 to 20 characters: at least 7 digits, and a `+` only in front; up to 16 numbers):
> `uci add_list mobiletrunk.main.direct_allow=0700000001; uci commit mobiletrunk`

**Status on 2026-12-24: on the router, switched on, and used from a mobile phone over 4G.** You can
ring, enter your PIN and hear the status. The restart by phone is built but was never tried for real.

| Proven on the router (2026-12-24, calls over 4G) | Not proven yet, so don't count on it |
|---|---|
| The caller is known by their number; the right PIN opens the menu the first time | **A modem restart asked for by phone**, with its mail and the result by voice. Only tests on a PC |
| A wrong PIN is refused, and the right one still works in the same call | The lock after 5 wrong PINs, and its mail |
| The status is spoken and easy to understand | A held key: it may count twice and make a PIN wrong |
| Calls to the house phone (`1 0 0`) still work with the menu on | `880`, PIN and `#` typed in one go, without waiting for the voice |
| The history has every visit, right and wrong | A call from a phone that isn't on the list |
| The owner searched the logs, the call records and the settings for their PIN: it's in none of them | Two callers at once, and the menu from a SIP phone at home |

## 1. How to use it (for the family)

You need: your own phone (the one the owner put on the list for you) and your PIN.

1. Ring the house's SIM number.
2. When the ringing stops, **wait for the voice to say "Extension" and beep**. Keys pressed before
   that can be lost, and nothing tells you they were.
3. Press `8` `8` `0`. Start within 10 seconds of the voice starting, with less than 4 seconds between keys.
   If you're too slow, the house phone rings instead. After `880` you may hear the start of "Please
   hold..." first. That is normal.
4. "This is the house. Enter your PIN, then hash." Type your PIN, then `#`.
5. Listen: the voice says how the house is doing.
6. `*` says it again. `1` restarts the modem, if you're allowed to. Or hang up.
7. Changed your mind at the restart warning? Press `*` before typing any digit, or hang up. Nothing
   is restarted.

**Press each key briefly.** Don't hold it. Typed a wrong digit? Press `*` and start the PIN again.

**Restarting the modem** cuts 4G, calls and texts, usually for a minute or two. In rare cases the
modem doesn't come back. **Then somebody at home has to switch the router's power off and on** (a
restart from the web page or ssh is not enough), and until that happens you can't ring the house.
So the voice warns you and asks for your PIN a second time. It restarts after you hang up. Ring
again in about ten minutes to hear how it went.

Your PIN only works from your own phones. Three wrong PINs end the call. Five in a row, also across
several calls, lock you out for one hour.

## 2. What the voice says, and what it means

The voice is `af_heart`, a computer voice. Nothing is made up during the call: it plays short
recorded pieces. The facts come from checks the router runs every minute, so they can be a minute
old.

| You hear | It means |
|---|---|
| "Fibre has been up for two hours and ten minutes." | the fibre link is connected |
| "Fibre has been down for …" | it isn't |
| "Fibre has been down since before the router last started." | the router can't know how long: it has no battery clock |
| "Fibre is up." / "Fibre is down." | the length isn't known |
| "But it passes no data." | the fibre is connected, and nothing gets through |
| "The 4G backup is ready." / "The 4G backup isn't working." | said while the fibre is up. It can lag by about 11 minutes (doc 18 §2g) |
| "4G is carrying the house." | the fibre is down and the internet still works |
| "4G passes no data either." | the house is offline |
| "Texts aren't working." | said only when true |
| "The modem restart … ago worked." | or "…worked, but 4G wasn't back right after it" (or texts, or both), "failed" (also when nobody knows how it went, §3), "wasn't done". Said for 24 hours, also for a restart the router did by itself. A restart of the router forgets it |
| "The router started … ago" | said for 24 hours after a start. Usually that was a power cut |
| "Careful, this may be old." | the router's own check hasn't run for over 5 minutes |
| "I can't read how the house is doing." | the state files are missing or the fibre check didn't run |

Lengths are in minutes, then hours and minutes, then from 48 hours on in whole days.

Other things it says:

| You hear | Why |
|---|---|
| "This phone isn't set up for the menu." | the number belongs to nobody on the list, or to somebody with no PIN. The call ends |
| "The menu is locked. Try again later." | 5 wrong PINs in a row for you. The admin gets a mail when it happens |
| "That PIN is wrong. Try again, then press hash." | 3 tries per call |
| "You can't restart the modem." | your entry has no "May restart the modem" tick |
| "The modem was restarted less than fifteen minutes ago. Try again later." | one restart by phone per 15 minutes |
| "A restart is already waiting." | somebody asked and it hasn't finished |
| "That PIN is wrong. Nothing was restarted." | the second PIN was wrong |
| "Goodbye." | also after 10 seconds without a key (it repeats itself once first), and after 3 minutes in the menu |

## 3. What happens after you confirm a restart

The voice says: "I'll restart it when you hang up. The admin gets a mail about it, or a text if the
house is offline. You can also ring again in ten minutes, and I'll tell you how it went." Then
"Goodbye", and it hangs up.

1. The router waits until your call is over. If another call is on the SIM line, it tries again
   every 15 seconds for up to 5 minutes, then gives up. It never cuts a call.
2. It restarts the modem (`modem-restart`, doc 23), with your name as the reason.
3. It tells people:

| Outcome | Mail to the admin | Text to the alert phones, **only if the house is offline** |
|---|---|---|
| worked | yes, the usual restart mail | yes |
| failed, modem still there | yes | yes |
| failed, modem gone | yes | no: it couldn't be sent, and would arrive days late |
| cut off, or still running after 30 minutes: nobody knows how it went | yes, "Modem restart, asked by Anna: result not known" | yes |
| not done (modem missing, another restart running, calls for 5 minutes, menu stopped) | yes, "Modem not restarted" | yes (with the modem missing, it can only arrive later) |

A mail written while the house is offline waits on the router and goes out when the internet returns.
The text goes to the alert phones, not to whoever rang. It is sent only when there's no internet,
because sending a text can itself knock 4G out (doc 23 §9).

The 15 minutes count only restarts asked for by phone. The router's own automatic limit (3 a day,
doc 23 §4) doesn't stop a restart by phone.

## 4. Setting it up (owner)

### 4.1 Installing

Done on the router on 2026-12-24 for the first three parts. The repair in the fourth was copied in by
hand; its package isn't installed. For a rebuild, or another router:

Four parts change. House messaging isn't published. **Install the package and
modem recovery together:** without modem recovery the voice says nothing about a restart that worked, and the history can say
"worked" although 4G didn't come back. The fourth is a separate repair.

| Part | Why it's needed | Command, from the repo folder on the PC |
|---|---|---|
| Package `mobiletrunk` 2026.12.24-r1 | the menu program, its voice, number 880 | build with `sh trunk/build.sh`, then doc 15 step 6d (`apk add`, then `trunk-setup apply`) |
| House messaging (not published) | without the new `house-notify` the voice can't read the status; also the settings box | not in this copy |
| Modem recovery (`scripts/modemrecovery/`) | writes the restart's result, which the voice reads | `/usr/bin/scp -O -r scripts/modemrecovery root@<router>:/root/` then `/usr/bin/ssh root@<router> 'sh /root/modemrecovery/install.sh apply'` |
| `slic-fxs` 2026.10.11-r8, then `slic-asterisk-setup` | repairs how SIP phones dial numbers without `#` (§4.4) | doc 15 steps 5 and 6 |

Run `trunk-setup apply` **with no call active**: it restarts `mobiled` and `trunkd`.

`install.sh apply` restarts the web page's backend, so **everybody has to log in to LuCI again**.

`trunk-setup apply` refuses, and changes nothing, if `880` is already used in your own dialplan or if
an Asterisk module it needs is missing. It says which.

### 4.2 In the web page

Everything is under **House → Settings** (root, or a House login with the Admin profile).

1. Under **Mobile line**, put each person's mobile number into **Direct-dial family numbers**, then
   press **Save** at the bottom. For a number that isn't there the router doesn't pick up, the house
   phone just rings, so its owner can't reach the menu.
2. Under **Call your house**, press **Add a person**. Fill in:
   - **Name**: 1 to 24 letters, digits, spaces or hyphens. It appears in mails and the history.
   - **Phones**: one per line, at most 4. A mobile number (7 digits or more), or a house extension
     such as 201 for calls from inside. Extension 100, the phone on the router, can't be used: its
     keys reach programs only as sound.
   - **May restart the modem**: without it the person only hears the status.
   - **PIN** and **PIN again**: 6 to 8 digits. Not one digit repeated, not a run like 123456.
3. Press **Save this person**. It takes effect at once. The page can seem to stand still for a moment
   while the router stores it (not measured).
4. Press **Turn on** in the row **Phone menu**. It should say **On, and ready.**
5. Under **Texts**, check **Phones for texts when the house is offline**, and under **Email alerts**
   that mail is set up. The box warns you if either is missing.

Up to 8 people. A phone can belong to one person only. In the same box you can **Change** someone
(leave both PIN fields empty to keep the PIN), **Remove** them, **Unlock** a locked person, and read
**The last 20 events**. Setting a new PIN also unlocks.

A person without a PIN hears "This phone isn't set up for the menu". While **nobody** has a PIN, the
menu is closed and `880` rings the house phone.

### 4.3 Try it at home

Put a SIP phone's extension (say 201) into your **Phones**, then dial `880#` on it. Don't use the
router's own phone (100): it can reach the number, but its keys can't be read.

Set SIP phones to send keys as **RFC 4733** (also called RFC 2833), not "SIP INFO". SIP INFO puts
the keys, your PIN included, into SIP messages, which get copied to the PC while the SIP capture is
on (doc 12 §7.1).

### 4.4 The `#` repair

Up to `slic-fxs` 2026.10.11-r7, one dialplan rule cut the last digit off **any** number a SIP phone
sent without `#`: `880` arrived as `88`, and short emergency numbers arrived cut too. The router's
dialplan was repaired on 2026-12-24, so numbers work with or without `#`. That was read in the running
dialplan; no call from a SIP phone has tried it yet. A rebuilt router needs r8 (then run
`slic-asterisk-setup`), or the fault is back. The router's own phone was never affected.

### 4.5 Turning it off

- Web page: **Turn off** in the row **Phone menu**. `880` then rings the house phone. The people and
  their PINs stay.
- Over ssh: `housecall admin off` (and `housecall admin on` to bring it back).

### 4.6 Going back to the version before

Turning it off (§4.5) is enough to close the menu. These steps take the new parts out again. They
follow from the code; nobody has done them on the router. Do them in this order, over ssh, **with no
call active**.

1. Close the menu: `housecall admin off`.
2. Stop its program, and don't let it start again. Do this before the old package goes in: the old
   `trunk-setup` doesn't know `housecall`, so it would neither stop nor disable it.

   ```sh
   /etc/init.d/housecall stop; /etc/init.d/housecall disable
   ```

3. Install the old `mobiletrunk` package (2026.12.23-r4) as in doc 15 step 6d, then run its
   `trunk-setup apply`. It writes the dialplan without `880` and restarts `mobiled` and `trunkd`. The
   people and their PIN hashes stay in `/etc/housecall/people`; delete that file if you don't want to
   keep them.

Modem recovery and the `#` repair can stay: they don't need the menu.

## 5. When things are broken

None of this was tried with the menu on the router. It follows from the code, or from how phones
work.

| What's broken | What happens when you ring |
|---|---|
| Fibre and 4G data dead, but the modem still has signal | should still answer: a call doesn't use the data connection (not tried) |
| PC off | should still answer: no part of the menu runs on the PC (not tried) |
| Texts stuck | should still answer (not tried). If no text comes after a restart, ring again |
| Somebody is on the SIM line | busy tone (built that way, never tried with a real second caller) |
| Asterisk down | every caller is cut off at once: a listed phone is answered first, any other is hung up on. From reading the code, not tried |
| `trunkd` or `mobiled` down | it rings and nobody answers |
| Router off, or no power | the network says you can't be reached |
| Modem without signal, or stuck | the same. After about 1 hour of dead 4G the router restarts the modem by itself (doc 23 §4) |
| **Modem gone from USB**, for example after a failed restart | the same, and nothing brings it back but **switching the router's power off and on** |
| Text limit for the day reached | no text. The mail still comes once there's internet |
| The mobile line is paused (`mobiletrunk.main.enabled=0`) | nobody answers the SIM. `880` at home should still answer (not tried) |

The menu program (`housecall`) itself:

| Case | What happens |
|---|---|
| Stopped or crashed before your call | `880` rings the house phone |
| Frozen (running, but doing nothing) | noticed after 10 seconds, then `880` rings the house phone. A call that arrives within those 10 seconds, or is already in the menu, hears nothing for at most 240 seconds, then ends |
| Dies during your call | the call ends |
| Stops just after letting you in, before the connection | you are cut off, and the house phone doesn't ring |
| Two calls are already in the menu | a third rings the house phone. If two race for the last place, the second is cut off |

A restart you confirmed:

| Case | What happens |
|---|---|
| The menu program is stopped cleanly while the restart waits | not done; recorded, with mail and (if offline) text |
| It crashes or is killed while the restart waits | **no restart and no message** |
| `modem-restart` is killed, or hasn't ended after 30 minutes | it counts as failed: history, mail and (if offline) text, and the voice says "failed". If it does end later, its own mail comes, and the voice tells that result |
| `modem-restart` works but can't save its result | its own mail comes and the history says "worked". The voice says nothing about this restart |
| Stopped while `modem-restart` runs | the restart goes on and sends its own mail; the history gets no result. If `modem-restart` then answers "a call is up", nothing restarted, no message comes, and the 15-minute limit stays. That window is seconds, at most about 40 |

### 5.1 The list of people is damaged

The page then says "The list of people is damaged or not safe to use." and offers no way to add
anyone. `housecall admin get` over ssh prints the same line. Callers hear "This phone isn't set up
for the menu", or, after the menu program has read the file again, `880` rings the house phone.

"Not safe" also means the file isn't owned by root, or others may read it. Check that first:

```sh
ls -l /etc/housecall/people                      # expect -rw------- root root
chown root:root /etc/housecall/people
chmod 600 /etc/housecall/people
/etc/init.d/housecall reload
```

If the content is damaged, move the file aside and set the people up again in the web page:

```sh
mv /etc/housecall/people /etc/housecall/people.damaged-$(date +%Y%m%d-%H%M%S)
/etc/init.d/housecall reload
```

Or take it back out of a LuCI backup (copy the archive to `/root` first). **An old backup also brings
back people you have removed since, and old PINs.** Check the list afterwards.

```sh
tar -xzf /root/backup.tar.gz -C / etc/housecall/people
chown root:root /etc/housecall/people
chmod 600 /etc/housecall/people
/etc/init.d/housecall reload
```

A damaged `/etc/config/housemsg` or `/etc/config/mobiletrunk` closes the whole settings page, this
box included. The page names the file; repair it over ssh.

### 5.2 Before any OpenWrt upgrade

**Check this first.** OpenWrt's service manager, procd, got a change on 2026-10-18 ("service: clean
up descendant processes for non-jail instances") that is not in the 25.12.x the router runs. With it,
when a service's main program ends, everything that program started is killed too. Then stopping or
crashing `housecall` in the middle of a modem restart would **kill the restart half way**, and the
mail or text of a stop could be lost. On today's version the restart survives (read in procd's
source, not tried). If the new release has that change, this must be fixed before upgrading.

## 6. Who did what: history and logs

**The history** is the simplest: **The last 20 events** in the web page. The file behind it is
`/srv/log/mobiletrunk/house.csv`, one line per event. It has no header row; the column names are
`time,clock,person,phone,what,result`. A line:

```text
2026-12-24 18:02:11,ok,Anna,947XXXXXXXX,status,heard
```

`clock` is `ok`, or `unset` when the router's clock wasn't set yet (after a power cut). **It holds
full phone numbers**, so treat it like the call log. PINs never go in. It is cut to the newest 1000
lines when it passes 256 KiB. It is **not** in the LuCI backup, so don't count on it after a firmware
upgrade or a reset.

**The log** has the program's side of the story, with long numbers masked:

```sh
logread -e housecall                  # only the newest lines: older ones drop out of memory
grep housecall /srv/log/messages      # the saved log
grep . /srv/log/modem-restarts.log    # every modem restart
```

| Line | Meaning |
|---|---|
| `the menu is open` / `the menu is closed: off, or nobody has a PIN` | state after a start or a settings change |
| `call from ********001, Anna` | who got through to the menu |
| `call over: …` | why it ended |
| `restarting the modem, asked by phone: Anna` | the restart began |
| `restart put off, a call is up` | it will try again |
| `restart ok, asked by Anna` | how it ended |
| `the house is offline: a text is on its way` | the text was queued |
| `… is damaged or not safe to use: nobody gets in` | §5.1 |
| `voice clip … can't be used; it is left out` | a sound file is missing or broken |

**Is the menu open right now?** The program keeps a small file while it is:

```sh
cat /var/run/housecall/ready     # process number, running time in seconds, free places (0 to 2)
housecall admin get              # settings, people (no PINs), lock time left, last 20 events
```

No `ready` file means `880` rings the house phone. The program renews it every 4 seconds; one older
than 10 seconds counts as frozen.

For keys that don't arrive: the key reader's lines are in `mobiled`'s log, with the
digits replaced by `?`.

## 7. Limits and traps

- **A caller's number can be faked.** The family list only decides who is answered. The PIN is the
  real lock. It allows at most 120 guesses a day per person, and a mail goes out at each lock.
- **A restart of the router clears all locks** and the 15-minute limit: both are kept in memory.
- **The PINs are stored as salted hashes**, readable by root only (`/etc/housecall/people`). The LuCI
  backup includes that folder, and a 6-digit PIN can be worked out from its hash. Store backups like
  passwords.
- **Somebody who fakes your number can lock you out** for an hour. Unlock it in the web page, from
  home.
- **From a borrowed phone your PIN doesn't work**, unless the owner adds that phone to you.
- **Your call itself may stop the SIM's data.** If the call drops to 2G, the data stops while you talk
  (doc 18 §2d). With the fibre down the voice can then say "4G passes no data either" only
  because of your call. This follows from what is written there; it wasn't tried.
- Saving a contact as `<SIM number>,,880` to skip typing was not tried, and may press the keys before
  the beep.
- The voice clips are English only. Their licence is in `trunk/housecall/voice/LICENSE.md`.

## 8. Where the parts are

| Part | On the router |
|---|---|
| the program `housecall` (`trunk/housecall/`) | `/usr/sbin/housecall`, started by `/etc/init.d/housecall`, listening on 127.0.0.1:4583 only |
| number 880 | `/etc/asterisk/extensions_mobiletrunk.conf` |
| the voice | `/usr/share/housecall/` |
| on/off | `mobiletrunk.main.house_menu` (`1` = on; missing = off) |
| people and PIN hashes | `/etc/housecall/people` |
| running files: `ready`, wrong tries, last restart | `/var/run/housecall/` |
| history | `/srv/log/mobiletrunk/house.csv` |
| the settings box | House → Settings (doc 21) |

Tests run on the PC with stand-ins: the C tests in `trunk/tests/`. Asterisk on the
PC is older than the router's (22 against 23.1.0).

