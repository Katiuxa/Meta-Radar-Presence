#include "ui.h"

#include "scanner.h"
#include "storage.h"

#include <M5Cardputer.h>
#include <lgfx/utility/lgfx_qrcode.h>

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static M5Canvas canvas(&M5Cardputer.Display);
static bool ready = false;
static const AppConfig* conf = nullptr;
static float menu_focus = 0;
static bool hold_frame = false;

constexpr uint16_t COL_GLOW  = rgb565(0x03, 0x26, 0x18);
constexpr uint16_t COL_NAMED = rgb565(0x1F, 0x8F, 0x62);
constexpr uint16_t COL_DIMBG = rgb565(0x00, 0x00, 0x00);

static const char* const kMenuName[MENU_COUNT] = {
    "Wi-Fi Devices", "Alerts", "Remote watch", "Log", "Rest mode", "Audio", "Help",
};

enum Icon : uint8_t { IC_DEVICES, IC_WIFI, IC_ALERT, IC_LOG, IC_SOUND, IC_REMOTE, IC_REST, IC_HELP };

static const uint8_t kMenuIcon[MENU_COUNT] = {
    IC_DEVICES, IC_ALERT, IC_REMOTE, IC_LOG, IC_REST, IC_SOUND, IC_HELP,
};

struct HelpPage {
    uint8_t icon;
    const char* title;
    const char* l1;
    const char* l2;
    const char* l3;
    const char* tip;
};

static const HelpPage kHelp[HELP_PAGES] = {
    {IC_WIFI, "How it works", "Leave the radar on any Wi-Fi.", "It sees every device that",
     "connects and disconnects.", "Each phone is a person."},
    {IC_REMOTE, "Remote watch", "Turn it on and scan the QR.", "Your phone opens this radar,",
     "from anywhere. No app.", "Keep that page open."},
    {IC_DEVICES, "Wi-Fi Devices", "Everything on the Wi-Fi.", "Online: it is here.",
     "Offline: it left.", "NEW: never seen here before."},
    {IC_ALERT, "Alerts", "Phones and computers pop up.", "Odd devices stay in the list.",
     "Name one and it warns too.", "ALERT on: that one beeps."},
    {IC_LOG, "Log", "Who came, who left, and when.", "First-time visitors in orange.",
     "Learn the habits of the place.", "Names make it easy to read."},
    {IC_WIFI, "Networks", "Each Wi-Fi has its own list,", "names and log.",
     "Give it your own name,", "like Home or Work."},
    {IC_REST, "Rest mode", "Screen off, less battery.", "Menu rest shows a notice.",
     "QR rest stays silent.", "Alerts go to the phone."},
    {IC_SOUND, "Audio", "The radar beeps when someone", "you watch comes or goes.",
     "Off: silent, still logged.", "M switches it anywhere."},
};

void ui_begin(const AppConfig* cfg) {
    conf = cfg;
    canvas.setColorDepth(16);
    canvas.setPsram(false);
    ready = canvas.createSprite(240, 135) != nullptr;
    if (!ready) return;
    canvas.setTextWrap(false);
    canvas.setTextSize(1);
}

bool ui_ready() { return ready; }

void ui_hold(bool on) { hold_frame = on; }

void ui_menu_reset(int idx) { menu_focus = (float)idx; }

static void stamp_sweep();

static void present(bool mark = true) {
    if (mark) stamp_sweep();
    if (!hold_frame) canvas.pushSprite(0, 0);
}

const char* ui_net_label(const char* ssid) {
    if (!ssid || !ssid[0]) return "";
    if (conf) {
        for (int i = 0; i < conf->name_count && i < MAX_NET_NAMES; ++i) {
            if (conf->names[i].alias[0] && strcmp(conf->names[i].ssid, ssid) == 0) return conf->names[i].alias;
        }
    }
    return ssid;
}

static bool sound_on() { return conf && conf->sound_enabled; }
static bool alerts_on() { return conf && conf->alerts_on; }

static void fit(char* dst, size_t n, const char* src, int max_w) {
    snprintf(dst, n, "%s", src ? src : "");
    if (canvas.textWidth(dst) <= max_w) return;
    size_t len = strlen(dst);
    while (len > 1) {
        dst[--len] = 0;
        char tmp[48];
        snprintf(tmp, sizeof(tmp), "%s.", dst);
        if (canvas.textWidth(tmp) <= max_w) {
            snprintf(dst, n, "%s", tmp);
            return;
        }
    }
}

static void say(const char* s, int x, int y, const lgfx::IFont* font, uint16_t col, uint8_t datum = TL_DATUM,
                int max_w = 0) {
    canvas.setFont(font);
    canvas.setTextColor(col);
    canvas.setTextDatum(datum);
    if (max_w > 0) {
        char buf[48];
        fit(buf, sizeof(buf), s, max_w);
        canvas.drawString(buf, x, y);
    } else {
        canvas.drawString(s ? s : "", x, y);
    }
    canvas.setTextDatum(TL_DATUM);
}

static const lgfx::IFont* F_S = &fonts::Font0;
static const lgfx::IFont* F_M = &fonts::Font2;

static void stamp_sweep() {
    if (!scanner_sweep_hint()) return;
    canvas.fillRect(78, 0, 84, 14, COL_BG);
    say("Sweeping", 120, 3, F_S, COL_NEW, TC_DATUM);
}

