// System Monitor: what computers are doing: CPU, memory, disk, battery. One screen a machine.
// Each computer measures and words it (host/sticky_monitor.py, once a minute) and sends it
// over the cable (the setup protocol's app_data) or through the owner's MQTT broker
// (sticky/app/sysmon/<machine>); this app only lays it out, so any computer can feed it.
//
// A message is text (up to 4 KB), a line each:
//   title|subtitle|epoch        the computer's name | when it was measured, as it says it | the same, UTC seconds (optional)
//   label|value|percent         a row; percent 0..100 draws a bar, "-" none
//   @h|row|avg                  a row's past, the row by its place (from 0): the last hour, 60 points
//   @d|row|avg|max              the last 24 hours, 96 points; @w: 7 days, 84; @m: 30 days, 90
// A point is a character: A-Z a-z 0-9 - _ are 0..63 (of 63: the percent is v * 100 / 63), '.' no
// data; the oldest first. The first row with a percent is drawn over the last hour under the rows,
// any of them full screen, over any of the spans, when its row is tapped. A sender that sends no
// @h gets its hour from the messages themselves (a sample each, while the app is open).
#include "sticky_app.h"

#define MAX_MACH 8
#define MAX_ROWS 8
#define HIST 60
#define NONE 255
#define CHAN 32
#define MARGIN 20
#define HEAD 56      // the title line, and what a tap there is as tall as
#define PAGER 176    // its right part when there are several machines: < 2/3 >
#define ROW_BAR 58
#define ROW_TEXT 34
#define MSG_MAX 4096
#define SPANS 4
#define SPAN_MAX 96
#define SEL_Y 132    // the span selector of the detail screen, under the title line and the row's own two lines
#define SEL_W 76
#define SEL_H 44
#define SEL_GAP 8

static const unsigned char SPAN_N[SPANS] = {60, 96, 84, 90};  // an hour, a day, a week, 30 days
static const char *const SPAN_NAME[SPANS] = {"1h", "24h", "7d", "30d"};
static const char *const SPAN_FROM[SPANS] = {"-1h", "-24h", "-7d", "-30d"};

typedef struct {
  char label[24], value[48];
  int pct;  // -1: no bar
  int key;  // one of the rows the app has its own word for (T_CPU...), -1: the label as sent
} sysmon_row;

typedef struct {
  char chan[CHAN], title[40], sub[32];
  uint32_t epoch;  // when it was measured, UTC seconds; 0: it didn't say
  sysmon_row rows[MAX_ROWS];
  int n, hn;
  unsigned char hist[MAX_ROWS][HIST];                 // a sample a message: the hour of a row sent without @h
  unsigned char has[MAX_ROWS][SPANS];                 // the last message had this span for this row
  unsigned char sp[MAX_ROWS][SPANS][2][SPAN_MAX];     // as sent: the average and the highest, percent or NONE
} machine;

typedef struct {
  machine m[MAX_MACH];
  int nm, sel, detail;  // detail: the row shown full screen, -1 none
  int span;             // which span the detail screen draws
  char want[CHAN];      // the machine last looked at, until it turns up
  int wantOn;
  char why[96];         // why the broker couldn't be read, as the firmware words it; "" when it could
  char buf[MSG_MAX + 1];
} sysmon_state;

static int same(const char *a, const char *b) {
  while (*a && *a == *b) a++, b++;
  return *a == *b;
}
static int len(const char *s) {
  int n = 0;
  while (s[n]) n++;
  return n;
}
static void copy(char *dst, const char *src, int cap) {
  int k = 0;
  for (; src[k] && k < cap - 1; k++) dst[k] = src[k];
  dst[k] = 0;
}

// Copies up to the field's end ('|', a line end, the text's end) into dst, cut on a whole
// UTF-8 character; returns where the field ended.
static const char *field(const char *p, char *dst, int cap) {
  int k = 0, cut = 0;
  while (*p && *p != '|' && *p != '\n' && *p != '\r') {
    if (k < cap - 1) dst[k++] = *p;
    else cut = 1;
    p++;
  }
  if (cut) {  // not inside a character
    int j = k;
    while (j > 0 && ((unsigned char)dst[j - 1] & 0xC0) == 0x80) j--;
    unsigned char c = j > 0 ? (unsigned char)dst[j - 1] : 0;
    if (k - j + 1 < (c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1)) k = j - 1;  // only a character that isn't whole
    if (k < 0) k = 0;
  }
  dst[k] = 0;
  return p;
}
static const char *next_line(const char *p) {
  while (*p && *p != '\n') p++;
  return *p ? p + 1 : p;
}

