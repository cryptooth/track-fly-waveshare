// Spectrum VU meter from the board's microphones (ES7210 ADC on the shared I2C bus,
// I2S in). The codec set-up is Waveshare's / Espressif's (src/codec_board,
// src/esp_codec_dev).
//
// A task reads 20 ms blocks, runs a 1024-point FFT over the last 43 ms (Hann window)
// and sums it into VU_BANDS bands two thirds of an octave wide, 63 Hz .. 10 kHz.
// Each band becomes 0..1 against a reference that follows the room: it jumps up to
// loud passages and drifts down about 1 dB a second, so the meter uses its full
// height at any listening volume. Each band also has its own reference (at most 18 dB under
// the loudest), and bands above 1 kHz get +2 dB per octave, so the treble moves too. The UI adds the ballistics.
#include "src/codec_board/codec_board.h"
#include "src/codec_board/codec_init.h"

#include <math.h>
#define VU_RATE   24000          // what Waveshare's own audio test uses with this codec
#define VU_BLOCK  480            // frames per read: 20 ms
#define VU_RANGE  30.0f          // dB shown across a column
#define FFT_N     1024
#define VU_SPREAD 18.0f          // a band's own reference may sit this far under the loudest

static esp_codec_dev_handle_t vuRec = nullptr;
static TaskHandle_t vuTaskHandle = nullptr;
static volatile bool vuWant = false;      // asked to run
static volatile bool vuOpen = false;      // record path open
static volatile float vuRaw = 0;          // 0..1, latest block (whole spectrum)
static volatile float vuBand[VU_BANDS];   // 0..1 per band
static const float BAND_LO = 50.0f, BAND_STEP = 1.5874f;   // 2/3 octave: 63, 100, 160 ... 10k Hz centres

// In-place radix-2 FFT (float; the S3 has an FPU, 1024 points take well under a ms).
static void fft(float *re, float *im, int n) {
  for (int i = 1, j = 0; i < n; i++) {
    int bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) { float t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
  }
  for (int len = 2; len <= n; len <<= 1) {
    float ang = -2 * PI / len, wr = cosf(ang), wi = sinf(ang);
    for (int i = 0; i < n; i += len) {
      float cr = 1, ci = 0;
      for (int k = 0; k < len / 2; k++) {
        int a = i + k, b = a + len / 2;
        float xr = re[b] * cr - im[b] * ci, xi = re[b] * ci + im[b] * cr;
        re[b] = re[a] - xr; im[b] = im[a] - xi;
        re[a] += xr; im[a] += xi;
        float t = cr * wr - ci * wi; ci = cr * wi + ci * wr; cr = t;
      }
    }
  }
}
static bool vuCodecReady = false;
static volatile uint32_t vuFailAt = 0;    // codec would not start: don't retry for a while

// Codec up only while the meter runs: left running, the I2S clocks (MCLK 6 MHz on
// GPIO7) kept going after the music stopped, and overnight the touch controller
// started reporting touches nobody made.
static bool vuInitCodec() {
  if (vuCodecReady) return true;
  set_codec_board_type("S3_LCD_3_49");
  codec_init_cfg_t c = {};
  c.in_mode = CODEC_I2S_MODE_TDM;
  c.out_mode = CODEC_I2S_MODE_TDM;
  c.in_use_tdm = false;
  c.reuse_dev = false;
  if (init_codec(&c) != 0) { Serial.println("vu: codec init failed"); deinit_codec(); return false; }
  vuRec = get_record_handle();
  if (!vuRec) { Serial.println("vu: no record handle"); deinit_codec(); return false; }
  vuCodecReady = true;
  return true;
}

static void vuDeinitCodec() {
  if (!vuCodecReady) return;
  deinit_codec();
  vuRec = nullptr;
  vuCodecReady = false;
  Serial.println("vu: codec off");
}

// ---------- start-up chime ----------
// Made here, not stored: one soft "tick" per hop of the orange dot on the start screen
// (140 ms), climbing a pentatonic scale, then a two-note landing. ~1.2 s, quiet. The
// codec and the amplifier are on only while it plays.
static volatile bool chimeBusy = false;