static void footer(const char* a, const char* b, const char* c) {
    canvas.fillRect(0, 117, 240, 18, COL_BG);
    if (a && a[0]) say(a, 6, 122, F_S, COL_MUTED);
    if (b && b[0]) say(b, 120, 122, F_S, COL_MUTED, TC_DATUM);
    if (c && c[0]) say(c, 234, 122, F_S, COL_MUTED, TR_DATUM);
}

static void hm(uint32_t epoch, char* dst, size_t n) {
    if (epoch < 1700000000) {
        snprintf(dst, n, "--:--");
        return;
    }
    time_t t = (time_t)epoch;
    struct tm tm;
    localtime_r(&t, &tm);
    snprintf(dst, n, "%02d:%02d", tm.tm_hour, tm.tm_min);
}

static void day_mark(uint32_t epoch, char* dst, size_t n) {
    if (epoch < 1700000000) {
        snprintf(dst, n, "--:--");
        return;
    }
    time_t t = (time_t)epoch;
    time_t now = time(nullptr);
    struct tm a, b;
    localtime_r(&t, &a);
    localtime_r(&now, &b);
    if (a.tm_yday == b.tm_yday && a.tm_year == b.tm_year) snprintf(dst, n, "%02d:%02d", a.tm_hour, a.tm_min);
    else snprintf(dst, n, "%02d/%02d", a.tm_mday, a.tm_mon + 1);
}

static void clock_text(const char* s, int right, int y, uint16_t col);

static void top_right_mark(int y) {
    if (!scanner_connected()) {
        say("No link", 232, y, F_M, COL_NEW, TR_DATUM);
    } else {
        char clk[8];
        scanner_clock(clk, sizeof(clk));
        clock_text(clk, 232, y, COL_TEXT);
    }
}

static int px(float v) { return (int)lroundf(v); }

static void wline(float x0, float y0, float x1, float y1, float r, uint16_t c) {
    canvas.drawWideLine(x0, y0, x1, y1, r, c);
}

// Anti-aliased rounded box: the edge is a smooth fill under a smooth inset fill.
static void rbox(int x, int y, int w, int h, int r, uint16_t fill, uint16_t edge, int t = 1) {
    if (t > 0) {
        canvas.fillSmoothRoundRect(x, y, w, h, r, edge);
        canvas.fillSmoothRoundRect(x + t, y + t, w - 2 * t, h - 2 * t, r > t ? r - t : 1, fill);
    } else {
        canvas.fillSmoothRoundRect(x, y, w, h, r, fill);
    }
}

static void arc(float cx, float cy, float r, float a0, float a1, float w, uint16_t c) {
    const int steps = 10;
    float px0 = cx + cosf(a0) * r, py0 = cy + sinf(a0) * r;
    for (int i = 1; i <= steps; ++i) {
        float a = a0 + (a1 - a0) * i / steps;
        float x = cx + cosf(a) * r, y = cy + sinf(a) * r;
        wline(px0, py0, x, y, w, c);
        px0 = x;
        py0 = y;
    }
}

static void icon(uint8_t kind, int cx, int cy, float s, uint16_t c, uint16_t bg) {
    float w = s > 0.8f ? 1.0f : 0.7f;
    int t = s > 0.8f ? 2 : 1;
    if (kind == IC_DEVICES) {
        int q = px(7 * s), gap = px(4 * s);
        int x0 = cx - q - gap / 2, y0 = cy - q - gap / 2;
        for (int r = 0; r < 2; ++r)
            for (int k = 0; k < 2; ++k) canvas.fillSmoothRoundRect(x0 + k * (q + gap), y0 + r * (q + gap), q, q, 2, c);
    } else if (kind == IC_WIFI) {
        float by = cy + 6 * s;
        const float rad[3] = {10.5f, 6.8f, 3.2f};
        for (int i = 0; i < 3; ++i) arc(cx, by, rad[i] * s, -2.45f, -0.69f, w, c);
        canvas.fillSmoothCircle(cx, px(by), px(1.3f * s) + 1, c);
    } else if (kind == IC_ALERT) {
        float tp = 9 * s, b = 8 * s;
        wline(cx, cy - tp, cx + b, cy + b, w, c);
        wline(cx + b, cy + b, cx - b, cy + b, w, c);
        wline(cx - b, cy + b, cx, cy - tp, w, c);
        wline(cx, cy - 2 * s, cx, cy + 2.5f * s, w, c);
        canvas.fillSmoothCircle(cx, px(cy + 5.5f * s), 1, c);
    } else if (kind == IC_LOG) {
        int h = px(11 * s);
        rbox(cx - h, cy - h, 2 * h, 2 * h, 4, bg, c, t);
        wline(cx - 5 * s, cy - 4 * s, cx + 5 * s, cy - 4 * s, w, c);
        wline(cx - 5 * s, cy + 1 * s, cx + 5 * s, cy + 1 * s, w, c);
        wline(cx - 5 * s, cy + 6 * s, cx + 2 * s, cy + 6 * s, w, c);
    } else if (kind == IC_SOUND) {
        float x = cx - 2 * s;
        canvas.fillSmoothRoundRect(px(x - 8 * s), px(cy - 3 * s), px(5 * s), px(6 * s) + 1, 1, c);
        canvas.fillTriangle(px(x - 3 * s), px(cy - 3 * s), px(x + 3 * s), px(cy - 9 * s), px(x + 3 * s),
                            px(cy + 9 * s), c);
        canvas.fillTriangle(px(x - 3 * s), px(cy - 3 * s), px(x - 3 * s), px(cy + 3 * s), px(x + 3 * s),
                            px(cy + 9 * s), c);
        if (sound_on()) {
            arc(x + 5 * s, cy, 5 * s, -0.75f, 0.75f, w, c);
            arc(x + 5 * s, cy, 9.5f * s, -0.75f, 0.75f, w, c);
        } else {
            wline(cx - 10 * s, cy - 10 * s, cx + 10 * s, cy + 10 * s, w + 1.2f, bg);
            wline(cx - 10 * s, cy - 10 * s, cx + 10 * s, cy + 10 * s, w, c);
        }
    } else if (kind == IC_REMOTE) {
        const int cs[3][2] = {{-11, -11}, {3, -11}, {-11, 3}};
        int q = px(8 * s);
        for (int i = 0; i < 3; ++i) {
            int x = px(cx + cs[i][0] * s), y = px(cy + cs[i][1] * s);
            rbox(x, y, q, q, 2, bg, c, t);
            canvas.fillRect(x + q / 2 - 1, y + q / 2 - 1, 2, 2, c);
        }
        int d = px(2.5f * s);
        canvas.fillRect(px(cx + 4 * s), px(cy + 4 * s), d, d, c);
        canvas.fillRect(px(cx + 9 * s), px(cy + 9 * s), d, d, c);
        canvas.fillRect(px(cx + 4 * s), px(cy + 9 * s), d, d, c);
        canvas.fillRect(px(cx + 9 * s), px(cy + 4 * s), d, d, c);
    } else if (kind == IC_REST) {
        int hw = px(12 * s), hh = px(8 * s);
        rbox(cx - hw, cy - hh - 1, 2 * hw, 2 * hh, 3, bg, c, t);
        wline(cx, cy + 7 * s, cx, cy + 10 * s, w, c);
        wline(cx - 6 * s, cy + 11 * s, cx + 6 * s, cy + 11 * s, w, c);
    } else {
        int h = px(11 * s);
        rbox(cx - h, cy - h, 2 * h, 2 * h, 4, bg, c, t);
        say("?", cx, cy + 1, s > 0.8f ? F_M : F_S, c, MC_DATUM);
    }
}