// A point's character as a percent, NONE for '.' and anything else.
static int point_value(char c) {
  int v;
  if (c >= 'A' && c <= 'Z') v = c - 'A';
  else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
  else if (c >= '0' && c <= '9') v = c - '0' + 52;
  else if (c == '-') v = 62;
  else if (c == '_') v = 63;
  else return NONE;
  return (v * 100 + 31) / 63;
}
// A run of points (up to '|' or the line's end) into n places: a short one is the newest (the
// oldest have no data), a long one's extra is left out. Returns where the run ended.
static const char *points(const char *p, unsigned char *dst, int n) {
  int k = 0;
  while (p[k] && p[k] != '|' && p[k] != '\n' && p[k] != '\r') k++;
  int use = k < n ? k : n;
  for (int i = 0; i < n - use; i++) dst[i] = NONE;
  for (int i = 0; i < use; i++) dst[n - use + i] = (unsigned char)point_value(p[k - use + i]);
  return p + k;
}
// "@d|2|avg|max": a row's span. Anything that doesn't fit is left out.
static void history_line(machine *mc, const char *p) {
  int span = p[1] == 'h' ? 0 : p[1] == 'd' ? 1 : p[1] == 'w' ? 2 : p[1] == 'm' ? 3 : -1;
  if (span < 0 || p[2] != '|') return;
  p += 3;
  int row = 0, digits = 0;
  for (; *p >= '0' && *p <= '9'; p++, digits++)
    if (row < 1000) row = row * 10 + (*p - '0');
  if (!digits || *p != '|' || row >= MAX_ROWS) return;
  int n = SPAN_N[span];
  unsigned char *avg = mc->sp[row][span][0], *max = mc->sp[row][span][1];
  p = points(p + 1, avg, n);
  if (*p == '|' && span) points(p + 1, max, n);
  else
    for (int i = 0; i < n; i++) max[i] = avg[i];
  mc->has[row][span] = 1;
}

// The third field of the first line as a time, 0 when it isn't one.
static uint32_t epoch_of(const char *p) {
  char num[16];
  for (int bars = 0; bars < 2; p++) {
    if (!*p || *p == '\n' || *p == '\r') return 0;
    if (*p == '|') bars++;
  }
  field(p, num, sizeof num);
  uint32_t e = 0;
  int i = 0;
  for (; num[i] >= '0' && num[i] <= '9' && i < 10; i++) {
    if (e > 429496729u || (e == 429496729u && num[i] > '5')) return 0;  // past 32 bits: not a time
    e = e * 10 + (uint32_t)(num[i] - '0');
  }
  return num[i] ? 0 : e;  // more digits than a time has, or something that isn't one
}

