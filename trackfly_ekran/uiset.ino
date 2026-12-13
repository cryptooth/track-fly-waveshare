// Info + settings on the device itself. Hold the screen for 2 s to open it.
// Swipe left / right for the pages, tap a choice to change it (it applies at once),
// DONE in the top right or 30 s without a touch closes it and saves.
//
//   ┌───────────────────────────────────────────────────────────────┐
//   │ SETTINGS  ·  DISPLAY                                     DONE │
//   │ BRIGHTNESS    ● 25%      50%       75%       100%             │
//   │ COLOURS         TRACK FLY ● GREEN  AMBER     WHITE            │
//   │ ...                                                           │
//   │                            ● ○ ○ ○                            │  <- page dots
//   └───────────────────────────────────────────────────────────────┘
//
// Lives after ui.ino in the sketch, so it uses ui.ino's palette, helpers and state.
// Feed address, name, password, news address, time zone, firmware and reset stay on
// the web page: they need a keyboard or are too easy to hit by accident.

#define SET_PAGES    5
#define SET_IDLE_MS  30000
#define SET_ROW_Y    42       // first row
#define SET_ROW_H    27
#define SET_SEG_X0   190      // choices start here...
#define SET_SEG_X1   624      // ...and end here
#define SET_SWIPE    60       // px sideways that count as a swipe

enum SetAct : uint8_t {
  SA_BRIGHT, SA_OLED, SA_SPEED, SA_ROT, SA_SHOW, SA_VU, SA_NEWS,
  SA_NIGHT, SA_NFROM, SA_NTO, SA_NMODE, SA_SLEEP, SA_BATSTYLE, SA_ART, SA_ARTTINT
};
struct SetHit { int16_t x, y, w, h; uint8_t act; int16_t val; };

static lv_obj_t *setPanel, *setPage, *setTitle, *setDone, *setDots[SET_PAGES], *setInfo;
// setOpen is declared in ui.ino (its touch handler needs it)
static uint8_t setPg = 0;
static uint32_t setOpenedAt = 0, setUntil = 0;
static bool setDirty = false;
static SetHit setHits[24];
static int setHitN = 0;

static const char *const SET_NAMES[SET_PAGES] = {"INFO", "DISPLAY", "SHOW  \xC2\xB7  TRACK", "SHOW  \xC2\xB7  SCREEN", "NIGHT  \xC2\xB7  POWER"};

