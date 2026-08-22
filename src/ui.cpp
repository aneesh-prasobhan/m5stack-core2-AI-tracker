#include "ui.h"
#include "config.h"
#include <Arduino.h>

// ── Palette (RGB565) ───────────────────────────────────────
#define COL_BG        0x0000  // black
#define COL_HDR_BG    0x10A2  // near-black slate
#define COL_CLAUDE    0xFD20  // amber
#define COL_KIMI      0x07FF  // cyan
#define COL_OK        0x07E0  // green
#define COL_WARN      0xFEA0  // amber
#define COL_ERR       0xF800  // red
#define COL_TEXT      0xFFFF  // white
#define COL_DIM       0x9CF3  // light gray
#define COL_FAINT     0x39E7  // outline gray
#define COL_BAR_BG    0x2124  // bar trough

// Card origins. Two equal cards fill the body exactly.
#define CARD1_Y       BODY_Y
#define CARD2_Y       (BODY_Y + CARD_H)

// ── Helpers ────────────────────────────────────────────────
static void drawBar(int x, int y, int w, int h, float pct, uint16_t color) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    int fillW = (int)((pct / 100.0f) * (w - 2));
    M5.Lcd.fillRect(x, y, w, h, COL_BAR_BG);
    if (fillW > 0) M5.Lcd.fillRect(x + 1, y + 1, fillW, h - 2, color);
    M5.Lcd.drawRect(x, y, w, h, COL_FAINT);
}

static uint16_t colorForPct(float pct) {
    if (pct < 50) return COL_OK;
    if (pct < 80) return COL_WARN;
    return COL_ERR;
}

static void fmtCountdown(uint32_t epoch, char* buf, size_t len) {
    time_t now = time(nullptr);
    if (now <= 0 || epoch == 0) { snprintf(buf, len, "--"); return; }
    if (epoch <= (uint32_t)now) { snprintf(buf, len, "now"); return; }
    unsigned long d = (unsigned long)(epoch - (uint32_t)now);
    if (d < 3600)       snprintf(buf, len, "%lum", d / 60);
    else if (d < 86400) snprintf(buf, len, "%luh%02lum", d / 3600, (d % 3600) / 60);
    else                snprintf(buf, len, "%lud%luh", d / 86400, (d % 86400) / 3600);
}

static void fmtAge(unsigned long lastFetchMs, char* buf, size_t len) {
    if (lastFetchMs == 0) { snprintf(buf, len, "never"); return; }
    unsigned long s = (millis() - lastFetchMs) / 1000;
    if (s < 60)        snprintf(buf, len, "%lus ago", s);
    else if (s < 3600) snprintf(buf, len, "%lum ago", s / 60);
    else               snprintf(buf, len, "%luh ago", s / 3600);
}

// A card: heading on the left, meta on the right, big value, progress bar.
static void drawCard(int y0, const char* heading, uint16_t accent,
                     const char* value, uint16_t valueColor,
                     const char* meta, float barPct, uint16_t barColor) {
    M5.Lcd.setTextDatum(ML_DATUM);
    M5.Lcd.setTextSize(2);
    M5.Lcd.setTextColor(accent, COL_BG);
    M5.Lcd.drawString(heading, 12, y0 + 13);

    if (meta && meta[0]) {
        M5.Lcd.setTextDatum(MR_DATUM);
        M5.Lcd.setTextSize(1);
        M5.Lcd.setTextColor(COL_DIM, COL_BG);
        M5.Lcd.drawString(meta, SCREEN_W - 12, y0 + 13);
    }

    M5.Lcd.setTextDatum(ML_DATUM);
    M5.Lcd.setTextSize(4);
    M5.Lcd.setTextColor(valueColor, COL_BG);
    M5.Lcd.drawString(value, 12, y0 + 45);

    drawBar(12, y0 + 66, SCREEN_W - 24, 14, barPct, barColor);
}

static void drawBodyError(const char* what, const char* detail) {
    M5.Lcd.setTextDatum(MC_DATUM);
    M5.Lcd.setTextSize(3);
    M5.Lcd.setTextColor(COL_ERR, COL_BG);
    M5.Lcd.drawString(what, SCREEN_W / 2, BODY_Y + BODY_H / 2 - 18);
    M5.Lcd.setTextSize(1);
    M5.Lcd.setTextColor(COL_DIM, COL_BG);
    M5.Lcd.drawString(detail, SCREEN_W / 2, BODY_Y + BODY_H / 2 + 14);
}

