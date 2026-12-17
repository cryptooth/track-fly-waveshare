// Shared types and function prototypes for the Track Fly display firmware.
#pragma once
#include <Arduino.h>
#include "lvgl.h"
#include <esp32s3/rom/tjpgd.h>   // JPEG decoder in ROM (art.ino)

// ---------- Settings (stored in NVS namespace "tfe") ----------
struct Settings {
  String feed    = "http://192.168.86.251:8765";  // Track Fly address (host:port)
  String primary  = "";              // name of the primary Track Fly (_trackfly._tcp); empty = learn it
  String zone    = "";              // ?zone= (Roon zone), empty = none
  String source  = "";              // &source= filter, empty = auto
  String name    = "";              // mDNS name -> http://<name>.local (default track-fly-<mac4>)
  String webPass = "";              // web UI password (user "admin"), empty = no password
  int32_t tz     = 10800;           // UTC offset in seconds (Turkey = +3)
  String  tzp    = "";              // POSIX TZ of a region (daylight saving); empty = fixed offset tz
  uint8_t bright = 3;               // brightness step 0..3
  bool flip      = false;           // rotated 180 degrees right now (set by `rotate`)
  uint8_t rotate = 2;               // 0 normal, 1 upside down, 2 auto (motion sensor)
  bool night     = false;           // night mode on
  uint16_t nightFrom = 23 * 60;     // minutes after midnight
  uint16_t nightTo   = 7 * 60;
  uint8_t nightMode  = 0;           // 0 dim to 10%, 1 dark (a touch lights it)
  bool sleep     = true;            // deep sleep on battery when nothing plays
  uint8_t sleepMin = 5;             // ...after this many idle minutes
  uint8_t speed  = 1;               // text scroll: 0 slow, 1 normal, 2 fast, 3 off (glide once, then …)
  uint16_t show  = 0xFFFF;          // SHOW_* bits: what the screen shows
  bool newsOn    = false;           // headlines along the bottom of the clock screen
  String newsUrl = "";              // RSS / Atom feed, read by Track Fly (/news)
  uint8_t newsN  = 10;              // how many headlines
  bool bootSnd   = true;            // short chime with the start-up animation
  bool vu        = false;           // the dot row is a VU meter (microphone) while music plays
  uint8_t oled   = 0;               // OLED mode: 0 off (Track Fly colours), 1 green, 2 amber, 3 white
  uint8_t batStyle = 0;             // battery in the top right: 0 five dots, 1 percent
  bool art       = true;            // album cover, full height on the left while music plays
  bool artTint   = false;           // in the OLED colours: the cover tinted to that colour (else real colours)
};

#define SHOW_ALBUM   0x01   // album after the artist
#define SHOW_SOURCE  0x02   // source name in the top line
#define SHOW_DOTS    0x04   // dot progress row
#define SHOW_TIME    0x08   // elapsed / total time
#define SHOW_BATTERY 0x10   // battery dots + percent
#define SHOW_CLOCK   0x20   // clock when idle; off = screen goes dark when nothing plays
#define SHOW_POS     0x40   // place on the album / in the playlist, in the top line
#define SHOW_ZONE    0x80   // Roon zone in the top line
#define SHOW_TOPLINE (SHOW_SOURCE | SHOW_ZONE | SHOW_POS)


// ---------- One reading of the /now feed ----------
struct NowPlaying {
  String state;          // playing | paused | stopped | not_running | "" (no data)
  String title, artist, album, text, source, zone, error;
  float position = 0;    // seconds, at rxMillis
  float duration = 0;    // seconds, 0 = unknown / stream
  int trackNumber = 0, trackCount = 0;   // place on the album
  String playlist;                       // playlist being played
  int queueIndex = 0, queueCount = 0;    // place in the playlist
  int queueRemaining = -1;               // tracks left in the queue (Roon), -1 unknown
  int volume = -1;                       // 0-100, -1 = no volume control
  String artwork;                        // artwork_url ('' = none yet)
  uint32_t rxMillis = 0;
  bool reachable = false;  // last fetch got an answer from Track Fly
};

