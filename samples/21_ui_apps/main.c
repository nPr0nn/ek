// Sample 21: the UI for apps. CUI's demos (references/CUI, read for ideas)
// rebuilt with ek_ui as one app with four pages:
//   Overview   metrics, a revenue chart, a donut, a sortable table of orders
//   Inbox      messages, a reading pane, compose in a modal
//   Components cards of CUI's component page: forms, toggles, a calendar,
//              charts, reviewers, a progress ring, chips, an alert, stars
//   Settings   a profile, the theme and accent, notifications, a danger zone
// The look is a theme made here (an app look: rounder, roomier, Noto Sans),
// not new style knobs: the same UI as sample 16's editor.
//
//   Ctrl+K command palette   toasts confirm actions (they leave after 4 s)
#include "ek.h"

enum { PAGE_OVERVIEW, PAGE_INBOX, PAGE_COMPONENTS, PAGE_SETTINGS, PAGE_COUNT };

typedef struct {
  const char *from, *email, *subject, *body, *time;
  u32 label; // 0 none, 1 work, 2 personal, 3 urgent
  u32 folder;
} mail_t;

static const mail_t MAIL[] = {
  { "Ines Duarte", "ines@example.com", "Boss fight feedback round", "The second phase of the moth queen telegraphs its dive too late on a 60 Hz monitor.",
    "9:41", 1, 0 },
  { "Rafael Oyelaran", "rafael@example.com", "Build 0.9.3 is up", "Windows and Linux builds passed overnight. The web build is still waiting on the shader cache.",
    "8:15", 1, 0 },
  { "Mira Castellanos", "mira@example.com", "Ambience stems for chapter two", "Here are the cave loops at 48 kHz, each one seamless at eight bars.",
    "Yesterday", 2, 0 },
  { "Tobias Lindgren", "tobias@example.com", "Re: Save files on the web", "IndexedDB writes are atomic now, so a closed tab can't leave half a save behind.",
    "Yesterday", 0, 0 },
  { "Akosua Mensah", "akosua@example.com", "Key art, second pass", "I pushed the lighting toward dusk and gave the lantern more bloom.",
    "Mon", 2, 0 },
  { "Hollow Pine Games", "noreply@example.com", "Your weekly playtest report", "312 sessions, 41 minutes on average, and the first crash-free week since August.",
    "Mon", 0, 1 },
  { "Jun Watanabe", "jun@example.com", "Controller remapping", "Gamepad remapping is in, with the glyphs following the pad that was used last.",
    "Sun", 3, 0 },
};
#define MAIL_COUNT ((u32)(sizeof(MAIL) / sizeof(MAIL[0])))

typedef struct {
  const char *id, *name, *email, *date;
  u32 status; // 0 paid, 1 pending, 2 refunded
  f32 amount;
} order_t;

static const order_t ORDERS[] = {
  { "#3021", "Noor Haddad", "noor@example.com", "Nov 30", 0, 24.99f },
  { "#3020", "Elias Brandt", "elias.b@example.com", "Nov 30", 1, 59.97f },
  { "#3019", "Priya Raman", "priya.r@example.com", "Nov 29", 0, 19.99f },
  { "#3018", "Lucas Ferreira", "lucasf@example.com", "Nov 29", 2, 24.99f },
  { "#3017", "Hana Kobayashi", "hana.k@example.com", "Nov 28", 0, 44.98f },
  { "#3016", "Dmitri Sokolov", "d.sokolov@example.com", "Nov 28", 0, 24.99f },
};
#define ORDER_COUNT ((u32)(sizeof(ORDERS) / sizeof(ORDERS[0])))

typedef struct {
  u32 page;
  bool light;
  u32 accent;
  f32 ui_size;            // the interface's scale, times the window's
  // Overview
  u32 range;              // 7 days, 30 days, 12 months
  u32 order_rows[ORDER_COUNT];
  u64 order_selected;
  // Inbox
  u32 mail_selected;
  u32 folder;
  bool starred[MAIL_COUNT], read[MAIL_COUNT], archived[MAIL_COUNT];
  c8 mail_search[64];
  c8 to[96], subject[128], body[1024];
  // Components
  u32 platform;
  c8 runner[64], address[64], token[64];
  bool notify[3];
  ek_date_t day;
  u32 slot;
  u32 reviewer_need[3];
  c8 link[96];
  u32 visibility;
  f32 fail_below;
  bool matrix[6];
  s32 jobs;
  u32 stars;
  // Settings
  c8 name[64], email[96];
  bool settings_notify[4];
  f32 t;
} app_t;

// ---------------------------------------------------------------------------
// The look: an app theme, dark or light, with an accent.

static const ek_color_t ACCENTS[5] = {
  EK_COLOR(0x5b, 0x9c, 0xf8, 255), EK_COLOR(0x9d, 0x83, 0xf2, 255), EK_COLOR(0x34, 0xc3, 0x8f, 255),
  EK_COLOR(0xf5, 0x8b, 0x3c, 255), EK_COLOR(0xec, 0x5f, 0xa0, 255),
};
static const char *const ACCENT_NAMES[5] = { "Blue", "Violet", "Green", "Orange", "Pink" };

static ek_ui_theme_t app_theme(ek_t *e, const app_t *s) {
  ek_ui_theme_t t = s->light ? ek_ui_theme_light() : ek_ui_theme_dark();
  ek_color_t accent = ACCENTS[s->accent % 5u];
  t.font = ek_font_builtin(e, EK_FONT_SANS);
  t.bold_font = ek_font_builtin(e, EK_FONT_SANS_BOLD);
  t.font_size = 15.0f;
  t.row_height = 34.0f;
  t.radius = 8.0f;
  t.window_radius = 14.0f;
  t.padding = 12.0f;
  t.gap = 8.0f;
  t.shadow_size = 14.0f;
  t.accent = accent;
  t.focus_border = accent;
  t.tab_border = accent;
  t.selection = EK_COLOR(accent.r, accent.g, accent.b, 0x50);
  t.focus_overlay = EK_COLOR(accent.r, accent.g, accent.b, 0x10);
  if (!s->light) {
    t.background = EK_COLOR(0x1a, 0x1a, 0x1a, 255);      // cards
    t.background_alt = EK_COLOR(0x12, 0x12, 0x12, 255);  // the page
    t.background_pop = EK_COLOR(0x2c, 0x2c, 0x2c, 255);
    t.field = EK_COLOR(0x15, 0x15, 0x15, 255);
    t.button = EK_COLOR(0x26, 0x26, 0x26, 255);
    t.border = EK_COLOR(0x2e, 0x2e, 0x2e, 255);
    t.text = EK_COLOR(0xee, 0xee, 0xee, 255);
    t.text_weak = EK_COLOR(0x9c, 0x9c, 0x9c, 255);
    t.text_good = EK_COLOR(0x34, 0xd3, 0x99, 255);
    t.text_bad = EK_COLOR(0xf8, 0x71, 0x71, 255);
    t.text_warn = EK_COLOR(0xfb, 0xbf, 0x24, 255);
    t.text_link = EK_COLOR(0x60, 0xa5, 0xfa, 255);
    t.cursor = accent;
    t.floating_background = EK_COLOR(0x20, 0x20, 0x20, 0xe8);
    t.shadow = EK_COLOR(0, 0, 0, 0x70);
  } else {
    t.background = EK_COLOR(255, 255, 255, 255);
    t.background_alt = EK_COLOR(0xf4, 0xf4, 0xf5, 255);
    t.background_pop = EK_COLOR(0xec, 0xec, 0xee, 255);
    t.field = EK_COLOR(255, 255, 255, 255);
    t.button = EK_COLOR(0xf4, 0xf4, 0xf5, 255);
    t.border = EK_COLOR(0xe2, 0xe2, 0xe5, 255);
    t.text = EK_COLOR(0x18, 0x18, 0x1b, 255);
    t.text_weak = EK_COLOR(0x6b, 0x6b, 0x72, 255);
    t.text_good = EK_COLOR(0x05, 0x96, 0x69, 255);
    t.text_bad = EK_COLOR(0xdc, 0x26, 0x26, 255);
    t.text_warn = EK_COLOR(0xc2, 0x7a, 0x0a, 255);
    t.text_link = EK_COLOR(0x25, 0x63, 0xeb, 255);
    t.cursor = accent;
    t.shadow = EK_COLOR(0x10, 0x18, 0x30, 0x22);
  }
  return t;
}