static const float kKnight[][2] = {
    {-5.08f, -26}, {-1.08f, -24.15f}, {0.46f, -24.15f}, {1.69f, -23.54f}, {4.46f, -23.23f},
    {10.92f, -21.38f}, {14.31f, -19.23f}, {16.46f, -17.08f}, {18, -14.31f}, {18.31f, -12.15f},
    {16.77f, -12.77f}, {16.15f, -12.46f}, {18.92f, -9.69f}, {18.92f, -5.38f}, {18.31f, -2.62f},
    {17.69f, 5.69f}, {15.54f, 4.46f}, {15.23f, 4.77f}, {17.38f, 7.85f}, {17.38f, 19.54f},
    {17.69f, 20.77f}, {14.62f, 19.54f}, {13.38f, 19.54f}, {11.85f, 20.46f}, {11.85f, 22.92f},
    {13.38f, 26}, {-9.69f, 26}, {-13.38f, 19.85f}, {-13.38f, 17.69f}, {-11.85f, 14.31f},
    {-8.77f, 10.62f}, {-0.46f, 2.31f}, {2.31f, -3.23f}, {2, -4.46f}, {-0.15f, -1.69f},
    {-3.54f, 0.15f}, {-8.77f, -0.15f}, {-10.92f, 0.46f}, {-13.69f, 2}, {-15.54f, 1.38f},
    {-16.77f, 0.15f}, {-18.62f, -3.23f}, {-18.92f, -4.46f}, {-18.62f, -6.31f}, {-14.92f, -8.15f},
    {-11.85f, -11.85f}, {-9.38f, -17.08f}, {-7.54f, -18.92f}, {-3.54f, -21.08f}, {-5.08f, -25.69f},
};

static void fill_poly(const float pts[][2], int n, int cx, int cy, float s, uint16_t col) {
    float xs[64], ys[64];
    float ymin = 1000, ymax = -1000;
    for (int i = 0; i < n; ++i) {
        xs[i] = cx + pts[i][0] * s;
        ys[i] = cy + pts[i][1] * s;
        if (ys[i] < ymin) ymin = ys[i];
        if (ys[i] > ymax) ymax = ys[i];
    }
    for (int y = (int)floorf(ymin); y <= (int)ceilf(ymax); ++y) {
        float mid = y + 0.5f;
        float hits[24];
        int nh = 0;
        for (int i = 0; i < n; ++i) {
            int j = (i + 1) % n;
            float yA = ys[i], yB = ys[j];
            if ((yA <= mid && yB > mid) || (yB <= mid && yA > mid)) {
                float t = (mid - yA) / (yB - yA);
                if (nh < 24) hits[nh++] = xs[i] + t * (xs[j] - xs[i]);
            }
        }
        for (int a = 0; a < nh; ++a) {
            for (int b = a + 1; b < nh; ++b) {
                if (hits[b] < hits[a]) {
                    float t = hits[a];
                    hits[a] = hits[b];
                    hits[b] = t;
                }
            }
        }
        for (int a = 0; a + 1 < nh; a += 2) {
            int x0 = (int)floorf(hits[a]);
            int x1 = (int)ceilf(hits[a + 1]);
            if (x1 > x0) canvas.fillRect(x0, y, x1 - x0, 1, col);
        }
    }
}

static void knight_piece(int cx, int cy, float s, uint16_t c) {
    fill_poly(kKnight, 50, cx, cy, s, c);
}