static void setAddHit(int x, int y, int w, int h, uint8_t act, int val) {
  if (setHitN < (int)(sizeof setHits / sizeof setHits[0])) setHits[setHitN++] = SetHit{(int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h, act, (int16_t)val};
}

static lv_obj_t *setLabel(const char *t, int x, int y, lv_color_t c) {
  lv_obj_t *l = mkLabel(setPage, &tf_font_small, c);
  lv_label_set_text(l, t);
  lv_obj_set_pos(l, x, y);
  return l;
}

// One row: a name on the left, then the choices side by side. The chosen one is
// bright with the orange dot in front of it, the others dim.
static void setRow(int row, const char *name, const char *const *opts, int n, int chosen, uint8_t act, const int *vals = nullptr) {
  int y = SET_ROW_Y + row * SET_ROW_H;
  setLabel(name, 20, y, C_DIM);
  int w = (SET_SEG_X1 - SET_SEG_X0) / n;
  for (int i = 0; i < n; i++) {
    int x = SET_SEG_X0 + i * w;
    bool on = i == chosen;
    if (on) lv_obj_set_pos(mkDot(setPage, 7, C_OR), x, y + 8);
    setLabel(opts[i], x + 14, y, on ? C_TX : C_DIM);
    setAddHit(x - 4, y - 3, w, SET_ROW_H, act, vals ? vals[i] : i);
  }
}

// A time with < > on either side: the left half of it steps back, the right half on.
static void setStepper(int x, int y, int w, int minutes, uint8_t act) {
  char b[24];
  snprintf(b, sizeof b, "<  %02d:%02d  >", minutes / 60, minutes % 60);
  setLabel(b, x, y, C_TX);
  setAddHit(x - 10, y - 3, w / 2, SET_ROW_H, act, -1);
  setAddHit(x - 10 + w / 2, y - 3, w / 2, SET_ROW_H, act, 1);
}

// One on/off cell of the SHOW page: a dot (orange = on) and its name.
static void setToggle(int col, int row, const char *name, bool on, uint8_t act, int val, bool usable = true) {
  int x = 20 + col * 206, y = 46 + row * 34;
  lv_obj_t *d = mkDot(setPage, 10, on ? C_OR : C_SLOT);
  lv_obj_set_pos(d, x, y + 6);
  setLabel(name, x + 22, y, on ? C_TX : C_DIM);
  if (usable) setAddHit(x - 8, y - 6, 206, 34, act, val);
}

static String setInfoText() {
  String s;
  s += "web      http://" + cfg.name + ".local\n";
  s += "wifi     " + WiFi.SSID() + "  " + String(WiFi.RSSI()) + " dBm\n";
  s += "feed     " + feedBase() + "\n";
  s += "follow   " + targetLabel() + "\n";
  s += "battery  " + String(batteryVolts, 2) + " V  " + String(batteryPct) + "%" + (batteryCharging ? "  charging" : "");
  return s;
}

static void setBuild() {
  lv_obj_clean(setPage);
  setHitN = 0;
  setInfo = nullptr;
  String t = String(setPg == 0 ? "" : "SETTINGS  \xC2\xB7  ") + SET_NAMES[setPg];
  if (setPg == 0) t += "  \xC2\xB7  V" FW_VERSION;
  lv_label_set_text(setTitle, t.c_str());
  for (int i = 0; i < SET_PAGES; i++) {
    bool on = i == setPg;
    lv_obj_set_size(setDots[i], on ? 8 : 6, on ? 8 : 6);
    lv_obj_set_style_bg_color(setDots[i], on ? C_OR : C_SLOT, 0);
    lv_obj_set_pos(setDots[i], 320 - SET_PAGES * 8 + i * 16 + (on ? 0 : 1), on ? 157 : 158);
  }

  if (setPg == 0) {
    setInfo = mkLabel(setPage, &tf_font_small, C_TX);
    lv_obj_set_style_text_line_space(setInfo, 2, 0);
    lv_obj_set_pos(setInfo, 20, 38);
    lv_label_set_text(setInfo, setInfoText().c_str());
    // Top right: a QR code of the web page (scan it with a phone to change settings),
    // the address under it. By IP: phones do not all resolve .local names.
    String ip = WiFi.localIP().toString();
    String url = "http://" + ip + "/";
    lv_obj_t *qr = lv_qrcode_create(setPage);
    lv_qrcode_set_size(qr, 92);
    lv_qrcode_set_dark_color(qr, C_BG);
    lv_qrcode_set_light_color(qr, C_TX);
    lv_obj_set_style_border_color(qr, C_TX, 0);
    lv_obj_set_style_border_width(qr, 4, 0);
    lv_qrcode_update(qr, url.c_str(), url.length());
    lv_obj_set_pos(qr, 640 - 20 - 100, 34);
    lv_obj_t *ipl = mkLabel(setPage, &tf_font_small, C_DIM);
    lv_label_set_text(ipl, ip.c_str());
    lv_obj_set_width(ipl, 160);
    lv_obj_set_style_text_align(ipl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(ipl, 640 - 20 - 50 - 80, 136);
  } else if (setPg == 1) {
    static const char *const OPT_BR[] = {"25%", "50%", "75%", "100%"};
    static const char *const OPT_OL[] = {"TRACK FLY", "GREEN", "AMBER", "WHITE"};
    static const char *const OPT_SP[] = {"SLOW", "NORMAL", "FAST", "OFF"};
    static const char *const OPT_RO[] = {"AUTO", "NORMAL", "FLIPPED"};
    static const int OPT_ROV[] = {2, 0, 1};
    setRow(0, "BRIGHTNESS", OPT_BR, 4, cfg.bright, SA_BRIGHT);
    setRow(1, "COLOURS", OPT_OL, 4, cfg.oled, SA_OLED);
    setRow(2, "SCROLL", OPT_SP, 4, cfg.speed, SA_SPEED);
    setRow(3, "TURN", OPT_RO, 3, cfg.rotate == 2 ? 0 : cfg.rotate == 0 ? 1 : 2, SA_ROT, OPT_ROV);
  } else if (setPg == 2) {
    // top line (each part on its own), then the track
    setToggle(0, 0, "SOURCE", cfg.show & SHOW_SOURCE, SA_SHOW, SHOW_SOURCE);
    setToggle(1, 0, "ZONE", cfg.show & SHOW_ZONE, SA_SHOW, SHOW_ZONE);
    setToggle(2, 0, "POSITION", cfg.show & SHOW_POS, SA_SHOW, SHOW_POS);
    setToggle(0, 1, "ALBUM", cfg.show & SHOW_ALBUM, SA_SHOW, SHOW_ALBUM);
    setToggle(1, 1, "PROGRESS", cfg.show & SHOW_DOTS, SA_SHOW, SHOW_DOTS);
    setToggle(2, 1, "TIME", cfg.show & SHOW_TIME, SA_SHOW, SHOW_TIME);
    setToggle(0, 2, "VU METER", cfg.vu, SA_VU, 0);
    setToggle(1, 2, "COVER", cfg.art, SA_ART, 0);
    setToggle(2, 2, "TINTED COVER", cfg.artTint, SA_ARTTINT, 0);
  } else if (setPg == 3) {
    static const char *const OPT_BS[] = {"DOTS", "PERCENT"};
    setToggle(0, 0, "BATTERY", cfg.show & SHOW_BATTERY, SA_SHOW, SHOW_BATTERY);
    setToggle(1, 0, "CLOCK", cfg.show & SHOW_CLOCK, SA_SHOW, SHOW_CLOCK);
    bool feed = cfg.newsUrl.length();
    setToggle(2, 0, feed ? "NEWS" : "NEWS: SET ON WEB", cfg.newsOn && feed, SA_NEWS, 0, feed);
    setRow(3, "BATTERY AS", OPT_BS, 2, cfg.batStyle, SA_BATSTYLE);
  } else {
    static const char *const OPT_OF[] = {"OFF", "ON"};
    static const char *const OPT_NM[] = {"DIM", "DARK"};
    static const char *const OPT_SL[] = {"OFF", "2M", "5M", "15M", "30M", "60M"};
    static const int OPT_SLV[] = {0, 2, 5, 15, 30, 60};
    setRow(0, "NIGHT MODE", OPT_OF, 2, cfg.night ? 1 : 0, SA_NIGHT);
    int y = SET_ROW_Y + SET_ROW_H;
    setLabel("NIGHT HOURS", 20, y, C_DIM);
    setStepper(SET_SEG_X0 + 14, y, 200, cfg.nightFrom, SA_NFROM);
    setLabel("-", SET_SEG_X0 + 200, y, C_DIM);
    setStepper(SET_SEG_X0 + 232, y, 200, cfg.nightTo, SA_NTO);
    setRow(2, "AT NIGHT", OPT_NM, 2, cfg.nightMode, SA_NMODE);
    int s = 0;
    if (cfg.sleep) { s = 2; for (int i = 1; i < 6; i++) if (OPT_SLV[i] == cfg.sleepMin) s = i; }
    setRow(3, "BATT. SLEEP", OPT_SL, 6, s, SA_SLEEP, OPT_SLV);
  }
}

static void setGo(int pg, int dir) {
  setPg = pg;
  setBuild();
  // the new page slides in from the side it came from
  lv_obj_set_x(setPage, dir * 50);
  lv_obj_set_style_opa(setPage, 0, 0);
  lv_anim_t a;
  lv_anim_init(&a);
  lv_anim_set_var(&a, setPage);
  lv_anim_set_values(&a, dir * 50, 0);
  lv_anim_set_duration(&a, 220);
  lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
  lv_anim_set_exec_cb(&a, [](void *o, int32_t v) {
    lv_obj_set_x((lv_obj_t *)o, v);
    lv_obj_set_style_opa((lv_obj_t *)o, 255 - abs(v) * 5, 0);
  });
  lv_anim_start(&a);
}

void setShow(bool on) {
  if (on == setOpen) return;
  setOpen = on;
  if (on) {
    setOpenedAt = millis();
    setUntil = setOpenedAt + SET_IDLE_MS;
    if (ctrlOpen) ctrlShow(false);
    setPg = 0;
    setBuild();
    lv_obj_set_x(setPage, 0);
    lv_obj_set_style_opa(setPage, 255, 0);
    lv_obj_remove_flag(setPanel, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(setPanel, LV_OBJ_FLAG_HIDDEN);
    if (setDirty) { settingsSave(); setDirty = false; }
  }
}

static void setDo(uint8_t act, int val) {
  switch (act) {
    case SA_BRIGHT: cfg.bright = val; backlightApply(); break;
    case SA_OLED:   cfg.oled = val; uiApplyTheme(); uiApplySettings(); break;
    case SA_SPEED:  cfg.speed = val; uiApplySettings(); break;
    case SA_ROT: {
      cfg.rotate = val;
      bool f = cfg.rotate == 1;
      if (cfg.rotate != 2 && f != cfg.flip) { cfg.flip = f; hwApplyRotation(); }
      break;
    }
    case SA_SHOW:   cfg.show ^= val; uiApplySettings(); break;
    case SA_VU:     cfg.vu = !cfg.vu; break;
    case SA_NEWS:   cfg.newsOn = !cfg.newsOn && cfg.newsUrl.length(); newsRefresh(); break;
    case SA_NIGHT:  cfg.night = val == 1; break;
    case SA_NFROM:  cfg.nightFrom = (cfg.nightFrom / 30 * 30 + val * 30 + 1440) % 1440; break;
    case SA_NTO:    cfg.nightTo = (cfg.nightTo / 30 * 30 + val * 30 + 1440) % 1440; break;
    case SA_NMODE:  cfg.nightMode = val; break;
    case SA_BATSTYLE: cfg.batStyle = val; uiApplySettings(); break;
    case SA_ART:    cfg.art = !cfg.art; uiApplySettings(); feedKick(); break;
    case SA_ARTTINT: cfg.artTint = !cfg.artTint; artRetint(); break;
    case SA_SLEEP:
      cfg.sleep = val > 0;
      if (val > 0) cfg.sleepMin = val;
      break;
  }
  setDirty = true;
  setBuild();
}

// Touches while the panel is open (screenEvent in ui.ino hands them over).
void setTouch(lv_event_code_t code, uint32_t pressedAt, lv_point_t from, lv_point_t to) {
  if (code != LV_EVENT_RELEASED) return;
  if (pressedAt < setOpenedAt + 50) return;           // the hold that opened it
  uint32_t now = millis();
  if (now - pressedAt < CTRL_MIN_MS) return;          // a brush, not a tap
  setUntil = now + SET_IDLE_MS;
  int dx = to.x - from.x, dy = to.y - from.y;
  if (abs(dx) > SET_SWIPE && abs(dx) > abs(dy)) {      // swipe: next / previous page
    int dir = dx < 0 ? 1 : -1;
    int pg = setPg + dir;
    if (pg >= 0 && pg < SET_PAGES) setGo(pg, dir);
    return;
  }
  if (abs(dx) > 20 || abs(dy) > 20) return;            // a drag that went nowhere
  if (from.y < 36 && from.x > 500) { flash(setDone); setShow(false); return; }
  for (int i = 0; i < setHitN; i++) {
    const SetHit &h = setHits[i];
    if (from.x >= h.x && from.x < h.x + h.w && from.y >= h.y && from.y < h.y + h.h) { setDo(h.act, h.val); return; }
  }
}

void setLoop() {
  if (!setOpen) return;
  if (millis() > setUntil) { setShow(false); return; }
  static uint32_t last = 0;
  if (setInfo && millis() - last > 1000) {             // live battery / wifi on the info page
    last = millis();
    String s = setInfoText();
    if (s != lv_label_get_text(setInfo)) lv_label_set_text(setInfo, s.c_str());
  }
}

void buildSettings() {
  setPanel = lv_obj_create(scrMain);
  lv_obj_remove_style_all(setPanel);
  lv_obj_set_size(setPanel, 640, 172);
  lv_obj_set_style_bg_color(setPanel, C_BG, 0);
  lv_obj_set_style_bg_opa(setPanel, LV_OPA_COVER, 0);
  lv_obj_remove_flag(setPanel, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_remove_flag(setPanel, LV_OBJ_FLAG_SCROLLABLE);

  setTitle = mkLabel(setPanel, &tf_font_small, C_DIM);
  lv_obj_set_pos(setTitle, 20, 10);
  setDone = mkLabel(setPanel, &tf_font_small, C_OR);
  lv_label_set_text(setDone, "DONE");
  lv_obj_set_pos(setDone, 640 - 20 - 40, 10);
  for (int i = 0; i < SET_PAGES; i++) setDots[i] = mkDot(setPanel, 6, C_SLOT);

  setPage = lv_obj_create(setPanel);
  lv_obj_remove_style_all(setPage);
  lv_obj_set_size(setPage, 640, 172);
  lv_obj_remove_flag(setPage, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_remove_flag(setPage, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(setPanel, LV_OBJ_FLAG_HIDDEN);
}