// The sidebar is a shade off the page.
static ek_color_t sidebar_color(const app_t *s) {
  return s->light ? EK_COLOR(0xfa, 0xfa, 0xfa, 255) : EK_COLOR(0x1c, 0x1c, 0x1c, 255);
}

static void set_text(c8 *dst, u32 cap, const char *src) {
  u32 n = 0;
  while (src[n] && n + 1u < cap) {
    dst[n] = src[n];
    n++;
  }
  dst[n] = 0;
}

// sp_fmt into the frame's scratch: FMT(arena, "{} items", sp_fmt_uint(n)).
static c8 *fmt_buf(ek_arena_t *arena) {
  return EK_PUSH_ARRAY(arena, c8, 256);
}

static sp_str_t fmt_done(sp_str_r r) {
  return r.err ? (sp_str_t){0} : r.value;
}

#define FMT(arena, f, ...) fmt_done(sp_fmt_buf(fmt_buf(arena), 256, (f), __VA_ARGS__))

static sp_str_t money(ek_arena_t *arena, f32 v) {
  s64 cents = (s64)(v * 100.0f + 0.5f);
  return FMT(arena, "${}.{}{}", sp_fmt_int(cents / 100), sp_fmt_int((cents / 10) % 10), sp_fmt_int(cents % 10));
}

// A row that grows: what comes after it goes to the right.
static void push_right(ek_ui_t *ui) {
  ek_ui_spacer(ui);
}

// ---------------------------------------------------------------------------
// Overview

static void overview_page(ek_ui_t *ui, app_t *s, ek_arena_t *frame) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  // The range picks the chart's points.
  const char *const ranges[] = { "7 days", "30 days", "12 months" };
  const char *const days[] = { "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun" };
  const char *const months[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
  const char *dates[30];
  c8 date_text[30][4];
  for (u32 i = 0; i < 30; i++) {
    sp_str_r r = sp_fmt_buf(date_text[i], sizeof(date_text[i]), "{}", sp_fmt_uint(i + 1u));
    if (r.err) date_text[i][0] = 0;
    dates[i] = date_text[i];
  }
  u32 n = s->range == 0 ? 7u : s->range == 1 ? 30u : 12u;
  const char *const *labels = s->range == 0 ? days : s->range == 1 ? dates : months;
  f32 now[30], before[30];
  for (u32 i = 0; i < n; i++) {
    f32 x = (f32)i / (f32)(n - 1u);
    f32 scale = s->range == 2 ? 30.0f : s->range == 1 ? 1.0f : 1.1f;
    now[i] = (1450.0f + 820.0f * x + 260.0f * ek_sinf(x * 9.0f + 0.3f) + 90.0f * ek_sinf(x * 23.0f)) * scale;
    before[i] = (1180.0f + 520.0f * x + 140.0f * ek_sinf(x * 7.0f + 1.1f)) * scale;
  }
  // Title and actions.
  EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .gap = 8, .width = EK_UI_GROW(), .align_y = EK_UI_ALIGN_END) {
    EK_UI_BOX(ui, "", .direction = EK_UI_COLUMN, .gap = 4) {
      ek_ui_title(ui, sp_str_lit("Overview"));
      ek_ui_label_pro(ui, s->range == 2 ? sp_str_lit("January to December, all stores") : sp_str_lit("November, all stores"),
                      &(ek_ui_label_t){ .weak = true });
    }
    push_right(ui);
    ek_ui_segmented(ui, sp_str_lit("range"), ranges, 3, &s->range);
    if (ek_ui_button_icon(ui, sp_str_lit("export"), EK_UI_ICON_DOWNLOAD, sp_str_lit("Export")).clicked) {
      ek_ui_toast(ui, sp_str_lit("Exported overview.csv"), EK_UI_TONE_GOOD);
    }
  }
  // The numbers.
  EK_UI_CARD(ui, "metrics", .row = true, .padding = 22) {
    const char *names[4] = { "Revenue", "Copies sold", "Wishlist conversion", "Refund rate" };
    const char *values[3][4] = { { "$14,880", "604", "3.8%", "1.9%" }, { "$64,210", "2,571", "4.1%", "1.7%" },
                                 { "$702,400", "28,940", "4.4%", "2.0%" } };
    const char *deltas[4] = { "+12.4% on last period", "+7.3% on last period", "+0.4 pts", "-0.6 pts, fewer refunds" };
    for (u32 i = 0; i < 4; i++) {
      if (i) ek_ui_separator(ui);
      EK_UI_BOX(ui, "", .width = EK_UI_GROW(), .padding = { i ? 18.0f : 0.0f, 0, 0, 0 }) {
        ek_ui_metric(ui, sp_cstr_as_str(names[i]), sp_cstr_as_str(values[s->range][i]), sp_cstr_as_str(deltas[i]), EK_UI_TONE_GOOD);
      }
    }
  }
  EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .width = EK_UI_GROW(), .gap = 20, .align_y = EK_UI_ALIGN_START) {
    EK_UI_CARD(ui, "revenue", .width = EK_UI_GROW(), .title = "Revenue", .subtitle = "Compared with the same period last year") {
      ek_ui_series_t series[2] = { { "This year", now, {0} }, { "Last year", before, {0} } };
      ek_ui_line_chart(ui, sp_str_lit("revenue_chart"), series, 2,
                       &(ek_ui_chart_t){ .height = 260, .labels = labels, .count = n, .prefix = "$", .area = true, .smooth = true });
    }
    EK_UI_CARD(ui, "sources", .width = EK_UI_FIXED(380), .title = "Where players come from", .subtitle = "Share of this period's sales") {
      const f32 share[4] = { 42, 26, 18, 14 };
      const char *const names[4] = { "Store search", "Direct", "Video creators", "Newsletter" };
      EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .align_y = EK_UI_ALIGN_CENTER, .width = EK_UI_GROW(), .gap = 18) {
        ek_ui_donut(ui, sp_str_lit("donut"), share, NULL, 4, 170, sp_str_lit("42%"), sp_str_lit("Search"));
        EK_UI_BOX(ui, "", .direction = EK_UI_COLUMN, .width = EK_UI_GROW(), .gap = 12) {
          for (u32 i = 0; i < 4; i++) {
            EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .gap = 8, .align_y = EK_UI_ALIGN_CENTER, .width = EK_UI_GROW()) {
              EK_UI_BOX(ui, "", .width = EK_UI_FIXED(9), .height = EK_UI_FIXED(9), .radius = 2, .background = ek_ui_chart_color(i)) {}
              ek_ui_label_pro(ui, sp_cstr_as_str(names[i]), &(ek_ui_label_t){ .weak = true, .width = EK_UI_GROW(), .ellipsis = true });
              ek_ui_label_pro(ui, FMT(frame, "{}%", sp_fmt_uint((u32)share[i])), &(ek_ui_label_t){ .bold = true });
            }
          }
        }
      }
    }
  }
  // Orders: a sortable table.
  EK_UI_CARD(ui, "orders", .title = "Recent orders", .subtitle = "Newest first") {
    const ek_ui_column_t cols[5] = { { .name = "Order", .width = 110 }, { .name = "Customer" }, { .name = "Date", .width = 120 }, { .name = "Status", .width = 130 }, { .name = "Amount", .width = 120 } };
    ek_ui_table_begin(ui, sp_str_lit("orders_table"), cols, 5, &(ek_ui_table_t){ .row_height = 56, .no_stripes = true });
    ek_ui_sort_t sort = ek_ui_table_sort(ui);
    if (sort.changed) { // order the rows by the clicked column
      for (u32 a = 1; a < ORDER_COUNT; a++) {
        u32 v = s->order_rows[a], j = a;
        while (j > 0) {
          const order_t *x = &ORDERS[s->order_rows[j - 1u]], *y = &ORDERS[v];
          s32 c = 0;
          if (sort.column == 0) c = sp_str_compare_alphabetical(sp_cstr_as_str(x->id), sp_cstr_as_str(y->id));
          if (sort.column == 1) c = sp_str_compare_alphabetical(sp_cstr_as_str(x->name), sp_cstr_as_str(y->name));
          if (sort.column == 2) c = sp_str_compare_alphabetical(sp_cstr_as_str(x->id), sp_cstr_as_str(y->id));
          if (sort.column == 3) c = (s32)x->status - (s32)y->status;
          if (sort.column == 4) c = x->amount < y->amount ? -1 : x->amount > y->amount ? 1 : 0;
          if (sort.descending) c = -c;
          if (c <= 0) break;
          s->order_rows[j] = s->order_rows[j - 1u];
          j--;
        }
        s->order_rows[j] = v;
      }
    }
    const char *const status[3] = { "Paid", "Pending", "Refunded" };
    const ek_ui_tone_t tones[3] = { EK_UI_TONE_GOOD, EK_UI_TONE_WARN, EK_UI_TONE_NEUTRAL };
    for (u32 r = 0; r < ORDER_COUNT; r++) {
      u32 i = s->order_rows[r];
      const order_t *o = &ORDERS[i];
      if (ek_ui_table_row(ui, i, s->order_selected == i + 1u).clicked) s->order_selected = i + 1u;
      ek_ui_table_cell(ui);
      ek_ui_label_pro(ui, sp_cstr_as_str(o->id), &(ek_ui_label_t){ .no_wrap = true });
      ek_ui_table_cell(ui);
      ek_ui_avatar(ui, sp_cstr_as_str(o->name), 34, EK_UI_TONE_NEUTRAL);
      EK_UI_BOX(ui, "", .direction = EK_UI_COLUMN, .gap = 1, .width = EK_UI_GROW()) {
        ek_ui_label_pro(ui, sp_cstr_as_str(o->name), &(ek_ui_label_t){ .ellipsis = true, .width = EK_UI_GROW() });
        ek_ui_label_pro(ui, sp_cstr_as_str(o->email), &(ek_ui_label_t){ .weak = true, .ellipsis = true, .width = EK_UI_GROW(), .scale = 0.9f });
      }
      ek_ui_table_cell(ui);
      ek_ui_label_pro(ui, sp_cstr_as_str(o->date), &(ek_ui_label_t){ .no_wrap = true });
      ek_ui_table_cell(ui);
      ek_ui_badge_pro(ui, sp_cstr_as_str(status[o->status]), &(ek_ui_badge_t){ .tone = tones[o->status], .dot = true });
      ek_ui_table_cell(ui);
      ek_ui_label_pro(ui, money(frame, o->amount), &(ek_ui_label_t){ .no_wrap = true, .align = EK_ALIGN_RIGHT, .width = EK_UI_GROW() });
    }
    ek_ui_table_end(ui);
  }
  (void)t;
}

