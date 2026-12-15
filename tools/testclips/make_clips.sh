#!/usr/bin/env bash
# 產生燒機測試用的 10 題預錄問題（台灣口音女聲，稍慢），轉成工牌錄音格式：16 kHz、單聲道、μ-law。
# 只在 GitHub Actions 上跑（需要 edge-tts、ffmpeg、faster-whisper 和網路）。
# 產出：out/q01.ulaw … q10.ulaw，和 out/transcripts.txt（用 Whisper 聽一次，確認聽得懂）。
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
mkdir -p out
i=0
while IFS= read -r line || [ -n "$line" ]; do
  [ -z "$line" ] && continue
  i=$((i + 1)); n=$(printf %02d "$i")
  edge-tts --voice zh-TW-HsiaoChenNeural --rate=-10% --text "$line" --write-media "out/q$n.mp3"
  ffmpeg -nostdin -loglevel error -y -i "out/q$n.mp3" \
    -af "adelay=300,apad=pad_dur=0.6,loudnorm=I=-18:TP=-2" -ar 16000 -ac 1 -c:a pcm_mulaw -f mulaw "out/q$n.ulaw"
  ffmpeg -nostdin -loglevel error -y -f mulaw -ar 16000 -ac 1 -i "out/q$n.ulaw" "out/q$n.check.wav"
done < "$here/questions.txt"
python3 - <<'PY'
import glob, wave
import numpy as np
from faster_whisper import WhisperModel
def load(p):  # 自己讀 WAV，不經過 PyAV
    with wave.open(p) as w:
        return np.frombuffer(w.readframes(w.getnframes()), dtype=np.int16).astype(np.float32) / 32768.0
m = WhisperModel("small", device="cpu", compute_type="int8")
with open("out/transcripts.txt", "w", encoding="utf-8") as f:
    for p in sorted(glob.glob("out/q*.check.wav")):
        segs, _ = m.transcribe(load(p), language="zh", beam_size=5)
        f.write(p.split("/")[-1][:3] + " " + "".join(s.text for s in segs).strip() + "\n")
print(open("out/transcripts.txt", encoding="utf-8").read())
PY
rm -f out/*.check.wav out/*.mp3
ls -l out
