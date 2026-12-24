#!/usr/bin/env python3
"""Makes the house menu's voice clips. Runs on a PC, never on the router.

Usage: make_voice.py <clips.txt> <voice> <output folder>
Writes <name>.sln per clip: raw 16-bit little-endian mono, 8000 Hz, 300-3400 Hz.

Needs: Python 3.12, sox (made with SoX_ng 14.7.0) and, in a fresh environment:
  pip install torch==2.7.1 --index-url https://download.pytorch.org/whl/cpu
  pip install kokoro==0.9.4 misaki==0.9.4 numpy==2.5.5
  pip install https://github.com/explosion/spacy-models/releases/download/en_core_web_sm-3.8.0/en_core_web_sm-3.8.0-py3-none-any.whl
The first run downloads the model Kokoro-82M v1.0 at the revision REVISION below;
after that HF_HUB_OFFLINE=1 works.

Whole sentences are spoken as they are. Short clips (numbers, "and", "hours",
openings) are cut out of whole sentences with the model's word times, because
the model speaks single words badly.
"""
import os, re, subprocess, sys
# the same sums in the same order each run, else samples differ by one step
os.environ["MKL_CBWR"] = "AVX2"
import numpy as np
import torch
from huggingface_hub import hf_hub_download
from kokoro import KModel, KPipeline

REPO, REVISION = "hexgrad/Kokoro-82M", "f3ff3571791e39611d31c381e3a41a3af07b4987"

RATE, MODEL_RATE, SPEED, SEED = 8000, 24000, 0.95, 0
TARGET_DB = -19.0        # speech level of every clip, dBFS
PEAK = 10 ** (-3.05 / 20)
FADE_MS = 5
MIN_S = 0.16             # shorter clips are padded with silence

# How the model should say what clips.txt writes
# ("ninety-nine" came out like "nine to nine"; "star to" like "start")
SPOKEN = [("PIN", "pin"), ("4G", "four gee"), ("ninety-nine", "ninety nine"),
          ("press star to", "press star, to"), ("Press star to", "Press star, to")]

# Sentences that can follow other speech in one prompt: 250 ms in front
FOLLOWS = {"stale", "fibre_is_up", "fibre_is_down", "no_data", "lte_carries",
           "lte_no_data", "lte_ready", "lte_broken", "sms_broken", "no_status",
           "menu_restart", "menu_plain", "bye"}
# Cut clips that begin a sentence: 250 ms in front
OPENINGS = {"fibre_up", "fibre_down", "restart", "router_started"}

# Outcomes end a sentence. The comma gives a real pause before them, so that the
# word before doesn't stick to the cut ("night worked" was heard as "to work").
OUTCOME = ["The modem restart, two days ago, {}", "As for the modem restart, {}",
           "The restart, by the way, {}"]
SINGULAR = ["We kept that {} back.", "Not that {} before.", "At the next {} we left."]

# Short clips: sentences to cut them from. {} is the clip's own words.
# The tone fits the place of use: only the outcomes and "before_start" end a sentence.
CARRIERS = {
    "fibre_up": ["{} for two days.", "{} since Tuesday.", "{} for ten days."],
    "fibre_down": ["{} for two days.", "{} since Tuesday.", "{} for ten days."],
    "for": ["Fibre has been up {} two days.", "Fibre has been down {} ten days.",
            "It was up {} two hours."],
    "before_start": ["Fibre has been down {}"],
    "restart": ["{} ten minutes ago worked.", "{} two days ago failed.",
                "{} twenty hours ago worked."],
    "router_started": ["{} two days ago.", "{} ten minutes ago.", "{} twenty hours ago."],
    "ago": ["The modem restart ten minutes {} worked.", "It was two days {} today.",
            "The router started two hours {} today."],
    "worked": OUTCOME,
    "worked_no_lte": OUTCOME,
    "worked_no_sms": OUTCOME,
    "worked_neither": OUTCOME,
    "failed": OUTCOME,
    "not_done": OUTCOME,
    "less_than_a_minute": ["The modem restart {} ago worked.", "Fibre has been down for {}.",
                           "The router started {} ago."],
    # a comma or a "t" in front of "more": "for more" left the vowel of "for" behind
    "over_99_days": ["As for the wait, {}.", "I would say that, {}.", "If you ask about it, {}."],
    # "and", "minute", "hours": after a stop or a comma, so nothing sticks in front
    "and": ["It took eight, {} ten minutes.", "It took a minute {} ten seconds.",
            "We waited one week {} two days."],
    "minute": ["At the next {} to go.", "At the next {} tick.", "At the next {} by the clock."],
    "minutes": ["It was ten {} ago today.", "We had two {} before that.",
                "It took eight {} and then stopped."],
    "hour": SINGULAR,
    "hours": ["We took {} to do it."],
    "day": SINGULAR,
    "days": ["It was two {} ago today.", "It took ten {} and then stopped.",
             "We had five {} before that."],
}
NUMBER_CARRIERS = ["It took {} days to finish.", "It was about {} days ago.",
                   "We had about {} boxes there.", "It was about {} pounds."]
