<div align="center">

# 🥝 Kiwi: the tamagotchi that dies if you stop studying

**A pixel-art kiwi bird living on your desk whose life depends on one thing: you actually sitting down and studying.**

ESP32-C3 · 1.5" RGB OLED · one clicky key · a Lovable-built dashboard that knows your deadlines


</div>

---

## What it is

Kiwi lives in a little burrow on a 128×128 OLED on your desk. You can't feed him with a button. **The only way to keep him alive is to study.**

- 📅 **It knows what's coming.** The Kiwi dashboard reads your calendar (exams, assignments, lectures) and shows what's next, on the web and on the device.
- ⏱️ **You log study sessions** from your phone or laptop with a timer.
- 📸 **You have to prove it.** After each session you upload photos of your work. An AI judges whether the evidence is convincing.
- 🍽️ **Convincing evidence = Kiwi eats.** Weak evidence (a blank page, a random photo, five minutes of "studying" for a 2-hour claim) = he starves.
- 💀 **Miss your daily study goal and he dies.** He falls on his back, goes grey, and stays dead until you hatch a new egg. Dead kiwis go to the graveyard.

It's not your average digital pet. It's accountability you can see from across the room.

## How it works

```mermaid
flowchart LR
    A[📱 You: log a session + upload evidence] --> B[🌐 Kiwi dashboard<br/>built with Lovable]
    C[📅 Your calendar .ics feed] --> B
    B -->|AI judges evidence,<br/>updates health| D[(Pet state)]
    D -->|/api/public/device-state<br/>polled every 5 s| E[🥝 ESP32-C3 + OLED]
```

The device is just a window into Kiwi's world. All the rules (hunger, health, the daily goal, evidence judging) live on the server, so the device stays simple and anyone can also use Kiwi in the browser with no hardware at all.

---

## 🧰 What you need

### Electronics

| Part | Notes | ≈ Cost (USD) |
|---|---|---|
| **ESP32-C3 Super Mini** | Tiny ESP32 with USB-C and Wi-Fi. Any ESP32 works if you change the pins. | $3–5 |
| **Waveshare 1.5" RGB OLED** (SSD1351, 128×128, SPI) | The screen. Other SSD1351 128×128 modules work too. | $20–25 |
| **Kailh Box Jade switch** + any MX-compatible keycap | Pairing + navigation. Any MX-style switch works; Jade is just the loudest click. | $2–4 |
| **Passive buzzer** | Either a bare 2-pin **piezo** or a blue 3-pin **passive buzzer module**. Avoid listings with an ohm rating (16Ω/42Ω): those need a transistor. | $1–2 |
| Thin hookup wire (28–30 AWG silicone) | 18 AWG won't fit inside a small shell. | $5 |
| USB-C cable + any USB power brick | Kiwi lives plugged in on your desk. | — |

**Total: roughly $35–45**, plus filament for the enclosure.

### Tools

