#include "price_query.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <ctime>
#include <vector>

#include <driver/uart.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <lvgl.h>

#include "application.h"
#include "board.h"
#include "display.h"
#include "display/lvgl_display/lvgl_font.h"
#include "mcp_server.h"
#include "settings.h"
#include <esp_heap_caps.h>
#include <miniz.h>
#include "pinyin_table.h"
#include "v40_art.h"

// Optional, device-owner configuration. Keep it outside source releases.
#if __has_include("xiaoyi_site_config.h")
#include "xiaoyi_site_config.h"
#else
#define XIAOYI_ADMIN_PIN ""
#define XIAOYI_VOICE_ENTER ""
#define XIAOYI_VOICE_EXIT ""
#endif

static_assert(sizeof(XIAOYI_ADMIN_PIN) == 1 || sizeof(XIAOYI_ADMIN_PIN) == 5,
              "XIAOYI_ADMIN_PIN must contain four digits");
LV_FONT_DECLARE(BUILTIN_TEXT_FONT);

#define TAG "PriceQuery"

// Embedded price DB: barcode \t name \t price_fen per line (2905 items).
extern const uint8_t price_db_tsv_start[] asm("_binary_price_db_tsv_start");
extern const uint8_t price_db_tsv_end[] asm("_binary_price_db_tsv_end");

extern const lv_font_t xiaoyi_bold_45;  // xiaoyi_bold45_font.cc
extern const lv_font_t xiaoyi_supplement_30;  // xiaoyi_supplement_font.cc

namespace price_query {
namespace {

struct Item {
    std::string barcode;
    std::string name;
    int price_fen;
};

std::string FormatPrice(int fen) {
    char buf[32];
    snprintf(buf, sizeof(buf), "¥%d.%02d", fen / 100, fen % 100);
    return buf;
}

std::string FormatItem(const Item& it) {
    return it.name + " " + FormatPrice(it.price_fen);
}

// Display name: drop trailing internal codes like "/0043/3014" so the
// spec (330ML/500ML/2L) stays visible and same-name items differ.
std::string DisplayName(const std::string& name) {
    size_t slash = name.find('/');
    if (slash != std::string::npos && slash > 0) {
        bool code = true;
        for (size_t i = slash; i < name.size(); i++)
            if (name[i] != '/' && !isdigit((unsigned char)name[i])) code = false;
        if (code) return name.substr(0, slash);
    }
    return name;
}

// Local items added/overridden by the owner in admin mode, persisted
// in NVS (survives power-off; a full 0x0 reflash still wipes NVS).
// A local entry wins over the embedded DB entry with the same barcode,
// which is how price edits of existing products work.
std::vector<Item> g_local_items;

void LoadLocalItems() {
    Settings settings("xiaoyi", false);
    std::string data = settings.GetString("local_items", "");
    size_t pos = 0;
    while (pos < data.size()) {
        size_t nl = data.find('\n', pos);
        if (nl == std::string::npos) nl = data.size();
        std::string line = data.substr(pos, nl - pos);
        size_t t1 = line.find('\t');
        size_t t2 = t1 == std::string::npos ? t1 : line.find('\t', t1 + 1);
        if (t2 != std::string::npos) {
            g_local_items.push_back({line.substr(0, t1),
                                     line.substr(t1 + 1, t2 - t1 - 1),
                                     atoi(line.c_str() + t2 + 1)});
        }
        pos = nl + 1;
    }
    ESP_LOGI(TAG, "Loaded %d local items from NVS", (int)g_local_items.size());
}

void SaveLocalItems() {
    std::string data;
    for (auto& it : g_local_items) {
        data += it.barcode + "\t" + it.name + "\t" +
                std::to_string(it.price_fen) + "\n";
    }
    Settings settings("xiaoyi", true);
    settings.SetString("local_items", data);
}

// Scan local items first, then embedded TSV (skipping barcodes that
// have a local override); collect items matching predicate, cap limit.
template <typename Pred>
std::vector<Item> Scan(Pred pred, size_t limit) {
    std::vector<Item> out;
    for (auto& it : g_local_items) {
        if (out.size() >= limit) return out;
        if (pred(it)) out.push_back(it);
    }
    const char* p = reinterpret_cast<const char*>(price_db_tsv_start);
    const char* end = reinterpret_cast<const char*>(price_db_tsv_end);
    while (p < end && out.size() < limit) {
        const char* nl = static_cast<const char*>(memchr(p, '\n', end - p));
        if (!nl) nl = end;
        // fields: barcode \t name \t price
        const char* t1 = static_cast<const char*>(memchr(p, '\t', nl - p));
        if (t1) {
            const char* t2 = static_cast<const char*>(memchr(t1 + 1, '\t', nl - t1 - 1));
            if (t2) {
                Item it{std::string(p, t1), std::string(t1 + 1, t2),
                        atoi(std::string(t2 + 1, nl).c_str())};
                bool overridden = false;
                for (auto& li : g_local_items)
                    if (li.barcode == it.barcode) overridden = true;
                if (!overridden && pred(it)) out.push_back(std::move(it));
            }
        }
        p = nl + 1;
    }
    return out;
}

bool AllDigits(const std::string& s) {
    return !s.empty() &&
           std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

// V42: normalise a voice transcript before display/query.
// - strip punctuation and spaces ("042118。" -> "042118")
// - homophone wake name unified to the real one (小益 -> 小易)
// - strip wake-word prefixes, so a bare "你好小易" cleans to empty
//   (caller stays on the listening page instead of searching for
//   the wake word itself, which V41 did: query showed 你好小益)
std::string CleanVoiceQuery(const std::string& raw) {
    static const char* kPunct[] = {"。", "！", "？", "，", "、", "；", "：",
                                   "·", "…", "「", "」", "『", "』", "《", "》",
                                   "（", "）", "【", "】", "“", "”", "‘", "’"};
    std::string q;
    for (size_t i = 0; i < raw.size();) {
        unsigned char c = raw[i];
        size_t len = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2
                     : (c & 0xF0) == 0xE0 ? 3 : 4;
        if (i + len > raw.size()) len = raw.size() - i;
        std::string ch = raw.substr(i, len);
        i += len;
        bool punct = len == 1 && (std::string(" .,!?;:|/\\@#$%^&*_+=~`'\"()[]{}<>\t\r\n")
                                      .find(ch[0]) != std::string::npos);
        for (const char* w : kPunct)
            if (ch == w) punct = true;
        if (!punct) q += ch;
    }
    for (size_t pos; (pos = q.find("小益")) != std::string::npos;)
        q.replace(pos, strlen("小益"), "小易");
    static const char* kWake[] = {"你好小易", "你好小智", "小易"};
    bool stripped = true;
    while (stripped) {
        stripped = false;
        for (const char* w : kWake) {
            size_t n = strlen(w);
            if (q.compare(0, n, w) == 0) {
                q.erase(0, n);
                stripped = true;
            }
        }
    }
    return q;
}

// V48: strip price-question phrasing around the product name.
// Prefix/suffix only -- the old code erased "的" anywhere, which
// broke names like 抓鱼的猫. Never strip down to empty.
std::string CleanQueryForPrice(const std::string& raw) {
    std::string q = CleanVoiceQuery(raw);
    static const char* kPrefix[] = {"请问一下", "请问", "帮我查一下", "帮我查",
                                    "查一下", "查查", "我想买", "我要买",
                                    "我想查", "有没有", "麻烦"};
    static const char* kSuffix[] = {"卖多少钱", "要多少钱", "多少钱", "怎么卖",
                                    "什么价格", "什么价", "价格是多少", "价格",
                                    "售价", "单价", "有吗", "卖吗", "呢", "啊",
                                    "呀", "吧"};
    bool changed = true;
    while (changed) {
        changed = false;
        for (const char* w : kPrefix) {
            size_t n = strlen(w);
            if (q.size() > n && q.compare(0, n, w) == 0) {
                q.erase(0, n);
                changed = true;
            }
        }
        for (const char* w : kSuffix) {
            size_t n = strlen(w);
            if (q.size() > n && q.compare(q.size() - n, n, w) == 0) {
                q.erase(q.size() - n);
                changed = true;
            }
        }
    }
    return q;
}

// ---- V48 fuzzy voice matching ----
// Non-standard Mandarin makes STT return homophones (东方树叶 ->
// 东方树业) and the old substring search found nothing. When the
// substring search misses, align the query tokens to each product
// name as a subsequence with integer costs: exact char 0, same
// confusion-normalised pinyin 12, similar syllable 55, different
// char 100, skipped name char (internal gap) 18, skipped query
// char 85. Score = 1000 - cost*10/query_len. Pinyin table covers
// price_db chars + GB2312 (pinyin_table.h, ~27KB flash).
struct FuzzyToken {
    uint32_t cp;
    uint16_t syl;  // 0 = none (ASCII / unknown char)
};

uint16_t PinyinOf(uint32_t cp) {
    size_t lo = 0, hi = sizeof(kPinyinTable) / sizeof(kPinyinTable[0]);
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        uint32_t c = kPinyinTable[mid] >> 16;
        if (c < cp) lo = mid + 1;
        else if (c > cp) hi = mid;
        else return static_cast<uint16_t>(kPinyinTable[mid] & 0xFFFF);
    }
    return 0;
}

std::vector<FuzzyToken> FuzzyTokens(const std::string& s) {
    std::vector<FuzzyToken> out;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = s[i];
        size_t len = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2
                     : (c & 0xF0) == 0xE0 ? 3 : 4;
        if (i + len > s.size()) break;
        uint32_t cp = c & (len == 1 ? 0x7F : len == 2 ? 0x1F : len == 3 ? 0x0F : 0x07);
        for (size_t k = 1; k < len; k++) cp = (cp << 6) | (s[i + k] & 0x3F);
        i += len;
        if (cp >= 0x4E00 && cp <= 0x9FFF) {
            out.push_back({cp, PinyinOf(cp)});
        } else if (cp < 0x80 && isalnum(static_cast<unsigned char>(cp))) {
            out.push_back({static_cast<uint32_t>(tolower(static_cast<unsigned char>(cp))), 0});
        }
    }
    return out;
}

int FuzzySubCost(const FuzzyToken& a, const FuzzyToken& b) {
    if (a.cp == b.cp) return 0;
    if (a.syl && b.syl) {
        if (a.syl == b.syl) return 12;
        if (kSylHead[a.syl] == kSylHead[b.syl] ||
            kSylTail[a.syl] == kSylTail[b.syl])
            return 55;
    }
    return 100;
}

int FuzzyScore(const std::vector<FuzzyToken>& q,
               const std::vector<FuzzyToken>& nt) {
    const int kInf = 1 << 28;
    std::vector<int> dp(nt.size() + 1, 0), ndp(nt.size() + 1, kInf);
    for (size_t i = 1; i <= q.size(); i++) {
        ndp[0] = 85 * static_cast<int>(i);
        for (size_t j = 1; j <= nt.size(); j++) {
            int best = dp[j - 1] + FuzzySubCost(q[i - 1], nt[j - 1]);
            best = std::min(best, ndp[j - 1] + 18);  // skip name char
            best = std::min(best, dp[j] + 85);       // skip query char
            ndp[j] = best;
        }
        dp.swap(ndp);
    }
    int cost = *std::min_element(dp.begin(), dp.end());
    return 1000 - cost * 10 / static_cast<int>(q.size());
}

int FuzzyThreshold(size_t qlen) {
    switch (qlen) {
        case 2: return 900;
        case 3: return 720;
        case 4: return 700;
        case 5: return 600;
        default: return 620;
    }
}

std::string JoinItems(const std::vector<Item>& items, const char* header) {
    (void)header;
    // v15: never read items aloud one by one. The screen shows the
    // result; speech is one short line, then back to wake-waiting.
    if (items.empty()) return "没查询到商品，请重新输入";
    return "找到了，请看屏幕";
}

// Structured result shared by voice/STT/MCP/scanner display and TTS text.
struct QueryResult {
    std::vector<Item> items;
    std::string text;    // spoken / MCP return text (unchanged format)
    std::string title;   // card panel header
};

QueryResult QueryStructured(const std::string& raw);
// expect_tts: voice/MCP results are spoken afterwards, so the 10s
// auto-hide countdown starts at OnAnswerDone() (TTS stop), with a long
// safety timeout in case no TTS ever arrives. Scanner results have no
// TTS, so their countdown starts immediately.
void ShowCards(const QueryResult& r, bool expect_tts);
void V40ShowCards(const QueryResult&,bool);
void V40SetFullMode(bool);
void V40Init();
const lv_font_t* V41TextFont();
void V40Stt(const std::string&);
void OpenPinPanel();
bool AdminActive();
bool AdminFullMode();
void AdminOnScan(const std::string& barcode);

// Spurious "没查到" guard (v14): the voice pipeline can emit an
// empty-result query (partial STT / LLM tool call with a wrong
// keyword) moments before the real query lands, flashing the
// not-found page first. Empty voice results are held 2.5s and
// cancelled if a found result arrives; empty results right after a
// found one are dropped. Scanner empty results show immediately.
QueryResult g_pending_empty;
bool g_pending_empty_valid = false;
bool g_pending_empty_tts = true;
esp_timer_handle_t g_pending_empty_timer = nullptr;
int64_t g_last_found_us = 0;

// Result/TTS sync (v21, fixed v22): the STT intercept knows the
// result ~2s before the voice is heard. v21 released the panel on
// the server's TTS "start" JSON, but that message arrives well
// before the first audio frame is synthesized/streamed, so on the
// real device text still led voice by ~2s. v22 releases on the
// first incoming TTS audio packet instead (OnTtsAudio), which is
// within a frame or two of audible speech. A 6s fallback shows the
// result anyway if no audio ever arrives (LLM/network failure),
// so a query is never silently swallowed.
QueryResult g_held_result;
std::string g_last_query_raw, g_last_query_text;  // V43 result cache
int64_t g_last_query_us = 0;
bool g_held_valid = false;
esp_timer_handle_t g_held_timer = nullptr;
bool g_tts_started_during_empty = false;

void FlushHeldResult() {
    if (!g_held_valid) return;
    g_held_valid = false;
    if (g_held_timer) esp_timer_stop(g_held_timer);
    QueryResult r = g_held_result;
    Application::GetInstance().Schedule([r]() { ShowCards(r, true); });
}

void HeldFallbackCb(void*) {
    ESP_LOGI(TAG, "Held result fallback: no TTS audio in 6s, showing now");
    FlushHeldResult();
}

void HoldForTts(const QueryResult& r) {
    g_held_result = r;
    g_held_valid = true;
    if (!g_held_timer) {
        const esp_timer_create_args_t args = {
            .callback = HeldFallbackCb, .arg = nullptr,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "held_result", .skip_unhandled_events = true};
        esp_timer_create(&args, &g_held_timer);
    }
    esp_timer_stop(g_held_timer);
    esp_timer_start_once(g_held_timer, 6000000);
}

void PendingEmptyCb(void*) {
    if (!g_pending_empty_valid) return;
    g_pending_empty_valid = false;
    QueryResult r = g_pending_empty;
    bool tts = g_pending_empty_tts;
    if (tts && !g_tts_started_during_empty) {
        HoldForTts(r);
        return;
    }
    g_tts_started_during_empty = false;
    Application::GetInstance().Schedule([r, tts]() { ShowCards(r, tts); });
}

void CancelPendingEmpty() {
    g_pending_empty_valid = false;
    g_tts_started_during_empty = false;
    if (g_pending_empty_timer) esp_timer_stop(g_pending_empty_timer);
}

void ShowOnScreen(const std::string& raw_query, bool expect_tts = true) {
    if (AdminActive() && !AdminFullMode()) return;
    // Voice flow shows the result directly at STT time; the MCP tool
    // call for the same query arrives seconds later and must not
    // re-pop the panel (店主: correct barcode should go straight
    // to the result, no dialog first / no double pop).
    static std::string last_query;
    static bool last_expect_tts = false;
    static int64_t last_us = 0;
    int64_t now = esp_timer_get_time();
    if (raw_query == last_query && expect_tts == last_expect_tts &&
        now - last_us < 8000000) {
        ESP_LOGI(TAG, "Duplicate query display skipped: %s", raw_query.c_str());
        return;
    }
    last_query = raw_query;
    last_expect_tts = expect_tts;
    last_us = now;
    QueryResult r = QueryStructured(raw_query);
    g_last_query_raw = raw_query; g_last_query_text = r.text;
    g_last_query_us = now;
    if (!r.items.empty()) {
        g_last_found_us = now;
        CancelPendingEmpty();
    } else if (expect_tts) {
        if (now - g_last_found_us < 8000000) {
            ESP_LOGI(TAG, "Empty result after found result skipped");
            return;
        }
        g_pending_empty = r;
        g_pending_empty_tts = expect_tts;
        g_pending_empty_valid = true;
        if (!g_pending_empty_timer) {
            const esp_timer_create_args_t args = {
                .callback = PendingEmptyCb, .arg = nullptr,
                .dispatch_method = ESP_TIMER_TASK,
                .name = "pending_empty", .skip_unhandled_events = true};
            esp_timer_create(&args, &g_pending_empty_timer);
        }
        esp_timer_stop(g_pending_empty_timer);
        esp_timer_start_once(g_pending_empty_timer, 2500000);
        return;
    }
    if (expect_tts) {
        // Voice/MCP: hold until TTS starts so text and voice land
        // together (v21). Scanner (expect_tts=false) shows at once.
        HoldForTts(r);
        return;
    }
    Application::GetInstance().Schedule(
        [r, expect_tts]() { ShowCards(r, expect_tts); });
}

// ---- Touch keypad (tail-6 entry) ----
// v4 UI: full-screen white panel. Left = result column (tail digits,
// wrapped product name, oversized red price on its own line), right =
// large keypad. Hidden by default; only a small "查价" pill shows at
// bottom-right so the assistant face/chat stay clear while idle.
std::string g_tail_input;
lv_obj_t* g_tail_label = nullptr;
lv_obj_t* g_tail_title = nullptr;
lv_obj_t* g_name_label = nullptr;
lv_obj_t* g_price_label = nullptr;
lv_obj_t* g_hint_label = nullptr;
lv_obj_t* g_panel = nullptr;
lv_obj_t* g_toggle_btn = nullptr;
bool g_admin_full = false;
// v37 GM60 diagnostics shown tiny beside the version tag.
volatile int g_scan_bytes = 0;   // raw bytes ever received from module
volatile int g_scan_baud = 0;    // locked baud, 0 = module never answered
lv_obj_t* g_scan_label = nullptr;  // v23 full-function chat (owner only); declared here for the toggle guard

// ---- v26 warm-light tokens, matched to the standby hero image ----
// 店主: every inner page in the standby style. No photo under the
// price pages (readability); instead the hero's left-wall warm white
// as bg, white rounded cards, dark-brown ink, Apple blue primary,
// dark-red price/accent -- one palette for result/table/keypad/
// not-found/admin/PIN/full-chat.
const lv_color_t kBg = lv_color_hex(0xF7EFE2);       // warm white wall
const lv_color_t kCard = lv_color_hex(0xFFFFFF);     // white card
const lv_color_t kInk = lv_color_hex(0x2B2118);      // dark brown ink
const lv_color_t kMuted = lv_color_hex(0x6B5744);  // v27 darker: contrast    // warm secondary
const lv_color_t kPriceRed = lv_color_hex(0xB03A2E); // dark red
const lv_color_t kKeyBg = lv_color_hex(0xFFFFFF);    // calculator key
const lv_color_t kFuncBg = lv_color_hex(0xF0E2CE);   // function key/pill
const lv_color_t kPressed = lv_color_hex(0xE7D6BC);  // pressed state
const lv_color_t kHairline = lv_color_hex(0xE3D3BA); // hairline divider
const lv_color_t kAccent = lv_color_hex(0x007AFF);   // Apple blue
const lv_color_t kSelRow = lv_color_hex(0xFBF3E4);   // selected admin row
// V41 admin page in V40 style (light blue bg, white cards, blue primary)
const lv_color_t kV41Bg = lv_color_hex(0xF2F7FE);
const lv_color_t kV41Ink = lv_color_hex(0x24374E);
const lv_color_t kV41Muted = lv_color_hex(0x697E98);
const lv_color_t kV41Border = lv_color_hex(0xA9C2E4);
const lv_color_t kV41Sel = lv_color_hex(0xE9F2FF);
const lv_color_t kV41Blue = lv_color_hex(0x267CF4);

// v27 bold 45px subset font for fixed UI text (see
// xiaoyi_bold45_font.cc). 店主: text looked blurry -- the 30px
// regular base font was transform-upscaled 1.25-3.5x everywhere.
// Bold45 rendered native and scaled back 2/3 = same visual size,
// sharper and heavier strokes. Dynamic text falls back to base.
void ApplyBold(lv_obj_t* lbl, int scale = 170, bool centered = false) {
    // 45px glyphs at scale/256; 170 ~= native 30px visual size.
    // Pivot always top-left. Centred labels are positioned with a
    // precomputed offset (CenterBold below), NOT a centre pivot:
    // v29's LV_PCT(50) pivot made every centred label take LVGL's
    // transform-redraw path with a centre-anchored invalidation box,
    // and on device v29 stuttered during TTS and flowered/blacked
    // out on the multi-result card. A static offset is free.
    (void)centered;
    lv_obj_set_style_text_font(lbl, &xiaoyi_bold_45, 0);
    lv_obj_set_style_transform_scale(lbl, scale, 0);
    lv_obj_set_style_transform_pivot_x(lbl, 0, 0);
    lv_obj_set_style_transform_pivot_y(lbl, 0, 0);
}

// Centre a bold scaled label in its parent by precomputed offset.
// Scaling about the top-left shrinks the visual box toward the
// layout box's top-left, so centring the layout box leaves the
// visual text left/up by (layout-visual)/2; shift back by that.
// dy_extra: optical correction for glyphs that sit low in the em
// box (decimal point) -- negative moves up.
void CenterBold(lv_obj_t* lbl, int scale, int dy_extra = 0) {
    lv_obj_update_layout(lbl);
    int w = lv_obj_get_width(lbl);
    int h = lv_obj_get_height(lbl);
    int dx = (w - w * scale / 256) / 2;
    int dy = (h - h * scale / 256) / 2 + dy_extra;
    lv_obj_align(lbl, LV_ALIGN_CENTER, dx, dy);
}

// v28: bold45 labels have a 66px line height and layout widths
// 1.5x their visual size, so a centred label's layout box is
// wider/taller than its button. LVGL clips children to the
// button's rounded corner by default, which cut 清空/退格 edges
// and ate the 退 of 退出全功能 on device. Buttons carrying bold
// labels must not clip their children.
void NoClip(lv_obj_t* btn) {
    lv_obj_set_style_clip_corner(btn, false, 0);
    lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLLABLE);
}