// ---------------------------------------------------------------------------
// Inbox

static bool mail_in(const app_t *s, u32 i) {
  const mail_t *m = &MAIL[i];
  bool in_folder = s->folder == 0 ? !s->archived[i] && m->folder == 0
                 : s->folder == 1 ? s->starred[i]
                 : s->folder == 2 ? s->archived[i] : m->folder == 1;
  if (!in_folder) return false;
  sp_str_t q = sp_cstr_as_str(s->mail_search);
  if (!q.len) return true;
  sp_str_t hay[3] = { sp_cstr_as_str(m->from), sp_cstr_as_str(m->subject), sp_cstr_as_str(m->body) };
  for (u32 h = 0; h < 3; h++) {
    for (u32 a = 0; a + q.len <= hay[h].len; a++) {
      bool same = true;
      for (u32 b = 0; b < q.len && same; b++) {
        c8 x = hay[h].data[a + b], y = q.data[b];
        x = (x >= 'A' && x <= 'Z') ? (c8)(x + 32) : x;
        y = (y >= 'A' && y <= 'Z') ? (c8)(y + 32) : y;
        same = x == y;
      }
      if (same) return true;
    }
  }
  return false;
}

static void compose_open(ek_ui_t *ui, app_t *s) {
  s->to[0] = s->subject[0] = s->body[0] = 0;
  ek_ui_popup_open(ui, sp_str_lit("New message"), NULL);
}

