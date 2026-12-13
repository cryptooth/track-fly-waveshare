// Album cover, full height on the left of the now-playing screen (Settings: Cover).
// Track Fly serves the cover at <feed>/artwork?... ("artwork_url" in /now); asked with
// &size=172 (Track Fly 1.11.3 / Server 1.2.8) it is a ~15 KB JPEG of our size, older
// versions send up to 640 px. It is decoded straight from the socket by the JPEG decoder
// in the S3's ROM (TJpgDec, scales 1/2, 1/4, 1/8) into a 172x172 RGB565 buffer in PSRAM,
// then copied into the buffer LVGL shows. Runs in the feed task.
// (esp32s3/rom/tjpgd.h is included in app.h, so the sketch's generated prototypes know JDEC)

extern Settings cfg;

static uint16_t *artWork = nullptr;       // decode target (feed task)
static uint16_t *artShow = nullptr;       // what LVGL draws (copied under artMux)
static SemaphoreHandle_t artMux;
static volatile uint32_t artRevNo = 0;    // changes when artShow changed
static volatile bool artHave = false;     // artShow holds the current cover
static String artUrlNow;                  // feed task only
static uint32_t artFailAt = 0;

struct ArtIo {
  WiFiClient *s;
  int left;                               // bytes still to come, -1 unknown
  uint32_t lastData;
  int sw, sh, dw, dh, ox, oy;             // scaled source size, box inside ART_PX x ART_PX
};

static void artInit() { if (!artMux) artMux = xSemaphoreCreateMutex(); }

// In the one-colour OLED modes the cover keeps its real colours, or (Settings: Cover in
// OLED colours: tinted) becomes one colour too: its brightness in the mode's green, amber
// or white. The decoded colours stay in artWork, so a switch redraws it either way.
static const uint32_t ART_TINT[4] = {0, 0x3CFF7A, 0xFFB000, 0xE4E4E4};
static void artCopy() {
  uint8_t m = cfg.oled > 3 ? 0 : cfg.oled;
  if (!m || !cfg.artTint) { memcpy(artShow, artWork, ART_PX * ART_PX * 2); return; }
  uint32_t tr = ART_TINT[m] >> 16, tg = (ART_TINT[m] >> 8) & 0xFF, tb = ART_TINT[m] & 0xFF;
  for (int i = 0; i < ART_PX * ART_PX; i++) {
    uint16_t c = artWork[i];
    uint32_t r = (c >> 11) << 3, g = ((c >> 5) & 0x3F) << 2, b = (c & 0x1F) << 3;
    uint32_t l = (r * 77 + g * 150 + b * 29) >> 8;            // 0..255
    artShow[i] = (uint16_t)((((tr * l) >> 8) & 0xF8) << 8 | (((tg * l) >> 8) & 0xFC) << 3 | ((tb * l) >> 8) >> 3);
  }
}

// The colour mode or the tint setting changed: redraw the cover we have.
void artRetint() {
  artInit();
  xSemaphoreTake(artMux, portMAX_DELAY);
  if (artHave && artWork && artShow) { artCopy(); artRevNo++; }
  xSemaphoreGive(artMux);
}

static void artPublish(bool have) {
  artInit();
  xSemaphoreTake(artMux, portMAX_DELAY);
  if (have && artWork && artShow) artCopy();
  artHave = have;
  artRevNo++;
  xSemaphoreGive(artMux);
}

// For the UI: the buffer to show (nullptr: no cover), and a number that changes with it.
const uint16_t *artPixels(uint32_t &rev) { rev = artRevNo; return artHave ? artShow : nullptr; }

static unsigned int artIn(JDEC *jd, uint8_t *buf, unsigned int n) {
  ArtIo *a = (ArtIo *)jd->device;
  uint8_t skip[64];
  unsigned int got = 0;
  while (got < n && a->left != 0) {
    int av = a->s->available();
    if (av <= 0) {
      if (!a->s->connected() || millis() - a->lastData > 4000) break;
      delay(2);
      continue;
    }
    int want = n - got;
    if (want > av) want = av;
    if (a->left > 0 && want > a->left) want = a->left;
    if (!buf && want > (int)sizeof skip) want = sizeof skip;
    int r = a->s->read(buf ? buf + got : skip, want);
    if (r <= 0) break;
    got += r;
    if (a->left > 0) a->left -= r;
    a->lastData = millis();
  }
  return got;
}