static void ui_author() {
    canvas.fillSprite(COL_BG);
    say("Author", 10, 6, F_M, COL_ACCENT);
    canvas.fillRect(8, 27, 224, 1, COL_BORDER);
    knight_piece(44, 74, 1.35f, COL_ACCENT);
    say("@Metamovidas", 100, 40, F_M, COL_TEXT);
    say("github.com/Katiuxa", 100, 62, F_S, COL_WIFI);
    say("More projects", 100, 80, F_S, COL_MUTED);
    say("Meta TV", 100, 94, F_M, COL_ACCENT);
    char mid[12];
    snprintf(mid, sizeof(mid), "%d / %d", HELP_PAGES, HELP_PAGES);
    footer("[OK] Start", mid, "[ESC] Menu");
    present();
}

static void title_bar(uint8_t ic, const char* title) {
    icon(ic, 18, 14, 0.62f, COL_ACCENT, COL_BG);
    say(title, 34, 6, F_M, COL_ACCENT, TL_DATUM, 196);
    canvas.fillRect(8, 27, 224, 1, COL_BORDER);
}

static void row_box(int y, int h, bool sel, uint16_t fill, uint16_t edge) {
    rbox(4, y, 232, h, 6, fill, sel ? COL_ACCENT : edge, sel ? 2 : 1);
}

// Fixed-width cells so the clock never shifts when the digits change.
static void clock_text(const char* s, int right, int y, uint16_t col) {
    canvas.setFont(F_M);
    canvas.setTextColor(col);
    canvas.setTextDatum(TC_DATUM);
    int n = (int)strlen(s);
    int total = 0;
    for (int i = 0; i < n; ++i) total += s[i] == ':' ? 5 : 9;
    int x = right - total;
    for (int i = 0; i < n; ++i) {
        int cw = s[i] == ':' ? 5 : 9;
        char ch[2] = {s[i], 0};
        canvas.drawString(ch, x + cw / 2, y);
        x += cw;
    }
    canvas.setTextDatum(TL_DATUM);
}

void ui_splash(float t) {
    if (!ready) return;
    canvas.fillSprite(COL_BG);
    const int cx = 120, cy = 44;
    for (int r = 9; r <= 27; r += 9) {
        canvas.fillSmoothCircle(cx, cy, r, COL_BORDER);
        canvas.fillSmoothCircle(cx, cy, r - 1, COL_BG);
    }
    float a = -1.57f + t * 6.2831853f * 1.5f;
    for (int i = 6; i >= 0; --i) {
        float b = a - i * 0.09f;
        uint16_t c = i == 0 ? COL_ACCENT : rgb565(0x00, 0x60 - i * 7, 0x3A - i * 4);
        wline(cx, cy, cx + cosf(b) * 26, cy + sinf(b) * 26, 0.9f, c);
    }
    canvas.fillSmoothCircle(cx, cy, 3, COL_ACCENT);
    say(APP_NAME, 120, 86, F_M, COL_TEXT, MC_DATUM);
    say("Who comes and goes on a Wi-Fi network", 120, 104, F_S, COL_MUTED, MC_DATUM);
    int bw = px(120 * (t > 1 ? 1 : t));
    canvas.fillSmoothRoundRect(60, 118, 120, 4, 2, COL_CARD);
    if (bw > 4) canvas.fillSmoothRoundRect(60, 118, bw, 4, 2, COL_ACCENT);
    say("v" APP_VERSION, 236, 126, F_S, COL_MUTED, TR_DATUM);
    present();
}

static bool before_join_hint(const ApInfo* ap) { return ap && (ap->saved || ap->open); }

void ui_wifi_list(int sel, bool can_back) {
    if (!ready) return;
    canvas.fillSprite(COL_BG);
    icon(IC_WIFI, 14, 12, 0.62f, COL_ACCENT, COL_BG);
    say("Pick a network", 28, 6, F_M, COL_TEXT);
    int n = scanner_ap_count();
    if (scanner_ap_busy()) {
        say("Scanning", 120, 64, F_M, COL_TEXT, MC_DATUM);
        int dots = (int)((millis() / 300) % 4);
        for (int i = 0; i < dots; ++i) canvas.fillSmoothCircle(108 + i * 8, 82, 2, COL_ACCENT);
        footer("", "", can_back ? "[ESC] Menu" : "");
        present();
        return;
    }
    if (n <= 0) {
        say("No networks", 120, 60, F_M, COL_TEXT, MC_DATUM);
        say("Move closer to the router", 120, 80, F_S, COL_MUTED, MC_DATUM);
        footer("", "", "[S] Scan");
        present();
        return;
    }
    if (sel >= n) sel = n - 1;
    if (sel < 0) sel = 0;
    int top = sel > 3 ? sel - 3 : 0;
    const char* here = scanner_ssid();
    for (int i = top; i < n && i < top + 4; ++i) {
        const ApInfo* ap = scanner_ap(i);
        if (!ap) continue;
        int y = 28 + (i - top) * 22;
        row_box(y, 20, i == sel, COL_CARD, COL_BORDER);
        const char* alias = ui_net_label(ap->ssid);
        bool aliased = alias != ap->ssid;
        bool conn = here[0] && strcmp(here, ap->ssid) == 0;
        const char* tag = conn ? "Here" : (ap->saved ? "Saved" : (ap->open ? "Open" : "Locked"));
        bool good = conn || ap->saved || ap->open;
        if (aliased) {
            say(alias, 12, y + 2, F_M, COL_ACCENT, TL_DATUM, 88);
            say(ap->ssid, 104, y + 6, F_S, COL_MUTED, TL_DATUM, 78);
        } else {
            say(ap->ssid, 12, y + 2, F_M, COL_TEXT, TL_DATUM, 160);
        }
        say(tag, 228, y + 6, F_S, good ? COL_HOME : COL_MUTED, TR_DATUM);
    }
    const ApInfo* cur = scanner_ap(sel);
    footer("[N] Name", before_join_hint(cur) ? "[OK] Join" : "[OK] Password", can_back ? "[ESC] Menu" : "[S] Scan");
    present();
}