// ── Boot / transient screens ───────────────────────────────
void uiInit() {
    M5.Lcd.fillScreen(COL_BG);
    M5.Lcd.setTextColor(COL_TEXT, COL_BG);
}

void uiShowSplash() {
    M5.Lcd.fillScreen(COL_BG);
    M5.Lcd.setTextDatum(MC_DATUM);
    M5.Lcd.setTextSize(4);
    M5.Lcd.setTextColor(COL_CLAUDE, COL_BG);
    M5.Lcd.drawString("AI TRACKER", SCREEN_W / 2, 90);
    M5.Lcd.setTextSize(1);
    M5.Lcd.setTextColor(COL_DIM, COL_BG);
    M5.Lcd.drawString("Claude + Kimi usage monitor", SCREEN_W / 2, 130);
    M5.Lcd.drawString("v" FW_VERSION, SCREEN_W / 2, 150);
}

void uiBootProgress(uint8_t pct, const char* msg) {
    M5.Lcd.fillRect(0, 100, SCREEN_W, 60, COL_BG);
    M5.Lcd.setTextDatum(MC_DATUM);
    M5.Lcd.setTextSize(2);
    M5.Lcd.setTextColor(COL_TEXT, COL_BG);
    M5.Lcd.drawString(msg, SCREEN_W / 2, 116);
    drawBar(40, 140, SCREEN_W - 80, 12, pct, COL_OK);
}

void uiError(const char* line1, const char* line2) {
    M5.Lcd.fillScreen(COL_BG);
    drawBodyError(line1, line2);
}

// ── Footer ─────────────────────────────────────────────────
// Labels are short enough to leave >=9px horizontal margin inside each
// BTN_W box, so they cannot run into each other.
static void drawFooterButton(int x, const char* label, bool active, uint16_t accent, bool flash) {
    uint16_t bg = flash ? COL_WARN : (active ? accent : COL_BG);
    uint16_t fg = flash ? COL_BG : (active ? COL_BG : COL_DIM);
    uint16_t border = flash ? COL_WARN : (active ? accent : COL_FAINT);

    if (active || flash) {
        M5.Lcd.fillRect(x, BTN_Y, BTN_W, BTN_H, bg);
    } else {
        M5.Lcd.fillRect(x, BTN_Y, BTN_W, BTN_H, COL_BG);
        M5.Lcd.drawRect(x, BTN_Y, BTN_W, BTN_H, border);
    }
    M5.Lcd.setTextDatum(MC_DATUM);
    M5.Lcd.setTextSize(2);
    M5.Lcd.setTextColor(fg, bg);
    M5.Lcd.drawString(label, x + BTN_W / 2, BTN_Y + BTN_H / 2);
}

void uiDrawButtonBar(ActiveTab activeTab) {
    M5.Lcd.fillRect(0, SCREEN_H - FOOTER_H, SCREEN_W, FOOTER_H, COL_BG);
    M5.Lcd.drawFastHLine(0, SCREEN_H - FOOTER_H, SCREEN_W, COL_FAINT);
    drawFooterButton(BTN_A_X, "CLAUDE", activeTab == ActiveTab::CLAUDE, COL_CLAUDE, false);
    drawFooterButton(BTN_B_X, "SYNC",   false,                          COL_TEXT,   false);
    drawFooterButton(BTN_C_X, "KIMI",   activeTab == ActiveTab::KIMI,   COL_KIMI,   false);
}

void uiFlashSyncButton() {
    drawFooterButton(BTN_B_X, "SYNC", false, COL_TEXT, true);
    M5.Lcd.setTextDatum(MC_DATUM);
    M5.Lcd.setTextSize(1);
    M5.Lcd.setTextColor(COL_DIM, COL_HDR_BG);
    M5.Lcd.drawString("syncing...", SCREEN_W - 8, 19);
}

void uiUnflashSyncButton(ActiveTab activeTab) {
    drawFooterButton(BTN_B_X, "SYNC", false, COL_TEXT, false);
}