static void inbox_page(ek_ui_t *ui, app_t *s, ek_arena_t *frame) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  const char *const labels[4] = { "", "Work", "Personal", "Urgent" };
  const ek_ui_tone_t label_tones[4] = { EK_UI_TONE_NEUTRAL, EK_UI_TONE_INFO, EK_UI_TONE_VIOLET, EK_UI_TONE_WARN };
  EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .width = EK_UI_GROW(), .height = EK_UI_GROW(), .gap = 0, .align_y = EK_UI_ALIGN_START) {
    // The list.
    EK_UI_BOX(ui, "", .direction = EK_UI_COLUMN, .width = EK_UI_FIXED(420), .height = EK_UI_GROW(), .padding = { 0, 20, 0, 0 }, .gap = 12) {
      EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .gap = 8, .align_y = EK_UI_ALIGN_CENTER, .width = EK_UI_GROW()) {
        ek_ui_title(ui, sp_str_lit("Inbox"));
        push_right(ui);
        if (ek_ui_button_icon(ui, sp_str_lit("compose"), EK_UI_ICON_EDIT, sp_str_lit("Compose")).clicked) compose_open(ui, s);
      }
      const char *const folders[4] = { "Inbox", "Starred", "Archive", "Updates" };
      ek_ui_segmented_pro(ui, sp_str_lit("folders"), folders, 4, &s->folder, &(ek_ui_segmented_t){ .fill = true });
      ek_ui_text_field(ui, sp_str_lit("Search mail"), s->mail_search, sizeof(s->mail_search));
      EK_UI_BOX(ui, "", .width = EK_UI_GROW(), .height = EK_UI_GROW(), .direction = EK_UI_COLUMN) {
        ek_ui_scroll_begin(ui, sp_str_lit("mail_list"), &(ek_ui_box_desc_t){
          .width = EK_UI_GROW(), .height = EK_UI_GROW(), .direction = EK_UI_COLUMN, .gap = 2, .scroll_y = true });
        u32 shown = 0;
        for (u32 i = 0; i < MAIL_COUNT; i++) {
          if (!mail_in(s, i)) continue;
          shown++;
          const mail_t *m = &MAIL[i];
          bool sel = s->mail_selected == i;
          ek_ui_box_t *row = ek_ui_box_begin(ui, FMT(frame, "mail{}", sp_fmt_uint(i)), &(ek_ui_box_desc_t){
            .width = EK_UI_GROW(), .padding = { 26, 14, 12, 12 }, .direction = EK_UI_COLUMN, .gap = 4, .radius = 10,
            .background = sel ? t->background_pop : (ek_color_t){0},
            .flags = EK_UI_CLICKABLE | EK_UI_NAV | EK_UI_HOT_EFFECTS, .kind = EK_UI_KIND_ROW, .cursor = EK_CURSOR_HAND });
          if (ek_ui_signal(ui, row).clicked) {
            s->mail_selected = i;
            s->read[i] = true;
          }
          if (!s->read[i]) { // the unread dot, in the margin
            EK_UI_BOX(ui, "", .width = EK_UI_FIXED(8), .height = EK_UI_FIXED(8), .radius = 4, .background = t->accent,
                      .floating = { .kind = EK_UI_FLOAT_PARENT, .self = EK_UI_CENTER, .to = EK_UI_LEFT_TOP, .offset = { 13, 22 } }) {}
          }
          EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .gap = 8, .align_y = EK_UI_ALIGN_CENTER, .width = EK_UI_GROW()) {
            ek_ui_label_pro(ui, sp_cstr_as_str(m->from), &(ek_ui_label_t){ .bold = !s->read[i], .ellipsis = true, .width = EK_UI_GROW() });
            if (s->starred[i]) ek_ui_icon(ui, EK_UI_ICON_STAR, 13, t->text_warn);
            ek_ui_label_pro(ui, sp_cstr_as_str(m->time), &(ek_ui_label_t){ .weak = true, .scale = 0.9f, .no_wrap = true });
          }
          ek_ui_label_pro(ui, sp_cstr_as_str(m->subject), &(ek_ui_label_t){ .ellipsis = true, .width = EK_UI_GROW() });
          ek_ui_label_pro(ui, sp_cstr_as_str(m->body), &(ek_ui_label_t){ .weak = true, .ellipsis = true, .width = EK_UI_GROW() });
          ek_ui_box_end(ui);
        }
        if (!shown) {
          EK_UI_BOX(ui, "", .width = EK_UI_GROW(), .padding = EK_UI_PAD(40), .direction = EK_UI_COLUMN, .gap = 8, .align_x = EK_UI_ALIGN_CENTER) {
            ek_ui_icon(ui, EK_UI_ICON_INBOX, 32, t->text_weak);
            ek_ui_label_pro(ui, sp_str_lit("Nothing here"), &(ek_ui_label_t){ .bold = true });
            ek_ui_label_pro(ui, sp_str_lit("Messages you star or archive show up in their folders."), &(ek_ui_label_t){ .weak = true, .align = EK_ALIGN_CENTER });
          }
        }
        ek_ui_scroll_end(ui);
      }
    }
    // The reading pane.
    u32 i = s->mail_selected;
    const mail_t *m = &MAIL[i];
    EK_UI_BOX(ui, "reading", .width = EK_UI_GROW(), .height = EK_UI_GROW(), .direction = EK_UI_COLUMN, .gap = 18,
              .padding = { 28, 4, 4, 4 }, .border = t->border, .border_width = 0) {
      EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .gap = 8, .align_y = EK_UI_ALIGN_CENTER, .width = EK_UI_GROW()) {
        ek_ui_signal_t arch = ek_ui_button_icon(ui, sp_str_lit("archive"), EK_UI_ICON_ARCHIVE, sp_str_lit(""));
        ek_ui_tooltip(ui, arch, sp_str_lit("Archive"));
        if (arch.clicked) {
          s->archived[i] = !s->archived[i];
          ek_ui_toast(ui, s->archived[i] ? sp_str_lit("Moved to Archive") : sp_str_lit("Moved to Inbox"), EK_UI_TONE_NEUTRAL);
        }
        ek_ui_signal_t del = ek_ui_button_icon(ui, sp_str_lit("delete"), EK_UI_ICON_TRASH, sp_str_lit(""));
        ek_ui_tooltip(ui, del, sp_str_lit("Delete"));
        if (del.clicked) ek_ui_toast(ui, sp_str_lit("This sample keeps its mail: nothing was deleted"), EK_UI_TONE_WARN);
        ek_ui_signal_t star = ek_ui_button_icon(ui, sp_str_lit("star"), EK_UI_ICON_STAR, sp_str_lit(""));
        ek_ui_tooltip(ui, star, sp_str_lit("Star"));
        if (star.clicked) s->starred[i] = !s->starred[i];
        if (s->starred[i]) ek_ui_box_desc(star.box)->icon_color = t->text_warn;
        push_right(ui);
        if (ek_ui_button_icon(ui, sp_str_lit("reply"), EK_UI_ICON_REPLY, sp_str_lit("Reply")).clicked) {
          compose_open(ui, s);
          set_text(s->to, sizeof(s->to), m->email);
          sp_str_t re = FMT(frame, "Re: {}", sp_fmt_cstr(m->subject));
          set_text(s->subject, sizeof(s->subject), ek_arena_cstr(frame, re));
        }
      }
      ek_ui_label_pro(ui, sp_cstr_as_str(m->subject), &(ek_ui_label_t){ .scale = 1.6f, .bold = true, .width = EK_UI_GROW() });
      EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .align_y = EK_UI_ALIGN_CENTER, .width = EK_UI_GROW(), .gap = 12) {
        ek_ui_avatar(ui, sp_cstr_as_str(m->from), 44, EK_UI_TONE_GOOD);
        EK_UI_BOX(ui, "", .direction = EK_UI_COLUMN, .gap = 2, .width = EK_UI_GROW()) {
          ek_ui_label_pro(ui, sp_cstr_as_str(m->from), &(ek_ui_label_t){ .bold = true });
          ek_ui_label_pro(ui, sp_cstr_as_str(m->email), &(ek_ui_label_t){ .weak = true });
        }
        if (m->label) ek_ui_badge(ui, sp_cstr_as_str(labels[m->label]), label_tones[m->label]);
        ek_ui_label_pro(ui, sp_cstr_as_str(m->time), &(ek_ui_label_t){ .weak = true, .no_wrap = true });
      }
      ek_ui_separator(ui);
      sp_str_t body = FMT(frame, "Hi team,\n\n{}\n\nCould we look at it together on Thursday at ten?\n\nThanks", sp_fmt_cstr(m->body));
      ek_ui_label_pro(ui, body, &(ek_ui_label_t){ .width = EK_UI_GROW(), .scale = 1.05f });
    }
  }
  // Compose.
  if (ek_ui_modal_begin(ui, sp_str_lit("New message"), 560)) {
    EK_UI_FORM(ui, "compose") {
      ek_ui_text_field(ui, sp_str_lit("To"), s->to, sizeof(s->to));
      ek_ui_text_field(ui, sp_str_lit("Subject"), s->subject, sizeof(s->subject));
    }
    ek_ui_text_area(ui, sp_str_lit("Write your message"), s->body, sizeof(s->body), 180);
    EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .gap = 8, .align_y = EK_UI_ALIGN_CENTER, .width = EK_UI_GROW()) {
      ek_ui_label_pro(ui, sp_str_lit("Ctrl+Enter sends"), &(ek_ui_label_t){ .weak = true, .scale = 0.9f });
      push_right(ui);
      if (ek_ui_button(ui, sp_str_lit("Discard")).clicked) ek_ui_popup_close(ui);
      if (ek_ui_button_accent(ui, sp_str_lit("Send")).clicked) {
        ek_ui_toast(ui, s->to[0] ? FMT(frame, "Message sent to {}", sp_fmt_cstr(s->to)) : sp_str_lit("Message sent"), EK_UI_TONE_GOOD);
        ek_ui_popup_close(ui);
      }
    }
    ek_ui_modal_end(ui);
  }
}

// ---------------------------------------------------------------------------
// Components: CUI's component page, card by card.

// A setting with a sentence under it and a switch on the right.
static void toggle_row(ek_ui_t *ui, const char *title, const char *note, bool *on) {
  EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .align_y = EK_UI_ALIGN_CENTER, .width = EK_UI_GROW(), .gap = 16) {
    EK_UI_BOX(ui, "", .direction = EK_UI_COLUMN, .width = EK_UI_GROW(), .gap = 3) {
      ek_ui_label_pro(ui, sp_cstr_as_str(title), NULL);
      ek_ui_label_pro(ui, sp_cstr_as_str(note), &(ek_ui_label_t){ .weak = true, .width = EK_UI_GROW() });
    }
    c8 key[96];
    sp_str_r k = sp_fmt_buf(key, sizeof(key), "##{}", sp_fmt_cstr(title));
    ek_ui_toggle(ui, k.err ? sp_str_lit("##toggle") : k.value, on);
  }
}