static void input_box(int y, const char* value, const char* hint, int max_w) {
    rbox(16, y, 208, 26, 8, COL_CARD, COL_ACCENT, 1);
    bool empty = !value || !value[0];
    canvas.setFont(F_M);
    char shown[40];
    const char* src = empty ? hint : value;
    int len = (int)strlen(src);
    while (len > 0 && canvas.textWidth(src + ((int)strlen(src) - len)) > max_w) len--;
    snprintf(shown, sizeof(shown), "%s", src + ((int)strlen(src) - len));
    say(shown, 26, y + 13, F_M, empty ? COL_MUTED : COL_TEXT, ML_DATUM);
    int tw = empty ? 0 : canvas.textWidth(shown);
    if (((millis() / 420) & 1) == 0) canvas.fillRect(27 + tw, y + 5, 2, 16, COL_ACCENT);
}

void ui_wifi_pass(const char* ssid, const char* pass, bool show, bool open_net) {
    if (!ready) return;
    canvas.fillSprite(COL_BG);
    say("Password", 120, 8, F_M, COL_TEXT, TC_DATUM);
    say(ssid, 120, 30, F_S, COL_WIFI, TC_DATUM, 220);
    say(open_net ? "Open network" : "Needs a password", 120, 44, F_S, open_net ? COL_HOME : COL_MUTED, TC_DATUM);
    char masked[PASS_MAX];
    int len = pass ? (int)strlen(pass) : 0;
    for (int i = 0; i < len && i < PASS_MAX - 1; ++i) masked[i] = show ? pass[i] : '*';
    masked[len < PASS_MAX - 1 ? len : PASS_MAX - 1] = 0;
    input_box(60, masked, "", 186);
    footer("[TAB] Show", "[OK] Join", "[ESC] Back");
    present();
}

void ui_wifi_join(const char* ssid, int progress, int state) {
    if (!ready) return;
    canvas.fillSprite(COL_BG);
    uint16_t c = state < 0 ? COL_NEW : COL_ACCENT;
    icon(IC_WIFI, 120, 26, 1.2f, c, COL_BG);
    say(ui_net_label(ssid), 120, 54, F_M, COL_TEXT, MC_DATUM, 220);
    int p = progress < 0 ? 0 : (progress > 100 ? 100 : progress);
    rbox(30, 72, 180, 10, 5, COL_CARD, COL_BORDER, 1);
    int bw = (180 * p) / 100;
    if (bw > 10) canvas.fillSmoothRoundRect(30, 72, bw, 10, 5, c);
    char line[24];
    if (state > 0) snprintf(line, sizeof(line), "Connected");
    else if (state < 0) snprintf(line, sizeof(line), "Could not join");
    else snprintf(line, sizeof(line), "Connecting%.*s", (int)((millis() / 300) % 4), "...");
    say(line, 120, 98, F_S, state < 0 ? COL_NEW : COL_MUTED, MC_DATUM);
    footer("[ESC] Cancel", "", "");
    present();
}

void ui_net_name(const char* ssid, const char* edit) {
    if (!ready) return;
    canvas.fillSprite(COL_BG);
    say("Name this network", 120, 6, F_M, COL_TEXT, TC_DATUM);
    say(ssid, 120, 28, F_S, COL_WIFI, TC_DATUM, 220);
    input_box(44, edit, "e.g. Home, Work", 186);
    say("Empty = show the real name", 120, 84, F_S, COL_MUTED, TC_DATUM);
    footer("[OK] Save", "[DEL] Erase", "[ESC] Back");
    present();
}

void ui_menu(int idx, bool remote_on) {
    if (!ready) return;
    canvas.fillSprite(COL_BG);
    menu_focus += ((float)idx - menu_focus) * 0.34f;
    if (fabsf((float)idx - menu_focus) < 0.01f) menu_focus = (float)idx;
    say(ui_net_label(scanner_ssid()), 8, 3, F_M, COL_MUTED, TL_DATUM, 140);
    top_right_mark(3);

    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < MENU_COUNT; ++i) {
            float dist = (float)i - menu_focus;
            if (fabsf(dist) > 2.15f) continue;
            bool on = fabsf(dist) < 0.45f;
            if ((pass == 1) != on) continue;
            float sc = 1.f - fminf(0.38f, fabsf(dist) * 0.24f);
            float cx = 120.f + dist * 78.f;
            int w = px(62 * sc);
            int x = px(cx - w / 2.f);
            int y = px(22 + (1 - sc) * 10);
            if (on) canvas.fillSmoothRoundRect(x - 4, y - 4, w + 8, w + 8, 13, COL_GLOW);
            if (on) rbox(x, y, w, w, 10, COL_SEL, COL_ACCENT, 2);
            else rbox(x, y, w, w, 9, COL_TILE, COL_EDGE, 1);
            icon(kMenuIcon[i], px(cx), px(y + w * 0.5f), sc, on ? COL_ACCENT : COL_MUTED, on ? COL_SEL : COL_TILE);
        }
    }
    char label[28];
    if (idx == MENU_SOUND) snprintf(label, sizeof(label), "> Audio %s", sound_on() ? "ON" : "OFF");
    else if (idx == MENU_REMOTE) snprintf(label, sizeof(label), "> Remote watch %s", remote_on ? "ON" : "OFF");
    else snprintf(label, sizeof(label), "> %s", kMenuName[idx]);
    say(label, 120, 96, F_M, COL_ACCENT, TC_DATUM);
    const char* ok = idx == MENU_SOUND ? "[OK] Toggle" : (idx == MENU_REST ? "[OK] Rest" : "[OK] Open");
    footer("[< >] Move", ok, "[R] Rest");
    present();
}