// ---------- hw.ino ----------
void hwInit();
void hwApplyRotation();
void backlightApply();
void backlightSet(bool on);
bool backlightDark();             // backlight off right now (the UI draws black then)
void batteryUpdate();
void buttonsUpdate();
void powerOff();
void idleSleep(bool on);
void hwTick();
void backlightTest();
void deepSleepNow();
extern bool sleepWake;            // woke from deep sleep (button or timer): skip the start-up screens
extern bool quietWake;            // woke from deep sleep by the timer: screen stays dark unless music plays
bool nightNow();
extern int  batteryPct;
extern float batteryVolts;
extern bool batteryCharging;
extern bool usbPower;
extern bool screenOn;

// ---------- net.ino ----------
void netBegin();
void netLoop();
void startSetupPortal(const char *why);
bool wifiReady();
String feedBase();
void netSaveWifi(const String &ssid, const String &pass);

// ---------- ble.ino ----------
void bleStart();
void bleLoop();
bool bleActive();
void bleSetupPortal(const char *why);
void bleConnected();
String bleJoinProblem(const String &ssid);

// ---------- feed.ino ----------
void feedBegin();
void feedKick();
bool feedTake(NowPlaying &out, uint32_t &rev);
// What the display can follow (from Track Fly /zones): label + the source/zone to ask for.
struct Target { String label, source, zone; };
struct CtrlMsg { char action[12]; int value; };   // one queued /control request
int  feedTargets(Target *out, int max);
void feedControl(const char *action, int value = -1);   // queued, sent by the feed task
// Which Track Fly to read: the primary (cfg.primary at cfg.feed) or, while it is away, a backup.
struct TfFound { String name, base; };          // one Track Fly seen on the LAN
struct Pick { bool has = false, clearBackup = false; String feed, primary, backup, backupName, toast; };   // a search's verdict
String feedSaved();                             // the primary's address, "http://host:port"
String feedBackupName();                        // the Track Fly filling in; "" = on the primary
int  feedFound(TfFound *out, int max);          // what the last search found
void feedSearch();                              // search the LAN now (web page)
bool feedSearching();
void feedApplyDiscovery();                      // loop task: apply what a search decided
void feedChosen(const String &addr, const String &primary, bool hasPrimary);   // loop task
bool newsTake(String &text, uint32_t &rev);   // headlines as one line; rev changes when they do
String newsStatus();                          // for the web page
void newsRefresh();                           // read the feed again now (settings saved)                   // new Track Fly address found on the LAN

// ---------- art.ino ----------
#define ART_PX 172                // cover size: the screen's height
void artFetch(const String &url);         // feed task: fetch + decode when the cover changed
const uint16_t *artPixels(uint32_t &rev); // UI: RGB565 ART_PX x ART_PX, nullptr = none
void artRetint();                         // colour mode / tint changed: redraw the cover

// ---------- vu.ino ----------
void vuBegin();
void bootChime();                 // plays once, in the background (vu.ino)
void vuRun(bool on);             // microphone on/off (only while the meter is on screen)
#define VU_BANDS 12              // 2/3-octave bands, 63 Hz .. 10 kHz
float vuLevel();                 // 0..1, latest 20 ms block against the room's reference
float vuBandLevel(int band);     // 0..1 per band
bool vuActive();

// ---------- ui.ino ----------
void uiInit();
void uiLoop();
void uiShowMessage(const char *title, const char *line, const char *qr = nullptr);
void uiShowMain();
void uiToast(const String &s, uint32_t ms = 1800);
void uiShowInfo();
void uiApplySettings();
void uiApplyTheme();             // OLED mode colours (cfg.oled)
bool localNow(struct tm &t);     // false until NTP has set the clock

// ---------- settings (trackfly_ekran.ino) ----------
void settingsLoad();
void settingsSave();
String macSuffix();