// A field with its label above it.
static void field_above(ek_ui_t *ui, const char *label, const char *key, c8 *buf, u32 cap) {
  EK_UI_BOX(ui, "", .direction = EK_UI_COLUMN, .width = EK_UI_GROW(), .gap = 6) {
    ek_ui_label_pro(ui, sp_cstr_as_str(label), NULL);
    ek_ui_text_field(ui, sp_cstr_as_str(key), buf, cap);
  }
}

static void components_page(ek_ui_t *ui, app_t *s, ek_arena_t *frame) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_title(ui, sp_str_lit("Components"));
  EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .width = EK_UI_GROW(), .gap = 20, .align_y = EK_UI_ALIGN_START) {
    // First column.
    EK_UI_BOX(ui, "", .direction = EK_UI_COLUMN, .width = EK_UI_GROW(), .gap = 20) {
      EK_UI_CARD(ui, "runner", .title = "Add a runner", .subtitle = "Runners pick up jobs for the platforms you choose.") {
        const char *const os[3] = { "Linux", "Windows", "Web" };
        ek_ui_segmented_pro(ui, sp_str_lit("platform"), os, 3, &s->platform, &(ek_ui_segmented_t){ .fill = true });
        field_above(ui, "Name", "##runner", s->runner, sizeof(s->runner));
        field_above(ui, "Address", "##address", s->address, sizeof(s->address));
        field_above(ui, "Registration token", "##token", s->token, sizeof(s->token));
        ek_ui_label_pro(ui, sp_str_lit("Shown once. Keep it with the runner."), &(ek_ui_label_t){ .weak = true });
        EK_UI_BOX(ui, "", .width = EK_UI_GROW(), .direction = EK_UI_COLUMN) {
          ek_ui_signal_t add = ek_ui_button_accent(ui, sp_str_lit("Add runner"));
          ek_ui_box_desc(add.box)->width = EK_UI_GROW();
          if (add.clicked) ek_ui_toast(ui, FMT(frame, "Runner {} added", sp_fmt_cstr(s->runner)), EK_UI_TONE_GOOD);
        }
      }
      EK_UI_CARD(ui, "email", .title = "Email me when") {
        toggle_row(ui, "A build fails", "Only for branches you pushed to", &s->notify[0]);
        toggle_row(ui, "A build recovers", "After at least one failure", &s->notify[1]);
        toggle_row(ui, "The nightly report is ready", "Every weekday at 07:00", &s->notify[2]);
      }
      EK_UI_CARD(ui, "cache") {
        EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .gap = 8, .align_y = EK_UI_ALIGN_CENTER, .width = EK_UI_GROW()) {
          ek_ui_icon(ui, EK_UI_ICON_ARCHIVE, 18, t->text_weak);
          ek_ui_label_pro(ui, sp_str_lit("Build cache"), &(ek_ui_label_t){ .bold = true });
          push_right(ui);
          if (ek_ui_button(ui, sp_str_lit("Clear")).clicked) ek_ui_toast(ui, sp_str_lit("Cache cleared: 68.4 GB freed"), EK_UI_TONE_GOOD);
        }
        EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .gap = 8, .align_y = EK_UI_ALIGN_CENTER, .width = EK_UI_GROW()) {
          ek_ui_label(ui, sp_str_lit("Used"));
          push_right(ui);
          ek_ui_label_pro(ui, sp_str_lit("68.4 / 100 GB"), &(ek_ui_label_t){ .weak = true });
        }
        ek_ui_progress(ui, 0.684f);
      }
    }
    // Second column.
    EK_UI_BOX(ui, "", .direction = EK_UI_COLUMN, .width = EK_UI_GROW(.min = 470), .gap = 20) {
      EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .align_y = EK_UI_ALIGN_CENTER, .width = EK_UI_GROW(), .gap = 20) {
        const f32 build[10] = { 5.1f, 4.8f, 4.9f, 4.5f, 4.55f, 4.2f, 4.1f, 3.9f, 3.95f, 3.7f };
        const f32 flaky[10] = { 3, 4, 3, 5, 4, 6, 5, 6, 7, 7 };
        EK_UI_CARD(ui, "median", .gap = 10) {
          EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .gap = 8, .align_y = EK_UI_ALIGN_CENTER) {
            ek_ui_icon(ui, EK_UI_ICON_CLOCK, 16, t->text_weak);
            ek_ui_label_pro(ui, sp_str_lit("Median build"), &(ek_ui_label_t){ .weak = true });
          }
          EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .align_y = EK_UI_ALIGN_CENTER, .gap = 10) {
            ek_ui_label_pro(ui, sp_str_lit("3m 42s"), &(ek_ui_label_t){ .scale = 2.0f, .bold = true });
            ek_ui_label_pro(ui, sp_str_lit("-17.6%"), &(ek_ui_label_t){ .tone = EK_UI_TONE_GOOD });
          }
          ek_ui_sparkline(ui, build, 10, (ek_vec2_t){ 0, 44 }, ek_ui_chart_color(0));
        }
        EK_UI_CARD(ui, "flaky", .gap = 10) {
          EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .gap = 8, .align_y = EK_UI_ALIGN_CENTER) {
            ek_ui_icon(ui, EK_UI_ICON_WARNING, 16, t->text_weak);
            ek_ui_label_pro(ui, sp_str_lit("Flaky tests"), &(ek_ui_label_t){ .weak = true });
          }
          EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .align_y = EK_UI_ALIGN_CENTER, .gap = 10) {
            ek_ui_label_pro(ui, sp_str_lit("7"), &(ek_ui_label_t){ .scale = 2.0f, .bold = true });
            ek_ui_label_pro(ui, sp_str_lit("+2 this week"), &(ek_ui_label_t){ .tone = EK_UI_TONE_BAD });
          }
          ek_ui_sparkline(ui, flaky, 10, (ek_vec2_t){ 0, 44 }, t->text_bad);
        }
      }
      EK_UI_CARD(ui, "release", .row = true) {
        ek_date_t today = { .year = 2026, .month = 11, .day = 17 };
        if (ek_ui_calendar(ui, sp_str_lit("calendar"), &s->day, today)) {
          ek_ui_toast(ui, FMT(frame, "Release on November {}", sp_fmt_uint(s->day.day)), EK_UI_TONE_INFO);
        }
        EK_UI_BOX(ui, "", .direction = EK_UI_COLUMN, .width = EK_UI_GROW(), .gap = 10, .padding = { 12, 0, 6, 0 }) {
          ek_ui_label_pro(ui, sp_str_lit("Release 2.4"), &(ek_ui_label_t){ .bold = true });
          ek_ui_label_pro(ui, sp_str_lit("Pick a window while the on-call team is in."), &(ek_ui_label_t){ .weak = true, .width = EK_UI_GROW() });
          const char *const slots[4] = { "09:00", "11:30", "14:00", "16:30" };
          for (u32 i = 0; i < 4; i++) {
            ek_ui_signal_t b = s->slot == i ? ek_ui_button_accent(ui, sp_cstr_as_str(slots[i])) : ek_ui_button(ui, sp_cstr_as_str(slots[i]));
            ek_ui_box_desc(b.box)->width = EK_UI_GROW();
            if (b.clicked) s->slot = i;
          }
        }
      }
      EK_UI_CARD(ui, "minutes", .title = "Build minutes", .subtitle = "Linux and Windows runners, last 7 days") {
        const char *const days[7] = { "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun" };
        const f32 linux_m[7] = { 410, 490, 360, 530, 470, 80, 60 };
        const f32 win_m[7] = { 230, 260, 250, 270, 240, 30, 30 };
        ek_ui_series_t series[2] = { { "Linux", linux_m, {0} }, { "Windows", win_m, {0} } };
        ek_ui_bar_chart(ui, sp_str_lit("minutes_chart"), series, 2, &(ek_ui_chart_t){ .height = 230, .labels = days, .count = 7 });
      }
    }
    // Third column.
    EK_UI_BOX(ui, "", .direction = EK_UI_COLUMN, .width = EK_UI_GROW(), .gap = 20) {
      EK_UI_CARD(ui, "reviewers") {
        EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .gap = 8, .align_y = EK_UI_ALIGN_CENTER, .width = EK_UI_GROW()) {
          ek_ui_label_pro(ui, sp_str_lit("Reviewers"), &(ek_ui_label_t){ .bold = true });
          push_right(ui);
          if (ek_ui_button_icon(ui, sp_str_lit("add_reviewer"), EK_UI_ICON_USER, sp_str_lit("Add")).clicked) {
            ek_ui_toast(ui, sp_str_lit("Invite sent"), EK_UI_TONE_INFO);
          }
        }
        const char *const people[3][2] = { { "Ines Duarte", "ines@example.com" }, { "Rafael Oyelaran", "rafael@example.com" },
                                           { "Jun Watanabe", "jun@example.com" } };
        const ek_ui_tone_t status[3] = { EK_UI_TONE_GOOD, EK_UI_TONE_WARN, EK_UI_TONE_NEUTRAL };
        const char *const need[2] = { "Required", "Optional" };
        for (u32 i = 0; i < 3; i++) {
          EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .align_y = EK_UI_ALIGN_CENTER, .width = EK_UI_GROW(), .gap = 12) {
            ek_ui_avatar(ui, sp_cstr_as_str(people[i][0]), 40, status[i]);
            EK_UI_BOX(ui, "", .direction = EK_UI_COLUMN, .width = EK_UI_GROW(), .gap = 2) {
              ek_ui_label_pro(ui, sp_cstr_as_str(people[i][0]), &(ek_ui_label_t){ .ellipsis = true, .width = EK_UI_GROW() });
              ek_ui_label_pro(ui, sp_cstr_as_str(people[i][1]), &(ek_ui_label_t){ .weak = true, .ellipsis = true, .width = EK_UI_GROW() });
            }
            EK_UI_BOX(ui, "", .width = EK_UI_FIXED(128)) {
              ek_ui_dropdown(ui, FMT(frame, "##need{}", sp_fmt_uint(i)), need, 2, &s->reviewer_need[i]);
            }
          }
        }
      }
      EK_UI_CARD(ui, "candidate", .title = "Release candidate", .subtitle = "Builds for all three platforms, signed.") {
        EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .gap = 8, .align_y = EK_UI_ALIGN_CENTER, .width = EK_UI_GROW()) {
          ek_ui_text_field(ui, sp_str_lit("##link"), s->link, sizeof(s->link));
          ek_ui_signal_t copy = ek_ui_button_icon(ui, sp_str_lit("copy"), EK_UI_ICON_COPY, sp_str_lit(""));
          ek_ui_tooltip(ui, copy, sp_str_lit("Copy the link"));
          if (copy.clicked) ek_ui_toast(ui, sp_str_lit("Link copied"), EK_UI_TONE_GOOD);
        }
        const char *const who[2] = { "Public", "Team only" };
        ek_ui_segmented_pro(ui, sp_str_lit("visibility"), who, 2, &s->visibility, &(ek_ui_segmented_t){ .fill = true });
      }
      EK_UI_CARD(ui, "coverage") {
        EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .align_y = EK_UI_ALIGN_CENTER, .width = EK_UI_GROW(), .gap = 18) {
          ek_ui_progress_ring(ui, 0.763f, 100, sp_str_lit("76%"));
          EK_UI_BOX(ui, "", .direction = EK_UI_COLUMN, .width = EK_UI_GROW(), .gap = 4) {
            ek_ui_label_pro(ui, sp_str_lit("Line coverage"), &(ek_ui_label_t){ .bold = true });
            ek_ui_label_pro(ui, sp_str_lit("76.3% on main, 3,912 of 5,127 lines."), &(ek_ui_label_t){ .weak = true, .width = EK_UI_GROW() });
          }
        }
        EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .gap = 8, .align_y = EK_UI_ALIGN_CENTER, .width = EK_UI_GROW()) {
          ek_ui_label(ui, sp_str_lit("Fail below"));
          push_right(ui);
          ek_ui_label_pro(ui, FMT(frame, "{}%", sp_fmt_uint((u32)(s->fail_below * 100.0f + 0.5f))), &(ek_ui_label_t){ .weak = true });
        }
        ek_ui_slider(ui, sp_str_lit("##fail"), &s->fail_below, 0.5f, 1.0f);
      }
      EK_UI_CARD(ui, "matrix", .title = "Build matrix") {
        const char *const names[6] = { "x86-64", "ARM64", "Debug", "Release", "ASan", "Wasm" };
        for (u32 r = 0; r < 2; r++) {
          EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .align_y = EK_UI_ALIGN_CENTER, .gap = 8) {
            for (u32 i = r * 3u; i < r * 3u + 3u; i++) ek_ui_chip(ui, sp_cstr_as_str(names[i]), &s->matrix[i]);
          }
        }
      }
      EK_UI_CARD(ui, "more", .title = "More") {
        ek_ui_alert(ui, EK_UI_TONE_INFO, sp_str_lit("Runners update tonight"),
                    sp_str_lit("Jobs queued after 23:00 wait for the new image, about ten minutes."));
        ek_ui_stepper(ui, sp_str_lit("Parallel jobs"), &s->jobs, 1, 16);
        EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .gap = 8, .align_y = EK_UI_ALIGN_CENTER, .width = EK_UI_GROW()) {
          ek_ui_label(ui, sp_str_lit("Rate this build"));
          push_right(ui);
          ek_ui_rating(ui, sp_str_lit("stars"), &s->stars, 5);
        }
        EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .align_y = EK_UI_ALIGN_CENTER, .gap = 6) {
          ek_ui_badge(ui, sp_str_lit("Stable"), EK_UI_TONE_GOOD);
          ek_ui_badge(ui, sp_str_lit("Beta"), EK_UI_TONE_INFO);
          ek_ui_badge(ui, sp_str_lit("Flaky"), EK_UI_TONE_WARN);
          ek_ui_badge(ui, sp_str_lit("Broken"), EK_UI_TONE_BAD);
          ek_ui_badge(ui, sp_str_lit("Draft"), EK_UI_TONE_NEUTRAL);
        }
        EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .align_y = EK_UI_ALIGN_CENTER, .gap = 10) {
          ek_ui_spinner(ui, 18);
          ek_ui_label_pro(ui, sp_str_lit("Deploying 2.4.0-rc.2"), &(ek_ui_label_t){ .weak = true });
        }
      }
    }
  }
}