static const char* title_of(const Device* d) {
    if (d->named && d->name[0]) return d->name;
    if (d->guess[0]) return d->guess;
    return d->mac;
}

static const char* last_octet(const char* ip) {
    const char* dot = ip ? strrchr(ip, '.') : nullptr;
    return dot ? dot : "";
}

void ui_devices(int sel) {
    if (!ready) return;
    canvas.fillSprite(COL_BG);
    say("Wi-Fi", 8, 3, F_M, COL_ACCENT);
    top_right_mark(3);
    int n = scanner_view_count(VIEW_DEVICES);
    if (n == 0) {
        say(scanner_sweeping() ? "Sweeping Wi-Fi" : "No answers yet", 120, 58, F_M, COL_TEXT, TC_DATUM);
        say(ui_net_label(scanner_ssid()), 120, 80, F_S, COL_MUTED, TC_DATUM, 220);
    } else {
        if (sel >= n) sel = n - 1;
        if (sel < 0) sel = 0;
        int top = sel > 3 ? sel - 3 : 0;
        for (int i = top; i < n && i < top + 4; ++i) {
            const Device* d = scanner_device(scanner_view_slot(VIEW_DEVICES, i));
            if (!d) continue;
            int y = 20 + (i - top) * 24;
            bool named = d->named != 0;
            row_box(y, 22, i == sel, named ? COL_SEL : COL_CARD, named ? COL_NAMED : COL_BORDER);
            uint16_t tc = named ? COL_ACCENT : (d->fresh ? COL_NEW : COL_TEXT);
            bool last = scanner_is_last(d);
            const char* tag = last ? "Last" : (d->fresh ? "New" : "");
            say(title_of(d), 10, y + 3, F_M, tc, TL_DATUM, tag[0] ? 100 : 148);
            if (tag[0]) say(tag, 114, y + 7, F_S, COL_NEW);
            const char* pill = d->home ? "Online" : "Offline";
            say(last_octet(d->ip), 152, y + 7, F_S, (d->fresh || last) ? COL_NEW : COL_MUTED);
            say(pill, 228, y + 7, F_S, d->home ? COL_HOME : COL_MUTED, TR_DATUM);
        }
    }
    footer("[OK] Name", "[S] Refresh", "[ESC] Menu");
    present();
}

void ui_rename(int slot, const char* edit) {
    if (!ready) return;
    canvas.fillSprite(COL_BG);
    say("Name & data", 120, 4, F_M, COL_ACCENT, TC_DATUM);
    const Device* d = scanner_device(slot);
    if (!d) {
        footer("", "", "[ESC] Back");
        present();
        return;
    }
    const char* st = !d->home ? "OFFLINE" : (d->fresh ? "NEW" : "ONLINE");
    uint16_t sc = d->fresh ? COL_NEW : (d->home ? COL_HOME : COL_MUTED);
    say(st, 120, 22, F_S, sc, TC_DATUM);
    char line[40];
    snprintf(line, sizeof(line), "%s  %s", d->guess[0] ? d->guess : "Unknown", d->mac);
    say(line, 120, 34, F_S, COL_TEXT, TC_DATUM, 228);
    say(d->ip[0] ? d->ip : "no IP", 120, 48, F_S, COL_WIFI, TC_DATUM);
    input_box(64, edit, "type a name", 186);
    footer("[OK] Save", "[DEL] Clear", "[ESC] Back");
    present();
}

void ui_alerts(int sel) {
    if (!ready) return;
    canvas.fillSprite(COL_BG);
    const char* net = ui_net_label(scanner_ssid());
    say(net[0] ? net : "Alerts", 8, 4, F_M, COL_TEXT, TL_DATUM, 120);
    say(alerts_on() ? "All alerts ON" : "All alerts OFF", 232, 8, F_S, alerts_on() ? COL_HOME : COL_NEW, TR_DATUM);
    int n = scanner_view_count(VIEW_NAMED);
    if (n == 0) {
        say("Nothing here yet", 120, 46, F_M, COL_TEXT, TC_DATUM);
        say("Name a device in Wi-Fi Devices", 120, 72, F_S, COL_MUTED, TC_DATUM);
        say("Then OK here = ALERT on or off", 120, 88, F_S, COL_MUTED, TC_DATUM);
    } else {
        if (sel >= n) sel = n - 1;
        if (sel < 0) sel = 0;
        int top = sel > 3 ? sel - 3 : 0;
        for (int i = top; i < n && i < top + 4; ++i) {
            const Device* d = scanner_device(scanner_view_slot(VIEW_NAMED, i));
            if (!d) continue;
            int y = 26 + (i - top) * 22;
            row_box(y, 20, i == sel, COL_CARD, COL_BORDER);
            say(title_of(d), 8, y + 2, F_M, COL_TEXT, TL_DATUM, 98);
            say(d->home ? "ONLINE" : "OFFLINE", 156, y + 6, F_S, d->home ? COL_HOME : COL_MUTED, TR_DATUM);
            say(d->alarm ? "ALERT" : "ALERT OFF", 228, y + 6, F_S, d->alarm ? COL_NEW : COL_MUTED, TR_DATUM);
        }
    }
    footer("[OK] Alert", "[A] All", "[ESC] Menu");
    present();
}