static void chimeTask(void *) {
  static const float TICK[6] = {659.3f, 784.0f, 880.0f, 1046.5f, 1174.7f, 1318.5f};  // E5 G5 A5 C6 D6 E6
  const int step = VU_RATE * 140 / 1000;              // one hop
  const int total = step * 6 + VU_RATE * 450 / 1000;  // ticks + landing
  static int16_t buf[VU_BLOCK * 2];
  bool ok = vuInitCodec();
  esp_codec_dev_handle_t out = ok ? get_playback_handle() : nullptr;
  if (out) {
    esp_codec_dev_sample_info_t fs = {};
    fs.sample_rate = VU_RATE; fs.channel = 2; fs.bits_per_sample = 16;
    if (esp_codec_dev_open(out, &fs) == ESP_CODEC_DEV_OK) {
      esp_codec_dev_set_out_vol(out, 55);
      i2c_set_amp_pin(true);
      vTaskDelay(pdMS_TO_TICKS(30));                  // amplifier settles, no pop in the first tick
      for (int n = 0; n < total; n += VU_BLOCK) {
        for (int i = 0; i < VU_BLOCK; i++) {
          int t = n + i;
          float v = 0;
          if (t < step * 6) {
            int k = t / step; float u = (float)(t % step) / VU_RATE;
            float env = u < 0.004f ? u / 0.004f : expf(-(u - 0.004f) * 38.0f);
            v = env * 0.30f * sinf(2 * PI * TICK[k] * u);
          } else {
            float u = (float)(t - step * 6) / VU_RATE;
            float env = (u < 0.006f ? u / 0.006f : expf(-(u - 0.006f) * 7.0f)) * (u > 0.43f ? (0.45f - u) / 0.02f : 1.0f);
            if (env < 0) env = 0;
            // E6 + B6, the second note a moment later: lands on the lifted dot
            v = env * (0.20f * sinf(2 * PI * 1318.5f * u) + (u > 0.07f ? 0.16f * sinf(2 * PI * 1975.5f * (u - 0.07f)) : 0)
                       + 0.05f * sinf(2 * PI * 2637.0f * u));
          }
          int16_t sm = (int16_t)(v * 32767);
          buf[2 * i] = sm; buf[2 * i + 1] = sm;
        }
        esp_codec_dev_write(out, buf, sizeof buf);
      }
      memset(buf, 0, sizeof buf);
      esp_codec_dev_write(out, buf, sizeof buf);      // trail of silence, so the end isn't cut
      i2c_set_amp_pin(false);
      esp_codec_dev_close(out);
    } else Serial.println("chime: open failed");
  } else Serial.println("chime: no codec");
  if (!vuWant) vuDeinitCodec();
  chimeBusy = false;
  vTaskDelete(NULL);
}

void bootChime() {
  if (chimeBusy || vuWant) return;                  // the meter has the codec: stay quiet
  chimeBusy = true;
  if (xTaskCreatePinnedToCore(chimeTask, "chime", 4096, NULL, 3, NULL, 0) != pdPASS) chimeBusy = false;
}