// ---------------------------------------------------------------- the board's eleven languages
// One block of text, a language a line: its code, then the texts in the order of the enum. No table
// of pointers: the app is loaded wherever there is room, and plain text needs no fixing up.
enum { T_CPU, T_MEM, T_DISK, T_BATT, T_LOAD, T_UP, T_WAIT, T_INSTALL, T_THEN, T_BACK, T_NODATA, T_NOW, T_MIN, T_AVG, T_MAX, T_AGO_MIN, T_AGO_H, T_AGO_D, T_COMPUTER, T_BROKER, T_LASTHOUR, T_COUNT };
static const char TEXTS[] =
  "en\0" "CPU\0" "Memory\0" "Disk\0" "Battery\0" "Load\0" "Uptime\0" "Waiting for a computer.\0" "Install the sticky-monitor program on your computer:\0" "Then leave the USB cable in, or set your MQTT broker.\0" "Back\0" "No data for this span yet\0" "now\0" "min\0" "avg\0" "max\0" "%d min ago\0" "%d h ago\0" "%d d ago\0" "Computer\0" "Broker\0" "%s, last hour\0"
  "es\0" "CPU\0" "Memoria\0" "Disco\0" "Batería\0" "Carga\0" "Encendido\0" "Esperando un ordenador.\0" "Instala el programa sticky-monitor en tu ordenador:\0" "Luego deja el cable USB puesto o configura tu broker MQTT.\0" "Atrás\0" "Aún no hay datos de este periodo\0" "ahora\0" "mín\0" "med\0" "máx\0" "hace %d min\0" "hace %d h\0" "hace %d d\0" "Ordenador\0" "Broker\0" "%s, última hora\0"
  "pt\0" "CPU\0" "Memória\0" "Disco\0" "Bateria\0" "Carga\0" "Ligado há\0" "À espera de um computador.\0" "Instale o programa sticky-monitor no seu computador:\0" "Depois deixe o cabo USB ligado ou configure o seu broker MQTT.\0" "Voltar\0" "Ainda sem dados para este período\0" "agora\0" "mín\0" "méd\0" "máx\0" "há %d min\0" "há %d h\0" "há %d d\0" "Computador\0" "Broker\0" "%s, última hora\0"
  "fr\0" "CPU\0" "Mémoire\0" "Disque\0" "Batterie\0" "Charge\0" "Allumé depuis\0" "En attente d'un ordinateur.\0" "Installez le programme sticky-monitor sur votre ordinateur :\0" "Puis laissez le câble USB branché, ou réglez votre broker MQTT.\0" "Retour\0" "Pas encore de données pour cette période\0" "maint.\0" "min\0" "moy\0" "max\0" "il y a %d min\0" "il y a %d h\0" "il y a %d j\0" "Ordinateur\0" "Broker\0" "%s, dernière heure\0"
  "de\0" "CPU\0" "Speicher\0" "Festplatte\0" "Akku\0" "Last\0" "Laufzeit\0" "Warte auf einen Computer.\0" "Installiere das Programm sticky-monitor auf deinem Computer:\0" "Lass dann das USB-Kabel stecken oder richte deinen MQTT-Broker ein.\0" "Zurück\0" "Noch keine Daten für diesen Zeitraum\0" "jetzt\0" "Min\0" "Mittel\0" "Max\0" "vor %d Min.\0" "vor %d Std.\0" "vor %d T.\0" "Computer\0" "Broker\0" "%s, letzte Stunde\0"
  "it\0" "CPU\0" "Memoria\0" "Disco\0" "Batteria\0" "Carico\0" "Acceso da\0" "In attesa di un computer.\0" "Installa il programma sticky-monitor sul tuo computer:\0" "Poi lascia il cavo USB collegato o imposta il tuo broker MQTT.\0" "Indietro\0" "Ancora nessun dato per questo periodo\0" "ora\0" "min\0" "med\0" "max\0" "%d min fa\0" "%d h fa\0" "%d g fa\0" "Computer\0" "Broker\0" "%s, ultima ora\0"
  "ru\0" "ЦП\0" "Память\0" "Диск\0" "Батарея\0" "Нагрузка\0" "Работает\0" "Ожидание компьютера.\0" "Установите программу sticky-monitor на компьютер:\0" "Затем оставьте кабель USB подключённым или настройте брокер MQTT.\0" "Назад\0" "Пока нет данных за этот период\0" "сейчас\0" "мин\0" "сред\0" "макс\0" "%d мин назад\0" "%d ч назад\0" "%d дн назад\0" "Компьютер\0" "Брокер\0" "%s, последний час\0"
  "tr\0" "CPU\0" "Bellek\0" "Disk\0" "Pil\0" "Yük\0" "Çalışma süresi\0" "Bilgisayar bekleniyor.\0" "Bilgisayarınıza sticky-monitor programını kurun:\0" "Sonra USB kablosunu takılı bırakın veya MQTT broker'ınızı ayarlayın.\0" "Geri\0" "Bu aralık için henüz veri yok\0" "şimdi\0" "min\0" "ort\0" "maks\0" "%d dk önce\0" "%d sa önce\0" "%d g önce\0" "Bilgisayar\0" "Broker\0" "%s, son saat\0"
  "pl\0" "CPU\0" "Pamięć\0" "Dysk\0" "Bateria\0" "Obciążenie\0" "Czas pracy\0" "Czekam na komputer.\0" "Zainstaluj program sticky-monitor na komputerze:\0" "Potem zostaw kabel USB podłączony albo ustaw brokera MQTT.\0" "Wstecz\0" "Brak danych z tego okresu\0" "teraz\0" "min\0" "śr\0" "maks\0" "%d min temu\0" "%d godz. temu\0" "%d dni temu\0" "Komputer\0" "Broker\0" "%s, ostatnia godzina\0"
  "ro\0" "CPU\0" "Memorie\0" "Disc\0" "Baterie\0" "Încărcare\0" "Pornit de\0" "Se așteaptă un calculator.\0" "Instalează programul sticky-monitor pe calculator:\0" "Apoi lasă cablul USB conectat sau configurează brokerul MQTT.\0" "Înapoi\0" "Încă nu sunt date pentru această perioadă\0" "acum\0" "min\0" "med\0" "max\0" "acum %d min\0" "acum %d h\0" "acum %d z\0" "Calculator\0" "Broker\0" "%s, ultima oră\0"
  "uk\0" "ЦП\0" "Пам'ять\0" "Диск\0" "Батарея\0" "Навантаження\0" "Працює\0" "Очікування комп'ютера.\0" "Встановіть програму sticky-monitor на комп'ютер:\0" "Потім залиште кабель USB підключеним або налаштуйте брокер MQTT.\0" "Назад\0" "Ще немає даних за цей період\0" "зараз\0" "мін\0" "сер\0" "макс\0" "%d хв тому\0" "%d год тому\0" "%d дн тому\0" "Комп'ютер\0" "Брокер\0" "%s, остання година\0";
#define LANGS 11
// The text `id` in the language `lang` (an index into TEXTS' lines).
static const char *tr(int lang, int id) {
  const char *p = TEXTS;
  for (int skip = lang * (T_COUNT + 1) + 1 + id; skip > 0; skip--) {
    while (*p) p++;
    p++;
  }
  return p;
}
// The board's language as an index, English when it is another.
static int lang_of(const sticky_api *api) {
  const char *code = api->size >= __builtin_offsetof(sticky_api, language) + sizeof(api->language) && api->language ? api->language() : 0;
  if (!code) return 0;
  for (int l = 0; l < LANGS; l++) {
    const char *c = tr(l, -1);
    if (c[0] == code[0] && c[1] == code[1]) return l;
  }
  return 0;
}
// What a row's fourth field names, so its label is said in the board's language: the text's id, -1 for another.
static int key_of(const char *k) {
  static const char KEYS[] = "cpu\0mem\0disk\0batt\0load\0up\0";
  const char *p = KEYS;
  for (int id = 0; *p; id++) {
    const char *a = p, *b = k;
    while (*a && *a == *b) a++, b++;
    if (!*a && !*b) return id;
    while (*p) p++;
    p++;
  }
  return -1;
}