static const LogLine* log_row(int i, bool new_only) {
    int n = storage_log_count();
    int seen = 0;
    for (int k = 0; k < n; ++k) {
        const LogLine* L = storage_log_at(k);
        if (!L || (new_only && !L->fresh)) continue;
        if (seen++ == i) return L;
    }
    return nullptr;
}

int ui_log_count(bool new_only) {
    if (!new_only) return storage_log_count();
    int c = 0;
    for (int k = 0; k < storage_log_count(); ++k) {
        const LogLine* L = storage_log_at(k);
        if (L && L->fresh) c++;
    }
    return c;
}

void ui_log(int sel, bool new_only, bool confirm) {
    if (!ready) return;
    canvas.fillSprite(COL_BG);
    const char* net = ui_net_label(scanner_ssid());
    if (!net[0]) net = "No network";
    char head[40];
    snprintf(head, sizeof(head), "Log %s", net);
    say(head, 8, 4, F_M, COL_TEXT, TL_DATUM, 160);
    say(new_only ? "New only" : "All", 232, 8, F_S, new_only ? COL_NEW : COL_MUTED, TR_DATUM);
    if (confirm) {
        say("Clear this log?", 120, 44, F_M, COL_TEXT, TC_DATUM);
        say(net, 120, 66, F_M, COL_NEW, TC_DATUM, 200);
        say("Only this network", 120, 90, F_S, COL_MUTED, TC_DATUM);
        footer("[OK] Yes", "", "[ESC] No");
        present();
        return;
    }
    int n = ui_log_count(new_only);
    if (n == 0) {
        say(new_only ? "No new devices" : "Nothing yet", 120, 50, F_M, COL_TEXT, TC_DATUM);
        say(new_only ? "Never-seen devices land here" : "Arrivals land here with the time", 120, 76, F_S,
            COL_MUTED, TC_DATUM);
    } else {
        if (sel >= n) sel = n - 1;
        if (sel < 0) sel = 0;
        int top = sel > 3 ? sel - 3 : 0;
        for (int i = top; i < n && i < top + 4; ++i) {
            const LogLine* L = log_row(i, new_only);
            if (!L) continue;
            int y = 26 + (i - top) * 22;
            bool fresh = L->fresh != 0;
            row_box(y, 20, i == sel, fresh ? COL_NEWBG : COL_CARD, fresh ? COL_NEW : COL_BORDER);
            char when[8];
            day_mark(L->epoch, when, sizeof(when));
            say(when, 8, y + 2, F_M, COL_MUTED);
            bool out = L->kind == LOG_OUT;
            const char* kind = fresh ? "NEW" : (out ? "Left" : "Came");
            say(kind, 54, y + 2, F_M, (fresh || out) ? COL_NEW : COL_HOME);
            const char* who = scanner_saved_name(L->mac);
            if (!who || !who[0]) who = L->text;
            say(who, 104, y + 2, F_M, fresh ? COL_NEW : COL_TEXT, TL_DATUM, 126);
        }
    }
    footer(new_only ? "[N] All" : "[N] New only", "[DEL] Clear", "[ESC] Menu");
    present();
}

// Light grey, not white: a full-white block on this LCD blows out phone cameras.
static void draw_qr(const char* text, int x, int y, int box) {
    constexpr uint16_t paper = rgb565(0xC4, 0xC8, 0xC6);
    for (uint8_t version = 1; version <= 6; ++version) {
        QRCode qr;
        uint8_t buf[256];
        if (lgfx_qrcode_getBufferSize(version) > sizeof(buf)) break;
        if (lgfx_qrcode_initText(&qr, buf, version, 0, text) != 0) continue;
        int quiet = 2;
        int cell = box / (qr.size + quiet * 2);
        if (cell < 2) cell = 2;
        int side = cell * (qr.size + quiet * 2);
        int ox = x + (box - side) / 2;
        int oy = y + (box - side) / 2;
        canvas.fillRect(ox, oy, side, side, paper);
        int mx = ox + quiet * cell, my = oy + quiet * cell;
        for (int r = 0; r < qr.size; ++r)
            for (int c = 0; c < qr.size; ++c)
                if (lgfx_qrcode_getModule(&qr, c, r)) canvas.fillRect(mx + c * cell, my + r * cell, cell, cell, TFT_BLACK);
        return;
    }
}

static void progress_bar(int x, int y, int w, int p, uint16_t c) {
    if (p < 0) p = 0;
    if (p > 100) p = 100;
    rbox(x, y, w, 10, 5, COL_CARD, COL_BORDER, 1);
    int bw = (w * p) / 100;
    if (bw > 10) canvas.fillSmoothRoundRect(x, y, bw, 10, 5, c);
}