// ---------------------------------------------------------------------------
// Settings

static void settings_page(ek_ui_t *ui, app_t *s, ek_arena_t *frame) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  EK_UI_BOX(ui, "", .direction = EK_UI_COLUMN, .width = EK_UI_GROW(.max = 780), .gap = 20) {
    EK_UI_BOX(ui, "", .direction = EK_UI_COLUMN, .gap = 4) {
      ek_ui_title(ui, sp_str_lit("Settings"));
      ek_ui_label_pro(ui, sp_str_lit("Your profile and how the app looks."), &(ek_ui_label_t){ .weak = true });
    }
    EK_UI_CARD(ui, "profile", .title = "Profile", .subtitle = "Shown to your team on reviews and in the inbox.") {
      EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .width = EK_UI_GROW(), .gap = 20, .align_y = EK_UI_ALIGN_START) {
        ek_ui_avatar(ui, sp_cstr_as_str(s->name), 72, EK_UI_TONE_GOOD);
        EK_UI_BOX(ui, "", .direction = EK_UI_COLUMN, .width = EK_UI_GROW(), .gap = 12) {
          EK_UI_FORM(ui, "profile_form") {
            ek_ui_text_field(ui, sp_str_lit("Name"), s->name, sizeof(s->name));
            ek_ui_text_field(ui, sp_str_lit("Email"), s->email, sizeof(s->email));
          }
          EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .gap = 8, .align_y = EK_UI_ALIGN_CENTER, .width = EK_UI_GROW()) {
            push_right(ui);
            if (ek_ui_button_accent(ui, sp_str_lit("Save profile")).clicked) ek_ui_toast(ui, sp_str_lit("Profile saved"), EK_UI_TONE_GOOD);
          }
        }
      }
    }
    EK_UI_CARD(ui, "appearance", .title = "Appearance") {
      EK_UI_FORM(ui, "appearance_form") {
        EK_UI_FORM_ROW(ui, "Theme") {
          const char *const themes[2] = { "Dark", "Light" };
          const ek_ui_icon_t icons[2] = { EK_UI_ICON_MOON, EK_UI_ICON_SUN };
          u32 v = s->light ? 1u : 0u;
          if (ek_ui_segmented_pro(ui, sp_str_lit("theme"), themes, 2, &v, &(ek_ui_segmented_t){ .icons = icons }).changed) s->light = v == 1u;
        }
        EK_UI_FORM_ROW(ui, "Accent") {
          for (u32 i = 0; i < 5; i++) {
            bool on = s->accent == i;
            ek_ui_box_t *b = ek_ui_box_begin(ui, sp_cstr_as_str(ACCENT_NAMES[i]), &(ek_ui_box_desc_t){
              .width = EK_UI_FIXED(26), .height = EK_UI_FIXED(26), .radius = 13, .background = ACCENTS[i],
              .border = on ? t->text : (ek_color_t){0}, .border_width = 2, .icon = on ? EK_UI_ICON_CHECK : EK_UI_ICON_NONE,
              .icon_t = 1, .icon_color = EK_COLOR(255, 255, 255, 255),
              .flags = EK_UI_CLICKABLE | EK_UI_NAV | EK_UI_HOT_EFFECTS, .kind = EK_UI_KIND_SWATCH, .cursor = EK_CURSOR_HAND });
            ek_ui_signal_t sg = ek_ui_signal(ui, b);
            ek_ui_box_end(ui);
            ek_ui_tooltip(ui, sg, sp_cstr_as_str(ACCENT_NAMES[i]));
            if (sg.clicked) s->accent = i;
          }
        }
        ek_ui_slider(ui, sp_str_lit("Interface size"), &s->ui_size, 0.8f, 1.3f);
      }
    }
    EK_UI_CARD(ui, "notifications", .title = "Notifications") {
      toggle_row(ui, "Playtest reports", "A summary every Monday morning", &s->settings_notify[0]);
      toggle_row(ui, "Mentions", "When someone names you in a review", &s->settings_notify[1]);
      toggle_row(ui, "Store reviews", "New reviews of the game, as they come", &s->settings_notify[2]);
      toggle_row(ui, "Sound", "A chime with each toast", &s->settings_notify[3]);
    }
    EK_UI_CARD(ui, "danger", .title = "Danger zone") {
      ek_ui_alert(ui, EK_UI_TONE_BAD, sp_str_lit("Deleting the workspace can't be undone"),
                  sp_str_lit("Builds, playtest reports and the inbox go with it. Export what you want to keep first."));
      EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .gap = 8, .align_y = EK_UI_ALIGN_CENTER, .width = EK_UI_GROW()) {
        push_right(ui);
        if (ek_ui_button(ui, sp_str_lit("Delete workspace")).clicked) ek_ui_popup_open(ui, sp_str_lit("Delete the workspace?"), NULL);
      }
    }
  }
  if (ek_ui_modal_begin(ui, sp_str_lit("Delete the workspace?"), 440)) {
    ek_ui_label_pro(ui, sp_str_lit("Hollow Pine and everything in it will be gone for the whole team."), &(ek_ui_label_t){ .width = EK_UI_GROW() });
    EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .gap = 8, .align_y = EK_UI_ALIGN_CENTER, .width = EK_UI_GROW()) {
      push_right(ui);
      if (ek_ui_button(ui, sp_str_lit("Cancel")).clicked) ek_ui_popup_close(ui);
      if (ek_ui_button(ui, sp_str_lit("Delete")).clicked) {
        ek_ui_toast(ui, sp_str_lit("Not really: this is a sample"), EK_UI_TONE_WARN);
        ek_ui_popup_close(ui);
      }
    }
    ek_ui_modal_end(ui);
  }
  (void)frame;
}