static void parse(machine *mc, const char *msg) {
  char num[16];
  const char *p = field(msg, mc->title, sizeof mc->title);
  mc->sub[0] = 0, mc->epoch = epoch_of(msg);
  if (*p == '|') p = field(p + 1, mc->sub, sizeof mc->sub);
  p = next_line(p);
  mc->n = 0;
  for (int r = 0; r < MAX_ROWS; r++)
    for (int k = 0; k < SPANS; k++) mc->has[r][k] = 0;
  for (; *p; p = next_line(p)) {
    if (*p == '@') {  // a row's past, never a row
      history_line(mc, p);
      continue;
    }
    if (*p == '#' || *p == '!' || *p == '\n' || *p == '\r') continue;  // kept for later kinds of line; an empty line
    if (mc->n >= MAX_ROWS) continue;
    sysmon_row *r = &mc->rows[mc->n];
    const char *q = field(p, r->label, sizeof r->label);
    r->value[0] = 0, r->pct = -1;
    if (*q == '|') q = field(q + 1, r->value, sizeof r->value);
    r->key = -1;
    if (*q == '|') {
      q = field(q + 1, num, 8);
      int v = 0, i = 0;
      for (; num[i] >= '0' && num[i] <= '9'; i++) v = v * 10 + (num[i] - '0');
      if (i && !num[i]) r->pct = v > 100 ? 100 : v;  // digits and nothing else
      if (*q == '|') field(q + 1, num, 8), r->key = key_of(num);
    }
    mc->n++;  // even with no label: history lines name rows by their place
  }
  for (int r = mc->n; r < MAX_ROWS; r++)  // a past for a row that isn't there
    for (int k = 0; k < SPANS; k++) mc->has[r][k] = 0;
  // A sample of every row, by its place: a row that has no percent now leaves a gap.
  if (mc->hn == HIST) {
    for (int i = 0; i < MAX_ROWS; i++)
      for (int k = 1; k < HIST; k++) mc->hist[i][k - 1] = mc->hist[i][k];
    mc->hn--;
  }
  for (int i = 0; i < MAX_ROWS; i++)
    mc->hist[i][mc->hn] = i < mc->n && mc->rows[i].pct >= 0 ? (unsigned char)mc->rows[i].pct : NONE;
  mc->hn++;
}

// Point i (0 the oldest) of a row's span: its average and its highest, NONE for no data.
static void point(const machine *mc, int row, int span, int i, int *avg, int *max) {
  if (span == 0 && !mc->has[row][0]) {  // no @h: the messages' own samples, the newest at the right
    int k = i - (HIST - mc->hn);
    *avg = *max = k >= 0 ? mc->hist[row][k] : NONE;
    return;
  }
  if (!mc->has[row][span]) {
    *avg = *max = NONE;
    return;
  }
  *avg = mc->sp[row][span][0][i], *max = mc->sp[row][span][1][i];
  if (*avg == NONE) *max = NONE;
  else if (*max == NONE || *max < *avg) *max = *avg;
}

// When a machine measured: in the board's time when both clocks are known ("21:14", and how long
// ago once that is 3 minutes), else as the machine worded it.
// A row's label: the board's own word for the rows it knows, else as sent.
static const char *row_label(const sticky_api *api, const sysmon_row *r) {
  return r->key >= 0 ? tr(lang_of(api), r->key) : r->label;
}

static void when(const sticky_api *api, const machine *mc, char *out, int cap) {
  int64_t u = api->utc ? api->utc() : 0;
  uint32_t now = u > 0 && u < 4294967295LL ? (uint32_t)u : 0;
  int hh = 0, mm = 0, ss = 0, wd = 0;
  // No clock on one side, or the machine's is ahead of the board's by more than 5 minutes: its own words.
  if (!mc->epoch || !now || mc->epoch > now + 300 || !api->local_time || !api->local_time(&hh, &mm, &ss, &wd)) {
    copy(out, mc->sub, cap);
    return;
  }
  int t = (int)(mc->epoch % 86400u) + (hh * 3600 + mm * 60 + ss) - (int)(now % 86400u);
  t = ((t % 86400) + 86400) % 86400;
  uint32_t age = now > mc->epoch ? now - mc->epoch : 0;
  // Once it is old, how old says more than the time, and is short enough to leave the name its room.
  if (age <= 180) api->format(out, (uint32_t)cap, "%02d:%02d", t / 3600, t % 3600 / 60);
  else if (age < 3600) api->format(out, (uint32_t)cap, tr(lang_of(api), T_AGO_MIN), (int)(age / 60));
  else if (age < 86400) api->format(out, (uint32_t)cap, tr(lang_of(api), T_AGO_H), (int)(age / 3600));
  else api->format(out, (uint32_t)cap, tr(lang_of(api), T_AGO_D), (int)(age / 86400));
}