void StylePlain(lv_obj_t* obj) {
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
}

// Scaled label: LVGL transform scale does not affect layout, so the
// caller must reserve (width*scale/256) x (lines*line_height*scale/256)
// pixels of visual space. Pivot at top-left keeps growth predictable.
lv_obj_t* MakeScaledLabel(lv_obj_t* parent, int width, int scale,
                          bool bold = true) {
    lv_obj_t* lbl = lv_label_create(parent);
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_WRAP);
    if (bold) {
        // Same chars/line and visual size as 30px at `scale`, but
        // glyphs rasterised at 45px bold: box 1.5x, scale 2/3.
        lv_obj_set_width(lbl, width * 3 / 2);
        lv_obj_set_style_text_font(lbl, &xiaoyi_bold_45, 0);
        lv_obj_set_style_transform_scale(lbl, scale * 2 / 3, 0);
    } else {
        // Dynamic text (product names): base font, old geometry.
        lv_obj_set_width(lbl, width);
        lv_obj_set_style_transform_scale(lbl, scale, 0);
    }
    lv_obj_set_style_transform_pivot_x(lbl, 0, 0);
    lv_obj_set_style_transform_pivot_y(lbl, 0, 0);
    lv_obj_set_style_text_color(lbl, kInk, 0);
    return lbl;
}

void ShowResult(const std::string& name, const std::string& price,
                const std::string& hint) {
    if (g_name_label) {
        // Multi-line lists use a smaller scale to fit the fixed name zone.
        bool multi = name.find('\n') != std::string::npos;
        bool not_found = price == "?";
        // v22: not-found message is 12 glyphs; in the 293-wide box it
        // wrapped ragged (9+3) and read as misaligned on device.
        // Widen the layout box to the full card inner width (440) at
        // native scale: 12 glyphs * ~35px = ~420 < 440, one line,
        // text-align center on card center 258 (x=38, visual 440).
        lv_obj_set_width(g_name_label, not_found ? 440 : 293);
        lv_obj_set_style_transform_scale(
            g_name_label, multi || not_found ? 256 : 384, 0);
        // Multi-line list uses the empty price band above.
        lv_obj_align(g_name_label, LV_ALIGN_TOP_LEFT, 38,
                     multi ? 170 : not_found ? 272 : 262);
        lv_label_set_text(g_name_label, name.c_str());
    }
    if (g_price_label) {
        lv_label_set_text(g_price_label, price.c_str());
        lv_obj_set_style_text_color(g_price_label,
                                    price == "?" ? kMuted : kPriceRed, 0);
    }
    if (g_hint_label) {
        lv_label_set_text(g_hint_label, hint.c_str());
        // v22: not-found hint sits higher, clear of the card bottom.
        lv_obj_align(g_hint_label, LV_ALIGN_TOP_LEFT, 66,
                     price == "?" ? 368 : 400);
    }
}

// Structured tail lookup for the keypad UI (voice/MCP keep using Query()).
void KeypadLookup() {
    if (g_tail_input.empty()) {
        ShowResult("", "", "");
        return;
    }
    const std::string& q = g_tail_input;
    auto items = Scan(
        [&](const Item& it) {
            return it.barcode.size() >= q.size() &&
                   it.barcode.compare(it.barcode.size() - q.size(), q.size(), q) == 0;
        },
        6);
    if (items.empty()) {
        // Apple-style not-found in the keypad card too: big muted
        // glyph in the price slot, message below, guidance hint.
        // Hide the tail digits first (v20): the "?" price slot overlaps
        // them, which read as a misaligned page on the real device.
        if (g_tail_label) lv_obj_add_flag(g_tail_label, LV_OBJ_FLAG_HIDDEN);
        if (g_tail_title) lv_obj_add_flag(g_tail_title, LV_OBJ_FLAG_HIDDEN);
        // v22: shortened hint (12 glyphs) fits one line in the card;
        // the old 16-glyph line wrapped and the last glyph fell out
        // of the card bottom on the real device.
        ShowResult("没查询到商品，请重新输入", "?", "请确认后六位再试");
    } else if (items.size() == 1) {
        // Found: tail digits no longer needed on screen (v15).
        if (g_tail_label) lv_obj_add_flag(g_tail_label, LV_OBJ_FLAG_HIDDEN);
        if (g_tail_title) lv_obj_add_flag(g_tail_title, LV_OBJ_FLAG_HIDDEN);
        ShowResult(DisplayName(items[0].name),
                   FormatPrice(items[0].price_fen), "");
    } else {
        if (g_tail_label) lv_obj_add_flag(g_tail_label, LV_OBJ_FLAG_HIDDEN);
        if (g_tail_title) lv_obj_add_flag(g_tail_title, LV_OBJ_FLAG_HIDDEN);
        std::string names;
        size_t shown = std::min<size_t>(items.size(), 4);
        for (size_t i = 0; i < shown; i++) {
            if (i) names += "\n";
            names += DisplayName(items[i].name) + "  " +
                     FormatPrice(items[i].price_fen);
        }
        ShowResult(names, "", "有多个商品，请输条码确认");
    }
}