// ---------------------------------------------------------------------------
// The frame: a sidebar, a top bar, the page.

static const ek_ui_command_t COMMANDS[] = {
  { "Go to Overview", "Page", EK_UI_ICON_GRID },
  { "Go to Inbox", "Page", EK_UI_ICON_INBOX },
  { "Go to Components", "Page", EK_UI_ICON_CUBE },
  { "Go to Settings", "Page", EK_UI_ICON_GEAR },
  { "Compose a message", "Ctrl+N", EK_UI_ICON_EDIT },
  { "Switch between dark and light", "Theme", EK_UI_ICON_SUN },
  { "Export the overview", "File", EK_UI_ICON_DOWNLOAD },
  { "Accent: blue", "Theme", EK_UI_ICON_SQUARE },
  { "Accent: violet", "Theme", EK_UI_ICON_SQUARE },
  { "Accent: green", "Theme", EK_UI_ICON_SQUARE },
  { "Show a toast", "Help", EK_UI_ICON_BELL },
};
#define COMMAND_COUNT ((u32)(sizeof(COMMANDS) / sizeof(COMMANDS[0])))

static void run_command(ek_ui_t *ui, app_t *s, s32 c) {
  if (c >= 0 && c < PAGE_COUNT) s->page = (u32)c;
  if (c == 4) {
    s->page = PAGE_INBOX;
    compose_open(ui, s);
  }
  if (c == 5) s->light = !s->light;
  if (c == 6) ek_ui_toast(ui, sp_str_lit("Exported overview.csv"), EK_UI_TONE_GOOD);
  if (c >= 7 && c <= 9) s->accent = (u32)(c - 7);
  if (c == 10) ek_ui_toast(ui, sp_str_lit("Toasts stack in the corner and leave on their own"), EK_UI_TONE_INFO);
}