// The machine of a channel, made if it's new and there is room: its index, -1 when full.
static int machine_for(sysmon_state *s, const char *chan, int *isNew) {
  *isNew = 0;
  for (int i = 0; i < s->nm; i++)
    if (same(s->m[i].chan, chan)) return i;
  if (s->nm >= MAX_MACH) return -1;
  machine *mc = &s->m[s->nm];
  copy(mc->chan, chan, CHAN);
  mc->title[0] = mc->sub[0] = 0;
  mc->n = mc->hn = 0, mc->epoch = 0;
  for (int r = 0; r < MAX_ROWS; r++)
    for (int k = 0; k < SPANS; k++) mc->has[r][k] = 0;
  *isNew = 1;
  return s->nm++;
}

static int has_host(const sticky_api *api) {
  return api->size >= __builtin_offsetof(sticky_api, host_read) + sizeof(api->host_read) && api->host_read;
}

// A message into its machine: the machine's index, -1 if there was no room; *isNew, *took (it became the one shown).
static int take(sysmon_state *s, const sticky_api *api, const char *chan, const char *msg, int *isNew, int *took) {
  *took = 0;
  int i = machine_for(s, chan, isNew);
  if (i < 0) return -1;
  // An older measurement than the one shown (the broker's retained copy read after the cable's newer one): not taken,
  // unless the one shown is from a clock ahead of the board's.
  uint32_t e = epoch_of(msg), cur = s->m[i].epoch;
  int64_t now = api->utc ? api->utc() : 0;
  if (!*isNew && e && e < cur && !(now > 0 && (int64_t)cur > now + 300)) return -1;
  parse(&s->m[i], msg);
  if (*isNew && s->wantOn && same(s->want, chan)) s->sel = i, s->detail = -1, s->wantOn = 0, *took = 1;
  return i;
}

// Every machine the firmware holds, from nothing: at the start, and when some were taken away.
// The one shown stays the one shown if it is still there.
static void read_all(sysmon_state *s, const sticky_api *api) {
  char chan[CHAN], shown[CHAN];
  int had = s->nm > 0;
  if (had) copy(shown, s->m[s->sel].chan, CHAN);
  s->nm = 0;
  if (!has_host(api)) return;
  for (int i = 0; i < MAX_MACH; i++) {
    chan[0] = 0;
    if (api->host_read(i, chan, sizeof chan, s->buf, sizeof s->buf, 0) < 0) break;
    chan[CHAN - 1] = 0, s->buf[sizeof s->buf - 1] = 0;
    int isNew, took;
    take(s, api, chan, s->buf, &isNew, &took);
  }
  if (!had) return;
  int at = -1;
  for (int i = 0; i < s->nm; i++)
    if (same(s->m[i].chan, shown)) at = i;
  if (at < 0) s->sel = 0, s->detail = -1;
  else s->sel = at;
}

static void *sysmon_open(const sticky_api *api) {
  sysmon_state *s = (sysmon_state *)api->alloc(sizeof(sysmon_state));
  if (!s) return 0;
  s->nm = s->sel = 0, s->detail = -1, s->span = 0;
  s->want[0] = 0, s->wantOn = 0;
  if (api->load) {
    int n = api->load("machine", s->want, CHAN - 1);
    if (n >= 0) s->want[n] = 0, s->wantOn = 1;
  }
  s->why[0] = 0;
  read_all(s, api);  // what came while the app was closed: shown at once, as old as it is
  return s;
}

// ---------------------------------------------------------------- drawing

static void right(const sticky_api *api, int x, int y, int font, const char *t) {
  api->text(x - api->text_width(font, t), y, font, STICKY_INK, t);
}
static void centre_at(const sticky_api *api, int cx, int y, int font, const char *t) {
  api->text(cx - api->text_width(font, t) / 2, y, font, STICKY_INK, t);
}

// src cut to fit maxw in the font, with ".." when cut, into dst (cap bytes).
static void fit(const sticky_api *api, int font, const char *src, int maxw, char *dst, int cap) {
  copy(dst, src, cap);
  if (api->text_width(font, dst) <= maxw) return;
  int k = len(dst);
  if (k > cap - 3) k = cap - 3;
  while (k > 0) {
    k--;
    while (k > 0 && ((unsigned char)dst[k] & 0xC0) == 0x80) k--;  // to a character's first byte
    dst[k] = '.', dst[k + 1] = '.', dst[k + 2] = 0;
    if (api->text_width(font, dst) <= maxw) return;
  }
  dst[0] = 0;
}

// A label at x and its value ending at x + cw: the value in the small font when it is long, never over the label.
static void label_value(const sticky_api *api, int x, int y, int cw, int lfont, const char *label, const char *value) {
  char v[48], l[64];
  fit(api, lfont, label, value[0] ? cw * 2 / 3 : cw, l, sizeof l);
  api->text(x, y, lfont, STICKY_INK, l);
  int lw = api->text_width(lfont, l) + 10, room = cw - lw;
  if (room < 20) return;
  int vf = api->text_width(STICKY_FONT_BODY, value) <= room ? STICKY_FONT_BODY : STICKY_FONT_SMALL;
  fit(api, vf, value, room, v, sizeof v);
  api->text(x + cw - api->text_width(vf, v), y, vf, STICKY_INK, v);
}

