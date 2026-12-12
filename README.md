# Track Fly display for the Waveshare ESP32-S3-Touch-LCD-3.49

<img src="media/in-hand.gif" alt="The Track Fly display in hand: a Roon track, the touch controls, and skipping to the next track" width="440">

Firmware that turns the [Waveshare ESP32-S3-Touch-LCD-3.49](https://www.waveshare.com/esp32-s3-touch-lcd-3.49.htm) (a 640×172 touch bar with a battery) into a now-playing display for your Mac.

It reads the feed of **[Track Fly](https://trackfly.stream)**, a free macOS menu bar app that turns what is playing in Apple Music, Spotify, Roon and Plex into one JSON feed on your local network. You need Track Fly running on a Mac on the same network.

**Website and downloads: [trackfly.stream](https://trackfly.stream)** · Ready-made firmware: [trackfly.stream/firmware](https://trackfly.stream/firmware/)

### Track Fly displays

| Display | Board | Screen | Repository |
|---|---|---|---|
| Touch bar | Waveshare ESP32-S3-Touch-LCD-3.49 | 640×172 colour touch, battery | [track-fly-waveshare](https://github.com/cryptooth/track-fly-waveshare) |
| OLED | ESP32-C3 SuperMini | 3.12" 256×64 SSD1322, 4 keys | [track-fly-oled](https://github.com/cryptooth/track-fly-oled) |
| TFT, CYD, Track Fly mini | ESP32-C3, ESP32-2432S028, Wemos D1 mini | 2.4"/2.8" colour touch, 0.96" 128×64 OLED | [track-fly-displays](https://github.com/cryptooth/track-fly-displays) |

| Nothing playing | Playing | Controls |
|---|---|---|
| ![Clock when nothing plays](media/clock.jpg) | ![A Roon track with album, artist and progress](media/playing.jpg) | ![Previous, play/pause and next](media/controls.jpg) |

## What it does

- **Now playing:** title, artist and album, with the source, Roon zone or player, place in the album or queue, and progress.
- **Album cover** full height on the left (Settings: Cover; Track Fly 1.11.3 or Server 1.2.8 sends it at the screen's size).
- **One tap for controls:** previous, play/pause, next, and a row of dots that becomes the volume.
- **Follows a room:** pick a Roon zone or a player on the screen or on its web page, or let it show whatever plays.
- **A clock when nothing plays,** a night mode, and it turns the picture when you flip it over (motion sensor).
- **Sleeps on battery:** after a few idle minutes it goes dark and checks every two minutes whether music is back. Plugged into a computer it stays awake; on a USB wall charger the board cannot tell, so turn sleep off in its settings.
- **Finds the Mac by itself:** if the Mac's address changes, it looks for Track Fly on the network (`_trackfly._tcp`).
- **Updates in one click:** Track Fly fetches new firmware from trackfly.stream and offers it to every display it sees. You can also upload a `.bin` on the display's own web page.
- **Set up from your phone** with a QR code. No app, no cloud, no account. Later, the info page (hold the screen) shows a QR code that opens the display's settings page.

## Install

The easiest way is a ready-made image from [trackfly.stream/firmware](https://trackfly.stream/firmware/):

- **First install over USB:** write `trackfly_ekran-<version>-full-usb.bin` at offset `0x0`, for example with
  `esptool.py --chip esp32s3 write_flash 0x0 trackfly_ekran-<version>-full-usb.bin`
- **Later versions:** Track Fly offers them by itself, or upload `trackfly_ekran-<version>.bin` on the display's page (`http://track-fly-xxxx.local`, Firmware).

Or build it yourself (below).

## First setup

1. Power on. The screen shows a QR code and the network `TRACK-FLY-XXXX` (password `trackfly`; XXXX is the end of the MAC address).
2. Scan the QR code with your phone, or join that network yourself. The setup page opens (otherwise go to `192.168.4.1`).
3. Pick your home network, type its password, check the Track Fly address, and press Save.
4. After it connects, its settings page is at `http://track-fly-xxxx.local` (same 4 characters).

Have a Mac with Track Fly 1.9 or newer? Skip the phone: Track Fly finds the display over Bluetooth and shows "New display found" in its menu. Pick your network, type the password once, and Track Fly sends it along with its own address.

On battery: after fitting the battery, connect USB once to wake the board; after that it runs on the battery. Long-press PWR to turn it on.

## Controls

| | short press | long press |
|---|---|---|
| BOOT | brightness (25/50/75/100%); two quick presses: play/pause | 3 s: WiFi setup mode |
| PWR | screen on/off; two quick presses: VU meter on/off | 2 s: power off (on battery) |

Touch: one tap opens the control layer (it ignores touches for its first 0.5 s and closes 6 s after the last touch). In it, the top corners `<` `>` switch what to follow (Auto, Roon zones, sources); the left, middle and right thirds are previous, play/pause and next; drag along the bottom row of dots for volume. Hold 1.5 s on the normal screen for info and settings: swipe left and right through Info, Display (brightness, colours, scroll speed, orientation), Show · Track (source, zone, position, album, progress, time, VU meter), Show · Screen (battery as dots or percent, clock, news) and Night & power (night hours, dim or dark, sleep on battery). A tap changes a setting at once; DONE, or 30 s without a touch, closes it and saves. The address, name, password, news feed and time zone stay on the web page.

## VU meter

<img src="media/vu.svg" alt="Twelve columns of dots from 63 Hz to 10 kHz with an orange peak on each" width="640">

Press PWR twice (or tick "VU meter" on the display's page) and, while music plays, the screen becomes a 12-band spectrum: 2/3-octave bands from 63 Hz to 10 kHz, lit dots climbing from the bottom, and an orange peak per band that holds for a moment and falls. The top line keeps the title and artist.

- **It listens to the room.** The sound comes from the board's own microphone (ES7210), not from the music's signal, so voices and other sounds move it too, and how far the display sits from the speakers matters.
- **It sets its own level.** A reference follows the loudest moments and drifts down about 1 dB a second, so the meter fills its height at any volume. Very low bass is weak: the microphones hear little below about 100 Hz.
- **It is quick.** 20 ms blocks, a 1024-point FFT and about 30 frames a second: a few hundredths of a second from sound to screen.
- **Only while it shows.** The microphone and codec are on only while the meter is on screen, and switched off 10 s after.

## Build

The sketch is in [`trackfly_ekran/`](trackfly_ekran). With [arduino-cli](https://arduino.github.io/arduino-cli/) and the ESP32 core installed:

```bash
cd trackfly_ekran
./build_firmware.sh          # firmware/trackfly_ekran-<ver>.bin (web update) and -full-usb.bin
./build_firmware.sh upload   # also flashes over USB
```

The script fetches LVGL 9.5.0 and Arduino_GFX 1.6.4 into `~/Library/Caches/trackfly_ekran-libs` and builds for ESP32-S3 with 16 MB flash, OPI PSRAM and the `app3M_fat9M_16MB` partition scheme (see `FQBN` in the script). It is written for macOS; on Linux, change the cache and esptool paths.

Waveshare sells two revisions of this board, and their pin maps differ. The pins are in `user_config.h`; check them against your board's schematic.

## How it talks to Track Fly

The display polls `http://<mac>:8765/now` and gets JSON like this:

```json
{ "state": "playing", "source": "roon", "zone": "Living Room",
  "title": "Wish You Were Here", "artist": "Pink Floyd", "album": "Wish You Were Here",
  "position": 61.2, "duration": 334.7, "progress": 0.18 }
```

Controls go to `/control?action=playpause|next|prev|volume&value=40`. The full field list is on [trackfly.stream](https://trackfly.stream/#fields). The same feed works for Home Assistant, an LED matrix, e-ink, a stream overlay or a script.

<img src="media/feed.gif" alt="One feed, many readers: an ESP32 display, a home automation card, a stream overlay and a script update together" width="640">

## Credits

- Thanks to **Jay Vasquez**, who found why a first USB install left some boards on a screen of random pixels: the image asked for QIO 80 MHz flash. Since 0.10.7 it is DIO 40 MHz.
- Board support (`i2c_bsp.*`, `user_config.h`) is based on Waveshare's examples for this board.
- Microphone: Espressif's [esp_codec_dev](https://components.espressif.com/components/espressif/esp_codec_dev) (Apache 2.0) and `codec_board` (Espressif MIT), as shipped in Waveshare's audio example, in `trackfly_ekran/src/`.
- [LVGL](https://lvgl.io) and [Arduino_GFX](https://github.com/moononournation/Arduino_GFX) for drawing, [ArduinoJson](https://arduinojson.org) (MIT, included as a single header) for the feed.
- Fonts: [Kode Mono](https://github.com/isaozler/kode-mono) (SIL Open Font License), converted with lv_font_conv.

## License

MIT, see [LICENSE](LICENSE). ArduinoJson, LVGL, Arduino_GFX and the Espressif codec code in `trackfly_ekran/src/` keep their own licenses (each folder has its LICENSE), and the Kode Mono fonts are under the SIL Open Font License.

Not affiliated with Waveshare, Apple, Spotify, Roon Labs or Plex.