# "took five", "took forty" left the "k" of "took" in front
CARRIERS["n5"] = CARRIERS["n40"] = NUMBER_CARRIERS[1:]


def read_clips(path):
    with open(path, encoding="utf-8") as f:
        return [line.rstrip("\n").split("|", 1) for line in f if line.strip()]


def spoken(text):
    for a, b in SPOKEN:
        text = text.replace(a, b)
    return text


def letters(text):
    return re.sub(r"[^a-z0-9]", "", text.lower())


pipes, said = {}, {}


def fetch(name):
    """A file of the model repository, always from the same revision."""
    return hf_hub_download(REPO, name, revision=REVISION)


def say(voice, text):
    """One sentence as 8 kHz phone-band sound, and its word times."""
    if text not in said:
        lang = voice[0]
        if lang not in pipes:
            model = KModel(repo_id=REPO, config=fetch("config.json"), model=fetch("kokoro-v1_0.pth"))
            pipes[lang] = KPipeline(lang_code=lang, repo_id=REPO, model=model.eval())
        path = fetch("voices/%s.pt" % voice)
        torch.manual_seed(SEED)
        audio, words, off = [], [], 0.0
        for r in pipes[lang](text, voice=path, speed=SPEED):
            a = r.audio.numpy().astype(np.float32)
            words += [(t.text, off + t.start_ts, off + t.end_ts)
                      for t in r.tokens or [] if t.start_ts is not None and t.end_ts is not None]
            audio.append(a)
            off += len(a) / MODEL_RATE
        raw = ["-t", "f32", "-c", "1"]
        out = subprocess.run(["sox", "-D"] + raw + ["-r", str(MODEL_RATE), "-"] + raw +
                             ["-r", str(RATE), "-", "sinc", "300-3400"],
                             input=np.concatenate(audio).tobytes(), check=True,
                             stdout=subprocess.PIPE).stdout
        said[text] = (np.frombuffer(out, np.float32).astype(np.float64), words)
    return said[text]


def rms(a):
    return float(np.sqrt(np.mean(a * a))) if len(a) else 0.0