// One row's span in a box, the newest at the right, a dashed line at 50%: a bar a point for the
// average, a tick above it where the highest was higher. How many points had data.
static int chart(const sticky_api *api, const machine *mc, int row, int span, int gx, int gy, int gw, int gh) {
  api->rect(gx, gy, gw, gh, STICKY_INK);
  for (int x = gx + 4; x < gx + gw - 8; x += 8) api->line(x, gy + gh / 2, x + 3, gy + gh / 2, STICKY_INK);
  int n = SPAN_N[span], iw = gw - 4, ih = gh - 4, drawn = 0;
  if (iw < n || ih < 8) return 0;
  for (int i = 0; i < n; i++) {
    int avg, max;
    point(mc, row, span, i, &avg, &max);
    if (avg == NONE) continue;
    drawn++;
    // The width is shared out so that the last bar ends at the box's edge; the gap is at a bar's left.
    int x0 = gx + 2 + i * iw / n, x1 = gx + 2 + (i + 1) * iw / n, bw = x1 - x0;
    if (bw > 2) x0++, bw--;
    int bh = ih * avg / 100, mh = ih * max / 100;
    if (bh < 1) bh = 1;
    api->fill_rect(x0, gy + gh - 2 - bh, bw, bh, STICKY_INK);
    if (mh > bh + 2) api->fill_rect(x0, gy + gh - 2 - mh, bw, 2, STICKY_INK);
  }
  return drawn;
}

// The detail screen's span selector: where target i is.
static void sel_at(const sticky_api *api, int i, int *x, int *y) {
  *x = MARGIN + i * (SEL_W + SEL_GAP);
  *y = api->top + SEL_Y;
}

// The rows of the overview: where row i is (its column's x and width, its top, its height).
static void row_at(const machine *mc, const sticky_api *api, int i, int *x, int *y, int *cw, int *rh) {
  int w = api->width, cols = w > api->height ? 2 : 1, gap = 28;
  int perCol = (mc->n + cols - 1) / cols, c = cols == 2 && i >= perCol, ry = api->top + HEAD + 6;
  *cw = (w - 2 * MARGIN - (cols - 1) * gap) / cols;
  *x = MARGIN + c * (*cw + gap);
  for (int k = c ? perCol : 0; k < i; k++) ry += mc->rows[k].pct >= 0 ? ROW_BAR : ROW_TEXT;
  *y = ry;
  *rh = mc->rows[i].pct >= 0 ? ROW_BAR : ROW_TEXT;
}

// "< 2/3 >" at the right of the title line, when there are several machines.
static void pager(const sysmon_state *s, const sticky_api *api) {
  if (s->nm < 2) return;
  int w = api->width, y = api->top + 36;
  char t[16];
  api->format(t, sizeof t, "%d/%d", s->sel + 1, s->nm);
  if (s->sel > 0) centre_at(api, w - PAGER + 28, y, STICKY_FONT_BOLD, "<");
  centre_at(api, w - PAGER / 2, y, STICKY_FONT_BODY, t);
  if (s->sel < s->nm - 1) centre_at(api, w - 28, y, STICKY_FONT_BOLD, ">");
}

static void draw_detail(const sysmon_state *s, const sticky_api *api) {
  const machine *mc = &s->m[s->sel];
  const sysmon_row *r = &mc->rows[s->detail];
  int w = api->width, h = api->height, top = api->top, m = MARGIN;
  char t[112], line[112], wt[64];
  char back[48];
  api->format(back, sizeof back, "< %s", tr(lang_of(api), T_BACK));
  api->text(m, top + 36, STICKY_FONT_BOLD, STICKY_INK, back);
  pager(s, api);
  api->line(m, top + 52, w - m, top + 52, STICKY_INK);
  label_value(api, m, top + 96, w - 2 * m, api->text_width(STICKY_FONT_TITLE, row_label(api, r)) <= (w - 2 * m) * 2 / 3 ? STICKY_FONT_TITLE : STICKY_FONT_BOLD, row_label(api, r), r->value);
  when(api, mc, wt, sizeof wt);
  api->format(t, sizeof t, "%s%s%s", mc->title[0] ? mc->title : tr(lang_of(api), T_COMPUTER), wt[0] ? ", " : "", wt);
  fit(api, STICKY_FONT_SMALL, t, w - 2 * m, line, sizeof line);
  api->text(m, top + 124, STICKY_FONT_SMALL, STICKY_INK, line);
  // The spans: the one drawn is inked in.
  for (int i = 0; i < SPANS; i++) {
    int x, y;
    sel_at(api, i, &x, &y);
    int on = i == s->span, tx = x + (SEL_W - api->text_width(STICKY_FONT_BOLD, SPAN_NAME[i])) / 2;
    if (on) api->fill_rect(x, y, SEL_W, SEL_H, STICKY_INK);
    else api->rect(x, y, SEL_W, SEL_H, STICKY_INK);
    api->text(tx, y + 29, STICKY_FONT_BOLD, on ? STICKY_PAPER : STICKY_INK, SPAN_NAME[i]);
  }
  right(api, w - m, top + SEL_Y + SEL_H - 4, STICKY_FONT_SMALL, "100%");
  int gy = top + SEL_Y + SEL_H + 6, gh = h - 28 - gy, gw = w - 2 * m;
  if (gh < 40) return;
  if (gh > 320) gh = 320;
  if (!chart(api, mc, s->detail, s->span, m, gy, gw, gh)) {
    centre_at(api, w / 2, gy + gh / 2 - 12, STICKY_FONT_BODY, tr(lang_of(api), T_NODATA));
    return;
  }
  int lo = 101, hi = -1, sum = 0, cnt = 0;
  for (int i = 0; i < SPAN_N[s->span]; i++) {
    int avg, max;
    point(mc, s->detail, s->span, i, &avg, &max);
    if (avg == NONE) continue;
    if (avg < lo) lo = avg;
    if (max > hi) hi = max;
    sum += avg, cnt++;
  }
  // Under the box: from when to now, and between them what the points come to.
  int by = gy + gh + 18;
  api->text(m, by, STICKY_FONT_SMALL, STICKY_INK, SPAN_FROM[s->span]);
  right(api, w - m, by, STICKY_FONT_SMALL, tr(lang_of(api), T_NOW));
  int room = gw - 2 * (api->text_width(STICKY_FONT_SMALL, SPAN_FROM[s->span]) + 12);
  int L = lang_of(api);
  api->format(t, sizeof t, "%s %d%%   %s %d%%   %s %d%%", tr(L, T_MIN), lo, tr(L, T_AVG), (sum + cnt / 2) / cnt, tr(L, T_MAX), hi);
  fit(api, STICKY_FONT_SMALL, t, room, line, sizeof line);
  centre_at(api, w / 2, by, STICKY_FONT_SMALL, line);
}

