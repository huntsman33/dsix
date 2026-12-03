# Voice recognition on the DSi: feasibility study

Question (Jack, 2026-12-03): can speech-to-text run locally on the DSi under dsix (2.6.14 uClinux, no MMU, ARM946E-S at 134 MHz,
no FPU, 16 MB RAM), with the acoustic model loaded from the SD card? PocketSphinx was the suggested engine.

## Answer in short

- **Command recognition: probably yes.** PocketSphinx in fixed-point mode with a small grammar (tens of words, "go forward ten
  meters" style) needs about **4 MB of heap** and an estimated **0.6 to 2x real time** on the DSi, depending on settings. With
  push-to-talk (hold a button, speak, release) a 2 s command would be recognised in roughly 1-4 s. This must be confirmed with one
  benchmark on the console before anything is built on it.
- **Free dictation (any English sentence): no, not on the DSi.** The general English language model alone is 26 MB, and the
  PC run with it peaked at **90 MB** of heap. That is for the cloud.
- **Always-on keyword spotting ("Hey DSi"): not with PocketSphinx.** Its keyword mode cost 2.5x the grammar mode in the test, which
  puts it at several times real time on the DSi, and it would keep the ARM9 busy all the time.
- **Recommendation:** a hybrid. On the DSi, a push-to-talk command grammar with PocketSphinx (launcher and shell commands, menu
  navigation, short CLI commands). For dictation into the Phase 5 Claude CLI, send the recording to a cloud speech-to-text service
  through dsget. First step: the console benchmark in [Next steps](#next-steps).

## What the DSi already has

From [DSI-NOTES.md](DSI-NOTES.md) section 7 and STAGE3.md (w95v-w96n, patches 0053-0071):

- **The microphone works.** The ARM7 reads the TSC2117 codec's ADC through `MICCNT`/`MICDATA` and the kernel offers capture on OSS
  `/dev/dsp`; Voice Memos (`dsmemo`) records WAV files with it. So no driver work is needed to start.
- Capture runs at **32728 samples/s only**, 16 bit mono. Speech models want 16 kHz (or 8 kHz), so the audio must be decimated:
  a low-pass filter and taking every other sample gives 16364 Hz, 2.3% off 16 kHz (see [Audio](#audio-path)).
- Quality issues already known: a remaining **whine**, and **FIFO overruns (small clicks/skips) while the ARM7 does SD
  transfers**. Recognition must not read the SD card while recording (load the model first), and the real fix is NDMA from the
  mic FIFO.
- RAM: `MemTotal` about 12.3 MB, **about 6.4 MB free with the desktop running**. No MMU means every allocation is one contiguous
  block rounded **up to a power of two**, so a 2.9 MB buffer needs a free 4 MB block (see [Memory](#memory)).
- Measured speed reference: BearSSL SHA-256 runs at 2192 KB/s on the console (`dsget -b`), about 60 cycles per byte. That is the
  calibration point used below for cache-friendly integer code.

## Measurements (PocketSphinx 5, on the PC)

Source: `cmusphinx/pocketsphinx` at f20ff1b (2026-08-30), built with `-DFIXED_POINT=ON` (the build option still exists and is
what the DSi needs: no floating point in the per-frame path). Model: the shipped US English model `en-us` (PTM: phonetically tied
mixtures, 6.4 MB on disk: `mdef` 2.9 MB, `sendump` 1.9 MB, `means` and `variances` 0.8 MB each). Test audio: PocketSphinx's own
`test/data/numbers.raw` (4.02 s, 16 kHz). Instruction counts from valgrind callgrind on x86-64, peak heap from valgrind massif.
"Decode" excludes start-up (measured separately on a 0.1 s file).

| Mode | Vocabulary | Result | Heap peak | Start-up | Decode, per second of audio |
|---|---|---|---|---|---|
| Grammar (JSGF `goforward.gram`), defaults | 18 words | "go forward ten meters" (correct) | 4.1 MB | 87 M instr | 83 M instr |
| Grammar, `-ds 2` (score every 2nd frame) | 18 words | same | 4.1 MB | 87 M | 62 M |
| Grammar, `-ds 2 -topn 2` | 18 words | same | 4.1 MB | 87 M | 52 M |
| Grammar, `-ds 3 -topn 2` | 18 words | same | 4.1 MB | 87 M | 44 M |
| Keyword spotting (`-kws`, "go forward", "backward") | 2 phrases | "go forward" (on goforward.raw) | 3.6 MB | 87 M | 223 M |
| Full English LM (`en-us.lm.bin` 26 MB, `cmudict` 3.2 MB) | ~130k words | — | **90 MB** | — | ~800 M |

Notes:

- With the full 3.2 MB dictionary loaded even the grammar run peaked at 19.8 MB. **The dictionary must be cut down to the words in
  the grammar** (a 18-line file here); that is what brings the heap to 4 MB.
- **69% of decode time is Gaussian scoring** (`ptm_mgau_frame_eval`); the front end (FFT, MFCC) is under 10%. So `-ds`/`-topn`
  and a cheaper acoustic model are the levers, not the signal processing.
- **Start-up is dominated by floating point**: 467,735 calls to `log()` (building log tables and converting model probabilities),
  about half of all start-up instructions, plus 19 M instructions to parse `mdef`. On the DSi `log()` is soft-float.
- The fixed-point build cross-compiled for ARMv5TE soft-float (`arm-linux-gnueabi-gcc -march=armv5te -mtune=arm946e-s`, static)
  ran correctly under qemu-arm and gave the same transcript. The library's code is **about 500 KB** (`size -t libpocketsphinx.a`).

## DSi estimates

PC instruction counts do not translate one-to-one. For this 32-bit integer code ARMv5 needs about 1.0-1.4 instructions per x86-64
instruction, and the ARM946E-S with a 4 KB data cache and slow main RAM needs about 1.5-2.5 cycles per instruction (SHA-256's
60 cycles/byte puts cache-friendly code near the low end; Gaussian scoring walks the model's means and is not cache-friendly).
Overall: **1.5x to 3.5x the x86 instruction count, in DSi cycles**, at 134 M cycles per second.

| Mode | DSi real-time factor (estimate) | A 2 s command takes |
|---|---|---|
| Grammar, defaults | 0.9 - 2.2x | 2 - 4.5 s |
| Grammar, `-ds 2 -topn 2` | 0.6 - 1.35x | 1.2 - 2.7 s |
| Grammar, `-ds 3 -topn 2` | 0.5 - 1.15x | 1 - 2.3 s |
| Keyword spotting, defaults | 2.5 - 5.8x | not usable always-on |

A cross-check from the literature: the original PocketSphinx paper (Huggins-Daines et al., ICASSP 2006) ran a **994-word** task at
**0.87x real time** on a 206 MHz StrongARM (also no FPU) with a semi-continuous model (one shared codebook of 256 Gaussians), at
13.95% word error rate. Fixed point gave the largest gain (2.7x); top-2 Gaussians, Viterbi-only search, frame downsampling and beam
tuning gave the rest. The DSi has 65% of that clock and a smaller cache, so a small grammar at about real time is consistent.

**Start-up** is the real problem if nothing is done: 467k soft-float `log()` calls at a few thousand cycles each is roughly
5-10 s, plus reading 6.4 MB from the SD card. Two fixes, either is enough:

1. Run the recogniser as a **resident daemon** started once (it loads the model once and then waits for audio on a socket), or
2. precompute the log tables and the converted model into files once and read them back (PocketSphinx already has `logmath_write`
   / `logmath_read`; the senone conversion would need a small patch).

## Memory

- 4 MB heap for a small grammar fits into the 6.4 MB that is free with the desktop running, but only just, and **the no-MMU
  allocator is the risk**: `mdef` (2.9 MB) is read in one piece, which needs a free **4 MB contiguous block**. After a while of
  desktop use the largest free block may be smaller (DOOM ran into this, see DSI-NOTES.md section 2).
- Ways to shrink it, in order of effort: start the recogniser early (daemon at boot) so the big blocks are taken while memory is
  unfragmented; read `mdef` in parts or keep only the triphones the grammar needs; use a smaller acoustic model (a semi-continuous
  model or a context-independent one: much less to score and a much smaller `mdef`, at some cost in accuracy).
- The model stays on the SD card (`/media/linux/...` in ROOTFS.IMG, or as a dspkg package); it is read into RAM at start-up.
  PocketSphinx could mmap model files, but uClinux can only map a file without copying from a ROM/romfs file system, not from ext2
  on the SD card, so it is a copy into RAM either way.

## Audio path

- Record from `/dev/dsp` at 32728 Hz, low-pass at about 7 kHz and take every other sample: 16364 Hz. Tell PocketSphinx
  `-samprate 16364`; the 2.3% frequency shift is small next to speaker differences (MLLR adaptation, which PocketSphinx supports,
  can absorb it and the DSi mic's colouring).
- Push-to-talk avoids the voice-activity problem and keeps the ARM9 free when no one is talking. Read nothing from the SD card
  while recording (the FIFO overruns).
- The known whine is narrow-band, so a notch filter before the front end is cheap; PocketSphinx's `-remove_noise yes` (already on
  in `en-us`) also helps.

## Realistic accuracy and vocabulary

- **Speaker-independent, push-to-talk, quiet room, a grammar of tens to a few hundred words: about 90-95% of commands right** is a
  reasonable expectation for this model class; the DSi mic quality and the 2.3% rate shift will cost a few points until a short
  adaptation (Jack reads 20-50 sentences once, MLLR) is done.
- Digits, letters (with a spelling alphabet), menu items, program names and a set of shell commands are realistic.
- Open dictation, long sentences, and anything needing a statistical language model are not.

## Other engines considered

| Engine | Verdict |
|---|---|
| **PocketSphinx 5** (fixed point, grammar mode) | Best fit: C, BSD licence, has a fixed-point build, made for exactly this class of CPU, grammars and keyword lists without training. Needs CMake 3.25 and C99; the build will be easier with the Phase 4 toolchain than with gcc 4.0.4. |
| **Template matching (DTW on MFCCs)**, speaker-dependent | Cheapest possible: Jack records each command 2-3 times, recognition compares against the recordings. Kilobytes of memory, far under real time. Works well for 10-30 commands and one speaker; the same idea let 2005-era DS games react to spoken names on a 67 MHz ARM9. A good fallback, or a first step, if PocketSphinx turns out too slow. |
| **Tiny neural keyword spotters** (TensorFlow Lite Micro "micro_speech", DS-CNN) | Models of tens of KB that run on microcontrollers, so an always-on wake word is possible in principle. But each word needs training data and training, TFLM is C++ (needs the Phase 4 toolchain or a hand port of the inference to C), and it only spots a fixed small set of words. Worth revisiting only if a wake word becomes a goal. |
| Vosk / Kaldi, Julius | Floating point and tens of MB of model; no. |
| Whisper (tiny: 39 M parameters), whisper.cpp | Far beyond 16 MB of RAM and the CPU; no. |
| Picovoice (Porcupine/Rhino) | Proprietary, no ARMv5 Linux build; no. |

## Cloud speech-to-text over dsget

- **Size:** 16 kHz 16-bit mono is 32 KB/s; a 5 s request is 160 KB. As 8 kHz mu-law (enough for most services) it is 8 KB/s, 40 KB.
- **Time:** dsget measured a new TLS handshake at 1.1-2.2 s and a resumed one at 0.05 s, and downloads at about 145 KB/s.
  Upload speed is not measured yet; at a similar rate a 5 s utterance costs about 0.3-1.1 s to send, so with the service's own
  processing a reply in **about 1.5-4 s** after release of the button, similar to local recognition, but with **full dictation
  quality**.
- **Needs:** Wi-Fi, an account and API key with a speech-to-text provider (several offer HTTPS endpoints that take a WAV upload),
  and POST plus a request body in dsget's `https.c` (the Claude CLI needs that anyway, DSGET.md says). Audio leaves the device.
- **The Claude API itself does not take audio** as far as could be found (text, images and PDFs), so dictation for the Claude CLI
  needs a separate speech-to-text service. Check again when Phase 5 starts.

## Recommendation

1. **Do a console benchmark first** (small, one evening of Jack's time): cross-build fixed-point PocketSphinx as a dspkg package
   with the `en-us` model, a cut-down dictionary and the `goforward` grammar; run it on a recorded memo with `-ds 2 -topn 2`; log
   start-up time, decode time and `memreport`. That replaces every estimate above with a measurement.
2. If decode is at or under about 1.5x real time: build **push-to-talk command recognition** as a resident daemon (`dsvoice`)
   that the desktop, the shell and the Claude CLI can ask for "one command from this grammar".
3. If it is too slow or memory does not fit: try a semi-continuous or context-independent model, else fall back to **DTW
   templates** for a fixed command set.
4. For **dictation into the Claude CLI**: cloud speech-to-text through dsget, once dsget can POST (Phase 5 work).
5. Skip always-on wake words for now (CPU, battery, and the ARM7 mic overruns).

Order relative to the plan: after Phase 4 (the modern toolchain makes the PocketSphinx build straightforward) and alongside or
after the Phase 5 Claude CLI.

## Next steps

- [ ] Phase 4 toolchain: cross-build PocketSphinx `-DFIXED_POINT=ON -DPS_THREAD_LOCAL_RNG=OFF` as a flat binary loaded into RAM.
- [ ] Package `en-us` + a grammar + trimmed dictionary as a dspkg package (model about 6.4 MB on the card).
- [ ] `dsvoice-bench`: decimate a `dsmemo` WAV to 16364 Hz, decode it, print start-up/decode times and memory.
- [ ] Measure upload speed with dsget once it can POST.

## Sources

- PocketSphinx source and model: https://github.com/cmusphinx/pocketsphinx (commit f20ff1b)
- D. Huggins-Daines et al., "PocketSphinx: A Free, Real-Time Continuous Speech Recognition System for Hand-Held Devices",
  ICASSP 2006: https://typeset.io/pdf/pocketsphinx-a-free-real-time-continuous-speech-recognition-1eowdrh4oo.pdf
- TensorFlow Lite Micro: https://arxiv.org/pdf/2010.08678
- On the Claude API and audio: https://iamtypist.dev/blog/can-claude-transcribe-audio
- dsix: [DSI-NOTES.md](DSI-NOTES.md) (sections 2 and 7), [DSGET.md](DSGET.md), STAGE3.md (w95v-w96n)