// ── First-run setup screen (no WiFi configured anywhere) ───
void uiSetupScreen() {
    M5.Lcd.fillScreen(COL_BG);

    M5.Lcd.setTextDatum(MC_DATUM);
    M5.Lcd.setTextSize(2);
    M5.Lcd.setTextColor(COL_CLAUDE, COL_BG);
    M5.Lcd.drawString("First-time setup", SCREEN_W / 2, 40);

    M5.Lcd.setTextSize(1);
    M5.Lcd.setTextColor(COL_DIM, COL_BG);
    M5.Lcd.drawString("No WiFi configured yet.", SCREEN_W / 2, 78);
    M5.Lcd.drawString("Keep this device plugged in via USB", SCREEN_W / 2, 96);
    M5.Lcd.drawString("and run on your PC:", SCREEN_W / 2, 112);

    M5.Lcd.setTextSize(2);
    M5.Lcd.setTextColor(COL_WARN, COL_BG);
    M5.Lcd.drawString("python tools/provision.py", SCREEN_W / 2, 156);

    M5.Lcd.setTextSize(1);
    M5.Lcd.setTextColor(COL_DIM, COL_BG);
    M5.Lcd.drawString("WiFi + Claude + Kimi are set up in one go.", SCREEN_W / 2, 200);
    M5.Lcd.drawString("Waiting for serial...", SCREEN_W / 2, 220);
}

// ── Kimi login screen ──────────────────────────────────────
void uiKimiLogin(const char* userCode, const char* verifyUri) {
    M5.Lcd.fillRect(0, BODY_Y, SCREEN_W, BODY_H, COL_BG);

    M5.Lcd.setTextDatum(MC_DATUM);
    M5.Lcd.setTextSize(2);
    M5.Lcd.setTextColor(COL_KIMI, COL_BG);
    M5.Lcd.drawString("Kimi Login Required", SCREEN_W / 2, BODY_Y + 20);

    M5.Lcd.setTextSize(1);
    M5.Lcd.setTextColor(COL_DIM, COL_BG);
    M5.Lcd.drawString("Visit:", SCREEN_W / 2, BODY_Y + 50);
    M5.Lcd.setTextColor(COL_TEXT, COL_BG);
    M5.Lcd.drawString(verifyUri, SCREEN_W / 2, BODY_Y + 66);

    M5.Lcd.setTextSize(1);
    M5.Lcd.setTextColor(COL_DIM, COL_BG);
    M5.Lcd.drawString("Enter code:", SCREEN_W / 2, BODY_Y + 95);

    M5.Lcd.setTextSize(3);
    M5.Lcd.setTextColor(COL_WARN, COL_BG);
    M5.Lcd.drawString(userCode, SCREEN_W / 2, BODY_Y + 120);

    M5.Lcd.setTextSize(1);
    M5.Lcd.setTextColor(COL_DIM, COL_BG);
    M5.Lcd.drawString("Polling... tap any button to cancel", SCREEN_W / 2, BODY_Y + 155);
}

// ── Header ─────────────────────────────────────────────────
static void drawHeaderStatus(unsigned long lastFetchMs, int rssi, uint8_t batPct) {
    // Only ever repaint right of STATUS_X; the title lives left of it.
    M5.Lcd.fillRect(STATUS_X, 0, SCREEN_W - STATUS_X, HEADER_H - 2, COL_HDR_BG);

    char line[32], age[16];
    M5.Lcd.setTextDatum(MR_DATUM);
    M5.Lcd.setTextSize(1);
    M5.Lcd.setTextColor(COL_DIM, COL_HDR_BG);

    snprintf(line, sizeof(line), "WiFi %ddBm", rssi);
    M5.Lcd.drawString(line, SCREEN_W - 8, 9);

    fmtAge(lastFetchMs, age, sizeof(age));
    snprintf(line, sizeof(line), "Bat %u%%  %s", batPct, age);
    M5.Lcd.drawString(line, SCREEN_W - 8, 19);
}

static void drawHeader(unsigned long lastFetchMs, int rssi, uint8_t batPct,
                       ActiveTab activeTab) {
    M5.Lcd.fillRect(0, 0, SCREEN_W, HEADER_H, COL_HDR_BG);
    M5.Lcd.setTextDatum(ML_DATUM);
    M5.Lcd.setTextSize(2);
    M5.Lcd.setTextColor(COL_TEXT, COL_HDR_BG);
    M5.Lcd.drawString("AI TRACKER", 8, HEADER_H / 2 - 1);

    drawHeaderStatus(lastFetchMs, rssi, batPct);

    // Accent underline reflects the active tab.
    uint16_t accent = (activeTab == ActiveTab::CLAUDE) ? COL_CLAUDE : COL_KIMI;
    M5.Lcd.fillRect(0, HEADER_H - 2, SCREEN_W, 2, accent);
}

void uiDashboardStatus(unsigned long lastFetchMs, int rssi, uint8_t batPct) {
    drawHeaderStatus(lastFetchMs, rssi, batPct);
}