static void sysmon_draw(void *state, const sticky_api *api) {
  sysmon_state *s = (sysmon_state *)state;
  int w = api->width, h = api->height, top = api->top, m = MARGIN;
  if (!s || !s->nm) {
    int y = top + (h - top) / 3;
    centre_at(api, w / 2, y, STICKY_FONT_TITLE, "System Monitor");
    centre_at(api, w / 2, y + 50, STICKY_FONT_BODY, tr(lang_of(api), T_WAIT));
    centre_at(api, w / 2, y + 96, STICKY_FONT_SMALL, tr(lang_of(api), T_INSTALL));
    centre_at(api, w / 2, y + 122, STICKY_FONT_BOLD, "stickyos.org/monitor");
    centre_at(api, w / 2, y + 152, STICKY_FONT_SMALL, tr(lang_of(api), T_THEN));
    if (s && s->why[0]) {
      char l[128], lf[128];
      api->format(l, sizeof l, "%s: %s", tr(lang_of(api), T_BROKER), s->why);
      fit(api, STICKY_FONT_SMALL, l, w - 2 * m, lf, sizeof lf);
      centre_at(api, w / 2, y + 190, STICKY_FONT_SMALL, lf);
    }
    return;
  }
  machine *mc = &s->m[s->sel];
  if (s->detail >= 0 && (s->detail >= mc->n || mc->rows[s->detail].pct < 0)) s->detail = -1;
  if (s->detail >= 0) return draw_detail(s, api);
  // The title line: the name (smaller, then cut, when it is long), when it was measured, the pager.
  char t[64], wt[64], ws[64];
  int endx = w - m - (s->nm > 1 ? PAGER - m + 8 : 0);
  when(api, mc, wt, sizeof wt);
  fit(api, STICKY_FONT_SMALL, wt, (endx - m) * 3 / 5, ws, sizeof ws);  // a long one leaves the name its part
  int room = endx - m - api->text_width(STICKY_FONT_SMALL, ws) - 12;
  const char *name = mc->title[0] ? mc->title : tr(lang_of(api), T_COMPUTER);
  int tf = api->text_width(STICKY_FONT_TITLE, name) <= room ? STICKY_FONT_TITLE : STICKY_FONT_BOLD;
  fit(api, tf, name, room, t, sizeof t);
  api->text(m, top + 38, tf, STICKY_INK, t);
  right(api, endx, top + 34, STICKY_FONT_SMALL, ws);
  pager(s, api);
  api->line(m, top + 52, w - m, top + 52, STICKY_INK);
  int bottom = top + HEAD + 6;
  for (int i = 0; i < mc->n; i++) {
    sysmon_row *r = &mc->rows[i];
    int x, ry, cw, rh;
    row_at(mc, api, i, &x, &ry, &cw, &rh);
    if (ry + rh > h) break;
    label_value(api, x, ry + 24, cw, STICKY_FONT_BOLD, row_label(api, r), r->value);
    if (r->pct >= 0) {
      int by = ry + 34, bh = 14, fill = (cw - 4) * r->pct / 100;
      api->round_rect(x, by, cw, bh, 4, STICKY_INK, 0);
      if (fill > 0) api->fill_rect(x + 2, by + 2, fill, bh - 4, STICKY_INK);
    }
    if (ry + rh > bottom) bottom = ry + rh;
  }
  // The first percent over time, in what is left under the rows.
  int first = -1;
  for (int i = 0; i < mc->n && first < 0; i++)
    if (mc->rows[i].pct >= 0) first = i;
  int cy = bottom + 12, ch = h - cy - 34;
  if (first < 0 || ch < 60) return;
  if (ch > 220) ch = 220;
  char cap[96], capf[96];
  api->format(cap, sizeof cap, tr(lang_of(api), T_LASTHOUR), row_label(api, &mc->rows[first]));
  fit(api, STICKY_FONT_SMALL, cap, w - 2 * m - 60, capf, sizeof capf);
  api->text(m, cy + 14, STICKY_FONT_SMALL, STICKY_INK, capf);
  right(api, w - m, cy + 14, STICKY_FONT_SMALL, "100%");
  chart(api, mc, first, 0, m, cy + 22, w - 2 * m, ch - 22);
}