static void vuTask(void *) {
  static int16_t buf[VU_BLOCK * 2];
  static float ring[FFT_N], re[FFT_N], im[FFT_N], win[FFT_N];
  static int binLo[VU_BANDS], binHi[VU_BANDS];
  static float tilt[VU_BANDS];
  for (int i = 0; i < FFT_N; i++) win[i] = 0.5f - 0.5f * cosf(2 * PI * i / (FFT_N - 1));
  for (int b = 0; b < VU_BANDS; b++) {
    float lo = BAND_LO * powf(BAND_STEP, b), hi = lo * BAND_STEP, fc = sqrtf(lo * hi);
    binLo[b] = max(1, (int)lroundf(lo * FFT_N / VU_RATE));
    binHi[b] = max(binLo[b], (int)lroundf(hi * FFT_N / VU_RATE) - 1);
    tilt[b] = fc > 1000.0f ? 2.0f * log2f(fc / 1000.0f) : 0.0f;   // music thins out above 1 kHz
  }
  float ref = -30.0f, refAll = -30.0f;
  for (;;) {
    if (!vuWant) {
      if (vuOpen) { esp_codec_dev_close(vuRec); vuOpen = false; vuRaw = 0; for (int b = 0; b < VU_BANDS; b++) vuBand[b] = 0; }
      // a short pause (track change) keeps the codec; a longer one switches it off
      if (vuCodecReady && ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(10000)) == 0 && !vuWant) vuDeinitCodec();
      else if (!vuCodecReady) ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
      continue;
    }
    if (chimeBusy) { vTaskDelay(pdMS_TO_TICKS(50)); continue; }   // the start-up chime has the codec
    if (!vuCodecReady && !vuInitCodec()) { vuWant = false; vuFailAt = millis(); continue; }
    if (!vuOpen) {
      esp_codec_dev_sample_info_t fs = {};
      fs.sample_rate = VU_RATE;
      fs.channel = 2;
      fs.bits_per_sample = 16;
      if (esp_codec_dev_open(vuRec, &fs) != ESP_CODEC_DEV_OK) {
        Serial.println("vu: open failed");
        vuWant = false;
        continue;
      }
      esp_codec_dev_set_in_gain(vuRec, 30.0);
      vuOpen = true;
    }
    if (esp_codec_dev_read(vuRec, buf, sizeof buf) != ESP_CODEC_DEV_OK) { vTaskDelay(pdMS_TO_TICKS(20)); continue; }
    // mono, newest block at the end of the ring
    memmove(ring, ring + VU_BLOCK, (FFT_N - VU_BLOCK) * sizeof(float));
    double sum = 0;
    for (int i = 0; i < VU_BLOCK; i++) {
      float v = (buf[2 * i] + buf[2 * i + 1]) * (0.5f / 32768.0f);
      ring[FFT_N - VU_BLOCK + i] = v;
      sum += v * v;
    }
    float mean = 0;
    for (int i = 0; i < FFT_N; i++) mean += ring[i];
    mean /= FFT_N;
    for (int i = 0; i < FFT_N; i++) { re[i] = (ring[i] - mean) * win[i]; im[i] = 0; }
    fft(re, im, FFT_N);

    // whole-signal level (for /api/state)
    float rms = sqrtf(sum / VU_BLOCK);
    float dbAll = rms > 1e-6f ? 20.0f * log10f(rms) : -120.0f;
    if (dbAll > refAll) refAll = dbAll; else refAll -= 0.02f;
    if (refAll < -50.0f) refAll = -50.0f;
    vuRaw = dbAll < -62.0f ? 0 : constrain((dbAll - (refAll - VU_RANGE)) / VU_RANGE, 0.0f, 1.0f);

    // bands: total energy in each band (wider high bands hold more bins)
    float db[VU_BANDS], top = -200;
    for (int b = 0; b < VU_BANDS; b++) {
      double p = 0;
      for (int k = binLo[b]; k <= binHi[b]; k++) p += re[k] * re[k] + im[k] * im[k];
      db[b] = (p > 1e-12 ? 10.0f * log10f(p) : -120.0f) + tilt[b];
      if (db[b] > top) top = db[b];
    }
    if (top > ref) ref = top; else ref -= 0.02f;   // ~1 dB/s down
    if (ref < 0.0f) ref = 0.0f;                     // quiet room: room noise stays below the bottom row
    // Each band also follows its own loudest moments, but never sits more than
    // VU_SPREAD dB under the loudest band: quiet treble still moves, and a band with
    // nothing in it (only noise) stays low.
    static float refB[VU_BANDS] = {0};
    for (int b = 0; b < VU_BANDS; b++) {
      if (db[b] > refB[b]) refB[b] = db[b]; else refB[b] -= 0.02f;
      float r = max(refB[b], ref - VU_SPREAD);
      vuBand[b] = vuRaw <= 0 ? 0 : constrain((db[b] - (r - VU_RANGE)) / VU_RANGE, 0.0f, 1.0f);
    }
  }
}

void vuBegin() {
  xTaskCreatePinnedToCore(vuTask, "vu", 6144, NULL, 2, &vuTaskHandle, 0);
}

// Run the microphone only while the meter is on screen.
void vuRun(bool on) {
  if (on == vuWant) return;
  if (on && vuFailAt && millis() - vuFailAt < 30000) return;
  vuWant = on;                    // the task opens / closes the codec itself
  if (vuTaskHandle) xTaskNotifyGive(vuTaskHandle);
}

float vuLevel() { return vuOpen ? vuRaw : 0; }
float vuBandLevel(int b) { return vuOpen && b >= 0 && b < VU_BANDS ? vuBand[b] : 0; }
bool vuActive() { return vuWant && vuOpen; }