// ── Views ──────────────────────────────────────────────────
static void drawClaudeView(const ClaudeUsage& u) {
    M5.Lcd.fillRect(0, BODY_Y, SCREEN_W, BODY_H, COL_BG);

    if (!u.ok) {
        drawBodyError("CLAUDE", u.error);
        return;
    }

    char value[16], meta[24], reset[16];

    fmtCountdown(u.h5ResetEpoch, reset, sizeof(reset));
    snprintf(value, sizeof(value), "%.1f%%", u.h5);
    snprintf(meta, sizeof(meta), "resets %s", reset);
    drawCard(CARD1_Y, "5-HOUR", COL_CLAUDE, value, colorForPct(u.h5),
             meta, u.h5, colorForPct(u.h5));

    M5.Lcd.drawFastHLine(12, CARD2_Y, SCREEN_W - 24, COL_FAINT);

    fmtCountdown(u.d7ResetEpoch, reset, sizeof(reset));
    snprintf(value, sizeof(value), "%.1f%%", u.d7);
    snprintf(meta, sizeof(meta), "resets %s", reset);
    drawCard(CARD2_Y, "7-DAY", COL_CLAUDE, value, colorForPct(u.d7),
             meta, u.d7, colorForPct(u.d7));
}

static void drawKimiView(const KimiUsage& u) {
    M5.Lcd.fillRect(0, BODY_Y, SCREEN_W, BODY_H, COL_BG);

    if (!u.ok) {
        drawBodyError("KIMI", u.error);
        return;
    }

    // Tier badge in the header area of the first card
    M5.Lcd.setTextDatum(TR_DATUM);
    M5.Lcd.setTextSize(1);
    M5.Lcd.setTextColor(COL_KIMI, COL_BG);
    M5.Lcd.drawString(u.tier, SCREEN_W - 12, CARD1_Y + 2);

    char value[16], meta[32], reset[16];

    // Short rolling window (e.g. 5h)
    char heading[16];
    if (u.windowMinutes >= 60 && u.windowMinutes % 60 == 0)
        snprintf(heading, sizeof(heading), "%dh WINDOW", u.windowMinutes / 60);
    else
        snprintf(heading, sizeof(heading), "%dm WINDOW", u.windowMinutes);

    fmtCountdown(u.h5ResetEpoch, reset, sizeof(reset));
    snprintf(value, sizeof(value), "%.1f%%", u.h5);
    snprintf(meta, sizeof(meta), "resets %s", reset);
    drawCard(CARD1_Y, heading, COL_KIMI, value, colorForPct(u.h5),
             meta, u.h5, colorForPct(u.h5));

    // Used/limit sub-label under the bar
    M5.Lcd.setTextDatum(TL_DATUM);
    M5.Lcd.setTextSize(1);
    M5.Lcd.setTextColor(COL_DIM, COL_BG);
    snprintf(value, sizeof(value), "%d / %d", u.h5Used, u.h5Limit);
    M5.Lcd.drawString(value, 12, CARD1_Y + 82);

    M5.Lcd.drawFastHLine(12, CARD2_Y, SCREEN_W - 24, COL_FAINT);

    // Overall subscription window
    fmtCountdown(u.totalResetEpoch, reset, sizeof(reset));
    snprintf(value, sizeof(value), "%.1f%%", u.total);
    snprintf(meta, sizeof(meta), "resets %s", reset);
    drawCard(CARD2_Y, "TOTAL", COL_KIMI, value, colorForPct(u.total),
             meta, u.total, colorForPct(u.total));

    M5.Lcd.setTextDatum(TL_DATUM);
    M5.Lcd.setTextSize(1);
    M5.Lcd.setTextColor(COL_DIM, COL_BG);
    snprintf(value, sizeof(value), "%d / %d", u.totalUsed, u.totalLimit);
    M5.Lcd.drawString(value, 12, CARD2_Y + 82);
}

// ── Dashboard ──────────────────────────────────────────────
void uiDashboard(const ClaudeUsage& claude, const KimiUsage& kimi,
                 unsigned long lastFetchMs, int rssi, uint8_t batPct,
                 ActiveTab activeTab) {
    drawHeader(lastFetchMs, rssi, batPct, activeTab);

    if (activeTab == ActiveTab::CLAUDE) drawClaudeView(claude);
    else                                drawKimiView(kimi);

    uiDrawButtonBar(activeTab);
}