// ---------------------------------------------------------------- taps and events

// To the machine before (-1) or after (+1): 1 when it changed. The choice is remembered.
static int step(sysmon_state *s, const sticky_api *api, int d) {
  int to = s->sel + d;
  if (to < 0 || to >= s->nm) return 0;
  s->sel = to, s->wantOn = 0;
  machine *mc = &s->m[to];
  if (s->detail >= 0 && (s->detail >= mc->n || mc->rows[s->detail].pct < 0)) s->detail = -1;
  if (api->save) api->save("machine", mc->chan, (uint32_t)len(mc->chan));
  return 1;
}

static int sysmon_tap(void *state, const sticky_api *api, int x, int y) {
  sysmon_state *s = (sysmon_state *)state;
  if (!s || !s->nm) return 0;
  int w = api->width, top = api->top;
  if (y < top + HEAD) {  // the title line
    if (s->nm > 1 && x >= w - PAGER) return step(s, api, x < w - PAGER / 2 ? -1 : 1);
    if (s->detail >= 0 && x < 160) return s->detail = -1, 1;
    return 0;
  }
  if (s->detail >= 0) {  // the spans
    for (int i = 0; i < SPANS; i++) {
      int sx, sy;
      sel_at(api, i, &sx, &sy);
      if (x >= sx - SEL_GAP / 2 && x < sx + SEL_W + SEL_GAP / 2 && y >= sy - 6 && y < sy + SEL_H + 6) {  // no dead strips between them
        if (s->span == i) return 0;
        return s->span = i, 1;
      }
    }
    return 0;
  }
  machine *mc = &s->m[s->sel];
  for (int i = 0; i < mc->n; i++) {
    int rx, ry, cw, rh;
    row_at(mc, api, i, &rx, &ry, &cw, &rh);
    if (mc->rows[i].pct >= 0 && x >= rx && x < rx + cw && y >= ry && y < ry + rh) return s->detail = i, s->wantOn = 0, 1;
  }
  return 0;
}

static int sysmon_event(void *state, const sticky_api *api, const sticky_event *e) {
  sysmon_state *s = (sysmon_state *)state;
  if (!s || !e) return STICKY_IGNORED;
  if (e->type == STICKY_EV_MOVE) return s->nm > 1 && step(s, api, e->a < 0 ? -1 : 1) ? STICKY_REDRAW : STICKY_IGNORED;
  if (e->type == STICKY_EV_SWIPE) {
    int dx = e->a < 0 ? -e->a : e->a, dy = e->b < 0 ? -e->b : e->b;
    if (dx <= dy || dx < 60) return STICKY_IGNORED;
    return step(s, api, e->a < 0 ? 1 : -1) ? STICKY_REDRAW : STICKY_IGNORED;
  }
  if (e->type == STICKY_EV_OK) {
    if (s->detail < 0) return STICKY_IGNORED;
    s->detail = -1;
    return STICKY_REDRAW;
  }
  if (e->type != STICKY_EV_HOST) return STICKY_IGNORED;
  if (e->a == -1) return read_all(s, api), STICKY_REDRAW;  // some were taken away
  if (e->a == -2) {  // the broker couldn't be read: said on the empty screen
    if (!e->text || same(s->why, e->text)) return STICKY_HANDLED;
    copy(s->why, e->text, sizeof s->why);
    return s->nm ? STICKY_HANDLED : STICKY_REDRAW;
  }
  if (e->a < 0) return STICKY_IGNORED;
  char chan[CHAN];
  const char *msg = e->text;
  chan[0] = 0;
  if (has_host(api) && e->a >= 0 && api->host_read(e->a, chan, sizeof chan, s->buf, sizeof s->buf, 0) >= 0) {
    chan[CHAN - 1] = 0, s->buf[sizeof s->buf - 1] = 0;
    msg = s->buf;
  } else {
    chan[0] = 0;
  }
  if (!msg) return STICKY_IGNORED;
  int isNew, took, i = take(s, api, chan, msg, &isNew, &took);
  if (i < 0) return STICKY_HANDLED;  // a ninth machine (no room for it), or an older message than the one shown
  s->why[0] = 0;
  return i == s->sel || isNew || took ? STICKY_REDRAW : STICKY_HANDLED;
}

static void sysmon_close(void *state, const sticky_api *api) { api->free(state); }

static const sticky_app sysmon = {3, sizeof(sticky_app), sysmon_open, sysmon_draw, sysmon_tap, sysmon_close, sysmon_event};
STICKY_APP(sysmon)