def speech_rms(a):
    """RMS of the 20 ms frames that are within 20 dB of the loudest one."""
    n = RATE // 50
    p = np.array([np.mean(a[i:i + n] ** 2) for i in range(0, max(1, len(a) - n + 1), n // 2)])
    return float(np.sqrt(np.mean(p[p > p.max() / 100])))


def db(x, ref=1.0):
    return 20 * np.log10(max(x, 1e-9) / ref)


def quiet_spot(a, ref, t, before, after):
    """The quietest 8 ms near time t (seconds); slightly prefers to stay near t."""
    half = RATE * 4 // 1000
    mid = int(t * RATE)
    best = None
    for i in range(max(0, mid - int(before * RATE)), min(len(a), mid + int(after * RATE)) + 1, 4):
        level = db(rms(a[max(0, i - half): i + half]), ref)
        cost = max(level, -50.0) + 100 * abs(i - mid) / RATE
        if best is None or cost < best[0]:
            best = (cost, i, level)
    return best[1], best[2]


def find(words, phrase):
    want = letters(phrase)
    for i in range(len(words)):
        got = ""
        for j in range(i, len(words)):
            got += letters(words[j][0])
            if got == want:
                return i, j
            if not want.startswith(got):
                break
    sys.exit("'%s' not found in the carrier words %s" % (phrase, [w[0] for w in words]))


def trim(a, ref, keep_ms, floor_db=-40.0):
    """Cuts the silence at both ends, keeping keep_ms of it."""
    n = RATE * 5 // 1000
    loud = [i for i in range(0, len(a), n) if db(rms(a[i:i + n]), ref) > floor_db]
    if not loud:
        sys.exit("a clip is silent")
    k = RATE * keep_ms // 1000
    return a[max(0, loud[0] - k): loud[-1] + n + k]


def drop_leftover(a, ref):
    """For a word that starts with a vowel, l, m, n, r or w: drops hiss in front of
    it, a bit of the word before ("restart worked" was heard as "to work")."""
    n = RATE // 100
    frames = [a[i:i + n] for i in range(0, min(len(a), 20 * n) - n + 1, n)]
    hiss = [np.count_nonzero(np.diff(np.signbit(f))) > 0.3 * n for f in frames]
    level = [db(rms(f), ref) for f in frames]
    for i in range(len(frames) - 2):
        if not any(hiss[i:i + 3]) and min(level[i:i + 3]) > -28:
            if any(h and v > -30 for h, v in zip(hiss[:i], level[:i])):
                return a[i * n:]
            break
    return a


def cut(voice, name, text):
    """The best of a few cuts. Returns sound, levels at its two ends (dB), whether
    hiss was removed, carrier."""
    found = []
    for carrier in CARRIERS.get(name, NUMBER_CARRIERS):
        sentence = carrier.format(text)
        sentence = sentence[0].upper() + sentence[1:]
        a, words = say(voice, sentence)
        i, j = find(words, text)
        ref = speech_rms(a)
        if i == 0:     # first words: nothing to separate from
            start, ls = 0, -99.0
        else:
            start, ls = quiet_spot(a, ref, words[i][1], 0.07, 0.025)
        if j + 1 >= len(words) or not letters(words[j + 1][0]):   # last words
            end, le = min(len(a), int(words[j][2] * RATE) + RATE // 5), -99.0
        else:
            end, le = quiet_spot(a, ref, words[j][2], 0.025, 0.07)
        c = trim(a[start:end], ref, 10)
        whole_start = len(c)
        if text[0] in "aeiouwlmnr" or text.startswith("hour"):
            c = drop_leftover(c, ref)
        # how loud the clip is where it really begins and ends, before the fades
        edges = db(rms(c[:64]), ref), db(rms(c[-64:]), ref)
        dropped = len(c) < whole_start
        if dropped:     # it now starts in the middle of sound: fade in slower
            c = c.copy()
            c[:96] *= np.linspace(0, 1, 96)
        found.append((max(ls, le), edges, dropped, c, sentence))
    # a much shorter cut than the others has lost a sound
    usual = np.median([len(f[3]) for f in found])
    best = min((f for f in found if len(f[3]) >= 0.8 * usual), key=lambda f: f[0])
    return best[3], best[1], best[2], best[4]


def limit(c):
    """Lowers only the peaks, smoothly, over 4 ms."""
    over = np.abs(c) / PEAK
    if over.max() <= 1:
        return c
    n = RATE * 4 // 1000
    pad = np.pad(np.maximum(over, 1), n)
    hold = np.array([pad[i:i + 2 * n + 1].max() for i in range(len(c))])
    soft = np.convolve(np.pad(hold, n // 2, mode="edge"), np.ones(n + 1) / (n + 1), "valid")
    return c / soft[:len(c)]


def finish(c, name):
    """Fades, equal speech level, peak limit, the pauses around the clip."""
    c = c.copy()
    f = RATE * FADE_MS // 1000
    ramp = np.linspace(0, 1, f)
    c[:f] *= ramp
    c[-f:] *= ramp[::-1]
    # limiting a spiky clip also takes some loudness, so level and limit again
    for _ in range(4):
        c *= 10 ** (TARGET_DB / 20) / speech_rms(c)
        c = limit(c)
    lead = 0
    if name in OPENINGS or name in FOLLOWS:
        lead = RATE // 4
    c = np.concatenate([np.zeros(lead), c])
    short = int(MIN_S * RATE) - len(c)
    if short > 0:
        c = np.concatenate([np.zeros(short // 2), c, np.zeros(short - short // 2)])
    return np.round(c * 32767).astype("<i2")


def main():
    if len(sys.argv) != 4:
        sys.exit("usage: make_voice.py <clips.txt> <voice> <output folder>")
    clips, voice, out = read_clips(sys.argv[1]), sys.argv[2], sys.argv[3]
    torch.set_num_threads(1)
    torch.backends.mkldnn.enabled = False
    os.makedirs(out, exist_ok=True)
    total = 0
    for name, text in clips:
        text = spoken(text)
        cut_clip = name in CARRIERS or re.fullmatch(r"n\d+", name)
        if cut_clip:
            sound, edges, dropped, carrier = cut(voice, name, text)
            note = "edges %4.0f / %4.0f dB%s from: %s" % (edges + (" (hiss removed)" if dropped else "", carrier))
        else:
            a, _ = say(voice, text)
            sound = trim(a, speech_rms(a), 60)
            note = "whole"
        pcm = finish(sound, name)
        with open(os.path.join(out, name + ".sln"), "wb") as f:
            f.write(pcm.tobytes())
        total += 2 * len(pcm)
        print("%-20s %6.2f s  %s" % (name, len(pcm) / RATE, note), flush=True)
    print("%d clips, %d bytes" % (len(clips), total))


if __name__ == "__main__":
    main()