void ui_remote(uint8_t mode, int progress, const char* url, const char* msg) {
    (void)progress;
    (void)msg;
    if (!ready) return;
    canvas.fillSprite(COL_BG);
    if (mode == REMOTE_LIVE && url && url[0]) {
        draw_qr(url, 2, 2, 118);
        const int tx = 124, cx = 181;
        say("ON AIR", cx, 4, F_M, COL_ACCENT, TC_DATUM);
        say("1 Scan the QR", tx, 24, F_S, COL_TEXT);
        say("2 Open anywhere", tx, 36, F_S, COL_TEXT);
        say("No app needed", tx, 48, F_S, COL_HOME);
        const char* rest = url;
        if (!strncmp(url, "https://", 8)) rest = url + 8;
        else if (!strncmp(url, "http://", 7)) rest = url + 7;
        say("http://", tx, 58, F_S, COL_MUTED);
        say(rest, tx, 68, F_S, COL_WIFI);
        rbox(tx + 4, 80, 106, 22, 7, COL_SEL, COL_ACCENT, 1);
        say("[R] Rest mode", cx, 91, F_S, COL_ACCENT, MC_DATUM);
        say("No beep. Use phone", cx, 108, F_S, COL_MUTED, TC_DATUM);
        say("[OK] Off", cx, 122, F_S, COL_MUTED, TC_DATUM);
        present(false);
        return;
    }
    say("Remote watch", 8, 3, F_M, COL_ACCENT);
    bool on = mode != REMOTE_OFF;
    say(on ? "ON" : "OFF", 232, 3, F_M, on ? COL_HOME : COL_MUTED, TR_DATUM);
    if (mode == REMOTE_FAIL) {
        say("Not on a Wi-Fi", 120, 40, F_M, COL_NEW, TC_DATUM);
        say("Join a network first.", 120, 66, F_S, COL_MUTED, TC_DATUM);
        say("Then the QR will work.", 120, 82, F_S, COL_MUTED, TC_DATUM);
        footer("[OK] Off", "", "[ESC] Menu");
    } else {
        if (mode == REMOTE_LINKING) {
            say("Opening a public link.", 120, 40, F_M, COL_TEXT, TC_DATUM);
            say("Any browser, away from home.", 120, 58, F_M, COL_MUTED, TC_DATUM);
            say("Never a home address.", 120, 82, F_M, COL_MUTED, TC_DATUM);
            footer("[OK] Off", "", "[ESC] Menu");
        } else {
            say("A public page in any browser.", 120, 28, F_M, COL_TEXT, TC_DATUM);
            say("It works away from home.", 120, 46, F_M, COL_TEXT, TC_DATUM);
            say("Who is here, who just left,", 120, 70, F_M, COL_MUTED, TC_DATUM);
            say("and you can name them.", 120, 88, F_M, COL_MUTED, TC_DATUM);
            footer("[OK] Turn on", "", "[ESC] Menu");
        }
    }
    present();
}

void ui_rest_info(int secs_left, bool from_remote) {
    if (!ready) return;
    canvas.fillSprite(COL_BG);
    title_bar(IC_REST, from_remote ? "Quiet rest" : "Rest mode");
    say("The screen turns off,", 10, 34, F_M, COL_TEXT);
    say("to use less battery.", 10, 52, F_M, COL_TEXT);
    const char* a;
    const char* b;
    if (from_remote) {
        a = "This one stays quiet.";
        b = "Alerts go to the phone.";
    } else if (!sound_on()) {
        a = "A small notice pops up.";
        b = "Sound is OFF.";
    } else {
        a = "A small notice pops up.";
        b = "Sound still beeps.";
    }
    uint16_t col = from_remote || !sound_on() ? COL_NEW : COL_TEXT;
    say(a, 10, 70, F_M, col);
    say(b, 10, 88, F_M, col);
    char mid[16];
    snprintf(mid, sizeof(mid), "Dark in %d", secs_left);
    footer("[OK] Now", mid, "[ESC] Cancel");
    present();
}

void ui_rest() {
    if (!ready) return;
    canvas.fillSprite(COL_DIMBG);
    present(false);
}

void ui_help(int page) {
    if (!ready) return;
    if (page < 0 || page >= HELP_PAGES) page = 0;
    if (page == HELP_PAGES - 1) {
        ui_author();
        return;
    }
    const HelpPage& p = kHelp[page];
    canvas.fillSprite(COL_BG);
    title_bar(p.icon, p.title);
    say(p.l1, 10, 34, F_M, COL_TEXT);
    say(p.l2, 10, 52, F_M, COL_TEXT);
    say(p.l3, 10, 70, F_M, COL_TEXT);
    say(p.tip, 10, 94, F_M, COL_NEW);
    char mid[12];
    snprintf(mid, sizeof(mid), "%d / %d", page + 1, HELP_PAGES);
    footer(page == HELP_PAGES - 1 ? "[OK] Start" : "[OK] Next", mid, "[ESC] Menu");
    present();
}

void ui_popup(const Popup* p) {
    if (!ready || !p) return;
    const int y = 64;
    uint16_t edge = p->fresh ? COL_NEW : (p->arrived ? COL_HOME : COL_NEW);
    rbox(6, y, 228, 50, 8, COL_CARD, edge, 2);
    const char* tag = p->fresh ? "NEW DEVICE" : (p->arrived ? "CONNECTED" : "DISCONNECTED");
    say(tag, 16, y + 4, F_S, edge);
    char when[8];
    hm(p->epoch, when, sizeof(when));
    say(when, 222, y + 4, F_S, COL_MUTED, TR_DATUM);
    say(p->name, 16, y + 16, F_M, COL_TEXT, TL_DATUM, 160);
    const char* tail = strrchr(p->ip, '.');
    if (tail && tail[1]) say(tail, 222, y + 20, F_S, COL_WIFI, TR_DATUM);
    if (p->sticky && !sound_on()) say("Sound OFF", 16, y + 36, F_S, COL_NEW);
    say("[OK] Close", 222, y + 36, F_S, COL_ACCENT, TR_DATUM);
    hold_frame = false;
    present();
}