static void sidebar(ek_ui_t *ui, app_t *s) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  EK_UI_BOX(ui, "sidebar", .width = EK_UI_FIXED(244), .height = EK_UI_GROW(), .direction = EK_UI_COLUMN, .padding = EK_UI_PAD(14),
            .gap = 4, .background = sidebar_color(s), .kind = EK_UI_KIND_PANEL) {
    EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .align_y = EK_UI_ALIGN_CENTER, .gap = 12, .padding = { 6, 0, 4, 18 }) {
      EK_UI_BOX(ui, "", .width = EK_UI_FIXED(32), .height = EK_UI_FIXED(32), .radius = 8, .background = t->text,
                .align_x = EK_UI_ALIGN_CENTER, .align_y = EK_UI_ALIGN_CENTER) {
        ek_ui_label_pro(ui, sp_str_lit("H"), &(ek_ui_label_t){ .bold = true, .color = t->background, .scale = 1.1f });
      }
      ek_ui_label_pro(ui, sp_str_lit("Hollow Pine"), &(ek_ui_label_t){ .bold = true, .scale = 1.1f });
    }
    u32 unread = 0;
    for (u32 i = 0; i < MAIL_COUNT; i++) unread += !s->read[i] && !s->archived[i] && MAIL[i].folder == 0;
    c8 note[8];
    sp_str_r nr = sp_fmt_buf(note, sizeof(note), "{}", sp_fmt_uint(unread));
    const char *const names[PAGE_COUNT] = { "Overview", "Inbox", "Components", "Settings" };
    const ek_ui_icon_t icons[PAGE_COUNT] = { EK_UI_ICON_GRID, EK_UI_ICON_INBOX, EK_UI_ICON_CUBE, EK_UI_ICON_GEAR };
    for (u32 p = 0; p < PAGE_COUNT; p++) {
      sp_str_t n = p == PAGE_INBOX && unread && !nr.err ? nr.value : (sp_str_t){0};
      if (ek_ui_nav_item(ui, sp_cstr_as_str(names[p]), icons[p], n, s->page == p).clicked) s->page = p;
    }
    ek_ui_space(ui, 18);
    ek_ui_label_pro(ui, sp_str_lit("Labels"), &(ek_ui_label_t){ .weak = true, .scale = 0.9f });
    EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .align_y = EK_UI_ALIGN_CENTER, .gap = 6, .padding = { 2, 0, 6, 0 }) {
      ek_ui_badge(ui, sp_str_lit("Work"), EK_UI_TONE_INFO);
      ek_ui_badge(ui, sp_str_lit("Personal"), EK_UI_TONE_VIOLET);
      ek_ui_badge(ui, sp_str_lit("Urgent"), EK_UI_TONE_WARN);
    }
    ek_ui_spacer(ui);
    EK_UI_CARD(ui, "payout", .padding = 16, .gap = 6) {
      ek_ui_label_pro(ui, sp_str_lit("Next payout"), &(ek_ui_label_t){ .weak = true });
      ek_ui_label_pro(ui, sp_str_lit("$4,812.30"), &(ek_ui_label_t){ .scale = 1.6f, .bold = true });
      ek_ui_label_pro(ui, sp_str_lit("To the account ending 4417 on December 8."), &(ek_ui_label_t){ .weak = true, .width = EK_UI_GROW() });
    }
  }
}

static void top_bar(ek_ui_t *ui, app_t *s) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  EK_UI_BOX(ui, "", .direction = EK_UI_ROW, .align_y = EK_UI_ALIGN_CENTER, .width = EK_UI_GROW(), .height = EK_UI_FIXED(64), .padding = EK_UI_PAD_XY(28, 0), .gap = 6) {
    // A search box that opens the palette.
    ek_ui_box_t *search = ek_ui_box_begin(ui, sp_str_lit("search"), &(ek_ui_box_desc_t){
      .width = EK_UI_FIXED(380), .height = EK_UI_FIXED(38), .padding = EK_UI_PAD_XY(12, 0), .gap = 10, .radius = 10,
      .background = t->field, .border = t->border, .border_width = 1, .align_y = EK_UI_ALIGN_CENTER,
      .flags = EK_UI_CLICKABLE | EK_UI_NAV | EK_UI_HOT_EFFECTS, .kind = EK_UI_KIND_FIELD, .cursor = EK_CURSOR_TEXT });
    if (ek_ui_signal(ui, search).clicked) ek_ui_palette_open(ui, sp_str_lit("palette"));
    ek_ui_icon(ui, EK_UI_ICON_SEARCH, 16, t->text_weak);
    ek_ui_label_pro(ui, sp_str_lit("Search or jump to..."), &(ek_ui_label_t){ .weak = true, .width = EK_UI_GROW(), .ellipsis = true });
    ek_ui_badge(ui, sp_str_lit("Ctrl K"), EK_UI_TONE_NEUTRAL);
    ek_ui_box_end(ui);
    push_right(ui);
    ek_ui_signal_t theme = ek_ui_button_icon(ui, sp_str_lit("theme_button"), s->light ? EK_UI_ICON_MOON : EK_UI_ICON_SUN, sp_str_lit(""));
    ek_ui_tooltip(ui, theme, s->light ? sp_str_lit("Dark theme") : sp_str_lit("Light theme"));
    if (theme.clicked) s->light = !s->light;
    ek_ui_signal_t bell = ek_ui_button_icon(ui, sp_str_lit("bell"), EK_UI_ICON_BELL, sp_str_lit(""));
    ek_ui_tooltip(ui, bell, sp_str_lit("Notifications"));
    if (bell.clicked) ek_ui_toast(ui, sp_str_lit("No new notifications"), EK_UI_TONE_NEUTRAL);
    ek_ui_space(ui, 6);
    ek_ui_avatar(ui, sp_cstr_as_str(s->name), 34, EK_UI_TONE_GOOD);
  }
  ek_ui_separator(ui);
}

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){ .title = "ek 21 ui apps", .width = 1440, .height = 900, .resizable = true })) return NULL;
  app_t *s = EK_PUSH(ek_arena(e), app_t);
  s->range = 1;
  s->ui_size = 1.0f;
  for (u32 i = 0; i < ORDER_COUNT; i++) s->order_rows[i] = i;
  s->read[2] = s->read[3] = s->read[4] = s->read[5] = true;
  s->starred[0] = s->starred[4] = true;
  s->notify[0] = s->notify[2] = true;
  s->settings_notify[0] = s->settings_notify[1] = true;
  s->day = (ek_date_t){ .year = 2026, .month = 11, .day = 17 };
  s->slot = 1;
  s->fail_below = 0.8f;
  s->matrix[0] = s->matrix[2] = s->matrix[3] = true;
  s->jobs = 4;
  s->stars = 4;
  set_text(s->runner, sizeof(s->runner), "linux-arm64-02");
  set_text(s->address, sizeof(s->address), "ssh://10.0.4.17:22");
  set_text(s->token, sizeof(s->token), "hp_rt_4f9c1e7a20b3");
  set_text(s->link, sizeof(s->link), "https://hollowpine.games/r/2.4.0-rc.2");
  set_text(s->name, sizeof(s->name), "Leila Amari");
  set_text(s->email, sizeof(s->email), "leila@example.com");
  return s;
}

void ek_game_frame(ek_t *e, void *state) {
  app_t *s = state;
  s->t += ek_frame_dt(e);
  ek_draw_begin(e);
  ek_ui_t *ui = ek_ui(e);
  ek_ui_theme_t theme = app_theme(e, s);
  ek_ui_set_theme(ui, &theme);
  ek_ui_set_scale(ui, ek_window(e).scale * s->ui_size);
  ek_clear(e, theme.background_alt);
  ek_temp_t frame = ek_scratch_begin(NULL);
  if ((ek_mods(e) & EK_MOD_CTRL) && ek_key_pressed(e, EK_KEY_K)) ek_ui_palette_open(ui, sp_str_lit("palette"));
  EK_UI_BOX(ui, "app", .width = EK_UI_GROW(), .height = EK_UI_GROW()) {
    sidebar(ui, s);
    EK_UI_BOX(ui, "main", .width = EK_UI_GROW(), .height = EK_UI_GROW(), .direction = EK_UI_COLUMN) {
      top_bar(ui, s);
      bool inbox = s->page == PAGE_INBOX;
      ek_ui_scroll_begin(ui, sp_str_lit("page"), &(ek_ui_box_desc_t){
        .width = EK_UI_GROW(), .height = EK_UI_GROW(), .direction = EK_UI_COLUMN, .padding = EK_UI_PAD_XY(28, 24), .gap = 20,
        .scroll_y = !inbox, .clip = true });
      switch (s->page) {
        case PAGE_OVERVIEW: overview_page(ui, s, frame.arena); break;
        case PAGE_INBOX: inbox_page(ui, s, frame.arena); break;
        case PAGE_COMPONENTS: components_page(ui, s, frame.arena); break;
        default: settings_page(ui, s, frame.arena); break;
      }
      ek_ui_scroll_end(ui);
    }
  }
  run_command(ui, s, ek_ui_palette(ui, sp_str_lit("palette"), COMMANDS, COMMAND_COUNT));
  ek_draw_end(e);
  ek_temp_end(frame);
}

void ek_game_shutdown(ek_t *e, void *state) {
  (void)e;
  (void)state;
}