void SetKeypadVisible(bool visible) {
    if (g_panel) {
        if (visible) {
            lv_obj_clear_flag(g_panel, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(g_panel);  // above avatar hit-area (v18)
        }
        else lv_obj_add_flag(g_panel, LV_OBJ_FLAG_HIDDEN);
    }
    if (g_toggle_btn) {
        // Toggle button only shown while keypad is hidden, so it never
        // covers the assistant face / chat text during conversation.
        // v29 (店主): no 查价 pill in full-function mode.
        if (visible || g_admin_full) lv_obj_add_flag(g_toggle_btn, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_clear_flag(g_toggle_btn, LV_OBJ_FLAG_HIDDEN);
    }
}

void ToggleEvent(lv_event_t* e) {
    bool show = lv_event_get_user_data(e) != nullptr;
    SetKeypadVisible(show);
}

void RefreshTailLabel() {
    // While entering (<6 digits) the tail slots show again.
    if (g_tail_input.size() < 6) {
        if (g_tail_label) lv_obj_clear_flag(g_tail_label, LV_OBJ_FLAG_HIDDEN);
        if (g_tail_title) lv_obj_clear_flag(g_tail_title, LV_OBJ_FLAG_HIDDEN);
    }
    if (g_tail_label) {
        // Show 6 slots, unfilled ones as underscores: "8 8 6 4 5 _"
        std::string t;
        for (int i = 0; i < 6; i++) {
            if (i) t += " ";
            t += i < static_cast<int>(g_tail_input.size()) ? g_tail_input[i] : '_';
        }
        lv_label_set_text(g_tail_label, t.c_str());
    }
}

void KeypadEvent(lv_event_t* e) {
    const char* key = static_cast<const char*>(lv_event_get_user_data(e));
    if (strcmp(key, "CLR") == 0) {
        g_tail_input.clear();
        ShowResult("", "", "");
    } else if (strcmp(key, "C") == 0) {
        // Backspace: delete one digit.
        if (!g_tail_input.empty()) g_tail_input.pop_back();
        if (g_tail_input.empty())
            ShowResult("", "", "");
        else if (g_tail_input.size() == 6)
            KeypadLookup();
    } else {
        // After a result (6 digits shown), typing a digit starts a
        // fresh query for the next product without clearing first.
        if (g_tail_input.size() >= 6) {
            g_tail_input.clear();
            ShowResult("", "", "");
        }
        g_tail_input += key;
        if (g_tail_input.size() == 6) KeypadLookup();
    }
    RefreshTailLabel();
}

[[maybe_unused]] void CreateKeypad() {
    auto* display = Board::GetInstance().GetDisplay();
    if (!display) return;
    DisplayLockGuard lock(display);
    const int W = lv_display_get_horizontal_resolution(nullptr);
    const int H = lv_display_get_vertical_resolution(nullptr);

    // Full-screen panel (800x480 on this board), white, no chrome.
    lv_obj_t* panel = lv_obj_create(lv_screen_active());
    g_panel = panel;
    lv_obj_set_size(panel, W, H);
    lv_obj_align(panel, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_style_bg_color(panel, kBg, 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(panel, 0, 0);
    StylePlain(panel);
    lv_obj_add_flag(panel, LV_OBJ_FLAG_HIDDEN);  // hidden by default

    // Floating "查价" pill (bottom-right) to open the panel.
    g_toggle_btn = lv_button_create(lv_screen_active());
    lv_obj_set_size(g_toggle_btn, 144, 68);
    lv_obj_align(g_toggle_btn, LV_ALIGN_BOTTOM_RIGHT, -16, -16);
    lv_obj_set_style_bg_color(g_toggle_btn, kAccent, 0);
    lv_obj_set_style_radius(g_toggle_btn, 34, 0);
    lv_obj_set_style_shadow_width(g_toggle_btn, 0, 0);
    NoClip(g_toggle_btn);
    lv_obj_t* tlbl = lv_label_create(g_toggle_btn);
    lv_label_set_text(tlbl, "查价");
    ApplyBold(tlbl, 170, true);
    lv_obj_set_style_text_color(tlbl, lv_color_white(), 0);
    CenterBold(tlbl, 170);
    lv_obj_add_event_cb(g_toggle_btn, ToggleEvent, LV_EVENT_CLICKED,
                        reinterpret_cast<void*>(1));

    // Header: title left, "收起" right.
    lv_obj_t* title = MakeScaledLabel(panel, 120, 384);
    lv_label_set_text(title, "小易查价");
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 32, 22);
    lv_obj_t* hide_btn = lv_button_create(panel);
    lv_obj_set_size(hide_btn, 104, 52);
    lv_obj_align(hide_btn, LV_ALIGN_TOP_RIGHT, -24, 16);
    lv_obj_set_style_bg_color(hide_btn, kFuncBg, 0);
    lv_obj_set_style_radius(hide_btn, 26, 0);
    lv_obj_set_style_shadow_width(hide_btn, 0, 0);
    NoClip(hide_btn);
    lv_obj_t* hlbl = lv_label_create(hide_btn);
    lv_label_set_text(hlbl, "收起");
    ApplyBold(hlbl, 170, true);
    lv_obj_set_style_text_color(hlbl, kAccent, 0);
    CenterBold(hlbl, 170);
    lv_obj_add_event_cb(hide_btn, ToggleEvent, LV_EVENT_CLICKED, nullptr);

    // Divider under header.
    lv_obj_t* line = lv_obj_create(panel);
    lv_obj_set_size(line, W - 64, 1);
    lv_obj_align(line, LV_ALIGN_TOP_LEFT, 32, 84);
    lv_obj_set_style_bg_color(line, kHairline, 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    StylePlain(line);

    // White rounded card behind the result column (Apple card style).
    lv_obj_t* result_card = lv_obj_create(panel);
    lv_obj_set_size(result_card, 484, 372);
    lv_obj_align(result_card, LV_ALIGN_TOP_LEFT, 16, 96);
    lv_obj_set_style_bg_color(result_card, kCard, 0);
    lv_obj_set_style_bg_opa(result_card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(result_card, 32, 0);
    StylePlain(result_card);
    lv_obj_set_style_border_width(result_card, 1, 0);
    lv_obj_set_style_border_color(result_card, kHairline, 0);

    // Left result column (x 32..432): tail digits, name, price, hint.
    g_tail_title = lv_label_create(panel);
    lv_obj_t* tail_title = g_tail_title;
    lv_label_set_text(tail_title, "请输入条码后六位");
    ApplyBold(tail_title);
    lv_obj_set_style_text_color(tail_title, kMuted, 0);
    lv_obj_align(tail_title, LV_ALIGN_TOP_LEFT, 32, 104);

    g_tail_label = MakeScaledLabel(panel, 220, 512);  // visual ~440 wide
    lv_obj_align(g_tail_label, LV_ALIGN_TOP_LEFT, 32, 132);

    // Result layout (v16, system-wide): price ABOVE the name, big,
    // bright red, centered in the card; name below it, centered.
    // Card spans x 16..500 (center 258); scaled labels pivot top-left
    // so x = 258 - visual_width/2 centers them.
    g_price_label = MakeScaledLabel(panel, 147, 768);  // visual ~440 wide
    // v28: bold45 line_height is 66; the old 32px box clipped the
    // glyphs to their lower half on device (¥2.90 half-cut).
    lv_obj_set_height(g_price_label, 66);
    lv_label_set_long_mode(g_price_label, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_color(g_price_label, kPriceRed, 0);
    lv_obj_set_style_text_align(g_price_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(g_price_label, LV_ALIGN_TOP_LEFT, 38, 140);

    g_name_label = MakeScaledLabel(panel, 293, 384, false);  // visual ~440 wide
    lv_obj_set_height(g_name_label, 94);               // visual ~141 tall
    lv_obj_set_style_text_align(g_name_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(g_name_label, LV_ALIGN_TOP_LEFT, 38, 262);

    g_hint_label = lv_label_create(panel);
    lv_label_set_long_mode(g_hint_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(g_hint_label, 660);  // v27 bold45 box (was 440 at 30px)
    // v21: the not-found hint "请确认条码后六位，或扫条码试试"
    // (16 glyphs) overflowed one line and clipped at the card
    // bottom. Scale 224/256, pivot top-left, visual width 385
    // centered on card center 258 -> x=66; two wrapped lines end
    // ~463, inside the card (96..468).
    ApplyBold(g_hint_label, 149);  // same visual size, native bold glyphs
    lv_obj_set_style_transform_pivot_x(g_hint_label, 0, 0);
    lv_obj_set_style_transform_pivot_y(g_hint_label, 0, 0);
    lv_obj_set_style_text_color(g_hint_label, kMuted, 0);
    lv_obj_set_style_text_align(g_hint_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(g_hint_label, LV_ALIGN_TOP_LEFT, 66, 400);

    // Keypad widened ~1cm to the left (x 516..756, v15). Bottom row:
    // 清空 | 0 | 删 (backspace). No OK: 6 digits auto-query.
    static const char* keys[] = {"1", "2", "3", "4", "5", "6",
                                 "7", "8", "9", "CLR", "0", "C"};
    for (int i = 0; i < 12; i++) {
        lv_obj_t* btn = lv_button_create(panel);
        // v28: wider ellipse keys so 清空/退格 (90px layout, 60px
        // visual) sit inside with margin; grid 512..760.
        lv_obj_set_size(btn, 80, 78);
        lv_obj_align(btn, LV_ALIGN_TOP_LEFT, 512 + (i % 3) * 84,
                     104 + (i / 3) * 90);
        NoClip(btn);
        bool is_func = strcmp(keys[i], "C") == 0 || strcmp(keys[i], "CLR") == 0;
        lv_obj_set_style_bg_color(btn, is_func ? kFuncBg : kKeyBg, 0);
        lv_obj_set_style_bg_color(btn, kPressed, LV_STATE_PRESSED);
        lv_obj_set_style_border_width(btn, 1, 0);
        lv_obj_set_style_border_color(btn, kHairline, 0);
        lv_obj_set_style_radius(btn, 30, 0);
        lv_obj_set_style_shadow_width(btn, 0, 0);
        lv_obj_t* lbl = lv_label_create(btn);
        lv_label_set_text(lbl, strcmp(keys[i], "C") == 0 ? "退格"
                               : strcmp(keys[i], "CLR") == 0 ? "清空"
                                                             : keys[i]);
        lv_obj_set_style_text_color(lbl, is_func ? kPriceRed : kInk, 0);
        // Function keys: two chars at native size, equal and uncrowded;
        // digits keep the larger scale.
        ApplyBold(lbl, is_func ? 150 : 213, true);  // v29: 清空/退格 smaller, inside key face
        CenterBold(lbl, is_func ? 150 : 213);
        lv_obj_add_event_cb(btn, KeypadEvent, LV_EVENT_CLICKED,
                            const_cast<char*>(keys[i]));
    }
    RefreshTailLabel();
    ShowResult("", "", "");
}


// ---- Voice price result cards (v5) ----
// Full-screen white panel matching the v4 keypad palette. Multi-result:
// one card per item (name left, big red price right). Single result:
// large centered name + oversized red price. Auto-hides after 10s or
// via the close button, returning to the assistant face.
lv_obj_t* g_card_panel = nullptr;
lv_obj_t* g_promo_label = nullptr;  // v30: pause marquee while card active
bool g_promo_scrolling = true;
void SetPromoScrolling(bool on) {
    // Circular-scroll label = perpetual animation invalidating a strip
    // over the 800x480 hero image; every frame redraws hero rows from
    // flash/PSRAM, competing with TTS decode + RGB scanout. Pause it
    // while a result card is up (the exact flower-screen moment) and
    // for the whole speaking state (v34 TTS stutter). No-op when the
    // mode is unchanged: set_long_mode itself invalidates.
    // V42: promo is a manually stepped marquee (v40_ui.inc timer);
    // pausing is just this flag, checked before each step.
    g_promo_scrolling = on;
}
lv_obj_t* g_card_title = nullptr;
lv_obj_t* g_card_box = nullptr;
lv_timer_t* g_card_timer = nullptr;

void HideCards() {
    SetPromoScrolling(true);
    if (g_card_panel) lv_obj_add_flag(g_card_panel, LV_OBJ_FLAG_HIDDEN);
    if (g_card_timer) { lv_timer_delete(g_card_timer); g_card_timer = nullptr; }
}

void CardTimerCb(lv_timer_t*) { HideCards(); }
void CardCloseEvent(lv_event_t*) { HideCards(); }

// (Re)start the auto-hide countdown. Voice results call this at TTS
// stop so the panel stays a full 10s after the answer finishes
// speaking, however long the broadcast took.
void RestartCardTimer(uint32_t ms) {
    if (g_card_timer) lv_timer_delete(g_card_timer);
    g_card_timer = lv_timer_create(CardTimerCb, ms, nullptr);
    lv_timer_set_repeat_count(g_card_timer, 1);
}

[[maybe_unused]] void CreateCardPanel() {
    auto* display = Board::GetInstance().GetDisplay();
    if (!display) return;
    DisplayLockGuard lock(display);
    const int W = lv_display_get_horizontal_resolution(nullptr);
    const int H = lv_display_get_vertical_resolution(nullptr);

    g_card_panel = lv_obj_create(lv_screen_active());
    lv_obj_set_size(g_card_panel, W, H);
    lv_obj_align(g_card_panel, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_style_bg_color(g_card_panel, kBg, 0);
    lv_obj_set_style_bg_opa(g_card_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(g_card_panel, 0, 0);
    StylePlain(g_card_panel);
    lv_obj_add_flag(g_card_panel, LV_OBJ_FLAG_HIDDEN);

    g_card_title = MakeScaledLabel(g_card_panel, 300, 384);
    lv_obj_align(g_card_title, LV_ALIGN_TOP_LEFT, 32, 22);

    lv_obj_t* close_btn = lv_button_create(g_card_panel);
    lv_obj_set_size(close_btn, 104, 52);
    lv_obj_align(close_btn, LV_ALIGN_TOP_RIGHT, -24, 16);
    lv_obj_set_style_bg_color(close_btn, kFuncBg, 0);
    lv_obj_set_style_radius(close_btn, 26, 0);
    lv_obj_set_style_shadow_width(close_btn, 0, 0);
    NoClip(close_btn);
    lv_obj_t* clbl = lv_label_create(close_btn);
    lv_label_set_text(clbl, "关闭");
    ApplyBold(clbl, 170, true);
    lv_obj_set_style_text_color(clbl, kAccent, 0);
    CenterBold(clbl, 170);
    lv_obj_add_event_cb(close_btn, CardCloseEvent, LV_EVENT_CLICKED, nullptr);

    lv_obj_t* line = lv_obj_create(g_card_panel);
    lv_obj_set_size(line, W - 64, 1);
    lv_obj_align(line, LV_ALIGN_TOP_LEFT, 32, 84);
    lv_obj_set_style_bg_color(line, kHairline, 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    StylePlain(line);

    g_card_box = lv_obj_create(g_card_panel);
    lv_obj_set_size(g_card_box, W - 64, H - 116);
    lv_obj_align(g_card_box, LV_ALIGN_TOP_LEFT, 32, 100);
    lv_obj_set_style_bg_color(g_card_box, kCard, 0);
    lv_obj_set_style_bg_opa(g_card_box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(g_card_box, 32, 0);
    lv_obj_set_style_border_width(g_card_box, 1, 0);
    lv_obj_set_style_border_color(g_card_box, kHairline, 0);
    lv_obj_set_style_pad_all(g_card_box, 0, 0);
    lv_obj_clear_flag(g_card_box, LV_OBJ_FLAG_SCROLLABLE);
}


// Multi-result table paging (v16): redraw one page of 5 rows per tap.
// Scroll/drag proved unreliable on the real device (touch intercepted,
// page buttons created before the rows ended up under them and covered
// prices), so paging is plain redraw with buttons in a footer strip
// below the table, created last so they stay on top and clickable.
std::vector<Item> g_table_items;
int g_table_page = 0;
const int kTablePageSize = 5;

void RenderTablePage() {
    lv_obj_clean(g_card_box);
    const int box_w = lv_obj_get_width(g_card_box);
    const int n = static_cast<int>(g_table_items.size());
    const int pages = (n + kTablePageSize - 1) / kTablePageSize;
    if (g_table_page >= pages) g_table_page = pages - 1;
    if (g_table_page < 0) g_table_page = 0;
    const int header_h = 40;
    const int row_h = 54;
    const int col_idx_x = 16, col_tail_x = 88, col_name_x = 256;
    const int col_price_w = 150;
    const int price_x = box_w - col_price_w - 24;
    auto header_cell = [&](const char* text, int x, int w, bool right) {
        lv_obj_t* h = lv_label_create(g_card_box);
        lv_label_set_text(h, text);
        lv_label_set_long_mode(h, LV_LABEL_LONG_CLIP);
        lv_obj_set_width(h, w);  // v30: native base font, no transform
        lv_obj_set_style_text_color(h, kMuted, 0);
        if (right) lv_obj_set_style_text_align(h, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_align(h, LV_ALIGN_TOP_LEFT, x, 2);
    };
    header_cell("序号", col_idx_x, 64, false);
    header_cell("条码后6位", col_tail_x, 160, false);
    header_cell("名称", col_name_x, 280, false);
    header_cell("零售价", price_x, col_price_w, true);
    lv_obj_t* hline = lv_obj_create(g_card_box);
    lv_obj_set_size(hline, box_w - 32, 1);
    lv_obj_align(hline, LV_ALIGN_TOP_LEFT, 16, header_h - 6);
    lv_obj_set_style_bg_color(hline, kHairline, 0);
    lv_obj_set_style_bg_opa(hline, LV_OPA_COVER, 0);
    StylePlain(hline);

    const int start = g_table_page * kTablePageSize;
    const int end = std::min(n, start + kTablePageSize);
    for (int i = start; i < end; i++) {
        const int y = header_h + (i - start) * row_h;
        if (i > start) {
            lv_obj_t* sep = lv_obj_create(g_card_box);
            lv_obj_set_size(sep, box_w - 32, 1);
            lv_obj_align(sep, LV_ALIGN_TOP_LEFT, 16, y);
            lv_obj_set_style_bg_color(sep, kV41Border, 0);
            lv_obj_set_style_bg_opa(sep, LV_OPA_COVER, 0);
            StylePlain(sep);
        }
        const Item& it = g_table_items[i];
        std::string tail = it.barcode.size() > 6
                               ? it.barcode.substr(it.barcode.size() - 6)
                               : it.barcode;
        auto row_label = [&](int w, lv_color_t color, int x) {
            lv_obj_t* lbl = lv_label_create(g_card_box);
            lv_label_set_long_mode(lbl, LV_LABEL_LONG_CLIP);
            lv_obj_set_width(lbl, w);  // v30: native base font, no transform
            lv_obj_set_style_text_color(lbl, color, 0);
            lv_obj_clear_flag(lbl, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_align(lbl, LV_ALIGN_TOP_LEFT, x, y + 9);
            return lbl;
        };
        lv_label_set_text(row_label(64, kMuted, col_idx_x),
                          std::to_string(i + 1).c_str());
        lv_label_set_text(row_label(160, kMuted, col_tail_x), tail.c_str());
        {
            lv_obj_t* nm = row_label(280, kInk, col_name_x);
            lv_label_set_text(nm, DisplayName(it.name).c_str());
        }
        lv_obj_t* price = row_label(col_price_w, kPriceRed, price_x);
        lv_label_set_text(price, FormatPrice(it.price_fen).c_str());
        lv_obj_set_style_text_align(price, LV_TEXT_ALIGN_RIGHT, 0);
    }

    if (pages > 1) {
        // Footer strip below the rows: never covers a price.
        const int footer_y = header_h + kTablePageSize * row_h + 4;
        auto page_cb = [](lv_event_t* e) {
            int delta = static_cast<int>(
                reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
            g_table_page += delta;
            RenderTablePage();
            RestartCardTimer(5000);  // v18 unified 5s
        };
        const struct { const char* text; int x; int delta; bool enabled; }
            btns[] = {{"上一页", box_w / 2 - 220, -1, g_table_page > 0},
                      {"下一页", box_w / 2 + 76, 1, g_table_page < pages - 1}};
        for (auto& b : btns) {
            lv_obj_t* btn = lv_button_create(g_card_box);
            lv_obj_set_size(btn, 144, 44);  // v28: 3 bold glyphs = 135 layout
            NoClip(btn);
            lv_obj_align(btn, LV_ALIGN_TOP_LEFT, b.x, footer_y);
            lv_obj_set_style_bg_color(btn, b.enabled ? kAccent : kFuncBg, 0);
            lv_obj_set_style_radius(btn, 22, 0);
            lv_obj_set_style_shadow_width(btn, 0, 0);
            lv_obj_t* l = lv_label_create(btn);
            lv_label_set_text(l, b.text);
        ApplyBold(l, 170, true);
            lv_obj_set_style_text_color(l, b.enabled ? lv_color_white()
                                                     : kMuted, 0);
            CenterBold(l, 170);
            lv_obj_add_event_cb(btn, page_cb, LV_EVENT_CLICKED,
                                reinterpret_cast<void*>(
                                    static_cast<intptr_t>(b.delta)));
            lv_obj_move_foreground(btn);
        }
        lv_obj_t* ind = lv_label_create(g_card_box);
        lv_label_set_text(ind, (std::to_string(g_table_page + 1) + "/" +
                                std::to_string(pages)).c_str());
        lv_obj_set_style_text_color(ind, kMuted, 0);
        lv_obj_set_width(ind, 80);
        lv_obj_set_style_text_align(ind, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(ind, LV_ALIGN_TOP_LEFT, box_w / 2 - 40, footer_y + 8);
    }
}

void ShowCards(const QueryResult& r, bool expect_tts) {
    V40ShowCards(r, expect_tts);
}

// ---- Admin mode (v17): owner-only add/edit/delete local products ----
// Entry: long-press Xiaoyang avatar 3s on standby -> 4-digit PIN pad
// (0000) -> admin page. Wrong PIN exits straight back to standby.
// Customers only ever see "没查询到商品，请重新输入" for unknown codes.
lv_obj_t* g_admin_panel = nullptr;
lv_obj_t* g_admin_title = nullptr;
lv_obj_t* g_admin_status = nullptr;
lv_obj_t* g_field_barcode = nullptr;
lv_obj_t* g_field_name = nullptr;
lv_obj_t* g_field_price = nullptr;
lv_obj_t* g_pin_circles[4] = {};  // V42: drawn PIN circles, dead centre
lv_obj_t* g_pin_hint = nullptr;
lv_obj_t* g_admin_dot_btn = nullptr;
lv_obj_t* g_admin_actions = nullptr;
lv_obj_t* g_admin_card = nullptr;  // v25 iOS grouped card holding fields
lv_obj_t* g_pin_card = nullptr;    // V41 PIN dots card
bool g_admin_active = false;
lv_obj_t* g_full_exit_btn = nullptr;
[[maybe_unused]] lv_obj_t* g_standby_overlay = nullptr;  // v26 hero+clock layer
[[maybe_unused]] int32_t g_standby_index = 0;            // z-order slot at creation
// v27 (店主): full-function page keeps the Xiaoyang hero image as
// background. Instead of hiding the overlay, sink it behind the chat
// layers (container/top/status/bottom bars are transparent on this
// board) and hide only its clock/date/promo/hint children, so the
// subtitle card, status and exit chip draw over the hero. Exiting
// restores the overlay to its original slot above the chat layers
// and below the price panels/toggle.
void SetStandbyFullMode(bool full) {
    V40SetFullMode(full);
}
// Mode-switch phrases sent to the server as detect text only after PIN
// entry / exit tap. The console role prompt keys full functions to the
// exact ON phrase; customers speaking normally never trigger it.
const char* kAdminFullOn = "小易管理员全功能模式开启九五二七";
const char* kAdminFullOff = "小易顾客查价模式开启";
bool g_pin_stage = true;
int g_admin_field = 0;  // 0 = barcode, 1 = price, 2 = name (voice)
std::string g_pin_input;
std::string g_admin_barcode;
std::string g_admin_name;
std::string g_admin_price;
bool g_name_from_lookup = false;   // name auto-filled from existing item
bool g_name_capture = false;       // waiting for STT to fill the name
bool g_admin_tts_suppress = false; // swallow the LLM reply to name dictation
lv_timer_t* g_name_capture_timer = nullptr;

bool AdminActive() { return g_admin_active; }
bool AdminFullMode() { return g_admin_full; }

[[maybe_unused]] void EnterFullMode() {  // v27: button removed, passphrase only
    g_admin_full = true;
    SetStandbyFullMode(true);  // v27: hero stays as chat background
    if (g_admin_panel) lv_obj_add_flag(g_admin_panel, LV_OBJ_FLAG_HIDDEN);
    if (g_full_exit_btn) {
        lv_obj_add_flag(g_full_exit_btn, LV_OBJ_FLAG_HIDDEN);
    }
    ESP_LOGI(TAG, "Admin full-function mode ON");
    Application::GetInstance().SendDetectText(kAdminFullOn);
}

void ExitFullMode() {
    g_admin_full = false;
    SetStandbyFullMode(false);
    if (g_full_exit_btn) lv_obj_add_flag(g_full_exit_btn, LV_OBJ_FLAG_HIDDEN);
    ESP_LOGI(TAG, "Admin full-function mode OFF -> customer price mode");
    Application::GetInstance().SendDetectText(kAdminFullOff);
}

// v25 voice passphrase (店主, stored in xiaoyi_site_config.h):
// enter phrase opens full-function chat, exit phrase returns to customer mode. The device only
// flips local state (subtitles, multi-turn listening, exit chip);
// the server switch + spoken reply come from the console prompt
// recognising the same phrase, so no detect text is sent here
// (that would double-reply). Security boundary: the passphrase
// opens chat/weather/music/news only. Add/edit/delete still
// requires long-press face + PIN; g_admin_active is untouched.
void EnterFullModeByVoice() {
    g_admin_full = true;
    {
        auto* display = Board::GetInstance().GetDisplay();
        if (display) {
            DisplayLockGuard lock(display);
            SetStandbyFullMode(true);
        }
    }
    if (g_full_exit_btn) {
        auto* display = Board::GetInstance().GetDisplay();
        if (display) {
            DisplayLockGuard lock(display);
            lv_obj_add_flag(g_full_exit_btn, LV_OBJ_FLAG_HIDDEN);
        }
    }
    ESP_LOGI(TAG, "Voice passphrase: full-function mode ON");
}

void ExitFullModeByVoice() {
    g_admin_full = false;
    {
        auto* display = Board::GetInstance().GetDisplay();
        if (display) {
            DisplayLockGuard lock(display);
            SetStandbyFullMode(false);
        }
    }
    if (g_full_exit_btn) {
        auto* display = Board::GetInstance().GetDisplay();
        if (display) {
            DisplayLockGuard lock(display);
            lv_obj_add_flag(g_full_exit_btn, LV_OBJ_FLAG_HIDDEN);
        }
    }
    ESP_LOGI(TAG, "Voice passphrase: back to customer price mode");
}

void AdminSetStatus(const std::string& text) {
    if (g_admin_status) lv_label_set_text(g_admin_status, text.c_str());
}

void AdminRefresh() {
    for (int i = 0; i < 4; i++) {
        if (!g_pin_circles[i]) continue;
        bool filled = i < (int)g_pin_input.size();
        lv_obj_set_style_bg_color(g_pin_circles[i],
                                  filled ? kV41Blue : lv_color_white(), 0);
        lv_obj_set_style_border_color(g_pin_circles[i],
                                      filled ? kV41Blue : lv_color_hex(0x8FB0DC), 0);
    }
    auto field_text = [](lv_obj_t* box, const std::string& value,
                         bool selected) {
        if (!box) return;
        // v26: row = fixed label (child 0) + value (child 1) +
        // selection bar (child 2). No hint/placeholder text at all
        // (店主 knows the page); empty value stays empty.
        lv_obj_t* lbl = lv_obj_get_child(box, 1);
        lv_label_set_text(lbl, value.c_str());
        lv_obj_set_style_text_color(lbl, kV41Ink, 0);
        lv_obj_set_style_bg_color(box, selected ? kV41Sel : lv_color_white(), 0);
        lv_obj_t* bar = lv_obj_get_child(box, 2);
        if (bar) {
            if (selected)
                lv_obj_clear_flag(bar, LV_OBJ_FLAG_HIDDEN);
            else
                lv_obj_add_flag(bar, LV_OBJ_FLAG_HIDDEN);
        }
    };
    field_text(g_field_barcode, g_admin_barcode, g_admin_field == 0);
    field_text(g_field_name, g_admin_name, g_admin_field == 2);
    if (g_field_name) {
        // Long names: shrink + wrap to two full lines inside the
        // 80px row, same standard as the success page. The 30px
        // text font has a 43px line height, so two lines at native
        // scale are 86px and the second line was covered by the
        // price row / clipped at the card edge. Estimate layout
        // width (CJK ~30px, ASCII ~16px at 30px font), pick a
        // transform scale whose two wrapped lines fit the 320px
        // value column and the 80px row, and widen the layout box
        // by 256/scale so the visual text still fills the column.
        lv_obj_t* lbl = lv_obj_get_child(g_field_name, 1);
        int est = 0;
        for (size_t i = 0; i < g_admin_name.size();) {
            unsigned char c = g_admin_name[i];
            if (c < 0x80) { est += 16; i += 1; }
            else { est += 30; i += (c >= 0xF0) ? 4 : (c >= 0xE0) ? 3 : 2; }
        }
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_transform_pivot_x(lbl, 0, 0);
        lv_obj_set_style_transform_pivot_y(lbl, 0, 0);
        if (est <= 320) {
            lv_obj_set_style_transform_scale(lbl, 256, 0);
            lv_obj_set_size(lbl, 320, 43);
            lv_obj_align(lbl, LV_ALIGN_TOP_LEFT, 112, 18);
        } else {
            int scale = 154000 / est;  // two lines, ~6% safety margin
            if (scale > 213) scale = 213;  // 2*43*213/256 = 71.6px row fit
            if (scale < 150) scale = 150;
            lv_obj_set_style_transform_scale(lbl, scale, 0);
            lv_obj_set_size(lbl, 320 * 256 / scale, 86);
            int visual_h = 86 * scale / 256;
            lv_obj_align(lbl, LV_ALIGN_TOP_LEFT, 112, (80 - visual_h) / 2);
        }
    }
    field_text(g_field_price,
               g_admin_price.empty() ? "" : "¥" + g_admin_price,
               g_admin_field == 1);
}

void AdminLookupStatus() {
    if (g_admin_barcode.size() < 6) {
        AdminSetStatus("");
        return;
    }
    auto items = Scan(
        [&](const Item& it) {
            return it.barcode == g_admin_barcode ||
                   (g_admin_barcode.size() == 6 && it.barcode.size() > 6 &&
                    it.barcode.compare(it.barcode.size() - 6, 6,
                                       g_admin_barcode) == 0);
        },
        6);
    if (items.empty())
        AdminSetStatus("新商品");
    else if (items.size() == 1) {
        if (g_admin_name.empty() || g_name_from_lookup) {
            g_admin_name = DisplayName(items[0].name);
            g_name_from_lookup = true;
            AdminRefresh();
        }
        AdminSetStatus("现价 " + FormatPrice(items[0].price_fen));
    }
    else
        AdminSetStatus("后六位对应多个商品");
}

void AdminClose() {
    g_admin_active = false;
    g_admin_full = false;
    SetStandbyFullMode(false);
    if (g_full_exit_btn) lv_obj_add_flag(g_full_exit_btn, LV_OBJ_FLAG_HIDDEN);
    g_name_capture = false;
    if (g_name_capture_timer) {
        lv_timer_delete(g_name_capture_timer);
        g_name_capture_timer = nullptr;
    }
    g_pin_input.clear();
    if (g_admin_panel) lv_obj_add_flag(g_admin_panel, LV_OBJ_FLAG_HIDDEN);
}

void AdminShowEdit() {
    g_pin_stage = false;
    lv_label_set_text(g_admin_title, "管理员 · 添加/改价");
    if (g_pin_hint) lv_obj_add_flag(g_pin_hint, LV_OBJ_FLAG_HIDDEN);
    if (g_pin_card) lv_obj_add_flag(g_pin_card, LV_OBJ_FLAG_HIDDEN);
    if (g_admin_dot_btn) lv_obj_clear_flag(g_admin_dot_btn, LV_OBJ_FLAG_HIDDEN);
    if (g_admin_card) lv_obj_clear_flag(g_admin_card, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(g_admin_actions, LV_OBJ_FLAG_HIDDEN);
    g_admin_field = 0;
    AdminRefresh();
    AdminLookupStatus();
}

int ParsePriceFen(const std::string& s) {
    if (s.empty()) return -1;
    size_t dot = s.find('.');
    std::string yuan = dot == std::string::npos ? s : s.substr(0, dot);
    std::string fen = dot == std::string::npos ? "" : s.substr(dot + 1);
    if (yuan.empty() && fen.empty()) return -1;
    if (fen.size() > 2) return -1;
    while (fen.size() < 2) fen += '0';
    int v = atoi(yuan.c_str()) * 100 + atoi(fen.c_str());
    return v > 0 && v < 10000000 ? v : -1;
}

// Resolve entered code to the barcode key for the local record:
// full code as-is; tail-6 matching one existing product keys to its
// full barcode (keeps the real name); unknown tail-6 keys to itself.
bool AdminResolve(std::string& key, std::string& name, bool& ambiguous) {
    ambiguous = false;
    auto items = Scan(
        [&](const Item& it) {
            return it.barcode == g_admin_barcode ||
                   (g_admin_barcode.size() == 6 && it.barcode.size() > 6 &&
                    it.barcode.compare(it.barcode.size() - 6, 6,
                                       g_admin_barcode) == 0);
        },
        6);
    if (items.size() > 1) { ambiguous = true; return false; }
    if (items.size() == 1) {
        key = items[0].barcode;
        name = items[0].name;
    } else {
        key = g_admin_barcode;
        name = "新商品";
    }
    return true;
}

void AdminSave() {
    if (g_admin_barcode.size() < 6) {
        AdminSetStatus("条码不完整");
        return;
    }
    int fen = ParsePriceFen(g_admin_price);
    if (fen < 0) {
        AdminSetStatus("价格不对");
        return;
    }
    std::string key, name;
    bool ambiguous;
    if (!AdminResolve(key, name, ambiguous)) {
        AdminSetStatus("后六位对应多个商品");
        return;
    }
    if (!g_admin_name.empty()) name = g_admin_name;
    if (name.empty() || name == "新商品") {
        AdminSetStatus("还差名称");
        g_admin_field = 2;
        AdminRefresh();
        return;
    }
    bool found = false;
    for (auto& it : g_local_items) {
        if (it.barcode == key) {
            it.name = name;
            it.price_fen = fen;
            found = true;
        }
    }
    if (!found) g_local_items.push_back({key, name, fen});
    SaveLocalItems();
    ESP_LOGI(TAG, "Admin saved %s %s %d fen", key.c_str(), name.c_str(), fen);
    AdminSetStatus("已保存 " + DisplayName(name) + " " + FormatPrice(fen));
    g_admin_barcode.clear();
    g_admin_name.clear();
    g_name_from_lookup = false;
    g_admin_price.clear();
    g_admin_field = 0;
    AdminRefresh();
}

void AdminDelete() {
    if (g_admin_barcode.size() < 6) {
        AdminSetStatus("");
        return;
    }
    std::string key, name;
    bool ambiguous;
    if (!AdminResolve(key, name, ambiguous)) {
        AdminSetStatus("后六位对应多个商品");
        return;
    }
    size_t before = g_local_items.size();
    g_local_items.erase(
        std::remove_if(g_local_items.begin(), g_local_items.end(),
                       [&](const Item& it) { return it.barcode == key; }),
        g_local_items.end());
    if (g_local_items.size() == before) {
        AdminSetStatus("没有本地记录");
        return;
    }
    SaveLocalItems();
    AdminSetStatus("已删除 " + DisplayName(name));
    g_admin_barcode.clear();
    g_admin_name.clear();
    g_name_from_lookup = false;
    g_admin_price.clear();
    g_admin_field = 0;
    AdminRefresh();
}

void AdminKeyEvent(lv_event_t* e) {
    const char* key = static_cast<const char*>(lv_event_get_user_data(e));
    if (g_pin_stage) {
        if (strcmp(key, "CLR") == 0) {
            g_pin_input.clear();
        } else if (strcmp(key, "C") == 0) {
            if (!g_pin_input.empty()) g_pin_input.pop_back();
        } else if (strcmp(key, ".") != 0 && g_pin_input.size() < 4) {
            g_pin_input += key;
            if (g_pin_input.size() == 4) {
                if (sizeof(XIAOYI_ADMIN_PIN) > 1 && g_pin_input == XIAOYI_ADMIN_PIN) {
                    g_pin_input.clear();
                    AdminShowEdit();
                    return;
                }
                AdminClose();  // wrong PIN: straight back to standby
                return;
            }
        }
        AdminRefresh();
        return;
    }
    std::string& target = g_admin_field == 0   ? g_admin_barcode
                          : g_admin_field == 2 ? g_admin_name
                                               : g_admin_price;
    if (g_admin_field == 2) g_name_from_lookup = false;
    if (g_admin_field == 0 && g_name_from_lookup) {
        g_admin_name.clear();  // barcode changed: drop auto-filled name
        g_name_from_lookup = false;
    }
    if (strcmp(key, "CLR") == 0) {
        target.clear();
    } else if (strcmp(key, "C") == 0) {
        // pop one UTF-8 character (name may be Chinese)
        while (!target.empty() &&
               (static_cast<unsigned char>(target.back()) & 0xC0) == 0x80)
            target.pop_back();
        if (!target.empty()) target.pop_back();
    } else if (strcmp(key, ".") == 0) {
        if (g_admin_field == 1 && target.find('.') == std::string::npos &&
            !target.empty())
            target += '.';
    } else if (target.size() < (g_admin_field == 0 ? 20u : 48u)) {
        target += key;  // digits also append to name (spec fix-up)
    }
    AdminRefresh();
    if (g_admin_field == 0) AdminLookupStatus();
}

void AdminOnScan(const std::string& barcode) {
    if (!g_admin_active || g_pin_stage) return;
    auto* display = Board::GetInstance().GetDisplay();
    if (!display) return;
    DisplayLockGuard lock(display);
    g_admin_barcode = barcode;
    g_admin_field = 1;  // jump straight to price entry
    AdminRefresh();
    AdminLookupStatus();
}

void StartNameCapture() {
    g_admin_field = 2;
    g_name_capture = true;
    AdminSetStatus("正在听…");
    AdminRefresh();
    if (g_name_capture_timer) lv_timer_delete(g_name_capture_timer);
    g_name_capture_timer = lv_timer_create(
        [](lv_timer_t* t) {
            lv_timer_delete(t);
            g_name_capture_timer = nullptr;
            if (g_name_capture) {
                g_name_capture = false;
                AdminSetStatus("没听清");
            }
        },
        15000, nullptr);
    lv_timer_set_repeat_count(g_name_capture_timer, 1);
    auto& app = Application::GetInstance();
    if (app.GetDeviceState() == kDeviceStateIdle) {
        // Direct listen (AutoStop), no wake-word greeting turn.
        app.ToggleChatState();
    }
    ESP_LOGI(TAG, "Admin name capture listening");
}

// v26: one row of the grouped card (452x80): fixed label left,
// value right of it, no hint text. Hairlines added by caller.
lv_obj_t* AdminFieldBox(lv_obj_t* parent, int y, int field,
                       const char* label) {
    lv_obj_t* box = lv_obj_create(parent);
    lv_obj_set_size(box, 452, 80);
    lv_obj_align(box, LV_ALIGN_TOP_LEFT, 0, y);
    lv_obj_set_style_bg_color(box, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(box, 0, 0);
    lv_obj_set_style_border_width(box, 0, 0);
    lv_obj_set_style_pad_all(box, 0, 0);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t* tag = lv_label_create(box);  // child 0: fixed label
    lv_label_set_text(tag, label);
    ApplyBold(tag);
    lv_obj_set_style_text_color(tag, kV41Muted, 0);
    lv_obj_align(tag, LV_ALIGN_TOP_LEFT, 24, 18);  // v27 bold visual h~44 centred in 80 row
    lv_obj_clear_flag(tag, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t* lbl = lv_label_create(box);  // child 1: value
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_CLIP);
    if (field != 2) {  // barcode/price digits: bold45 subset
        lv_obj_set_width(lbl, 480);
        ApplyBold(lbl);
    } else {
        // name: dynamic, theme common font; AdminRefresh shrinks
        // and wraps long names to two lines inside the row.
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_WRAP);
        lv_obj_set_size(lbl, 320, 43);
        lv_obj_set_style_transform_pivot_x(lbl, 0, 0);
        lv_obj_set_style_transform_pivot_y(lbl, 0, 0);
        lv_obj_set_style_text_font(lbl, V41TextFont(), 0);
    }
    lv_obj_align(lbl, LV_ALIGN_TOP_LEFT, 112, 18);
    lv_obj_clear_flag(lbl, LV_OBJ_FLAG_CLICKABLE);
    // Selection bar (child 2, toggled by AdminRefresh).
    lv_obj_t* bar = lv_obj_create(box);
    lv_obj_set_size(bar, 6, 44);
    lv_obj_align(bar, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_style_bg_color(bar, kV41Blue, 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(bar, 3, 0);
    lv_obj_set_style_border_width(bar, 0, 0);
    lv_obj_set_style_pad_all(bar, 0, 0);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(bar, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(
        box,
        [](lv_event_t* e) {
            int f = static_cast<int>(
                reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
            if (f == 2) {
                StartNameCapture();
                return;
            }
            g_admin_field = f;
            AdminRefresh();
        },
        LV_EVENT_CLICKED,
        reinterpret_cast<void*>(static_cast<intptr_t>(field)));
    return box;
}

void CreateAdminPanel() {
    auto* display = Board::GetInstance().GetDisplay();
    if (!display) return;
    DisplayLockGuard lock(display);
    const int W = lv_display_get_horizontal_resolution(nullptr);
    const int H = lv_display_get_vertical_resolution(nullptr);
    g_admin_panel = lv_obj_create(lv_screen_active());
    lv_obj_set_size(g_admin_panel, W, H);
    lv_obj_align(g_admin_panel, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_style_bg_color(g_admin_panel, kV41Bg, 0);
    lv_obj_set_style_bg_opa(g_admin_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(g_admin_panel, 0, 0);
    StylePlain(g_admin_panel);
    lv_obj_add_flag(g_admin_panel, LV_OBJ_FLAG_HIDDEN);

    // V48: version marker lives here (home page hides it).
    // Bottom-left below the action buttons (y392-452): the old
    // top-right spot sat under the keypad (y80+, drawn later)
    // and only "...45" showed on device. Layout box top y454,
    // glyph visual y~458-473, clear of buttons and keypad.
    {
        lv_obj_t* ver = MakeScaledLabel(g_admin_panel, 90, 130);
        lv_obj_set_style_text_color(ver, kV41Muted, 0);
        lv_obj_set_style_text_align(ver, LV_TEXT_ALIGN_LEFT, 0);
        lv_label_set_text(ver, "V48");
        lv_obj_align(ver, LV_ALIGN_TOP_LEFT, 32, 454);
    }
    g_admin_title = MakeScaledLabel(g_admin_panel, 300, 384);
    lv_obj_set_style_text_color(g_admin_title, kV41Ink, 0);
    lv_label_set_text(g_admin_title, "管理员");
    lv_obj_align(g_admin_title, LV_ALIGN_TOP_LEFT, 32, 22);
    lv_obj_t* exit_btn = lv_button_create(g_admin_panel);
    lv_obj_set_size(exit_btn, 104, 52);
    lv_obj_align(exit_btn, LV_ALIGN_TOP_RIGHT, -24, 16);
    lv_obj_set_style_bg_color(exit_btn, lv_color_white(), 0);
    lv_obj_set_style_border_width(exit_btn, 2, 0);
    lv_obj_set_style_border_color(exit_btn, kV41Border, 0);
    lv_obj_set_style_radius(exit_btn, 26, 0);
    lv_obj_set_style_shadow_width(exit_btn, 0, 0);
    NoClip(exit_btn);
    lv_obj_t* elbl = lv_label_create(exit_btn);
    lv_label_set_text(elbl, "退出");
    ApplyBold(elbl, 170, true);
    lv_obj_set_style_text_color(elbl, kV41Blue, 0);
    CenterBold(elbl, 170);
    lv_obj_add_event_cb(exit_btn, [](lv_event_t*) { AdminClose(); },
                        LV_EVENT_CLICKED, nullptr);

    g_pin_card = lv_obj_create(g_admin_panel);
    lv_obj_set_size(g_pin_card, 452, 120);
    lv_obj_align(g_pin_card, LV_ALIGN_TOP_LEFT, 32, 150);
    lv_obj_set_style_bg_color(g_pin_card, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(g_pin_card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(g_pin_card, 24, 0);
    lv_obj_set_style_border_width(g_pin_card, 2, 0);
    lv_obj_set_style_border_color(g_pin_card, kV41Border, 0);
    lv_obj_set_style_shadow_width(g_pin_card, 12, 0);
    lv_obj_set_style_shadow_color(g_pin_card, lv_color_hex(0xDBE7F5), 0);
    lv_obj_set_style_shadow_opa(g_pin_card, LV_OPA_60, 0);
    lv_obj_set_style_shadow_offset_y(g_pin_card, 3, 0);
    lv_obj_set_style_pad_all(g_pin_card, 0, 0);
    lv_obj_clear_flag(g_pin_card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(g_pin_card, LV_OBJ_FLAG_CLICKABLE);
    // V42: prompt + 4 drawn circles dead centre of the card
    // (centres at card-centre offsets -96/-32/+32/+96, d=36).
    // The old scaled ○ label sat ~13px right of card centre.
    g_pin_hint = MakeScaledLabel(g_admin_panel, 452, 200);
    lv_obj_set_style_text_color(g_pin_hint, kV41Muted, 0);
    lv_obj_set_style_text_align(g_pin_hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(g_pin_hint, "请输入管理员密码");
    lv_obj_align(g_pin_hint, LV_ALIGN_TOP_LEFT, 32, 104);
    for (int i = 0; i < 4; i++) {
        lv_obj_t* c = lv_obj_create(g_pin_card);
        lv_obj_remove_style_all(c);
        lv_obj_set_size(c, 36, 36);
        lv_obj_set_style_radius(c, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(c, lv_color_white(), 0);
        lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(c, 2, 0);
        lv_obj_set_style_border_color(c, lv_color_hex(0x8FB0DC), 0);
        lv_obj_align(c, LV_ALIGN_CENTER, -96 + i * 64, 0);
        lv_obj_clear_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
        g_pin_circles[i] = c;
    }

    // v25 iOS grouped card: one rounded card, three rows, inset
    // hairlines. Card clips rows to its 24px radius.
    g_admin_card = lv_obj_create(g_admin_panel);
    lv_obj_set_size(g_admin_card, 452, 240);
    lv_obj_align(g_admin_card, LV_ALIGN_TOP_LEFT, 32, 84);
    lv_obj_set_style_bg_color(g_admin_card, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(g_admin_card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(g_admin_card, 24, 0);
    lv_obj_set_style_border_width(g_admin_card, 2, 0);
    lv_obj_set_style_border_color(g_admin_card, kV41Border, 0);
    lv_obj_set_style_shadow_width(g_admin_card, 12, 0);
    lv_obj_set_style_shadow_color(g_admin_card, lv_color_hex(0xDBE7F5), 0);
    lv_obj_set_style_shadow_opa(g_admin_card, LV_OPA_60, 0);
    lv_obj_set_style_shadow_offset_y(g_admin_card, 3, 0);
    lv_obj_set_style_pad_all(g_admin_card, 0, 0);
    lv_obj_set_style_clip_corner(g_admin_card, true, 0);
    lv_obj_clear_flag(g_admin_card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(g_admin_card, LV_OBJ_FLAG_CLICKABLE);
    g_field_barcode = AdminFieldBox(g_admin_card, 0, 0, "条码");
    g_field_name = AdminFieldBox(g_admin_card, 80, 2, "名称");
    g_field_price = AdminFieldBox(g_admin_card, 160, 1, "价格");
    for (int i = 0; i < 2; i++) {
        lv_obj_t* sep = lv_obj_create(g_admin_card);
        lv_obj_set_size(sep, 404, 1);
        lv_obj_align(sep, LV_ALIGN_TOP_LEFT, 24, 80 + i * 80);
        lv_obj_set_style_bg_color(sep, kHairline, 0);
        lv_obj_set_style_bg_opa(sep, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(sep, 0, 0);
        lv_obj_set_style_pad_all(sep, 0, 0);
        lv_obj_clear_flag(sep, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_clear_flag(sep, LV_OBJ_FLAG_SCROLLABLE);
    }

    g_admin_status = lv_label_create(g_admin_panel);
    lv_label_set_long_mode(g_admin_status, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(g_admin_status, 452);
    lv_obj_set_style_text_font(g_admin_status, V41TextFont(), 0);
    lv_obj_set_style_text_color(g_admin_status, kV41Muted, 0);
    lv_obj_align(g_admin_status, LV_ALIGN_TOP_LEFT, 32, 340);

    g_admin_actions = lv_obj_create(g_admin_panel);
    lv_obj_set_size(g_admin_actions, 452, 60);
    lv_obj_align(g_admin_actions, LV_ALIGN_TOP_LEFT, 32, 392);
    lv_obj_set_style_bg_opa(g_admin_actions, LV_OPA_TRANSP, 0);
    StylePlain(g_admin_actions);
    // v27: no 全功能对话 button (voice passphrase covers it).
    // 保存 filled blue, 删除本地 red text. Widths 220+12+220=452.
    const struct {
        const char* text; int x; int w; lv_color_t bg; lv_color_t fg;
        void (*fn)();
    } actions[] = {{"保存", 0, 220, kV41Blue, lv_color_white(), AdminSave},
                   {"删除本地", 232, 220, lv_color_white(), kPriceRed, AdminDelete}};
    for (auto& a : actions) {
        lv_obj_t* btn = lv_button_create(g_admin_actions);
        lv_obj_set_size(btn, a.w, 60);
        lv_obj_align(btn, LV_ALIGN_TOP_LEFT, a.x, 0);
        lv_obj_set_style_bg_color(btn, a.bg, 0);
        lv_obj_set_style_bg_color(btn, kV41Sel, LV_STATE_PRESSED);
        lv_obj_set_style_border_width(btn, 2, 0);
        lv_obj_set_style_border_color(btn, kV41Border, 0);
        lv_obj_set_style_radius(btn, 18, 0);
        lv_obj_set_style_shadow_width(btn, 0, 0);
        NoClip(btn);
        lv_obj_t* l = lv_label_create(btn);
        lv_label_set_text(l, a.text);
        ApplyBold(l, 170, true);
        lv_obj_set_style_text_color(l, a.fg, 0);
        CenterBold(l, 170);
        lv_obj_add_event_cb(
            btn,
            [](lv_event_t* e) {
                auto fn = reinterpret_cast<void (*)()>(
                    lv_event_get_user_data(e));
                fn();
            },
            LV_EVENT_CLICKED, reinterpret_cast<void*>(a.fn));
    }

    static const char* keys[] = {"1", "2", "3", "4", "5", "6",
                                 "7", "8", "9", "CLR", "0", "C", "."};
    // 4 rows: digits, then 清空 0 退格, price decimal key at bottom-right
    const int pos[][2] = {{0,0},{1,0},{2,0},{0,1},{1,1},{2,1},{0,2},{1,2},
                          {2,2},{0,3},{1,3},{2,3},{2,4}};
    for (int i = 0; i < 13; i++) {
        if (i == 12) continue;  // decimal handled below, keeps grid 3x4
        // v25: iOS calculator circles, 76px diameter, 88/84 grid.
        lv_obj_t* btn = lv_button_create(g_admin_panel);
        // v28: ellipse keys 84 wide for 清空/退格; grid 508..768.
        lv_obj_set_size(btn, 84, 76);
        lv_obj_align(btn, LV_ALIGN_TOP_LEFT, 508 + pos[i][0] * 88,
                     80 + pos[i][1] * 84);
        bool is_func = strcmp(keys[i], "C") == 0 || strcmp(keys[i], "CLR") == 0;
        lv_obj_set_style_bg_color(btn, is_func ? kV41Sel : lv_color_white(), 0);
        lv_obj_set_style_bg_color(btn, kV41Sel, LV_STATE_PRESSED);
        lv_obj_set_style_border_width(btn, 2, 0);
        lv_obj_set_style_border_color(btn, kV41Border, 0);
        lv_obj_set_style_radius(btn, 18, 0);
        lv_obj_set_style_shadow_width(btn, 8, 0);
        lv_obj_set_style_shadow_color(btn, lv_color_hex(0xDBE7F5), 0);
        lv_obj_set_style_shadow_opa(btn, LV_OPA_60, 0);
        lv_obj_set_style_shadow_offset_y(btn, 2, 0);
        NoClip(btn);
        lv_obj_t* lbl = lv_label_create(btn);
        lv_label_set_text(lbl, strcmp(keys[i], "C") == 0 ? "退格"
                               : strcmp(keys[i], "CLR") == 0 ? "清空"
                                                             : keys[i]);
        lv_obj_set_style_text_color(lbl, is_func ? kV41Blue : kV41Ink, 0);
        ApplyBold(lbl, is_func ? 150 : 213, true);  // v29: 清空/退格 smaller, inside key face
        CenterBold(lbl, is_func ? 150 : 213);
        lv_obj_add_event_cb(btn, AdminKeyEvent, LV_EVENT_CLICKED,
                            const_cast<char*>(keys[i]));
    }
    // Decimal point: wide key under the keypad grid.
    lv_obj_t* dot = lv_button_create(g_admin_panel);
    g_admin_dot_btn = dot;
    // v28: centred pill matching key height/radius family,
    // not the old full-width strip.
    lv_obj_set_size(dot, 168, 52);
    lv_obj_align(dot, LV_ALIGN_TOP_LEFT, 554, 416);
    NoClip(dot);
    lv_obj_set_style_bg_color(dot, lv_color_white(), 0);
    lv_obj_set_style_bg_color(dot, kV41Sel, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(dot, 2, 0);
    lv_obj_set_style_border_color(dot, kV41Border, 0);
    lv_obj_set_style_radius(dot, 18, 0);
    lv_obj_set_style_shadow_width(dot, 0, 0);
    // Draw the decimal point as a real circle at the exact key
    // centre (店主: the dot itself must be dead centre). A text
    // '.' glyph sits low in its em box and optical offsets kept
    // landing it below centre on device and in mocks.
    lv_obj_t* dlbl = lv_obj_create(dot);
    lv_obj_remove_style_all(dlbl);
    lv_obj_set_size(dlbl, 11, 11);
    lv_obj_set_style_bg_color(dlbl, kV41Ink, 0);
    lv_obj_set_style_bg_opa(dlbl, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(dlbl, LV_RADIUS_CIRCLE, 0);
    lv_obj_align(dlbl, LV_ALIGN_CENTER, 0, 0);
    lv_obj_clear_flag(dlbl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(dlbl, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(dot, AdminKeyEvent, LV_EVENT_CLICKED,
                        const_cast<char*>("."));

    // v23: floating exit chip shown only in full-function mode.
    g_full_exit_btn = lv_button_create(lv_screen_active());
    lv_obj_set_size(g_full_exit_btn, 216, 56);  // v29: 5 glyphs visual 150, symmetric margins
    NoClip(g_full_exit_btn);
    lv_obj_align(g_full_exit_btn, LV_ALIGN_TOP_RIGHT, -24, 16);
    lv_obj_set_style_bg_color(g_full_exit_btn, kPriceRed, 0);
    lv_obj_set_style_radius(g_full_exit_btn, 28, 0);
    lv_obj_set_style_shadow_width(g_full_exit_btn, 0, 0);
    lv_obj_t* flbl = lv_label_create(g_full_exit_btn);
    lv_label_set_text(flbl, "退出全功能");
    ApplyBold(flbl, 170, true);
    lv_obj_set_style_text_color(flbl, lv_color_white(), 0);
    CenterBold(flbl, 170);
    lv_obj_add_event_cb(g_full_exit_btn,
                        [](lv_event_t*) {
                            ExitFullMode();
                            AdminClose();
                        },
                        LV_EVENT_CLICKED, nullptr);
    lv_obj_add_flag(g_full_exit_btn, LV_OBJ_FLAG_HIDDEN);
}

void OpenPinPanel() {
    auto* display = Board::GetInstance().GetDisplay();
    if (!display || !g_admin_panel) return;
    DisplayLockGuard lock(display);
    g_admin_active = true;
    g_pin_stage = true;
    g_pin_input.clear();
    g_admin_barcode.clear();
    g_admin_name.clear();
    g_name_from_lookup = false;
    g_admin_price.clear();
    lv_label_set_text(g_admin_title, "管理员");
    (void)V41TextFont();  // refresh theme-font wrapper for admin labels
    if (g_pin_hint) lv_obj_clear_flag(g_pin_hint, LV_OBJ_FLAG_HIDDEN);
    if (g_pin_card) lv_obj_clear_flag(g_pin_card, LV_OBJ_FLAG_HIDDEN);
    // V42: no decimal key on the PIN pad (digits only).
    if (g_admin_dot_btn) lv_obj_add_flag(g_admin_dot_btn, LV_OBJ_FLAG_HIDDEN);
    if (g_admin_card) lv_obj_add_flag(g_admin_card, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_admin_actions, LV_OBJ_FLAG_HIDDEN);
    AdminSetStatus("");
    AdminRefresh();
    lv_obj_clear_flag(g_admin_panel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(g_admin_panel);
}

// ---- GM60 scanner on UART1: TX=GPIO11, RX=GPIO13 (ex-SD pins) ----
// v37: module breathes (red/green/blue) but never decodes, not even
// setup code #1, both TX/RX wirings tried. Suspect seller preset
// Command Triggered Mode: zone 0x0002 bit0 is the trigger flag
// (auto-resets after a scan), so send it at boot on both bauds and
// re-send every 3s. v36 probe/configure kept; diag counters feed
// the tiny standby label (bytes received / locked baud).
// GPIO11/13 are the TF-card SPI MOSI/MISO lines; no card is mounted
// by this board build, so UART1 owns them exclusively.
uint16_t Gm60Crc(const uint8_t* data, size_t len) {
    uint32_t crc = 0;
    for (size_t i = 0; i < len; i++) {
        for (uint8_t bit = 0x80; bit; bit >>= 1) {
            crc <<= 1;
            if (crc & 0x10000) crc ^= 0x11021;
            if (data[i] & bit) crc ^= 0x1021;
        }
    }
    return static_cast<uint16_t>(crc);
}

void Gm60Send(uint8_t type, uint16_t addr, const uint8_t* datas, uint8_t len) {
    uint8_t frame[16];
    frame[0] = 0x7E; frame[1] = 0x00; frame[2] = type; frame[3] = len;
    frame[4] = static_cast<uint8_t>(addr >> 8);
    frame[5] = static_cast<uint8_t>(addr & 0xFF);
    memcpy(frame + 6, datas, len);
    uint16_t crc = Gm60Crc(frame + 2, 4 + len);
    frame[6 + len] = static_cast<uint8_t>(crc >> 8);
    frame[7 + len] = static_cast<uint8_t>(crc & 0xFF);
    uart_write_bytes(UART_NUM_1, frame, 8 + len);
    uart_wait_tx_done(UART_NUM_1, pdMS_TO_TICKS(200));
}

// Read one zone byte; true if the module answered (02 00 00 ...).
bool Gm60Probe() {
    uart_flush_input(UART_NUM_1);
    uint8_t one = 1;
    Gm60Send(0x07, 0x0000, &one, 1);
    uint8_t buf[32];
    int64_t deadline = esp_timer_get_time() + 600000;
    size_t got = 0;
    while (esp_timer_get_time() < deadline) {
        int n = uart_read_bytes(UART_NUM_1, buf + got, sizeof(buf) - got,
                                pdMS_TO_TICKS(100));
        if (n > 0) {
            got += n;
            g_scan_bytes += n;
            for (size_t i = 0; i + 2 < got; i++)
                if (buf[i] == 0x02 && buf[i + 1] == 0x00 && buf[i + 2] == 0x00)
                    return true;
        }
    }
    return false;
}

void Gm60Configure() {
    struct { uint16_t addr; uint8_t val; } writes[] = {
        {0x0000, 0x8B},  // success LED on, standard light, induction mode
        {0x000E, 0x04},  // decode beep on, startup tone on
        {0x002E, 0x01},  // EAN13 allow
        {0x0031, 0x01},  // EAN8 allow
        {0x0034, 0x01},  // UPCA allow
        {0x0060, 0x01},  // original data + CR tail
    };
    for (auto& w : writes) {
        Gm60Send(0x08, w.addr, &w.val, 1);
        vTaskDelay(pdMS_TO_TICKS(60));
        uart_flush_input(UART_NUM_1);  // drop acks
    }
    uint8_t zero = 0;
    Gm60Send(0x09, 0x0000, &zero, 1);  // save zone bits to flash
    vTaskDelay(pdMS_TO_TICKS(120));
    uart_flush_input(UART_NUM_1);
    ESP_LOGI(TAG, "GM60 configured: induction, EAN13/8, CR tail, beep");
}

// v37: command-mode trigger, zone 0x0002 bit0=1 (manual zone list).
void Gm60Trigger() {
    uint8_t one = 1;
    Gm60Send(0x08, 0x0002, &one, 1);
}

void ScannerTask(void*) {
    uart_config_t cfg = {};
    cfg.baud_rate = 9600;
    cfg.data_bits = UART_DATA_8_BITS;
    cfg.parity = UART_PARITY_DISABLE;
    cfg.stop_bits = UART_STOP_BITS_1;
    cfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    cfg.source_clk = UART_SCLK_DEFAULT;
    ESP_ERROR_CHECK(uart_driver_install(UART_NUM_1, 1024, 0, 0, nullptr, 0));
    ESP_ERROR_CHECK(uart_param_config(UART_NUM_1, &cfg));
    ESP_ERROR_CHECK(uart_set_pin(UART_NUM_1, GPIO_NUM_11, GPIO_NUM_13,
                                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
    vTaskDelay(pdMS_TO_TICKS(800));  // module boot
    const int bauds[2] = {9600, 57600};
    int baud_idx = 0;
    bool locked = false;
    for (int i = 0; i < 2 && !locked; i++) {
        uart_set_baudrate(UART_NUM_1, bauds[i]);
        if (Gm60Probe()) {
            baud_idx = i;
            locked = true;
            g_scan_baud = bauds[i];
            ESP_LOGI(TAG, "GM60 answered at %d baud", bauds[i]);
            Gm60Configure();
            Gm60Trigger();
        } else {
            Gm60Trigger();  // v37: maybe command mode, probe ack lost
        }
    }
    if (!locked)
        ESP_LOGW(TAG, "GM60 no answer at 9600/57600, alternating listen");
    std::string line;
    uint8_t buf[64];
    int64_t last_switch = esp_timer_get_time();
    int64_t last_trigger = esp_timer_get_time();
    int ack_state = 0;  // 0 normal, 1 saw 02, 2 saw 02 00, >2 skipping ack
    int ack_skip = 0;
    auto flush = [&line]() {
        if (line.size() >= 6) {
            ESP_LOGI(TAG, "Scanned: %s", line.c_str());
            if (AdminActive() && !AdminFullMode()) {
                std::string code = line;
                Application::GetInstance().Schedule(
                    [code]() { AdminOnScan(code); });
            } else {
                ShowOnScreen(line, false);  // no TTS: hide after 10s
            }
        }
        line.clear();
    };
    while (true) {
        int n = uart_read_bytes(UART_NUM_1, buf, sizeof(buf), pdMS_TO_TICKS(200));
        if (n == 0 && line.size() >= 8) flush();  // no CR suffix configured
        if (n > 0) {
            char hex[3 * 64 + 1];
            int pos = 0;
            for (int i = 0; i < n && pos < (int)sizeof(hex) - 3; i++)
                pos += snprintf(hex + pos, sizeof(hex) - pos, "%02X ", buf[i]);
            ESP_LOGI(TAG, "GM60 raw @%d: %s", bauds[baud_idx], hex);
            g_scan_bytes += n;
            if (!locked) {  // something talks: stay on this baud, configure
                locked = true;
                g_scan_baud = bauds[baud_idx];
                ESP_LOGI(TAG, "GM60 raw data at %d, locking", bauds[baud_idx]);
                Gm60Configure();
                Gm60Trigger();
                last_trigger = esp_timer_get_time();
            }
        }
        for (int i = 0; i < n; i++) {
            // v37: swallow 7-byte ack frames (02 00 00 01 00 33 31);
            // their 0x33/0x31 bytes would pollute the barcode digits.
            if (ack_skip > 0) { ack_skip--; continue; }
            if (ack_state == 0 && buf[i] == 0x02) { ack_state = 1; continue; }
            if (ack_state == 1) {
                ack_state = (buf[i] == 0x00) ? 2 : 0;
                if (ack_state == 2) continue;
            } else if (ack_state == 2) {
                ack_state = 0;
                if (buf[i] == 0x00) { ack_skip = 4; continue; }
            }
            char c = static_cast<char>(buf[i]);
            if (c == '\r' || c == '\n') {
                flush();
            } else if (c >= '0' && c <= '9') {
                if (line.size() < 20) line += c;
            }
        }
        if (!locked && esp_timer_get_time() - last_switch > 6000000) {
            baud_idx ^= 1;
            uart_set_baudrate(UART_NUM_1, bauds[baud_idx]);
            last_switch = esp_timer_get_time();
            ESP_LOGI(TAG, "GM60 listen baud -> %d", bauds[baud_idx]);
            // v37: probe+trigger on the new baud too; an ack here
            // proves TX/RX and baud, and arms command-mode decode.
            if (Gm60Probe()) {
                locked = true;
                g_scan_baud = bauds[baud_idx];
                ESP_LOGI(TAG, "GM60 answered at %d baud", bauds[baud_idx]);
                Gm60Configure();
            }
            Gm60Trigger();
            last_trigger = esp_timer_get_time();
        }
        // v37: command-mode trigger auto-resets after each scan, so
        // keep re-arming. Harmless in induction/continuous mode.
        if (locked && esp_timer_get_time() - last_trigger > 3000000) {
            Gm60Trigger();
            last_trigger = esp_timer_get_time();
        }
    }
}

// V48: fuzzy fallback when substring search misses. Direct result
// only when one candidate clearly leads; the spoken text then
// carries the full product name + price so the customer can verify
// it is the right item. Close candidates go to the tap-to-choose
// list; weak scores stay not-found. Never speak a wrong price as
// if it were right.
QueryResult FuzzyQuery(const std::string& q) {
    auto qt = FuzzyTokens(q);
    if (qt.size() < 2 || qt.size() > 24)
        return {{}, "没查询到商品，请重新输入", "没查到"};
    const int threshold = FuzzyThreshold(qt.size());
    struct Cand { int score; Item item; };
    std::vector<Cand> cands;
    auto consider = [&](const Item& it) {
        int score = FuzzyScore(qt, FuzzyTokens(DisplayName(it.name)));
        if (score >= threshold) cands.push_back({score, it});
    };
    for (auto& it : g_local_items) consider(it);
    const char* p = reinterpret_cast<const char*>(price_db_tsv_start);
    const char* end = reinterpret_cast<const char*>(price_db_tsv_end);
    while (p < end) {
        const char* nl = static_cast<const char*>(memchr(p, '\n', end - p));
        if (!nl) nl = end;
        const char* t1 = static_cast<const char*>(memchr(p, '\t', nl - p));
        if (t1) {
            const char* t2 = static_cast<const char*>(memchr(t1 + 1, '\t', nl - t1 - 1));
            if (t2) {
                Item it{std::string(p, t1), std::string(t1 + 1, t2),
                        atoi(std::string(t2 + 1, nl).c_str())};
                bool overridden = false;
                for (auto& li : g_local_items)
                    if (li.barcode == it.barcode) overridden = true;
                if (!overridden) consider(it);
            }
        }
        p = nl + 1;
    }
    if (cands.empty()) return {{}, "没查询到商品，请重新输入", "没查到"};
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.item.name.size() < b.item.name.size();
    });
    const int top = cands[0].score;
    ESP_LOGI(TAG, "Fuzzy query %s top=%d cands=%d best=%s", q.c_str(), top,
             (int)cands.size(), cands[0].item.name.c_str());
    std::vector<Item> items;
    for (auto& c : cands) {
        if (c.score < top - 50 || items.size() >= 20) break;
        items.push_back(c.item);
    }
    bool direct = items.size() == 1 ||
                  (top >= 950 && cands.size() > 1 && top - cands[1].score >= 50);
    if (direct) {
        Item it = cands[0].item;
        return {{it},
                "找到" + DisplayName(it.name) + "，" + FormatPrice(it.price_fen) +
                    "，请看屏幕核对",
                "查价格"};
    }
    return {items,
            "找到" + std::to_string(items.size()) + "件相似商品，请看屏幕点选",
            "找到" + std::to_string(items.size()) + "个"};
}

QueryResult QueryStructured(const std::string& raw) {
    std::string q = CleanQueryForPrice(raw);
    if (q.empty()) return {{}, "请说商品名，或输条码查价", "查价格"};

    if (AllDigits(q)) {
        if (q.size() >= 8) {
            auto items = Scan([&](const Item& it) { return it.barcode == q; }, 3);
            if (!items.empty()) return {items, JoinItems(items, ""), "查价格"};
            return {{}, "没查询到商品，请重新输入", "没查到"};
        }
        auto items = Scan(
            [&](const Item& it) {
                return it.barcode.size() >= q.size() &&
                       it.barcode.compare(it.barcode.size() - q.size(), q.size(), q) == 0;
            },
            20);
        if (items.size() > 1)
            return {items, JoinItems(items, "有多个，请确认："),
                    "找到" + std::to_string(items.size()) + "个"};
        if (items.empty()) return {{}, JoinItems(items, ""), "没查到"};
        return {items, JoinItems(items, ""), "查价格"};
    }

    auto items = Scan([&](const Item& it) { return it.name.find(q) != std::string::npos; },
                      20);
    std::sort(items.begin(), items.end(),
              [](const Item& a, const Item& b) { return a.name.size() < b.name.size(); });
    if (items.size() > 20) items.resize(20);
    if (items.size() > 1)
        return {items, JoinItems(items, "找到这些："),
                "找到" + std::to_string(items.size()) + "个"};
    // V48: substring missed -- likely a homophone STT error
    // (东方树业 for 东方树叶). Fuzzy-match before giving up.
    if (items.empty()) return FuzzyQuery(q);
    return {items, JoinItems(items, ""), "查价格"};
}

#include "v40_ui.inc"

}  // namespace

std::string Query(const std::string& raw) {
    // V43: the MCP tool calls ShowOnScreen then Query for the same
    // utterance; the second 2905-item scan ran during TTS. Serve
    // the cached text instead.
    if (raw == g_last_query_raw &&
        esp_timer_get_time() - g_last_query_us < 8000000)
        return g_last_query_text;
    return QueryStructured(raw).text;
}

bool ConsumeAdminTtsSuppress() {
    bool v = g_admin_tts_suppress;
    g_admin_tts_suppress = false;
    return v;
}

bool AdminFullMode() { return g_admin_full; }

void OnSttText(const std::string& text) {
    // v25 voice passphrase in/out of full-function chat. Ignored
    // while the PIN/admin page is open so dictating a product name
    // can never flip modes.
    if (!g_admin_active) {
        if (!g_admin_full &&
            sizeof(XIAOYI_VOICE_ENTER) > 1 && text.find(XIAOYI_VOICE_ENTER) != std::string::npos) {
            EnterFullModeByVoice();
            return;
        }
        if (g_admin_full &&
            sizeof(XIAOYI_VOICE_EXIT) > 1 && text.find(XIAOYI_VOICE_EXIT) != std::string::npos) {
            ExitFullModeByVoice();
            return;
        }
    }
    if (g_admin_full) {
        Application::GetInstance().Schedule([text](){V40Stt(text);});
        return;
    }  // full chat: no price intercept
    // Admin dictation: STT fills the product name, never a price query.
    if (g_admin_active && g_name_capture) {
        if (text.find("你好小易") != std::string::npos ||
            text.find("你好小益") != std::string::npos ||
            text.find("你好小智") != std::string::npos)
            return;
        std::string name;
        for (size_t i = 0; i < text.size();) {
            unsigned char c = text[i];
            size_t len = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2
                         : (c & 0xF0) == 0xE0 ? 3 : 4;
            std::string ch = text.substr(i, len);
            i += len;
            if (ch == "。" || ch == "，" || ch == "," || ch == "." ||
                ch == " " || ch == "！")
                continue;
            name += ch;
        }
        g_name_capture = false;
        g_admin_tts_suppress = true;  // swallow LLM reply to dictation
        auto* display = Board::GetInstance().GetDisplay();
        if (display) {
            DisplayLockGuard lock(display);
            if (g_name_capture_timer) {
                lv_timer_delete(g_name_capture_timer);
                g_name_capture_timer = nullptr;
            }
            if (!name.empty()) {
                g_admin_name = name;
                g_name_from_lookup = false;
                AdminSetStatus("");
            } else {
                AdminSetStatus("没听清");
            }
            AdminRefresh();
        }
        ESP_LOGI(TAG, "Admin name captured: %s", g_admin_name.c_str());
        return;
    }
    if (g_admin_active) return;  // no customer queries over admin page
    // V42: wake word alone (你好小易/你好小益) cleans to empty --
    // stay on the listening page, never search for the wake word.
    std::string cleaned = CleanVoiceQuery(text);
    Application::GetInstance().Schedule([text](){V40Stt(text);});
    if (cleaned.empty()) return;
    // Show the local result immediately at STT time, before any LLM
    // chat dialog: a spoken barcode (digit run >= 6) goes straight
    // to its result page, as do price-question phrases.
    std::string digits;
    for (char c : cleaned) {
        if (c >= '0' && c <= '9') {
            digits += c;
        } else if (digits.size() >= 6) {
            break;
        } else {
            digits.clear();
        }
    }
    if (digits.size() >= 6) {
        ESP_LOGI(TAG, "STT barcode intercept: %s", digits.c_str());
        ShowOnScreen(digits);
        return;
    }
    if (cleaned.find("多少钱") != std::string::npos ||
        cleaned.find("查一下") != std::string::npos ||
        cleaned.find("怎么卖") != std::string::npos ||
        cleaned.find("什么价") != std::string::npos ||
        cleaned.find("售价") != std::string::npos ||
        cleaned.find("价格") != std::string::npos) {
        ESP_LOGI(TAG, "STT price intercept: %s", cleaned.c_str());
        ShowOnScreen(cleaned);
    }
}

void OnTtsStart() {
    // v22: do NOT release here. The TTS "start" JSON precedes the
    // first audio frame by ~2s on the real device, so releasing
    // here still showed text long before voice. Release happens
    // in OnTtsAudio() on the first audio packet.
    if (g_pending_empty_valid) g_tts_started_during_empty = true;
    // v34: pause promo marquee the moment TTS starts, not up to 1s
    // later when the clock timer notices the speaking state.
    auto* display = Board::GetInstance().GetDisplay();
    if (display) {
        DisplayLockGuard lock(display);
        SetPromoScrolling(false);
    }
}

void OnTtsAudio() {
    // First answer-TTS audio packet arrived: speech is audible
    // within a frame or two, so show the held result now and the
    // text and voice land together (v22).
    if (g_pending_empty_valid) g_tts_started_during_empty = true;
    FlushHeldResult();
}

void OnAnswerDone() {
    FlushHeldResult();
    SetPromoScrolling(true);  // V42: resume promo marquee after TTS
    Application::GetInstance().Schedule([](){
        auto* display=Board::GetInstance().GetDisplay();
        if(!display || !v40_root || g_admin_active || g_admin_full) return;
        DisplayLockGuard lock(display);
        if(v40_page==V40Page::Voice || v40_page==V40Page::Transcript ||
           v40_page==V40Page::Searching) {
            if(!v40_voice_had_stt) V40Render(V40Page::Unclear);
            else if(v40_page==V40Page::Transcript) V40Render(V40Page::Searching);
        }
    });
}

void Initialize() {
    LoadLocalItems();
    auto& mcp = McpServer::GetInstance();
    mcp.AddTool(
        "self.price.query",
        "查询店内商品价格。用户问某商品多少钱、或报条码/条码后6位时调用，"
        "参数 query 为商品名或条码数字。结果已显示在屏幕上。播报按返回文本说："
        "返回具体商品名和价格时原样念出让顾客核对；返回多件相似商品时只说找到几件请看屏幕点选，不要逐个念。",
        PropertyList({Property("query", kPropertyTypeString)}),
        [](const PropertyList& properties) -> ReturnValue {
            std::string q = properties["query"].value<std::string>();
            ShowOnScreen(q);
            return Query(q);
        });
    // v38: scanner removed per 店主 (2026-12-28): voice + keypad
    // only. ScannerTask code kept compiled but never started, so
    // UART1/GPIO11/13 stay untouched and re-enabling is one line.
    V40Init();
    CreateAdminPanel();
    ESP_LOGI(TAG, "Price query initialized (2905 items embedded)");
}

void OnV40StateChanged(int state) {
    auto* display=Board::GetInstance().GetDisplay();
    if(!display || !v40_root) return;
    DisplayLockGuard lock(display);
    if(g_admin_active) return;
    if(state==kDeviceStateStarting || state==kDeviceStateWifiConfiguring || state==kDeviceStateActivating ||
       state==kDeviceStateUpgrading) {lv_obj_add_flag(v40_root,LV_OBJ_FLAG_HIDDEN);return;}
    lv_obj_clear_flag(v40_root,LV_OBJ_FLAG_HIDDEN);
    if(g_admin_full) return;
    if(state==kDeviceStateConnecting || state==kDeviceStateListening) {
        if(v40_page==V40Page::Home || v40_page==V40Page::Voice ||
           v40_page==V40Page::Timeout || v40_page==V40Page::Network ||
           v40_page==V40Page::Unclear || v40_page==V40Page::NotFound ||
           v40_page==V40Page::Success || v40_page==V40Page::Multi) {
            v40_accept_voice=true;
            v40_voice_had_stt=false;
            if(v40_page!=V40Page::Voice) V40Render(V40Page::Voice);
        }
    } else if(state==kDeviceStateSpeaking && v40_page==V40Page::Transcript &&
              !g_held_valid) {
        // V43: with a held result, the first audio packet renders
        // the result page directly; decoding/rendering Searching
        // in between only competed with TTS start.
        V40Render(V40Page::Searching);
    } else if(state==kDeviceStateIdle &&
              (v40_page==V40Page::Voice || v40_page==V40Page::Transcript ||
               v40_page==V40Page::Searching)) {
        // Pending results may still arrive after TTS stop; preserve a brief wait.
        v40_deadline=lv_tick_get()+6000;
    }
}
void OnV40Timeout() {
    auto* display=Board::GetInstance().GetDisplay();
    if(!display || !v40_root || g_admin_active || g_admin_full) return;
    DisplayLockGuard lock(display);
    if(v40_page==V40Page::Voice || v40_page==V40Page::Transcript || v40_page==V40Page::Searching) {
        v40_accept_voice=false; V40Render(V40Page::Timeout);
    }
}
void OnV40Network(bool connected) {
    auto* display=Board::GetInstance().GetDisplay();
    if(!display || !v40_root) return;
    DisplayLockGuard lock(display);
    v40_network=connected;
    if(g_admin_active || g_admin_full) return;
    if(v40_page==V40Page::Home) V40Render(V40Page::Home);
    else if(!connected && (v40_page==V40Page::Voice || v40_page==V40Page::Transcript ||
                           v40_page==V40Page::Searching)) {
        v40_accept_voice=false; V40Render(V40Page::Network);
    }
}
void OnV40ChatAnswer(const std::string& text) {
    auto* display=Board::GetInstance().GetDisplay();
    if(!display || !v40_root || !g_admin_full || g_admin_active) return;
    DisplayLockGuard lock(display);
    v40_reply=text; V40Render(V40Page::Chat);
}
}  // namespace price_query
