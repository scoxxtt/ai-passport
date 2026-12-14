# Easter-egg expression (quick up, down, up, down)

[简体中文](README.zh_CN.md)

While the badge is idle (dialogue box hidden, not recording or answering), pressing up,
down, up, down within 2 seconds plays the images in this folder. The volume ends where it
started. Pressing both keys at once can't work: all three keys share one analog pin, and a
held up key hides the down key. With no `order.txt` they play once in
filename order, 0.3 s each. With no images here the badge uses the built-in placeholder.

`order.txt` (optional): image numbers in play order; the part after `|` repeats until any
button is pressed. Example: `1234|45` plays 1 2 3 4, then 4 5 4 5 ... An optional line
`ms=300` sets the time per image in milliseconds. An optional line `fx=scan` adds a cyan
scanline overlay while the images play (off by default).

## Adding images on the GitHub website

1. Open this folder on the `gemini-chat` branch:
   https://github.com/scoxxtt/ai-passport/tree/gemini-chat/assets/easter_egg
2. Choose "Add file" → "Upload files".
3. Drop in up to 6 images named by number: `1.png`, `2.png`, `3.png`, and so on
   (png, jpg or webp, any size).
4. Keep "Commit directly to the gemini-chat branch" and choose "Commit changes".
5. Wait for the "Gemini chat firmware" run on the Actions tab to show a green check.
6. Flash https://github.com/scoxxtt/ai-passport/raw/ci-out/FoloToy-AI-Passport-full.bin
   and set up Wi-Fi again.

Uploading a file with the same name replaces it; deleting every image brings back the
placeholder. `tools/avatar/make_egg.py` converts the images during the build (same crop,
pixel style and scanlines as the idle frames).