// A block of decoded pixels (RGB888) -> nearest-neighbour into the box.
static unsigned int artOut(JDEC *jd, void *bitmap, JRECT *r) {
  ArtIo *a = (ArtIo *)jd->device;
  const uint8_t *p = (const uint8_t *)bitmap;
  int bw = r->right - r->left + 1;
  for (int sy = r->top; sy <= r->bottom; sy++) {
    int dy0 = sy * a->dh / a->sh, dy1 = (sy + 1) * a->dh / a->sh;
    for (int sx = r->left; sx <= r->right; sx++) {
      const uint8_t *q = p + ((sy - r->top) * bw + (sx - r->left)) * 3;
      uint16_t c = ((q[0] & 0xF8) << 8) | ((q[1] & 0xFC) << 3) | (q[2] >> 3);
      int dx0 = sx * a->dw / a->sw, dx1 = (sx + 1) * a->dw / a->sw;
      for (int dy = dy0; dy < dy1; dy++) {
        int y = dy + a->oy;
        if ((unsigned)y >= (unsigned)ART_PX) continue;
        for (int dx = dx0; dx < dx1; dx++) {
          int x = dx + a->ox;
          if ((unsigned)x < (unsigned)ART_PX) artWork[y * ART_PX + x] = c;
        }
      }
    }
  }
  return 1;
}

// Called by the feed task after every /now. Fetches only when the cover changed (or a
// failed one is 20 s old).
void artFetch(const String &url) {
  if (!cfg.art) { if (artHave) { artUrlNow = ""; artPublish(false); } return; }
  if (url == artUrlNow && !(artFailAt && millis() - artFailAt > 20000)) return;
  bool same = url == artUrlNow;
  artUrlNow = url;
  artFailAt = 0;
  if (!same && artHave) artPublish(false);     // placeholder until the new one is in
  if (!url.length()) return;
  if (!artWork) artWork = (uint16_t *)heap_caps_malloc(ART_PX * ART_PX * 2, MALLOC_CAP_SPIRAM);
  if (!artShow) artShow = (uint16_t *)heap_caps_malloc(ART_PX * ART_PX * 2, MALLOC_CAP_SPIRAM);
  if (!artWork || !artShow) { Serial.println("art: no memory"); artFailAt = millis() | 1; return; }
  String full = url.startsWith("http") ? url : feedBase() + url;
  full += (full.indexOf('?') < 0 ? "?" : "&");
  full += "size=" + String(ART_PX);
  WiFiClient client;
  HTTPClient http;
  http.useHTTP10(true);                   // no chunked framing in the stream
  http.setConnectTimeout(2500);
  http.setTimeout(4000);
  JRESULT r = JDR_INP;
  if (http.begin(client, full)) {
    http.addHeader("X-TrackFly-Display", cfg.name + ";" FW_VERSION ";" + WiFi.macAddress());
    int code = http.GET();
    if (code == 200) {
      ArtIo a{http.getStreamPtr(), http.getSize(), millis(), 0, 0, 0, 0, 0, 0};
      static uint8_t work[4096];
      JDEC jd;
      r = jd_prepare(&jd, artIn, work, sizeof work, &a);
      if (r == JDR_OK) {
        int w = jd.width, h = jd.height, big = max(w, h);
        uint8_t sc = 0;
        while (sc < 3 && (big >> (sc + 1)) >= ART_PX) sc++;
        a.sw = max(1, w >> sc); a.sh = max(1, h >> sc);
        int s = max(a.sw, a.sh);
        a.dw = a.sw * ART_PX / s; a.dh = a.sh * ART_PX / s;
        a.ox = (ART_PX - a.dw) / 2; a.oy = (ART_PX - a.dh) / 2;
        memset(artWork, 0, ART_PX * ART_PX * 2);   // letterbox black
        uint32_t t0 = millis();
        r = jd_decomp(&jd, artOut, sc);
        Serial.printf("art: %dx%d 1/%d in %lu ms -> %d\n", w, h, 1 << sc, millis() - t0, (int)r);
      } else Serial.printf("art: not a JPEG I can read (%d)\n", (int)r);
    } else Serial.printf("art: HTTP %d\n", code);
    http.end();
  }
  if (r == JDR_OK) artPublish(true);
  else artFailAt = millis() | 1;
}