- Soldering iron + solder
- A 3D printer (or a friend / school makerspace with one)
- A computer with **[VS Code or Cursor](https://cursor.com) + the [PlatformIO](https://platformio.org) extension**
- Python 3 (only for the optional tools)

### Accounts

- A free account on the **Kiwi dashboard: [kiwigotchi.lovable.app](https://kiwigotchi.lovable.app)**
- Optional: your calendar's private iCal link (Google Calendar or your school's LMS) so Kiwi knows your deadlines

---

## 🔧 Build it

### 1. Wire it up

| OLED pin | ESP32-C3 Super Mini |
|---|---|
| VCC | 3.3V |
| GND | GND |
| DIN | GPIO 6 |
| CLK | GPIO 4 |
| CS | GPIO 7 |
| DC | GPIO 10 |
| RST | GPIO 3 |

| Other parts | ESP32-C3 Super Mini |
|---|---|
| Buzzer signal (`+` on a bare piezo, `I/O` on a module) | GPIO 5 |
| Buzzer `−` / `GND` | GND |
| Buzzer module `VCC` (3-pin modules only) | **3.3V** (not 5V, or it whines) |
| Key switch, leg 1 | GPIO 1 |
| Key switch, leg 2 | GND |

> ⚠️ Avoid GPIO 2, 8 and 9 on the C3 Super Mini: they affect boot (GPIO 9 is the BOOT button).

**Tip:** wire everything on a breadboard first and flash the firmware before you solder anything into the shell.

### 2. Flash the firmware

1. Clone this repo and open the folder in VS Code / Cursor with PlatformIO installed.
2. Open `src/config.h` and check the settings:
   - `BUZZER_ACTIVE_LOW`: `1` for a blue 3-pin buzzer module (LOW = sounding), `0` for a bare 2-pin piezo
   - `VOLUME`: 0–100 (firmware default is `10`)
   - `API_BASE`: leave as is to use the hosted Kiwi dashboard (`https://kiwigotchi.lovable.app/api/public`)
3. Plug in the board and click **Upload** (or run `pio run -t upload`).
   - Upload won't connect? Hold **BOOT** on the board while plugging it in, then upload again.
4. Open the serial monitor (`pio device monitor`) to watch Kiwi boot.

### 3. Connect it to Wi-Fi

On first boot the screen says **"Connect your phone to Wi-Fi: Kiwi-Setup"**.

1. On your phone, join the **Kiwi-Setup** Wi-Fi network.
2. A setup page opens. Pick your Wi-Fi and enter the password.
3. Kiwi reboots and connects.

> Wi-Fi keeps dropping? The C3 Super Mini has a weak antenna; the firmware already lowers its transmit power to fix this. Keep it within reasonable range of your router.

### 4. Make your account and pair your Kiwi

1. Sign up at **[kiwigotchi.lovable.app](https://kiwigotchi.lovable.app)**.
2. Set your **daily study goal** and your **timezone**.
3. (Optional) Paste your calendar's **private iCal link** in Settings:
   - Google Calendar → ⚙️ Settings → your calendar → *Integrate calendar* → **Secret address in iCal format**
   - Most school LMS calendars (D2L, Canvas, Moodle) have a **Subscribe / iCal** link too
   - Treat that link like a password: anyone with it can read your calendar.
4. On the device, **hold the key for 3 seconds**. A 6-character pairing code appears.
5. On the dashboard, go to **Devices → Pair a device** and type the code.

Kiwi hatches. Don't let him die.

### 5. Design your enclosure (the creative part 🎨)

**This is where you make it yours.** There's no official case on purpose: the egg, the cabinet, the creature, the vibe is up to you.

**Hard requirements**

- **Screen window:** measure your OLED module (or use the manufacturer's dimension drawing). Leave a bezel over the module edges so only the glass shows.
- **Key switch cutout:** **14.0 × 14.0 mm square**, with the plate about **1.5 mm thick** around it so the switch clips snap in. Thicker? Thin the area around the hole from the inside.
- **USB-C access** for power (and for reflashing later).
- **Sound hole** of a few mm near the buzzer.
- **Mounting:** M2 screws, heat-set inserts, or a snug press-fit pocket for the OLED; double-sided foam tape is fine for the ESP32.

**Ideas to steal**

- 🥚 Classic tamagotchi egg with a lanyard loop (it's USB-powered, but it looks the part)
- 🕹️ Mini arcade cabinet with the key as the "start" button
- 🏡 A tiny house or burrow mound, with the screen as the window into Kiwi's home
- 🖥️ A retro desk monitor (CRT-style shell) on a little stand
- 🌱 Planter-style base with fake moss around the screen

**Print tips:** PLA is fine. 0.2 mm layers. Print the front face down for a clean finish around the screen. Do a quick test print of just the key cutout and screen window before printing the whole thing.

Share your design! Open a pull request with your STL/STEP files in `cad/<your-name>/` and a photo.

---

## 🎮 Using Kiwi

| Key | Action |
|---|---|
| Short press | Next screen: **Pet → Today → Next up → System** (then back to Pet). Ignored until the device is paired. On the pair screen, short press exits to Pet. |
| Hold 3 s (`LONG_PRESS_MS`) | Show the pairing code (**PAIR**) |
| Hold 10 s (`RESET_HOLD_MS`) | Wipe Wi-Fi credentials + device token and reboot into setup |

**On the dashboard:** start a session → study → stop → upload your evidence → Kiwi reacts on your desk within seconds.

| Kiwi looks… | Means |
|---|---|
| Hopping around, hearts | Happy, fed, you're on track |
| Hanging around the empty bowl, worm thought bubble | Hungry: go study |
| Green, shivering, sitting a lot | Sick: you're close to losing him |
| On his back, grey, halo | Dead. Hatch a new egg on the dashboard. |

---

## 🛠️ Extras

### Record the screen cleanly (no camera flicker)

Filming an OLED with a camera gives flicker and reflections. Instead, mirror the exact pixels to your computer:

```bash
pip3 install pyserial numpy opencv-python
brew install ffmpeg            # macOS, optional: records ProRes for editing
python3 tools/kiwi_capture.py  # close the PlatformIO serial monitor first
```

The script sends **`v`** to start the device mirror stream and **`x`** to stop it. A window shows the live screen, scaled up with crisp pixels. Press **r** to record, **s** for a screenshot, **q** to quit.

Turn a recording into a README-ready GIF:

```bash
ffmpeg -i kiwi_captures/kiwi_XXXX.mov -vf "fps=15,scale=512:-1:flags=neighbor,split[a][b];[a]palettegen[p];[b][p]paletteuse" docs/kiwi.gif
```

### Edit Kiwi's world

The background is real pixel art generated by `tools/make_world.py` (day, golden hour, night and the grey "dead" palette are all palette swaps of one image).

- Tweak the script and run `python3 tools/make_world.py`, **or**
- Open `assets/world/world_indexed.png` in Aseprite, edit it, then run
  `python3 tools/make_world.py --export assets/world/world_indexed.png`

Either way it regenerates `src/world_bg.h`.

### Use your own kiwi sprite sheet

The firmware ships with a simple built-in kiwi. To use a full animated sprite sheet:

1. Put a GIF sprite sheet at `assets/kiwi.gif` (see the clip table at the top of `tools/gif_to_sprites.py` for the expected animations).
2. Run `python3 tools/gif_to_sprites.py`. It generates `src/kiwi_sprites.h` and a preview contact sheet.
3. Rebuild and upload.

Only use art you made or have permission to use.

### Serial test commands

With the serial monitor open (close `kiwi_capture.py` first — the port can only be open once):

| Key | Action |
|---|---|
| `1` | walk |
| `2` | idle |
| `3` | hop |
| `4` | hops (multi) |
| `5` | look |
| `6` | forage |
| `7` | eat |
| `8` | drink |
| `9` | read |
| `a` | spin |
| `b` | nap |
| `c` | sit |
| `e` | dig |
| `o` | run off-screen |
| `w` | wave |
| `f` | play fed event |
| `r` | play reject event |
| `d` | death |
| `h` | hatch |
| `m` | cycle mood lock: server → happy → hungry → sick → dead → server |
| `t` | cycle time of day: day → golden → night → auto |
| `v` | start screen-mirror stream (KIWIFRM2) |
| `x` | stop screen-mirror stream |

Boot also prints `[crc] PASS` / `[crc] FAIL` for the mirror CRC-32 self-test.

---

## 🩺 Troubleshooting

| Problem | Fix |
|---|---|
| Screen stays black | Check CS/DC/RST wiring and that VCC is on **3.3V**. Watch the serial monitor for where boot stops. |
| Buzzer whines constantly | Flip `BUZZER_ACTIVE_LOW` in `src/config.h`. Power 3-pin modules from 3.3V. |
| Buzzer is way too loud | Lower `VOLUME` in `src/config.h`, or put a 100–220 Ω resistor in series. |
| Wi-Fi name shows garbage on the System screen | Hotspot names with curly apostrophes (`’`). Already handled by the firmware's text sanitizer; update to the latest version. |
| `API 404` on screen | The device can't find the dashboard. Check `API_BASE` in `src/config.h`. |
| "Next up" is empty | Add a calendar feed on the dashboard and press **Test feed**. |
| Kiwi seems stuck | The firmware has a watchdog that resets stuck animations; if it persists, open an issue with your serial log. |

---

## 🗂️ Repo layout

```
├── src/                  firmware (PlatformIO, Arduino framework)
│   ├── config.h          pins, API_BASE, volume, buzzer type
│   └── world_bg.h        generated background (don't hand-edit)
├── tools/
│   ├── make_world.py     generates the pixel-art world + palettes
│   ├── gif_to_sprites.py turns a GIF sprite sheet into firmware sprites
│   └── kiwi_capture.py   live screen mirror + recorder
├── assets/world/         world previews + editable indexed PNG
├── cad/                  community enclosure designs
├── docs/                 images for this README
└── platformio.ini
```

## 🙏 Credits

- Built by **[Izy](https://izyanali.com)**, an engineer-filmmaker. Follow the build on Instagram and YouTube.
- Dashboard built with **[Lovable](https://lovable.dev)**. Firmware built in **[Cursor](https://cursor.com)**.
- <!-- KIWI SPRITE CREDIT: if you have permission, write "Kiwi sprite art by milesartanddesign, used with permission." Otherwise delete this line. -->

## 📄 License

Code is released under the [MIT License](LICENSE). Art assets you add yourself stay yours; third-party sprite art is not covered by this license.
