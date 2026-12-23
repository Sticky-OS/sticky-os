// Home Assistant: your Home Assistant's dashboards, on the board. The firmware holds the connection
// to its websocket API (Settings: hass.url and a long-lived token, hass.token; app interface v5) and
// logs in itself: the app never sees the token. ha.c asks for the dashboards, their layout and the
// states of what they show, and makes each view the text this file lays out:
//   V|title|index|views|epoch|dashboard|n   the view: its title, its place among all the views, when
//                                  its states were last current (UTC seconds; 0: now), its dashboard
//   H|heading                      a section's or a card's title: a new row
//   E|name|state|unit|kind         an entity, as a tile; kind "alert" is drawn black (needs looking at: a
//                                  door open, a link down), "on" with a heavy edge (a light on), "time" a moment
//                                  (state: UTC seconds), said as how long ago or until each time it's drawn
//   G|name|value|unit|pct          a gauge: a tile with a bar, pct 0..100
//   M|text                         a line of text
//   N|n                            cards the board can't draw, left out
#include "sticky_app.h"
#include "ha.h"

char *strstr(const char *h, const char *n);  // sdk/minilibc.c

#define MAX_VIEWS 8
#define MAX_ITEMS 56
#define CHAN 32
#define MSG_MAX 4096
#define MARGIN 16
#define HEAD 56
#define PAGER 176
#define GAP 10
#define TILE_H 78
#define HEAD_H 40
#define TEXT_H 30
#define FOOT 26
#define STALE 1800  // seconds: older than this, the title line says since when

#define ROW_H 42     // the dashboards sheet: a view
#define DASH_H 34    // the dashboards sheet: a dashboard's name
#define MAX_ROWS (2 * MAX_VIEWS)

enum { IT_HEAD, IT_ENTITY, IT_GAUGE, IT_TEXT };
enum { K_PLAIN, K_ON, K_ALERT };

typedef struct {
  unsigned char type, kind, pct;
  char name[44], state[40], unit[16];
  uint32_t at;  // a moment (UTC seconds) to say instead of state, or 0
} item;

typedef struct {
  char chan[CHAN], title[44], dash[44];
  int index, dno, n, skipped, alerts;
  uint32_t epoch;
  item it[MAX_ITEMS];
} view;

// The app's words, in the board's language (the firmware's eleven). Counts are put as "label: N" where
// a language's plural would need forms the app doesn't have (Polish, Russian, Ukrainian).
typedef struct {
  const char *page, *one_left_out, *left_out, *since, *days, *nothing, *dashboards, *close, *to_check, *overview;
  const char *not_set, *setup[4], *connecting, *cant, *loading, *no_dash, *no_dash_why[2];
  // the firmware's reasons (hass.cpp, in English), said again in the language: the rest stay as they are
  const char *no_wifi, *reach, *token, *closed, *silent, *too_old, *cert;
} words;
static const words EN = {"Page %d/%d", "1 card not shown", "%d cards not shown", "Not updated since %02d:%02d",
                         "Not updated for %d days", "Nothing on this view the board can show.", "Dashboards", "Close", "%d to check",
                         "Overview", "Not connected yet.",
                         {"In the setup app, under Home Assistant, set", "its address and a long-lived access token.",
                          "Make the token in Home Assistant: your profile,", "Security, Long-lived access tokens."},
                         "Connecting to Home Assistant...", "Can't connect to Home Assistant.", "Loading the dashboards...",
                         "No dashboard the board can show.",
                         {"Make one in Home Assistant (Settings, Dashboards):", "an auto-generated one has no layout to show."},
                         "No WiFi", "Can't reach %s", "Home Assistant refused the token", "Home Assistant closed the connection",
                         "Home Assistant stopped answering", "This Sticky OS is too old for it", "Home Assistant's certificate isn't trusted"};
static const words RO = {"Pagina %d/%d", "1 card neafișat", "%d carduri neafișate", "Neactualizat din %02d:%02d",
                         "Neactualizat de %d zile", "Nimic din această pagină nu se poate afișa.", "Tablouri de bord", "Închide", "%d de verificat",
                         "Prezentare generală", "Încă neconectat.",
                         {"În aplicația de configurare, la Home Assistant,", "pune adresa și un token de acces de lungă durată.",
                          "Tokenul se face în Home Assistant: profilul tău,", "Securitate, Tokenuri de acces de lungă durată."},
                         "Conectare la Home Assistant...", "Nu se poate conecta la Home Assistant.", "Se încarcă tablourile de bord...",
                         "Niciun tablou de bord de afișat.",
                         {"Fă unul în Home Assistant (Setări, Tablouri de bord):", "cel generat automat nu are un aspect de afișat."},
                         "Fără WiFi", "Nu se poate ajunge la %s", "Home Assistant a refuzat tokenul", "Home Assistant a închis conexiunea",
                         "Home Assistant nu mai răspunde", "Acest Sticky OS e prea vechi pentru ea", "Certificatul Home Assistant nu e de încredere"};
static const words ES = {"Página %d/%d", "1 tarjeta no se muestra", "%d tarjetas no se muestran", "Sin actualizar desde las %02d:%02d",
                         "Sin actualizar desde hace %d días", "Nada de esta vista se puede mostrar.", "Paneles", "Cerrar", "%d por revisar",
                         "Resumen", "Aún sin conectar.",
                         {"En la app de configuración, en Home Assistant,", "pon su dirección y un token de acceso de larga duración.",
                          "Crea el token en Home Assistant: tu perfil,", "Seguridad, Tokens de acceso de larga duración."},
                         "Conectando con Home Assistant...", "No se puede conectar con Home Assistant.", "Cargando los paneles...",
                         "Ningún panel que se pueda mostrar.",
                         {"Crea uno en Home Assistant (Ajustes, Paneles):", "uno generado automáticamente no tiene diseño que mostrar."},
                         "Sin WiFi", "No se puede llegar a %s", "Home Assistant rechazó el token", "Home Assistant cerró la conexión",
                         "Home Assistant dejó de responder", "Este Sticky OS es demasiado antiguo", "El certificado de Home Assistant no es de confianza"};
static const words PT = {"Página %d/%d", "1 cartão não mostrado", "%d cartões não mostrados", "Não atualizado desde as %02d:%02d",
                         "Não atualizado há %d dias", "Nada desta vista pode ser mostrado.", "Painéis", "Fechar", "%d a verificar",
                         "Visão geral", "Ainda não ligado.",
                         {"Na app de configuração, em Home Assistant,", "indique o endereço e um token de acesso de longa duração.",
                          "Crie o token no Home Assistant: o seu perfil,", "Segurança, Tokens de acesso de longa duração."},
                         "A ligar ao Home Assistant...", "Não é possível ligar ao Home Assistant.", "A carregar os painéis...",
                         "Nenhum painel que possa ser mostrado.",
                         {"Crie um no Home Assistant (Definições, Painéis):", "um gerado automaticamente não tem disposição a mostrar."},
                         "Sem WiFi", "Não é possível chegar a %s", "O Home Assistant recusou o token", "O Home Assistant fechou a ligação",
                         "O Home Assistant deixou de responder", "Este Sticky OS é demasiado antigo", "O certificado do Home Assistant não é confiável"};
static const words FR = {"Page %d/%d", "1 carte non affichée", "%d cartes non affichées", "Pas mis à jour depuis %02d:%02d",
                         "Pas mis à jour depuis %d jours", "Rien sur cette vue ne peut être affiché.", "Tableaux de bord", "Fermer", "%d à vérifier",
                         "Aperçu", "Pas encore connecté.",
                         {"Dans l'app de configuration, sous Home Assistant,", "indiquez son adresse et un jeton d'accès longue durée.",
                          "Créez le jeton dans Home Assistant : votre profil,", "Sécurité, Jetons d'accès longue durée."},
                         "Connexion à Home Assistant...", "Impossible de se connecter à Home Assistant.", "Chargement des tableaux de bord...",
                         "Aucun tableau de bord affichable.",
                         {"Créez-en un dans Home Assistant (Paramètres, Tableaux de bord) :", "celui généré automatiquement n'a pas de disposition."},
                         "Pas de WiFi", "Impossible de joindre %s", "Home Assistant a refusé le jeton", "Home Assistant a fermé la connexion",
                         "Home Assistant ne répond plus", "Ce Sticky OS est trop ancien", "Le certificat de Home Assistant n'est pas approuvé"};
static const words DE = {"Seite %d/%d", "1 Karte nicht angezeigt", "%d Karten nicht angezeigt", "Nicht aktualisiert seit %02d:%02d",
                         "Seit %d Tagen nicht aktualisiert", "Nichts in dieser Ansicht kann angezeigt werden.", "Dashboards", "Schließen", "%d zu prüfen",
                         "Übersicht", "Noch nicht verbunden.",
                         {"In der Einrichtungs-App unter Home Assistant", "die Adresse und ein langlebiges Zugangstoken eintragen.",
                          "Das Token in Home Assistant erstellen: dein Profil,", "Sicherheit, Langlebige Zugangstokens."},
                         "Verbinde mit Home Assistant...", "Keine Verbindung zu Home Assistant.", "Dashboards werden geladen...",
                         "Kein Dashboard, das angezeigt werden kann.",
                         {"Erstelle eines in Home Assistant (Einstellungen, Dashboards):", "ein automatisch erstelltes hat kein Layout."},
                         "Kein WLAN", "%s nicht erreichbar", "Home Assistant hat das Token abgelehnt", "Home Assistant hat die Verbindung beendet",
                         "Home Assistant antwortet nicht mehr", "Dieses Sticky OS ist zu alt dafür", "Das Zertifikat von Home Assistant ist nicht vertrauenswürdig"};
static const words IT = {"Pagina %d/%d", "1 scheda non mostrata", "%d schede non mostrate", "Non aggiornato dalle %02d:%02d",
                         "Non aggiornato da %d giorni", "Niente di questa vista si può mostrare.", "Plance", "Chiudi", "%d da controllare",
                         "Panoramica", "Non ancora connesso.",
                         {"Nell'app di configurazione, sotto Home Assistant,", "imposta l'indirizzo e un token di accesso a lunga durata.",
                          "Crea il token in Home Assistant: il tuo profilo,", "Sicurezza, Token di accesso a lunga durata."},
                         "Connessione a Home Assistant...", "Impossibile connettersi a Home Assistant.", "Caricamento delle plance...",
                         "Nessuna plancia che si possa mostrare.",
                         {"Creane una in Home Assistant (Impostazioni, Plance):", "quella generata automaticamente non ha un layout."},
                         "Nessun WiFi", "Impossibile raggiungere %s", "Home Assistant ha rifiutato il token", "Home Assistant ha chiuso la connessione",
                         "Home Assistant non risponde più", "Questo Sticky OS è troppo vecchio", "Il certificato di Home Assistant non è attendibile"};
static const words RU = {"Стр. %d/%d", "1 карточка не показана", "Не показано карточек: %d", "Не обновлялось с %02d:%02d",
                         "Не обновлялось дней: %d", "Ничего из этого вида нельзя показать.", "Панели", "Закрыть", "Проверить: %d",
                         "Обзор", "Ещё не подключено.",
                         {"В приложении настройки, в разделе Home Assistant,", "укажите адрес и долгосрочный токен доступа.",
                          "Токен создаётся в Home Assistant: ваш профиль,", "Безопасность, Долгосрочные токены доступа."},
                         "Подключение к Home Assistant...", "Не удаётся подключиться к Home Assistant.", "Загрузка панелей...",
                         "Нет панели, которую можно показать.",
                         {"Создайте её в Home Assistant (Настройки, Панели):", "у автоматической панели нет макета."},
                         "Нет WiFi", "Нет связи с %s", "Home Assistant отклонил токен", "Home Assistant закрыл соединение",
                         "Home Assistant перестал отвечать", "Этот Sticky OS слишком старый", "Сертификат Home Assistant не является доверенным"};
static const words TR = {"Sayfa %d/%d", "1 kart gösterilmiyor", "%d kart gösterilmiyor", "%02d:%02d'den beri güncellenmedi",
                         "%d gündür güncellenmedi", "Bu görünümde gösterilebilecek bir şey yok.", "Panolar", "Kapat", "%d kontrol edilecek",
                         "Genel Bakış", "Henüz bağlı değil.",
                         {"Kurulum uygulamasında, Home Assistant altında", "adresini ve uzun ömürlü bir erişim belirteci girin.",
                          "Belirteci Home Assistant'ta oluşturun: profiliniz,", "Güvenlik, Uzun ömürlü erişim belirteçleri."},
                         "Home Assistant'a bağlanılıyor...", "Home Assistant'a bağlanılamıyor.", "Panolar yükleniyor...",
                         "Gösterilebilecek pano yok.",
                         {"Home Assistant'ta bir tane oluşturun (Ayarlar, Panolar):", "otomatik oluşturulanın düzeni yok."},
                         "WiFi yok", "%s adresine ulaşılamıyor", "Home Assistant belirteci reddetti", "Home Assistant bağlantıyı kapattı",
                         "Home Assistant yanıt vermiyor", "Bu Sticky OS bunun için çok eski", "Home Assistant sertifikası güvenilir değil"};
static const words PL = {"Strona %d/%d", "1 karta niepokazana", "Niepokazane karty: %d", "Nieaktualne od %02d:%02d",
                         "Nieaktualne, dni: %d", "Nic z tego widoku nie da się pokazać.", "Pulpity", "Zamknij", "Do sprawdzenia: %d",
                         "Przegląd", "Jeszcze nie połączono.",
                         {"W aplikacji konfiguracyjnej, w sekcji Home Assistant,", "podaj adres i token dostępu długoterminowego.",
                          "Token utworzysz w Home Assistant: twój profil,", "Bezpieczeństwo, Tokeny dostępu długoterminowego."},
                         "Łączenie z Home Assistant...", "Nie można połączyć się z Home Assistant.", "Ładowanie pulpitów...",
                         "Brak pulpitu do pokazania.",
                         {"Utwórz go w Home Assistant (Ustawienia, Pulpity):", "automatycznie wygenerowany nie ma układu."},
                         "Brak WiFi", "Nie można połączyć z %s", "Home Assistant odrzucił token", "Home Assistant zamknął połączenie",
                         "Home Assistant przestał odpowiadać", "Ten Sticky OS jest za stary", "Certyfikat Home Assistant nie jest zaufany"};
static const words UK = {"Стор. %d/%d", "1 картка не показана", "Не показано карток: %d", "Не оновлювалось з %02d:%02d",
                         "Не оновлювалось днів: %d", "Нічого з цього вигляду не можна показати.", "Панелі", "Закрити", "Перевірити: %d",
                         "Огляд", "Ще не під'єднано.",
                         {"У застосунку налаштування, у розділі Home Assistant,", "вкажіть адресу і довгостроковий токен доступу.",
                          "Токен створюється в Home Assistant: ваш профіль,", "Безпека, Довгострокові токени доступу."},
                         "Під'єднання до Home Assistant...", "Не вдається під'єднатися до Home Assistant.", "Завантаження панелей...",
                         "Немає панелі, яку можна показати.",
                         {"Створіть її в Home Assistant (Налаштування, Панелі):", "автоматична панель не має макета."},
                         "Немає WiFi", "Немає зв'язку з %s", "Home Assistant відхилив токен", "Home Assistant закрив з'єднання",
                         "Home Assistant перестав відповідати", "Цей Sticky OS застарий", "Сертифікат Home Assistant не є довіреним"};
static const struct { char code[3]; const words *w; } LANGS[] = {{"en", &EN}, {"ro", &RO}, {"es", &ES}, {"pt", &PT}, {"fr", &FR},
                                                              {"de", &DE}, {"it", &IT}, {"ru", &RU}, {"tr", &TR}, {"pl", &PL}, {"uk", &UK}};

// How long ago, or until: LANGS' order. A unit's forms: one, a few, many (which is which: plural()).
typedef struct {
  const char *now, *ago, *in, *unit[6][3];  // minutes, hours, days, weeks, months, years
} ages;
#define TWO(a, b) {a, b, b}
static const ages AGES[] = {
  {"Now", "%s ago", "In %s", {TWO("minute", "minutes"), TWO("hour", "hours"), TWO("day", "days"), TWO("week", "weeks"),
                              TWO("month", "months"), TWO("year", "years")}},
  {"Acum", "Acum %s", "Peste %s", {{"minut", "minute", "de minute"}, {"oră", "ore", "de ore"}, {"zi", "zile", "de zile"},
                                   {"săptămână", "săptămâni", "de săptămâni"}, {"lună", "luni", "de luni"}, {"an", "ani", "de ani"}}},
  {"Ahora", "Hace %s", "Dentro de %s", {TWO("minuto", "minutos"), TWO("hora", "horas"), TWO("día", "días"), TWO("semana", "semanas"),
                                        TWO("mes", "meses"), TWO("año", "años")}},
  {"Agora", "Há %s", "Dentro de %s", {TWO("minuto", "minutos"), TWO("hora", "horas"), TWO("dia", "dias"), TWO("semana", "semanas"),
                                      TWO("mês", "meses"), TWO("ano", "anos")}},
  {"Maintenant", "Il y a %s", "Dans %s", {TWO("minute", "minutes"), TWO("heure", "heures"), TWO("jour", "jours"), TWO("semaine", "semaines"),
                                          TWO("mois", "mois"), TWO("an", "ans")}},
  {"Jetzt", "Vor %s", "In %s", {TWO("Minute", "Minuten"), TWO("Stunde", "Stunden"), TWO("Tag", "Tagen"), TWO("Woche", "Wochen"),
                                TWO("Monat", "Monaten"), TWO("Jahr", "Jahren")}},
  {"Ora", "%s fa", "Tra %s", {TWO("minuto", "minuti"), TWO("ora", "ore"), TWO("giorno", "giorni"), TWO("settimana", "settimane"),
                              TWO("mese", "mesi"), TWO("anno", "anni")}},
  {"Сейчас", "%s назад", "Через %s", {{"минуту", "минуты", "минут"}, {"час", "часа", "часов"}, {"день", "дня", "дней"},
                                      {"неделю", "недели", "недель"}, {"месяц", "месяца", "месяцев"}, {"год", "года", "лет"}}},
  {"Şimdi", "%s önce", "%s sonra", {TWO("dakika", "dakika"), TWO("saat", "saat"), TWO("gün", "gün"), TWO("hafta", "hafta"),
                                    TWO("ay", "ay"), TWO("yıl", "yıl")}},
  {"Teraz", "%s temu", "Za %s", {{"minutę", "minuty", "minut"}, {"godzinę", "godziny", "godzin"}, {"dzień", "dni", "dni"},
                                 {"tydzień", "tygodnie", "tygodni"}, {"miesiąc", "miesiące", "miesięcy"}, {"rok", "lata", "lat"}}},
  {"Зараз", "%s тому", "Через %s", {{"хвилину", "хвилини", "хвилин"}, {"годину", "години", "годин"}, {"день", "дні", "днів"},
                                    {"тиждень", "тижні", "тижнів"}, {"місяць", "місяці", "місяців"}, {"рік", "роки", "років"}}}};
_Static_assert(sizeof AGES / sizeof AGES[0] == sizeof LANGS / sizeof LANGS[0], "a language without its ages");

typedef struct {
  view v[MAX_VIEWS];
  int nv, sel, page, pages;
  int chosen;      // the owner picked the view on screen (or it was the one last looked at): kept as views come
  char want[CHAN]; // the view last looked at, from before: picked when it comes, if the owner hasn't picked one
  int sheet, hl;   // the dashboards sheet is open; the view its UP / DOWN / OK are on
  char why[96];          // why the connection is as it is (from the firmware)
  int conn;              // STICKY_HASS_*
  uint32_t lost_at;      // when it was last logged in, after it stopped being (UTC seconds), or 0
  uint32_t sig[MAX_VIEWS];  // each view's text, hashed: whether it changed
  int pending;           // states changed that aren't on the views yet (hass.redraw: not yet time)
  uint32_t applied_at;   // api->millis() when the views last took the states in
  const sticky_api *api; // for ha.c's sending: the firmware's table lives as long as the app
  ha ha;
  char buf[MSG_MAX + 1];
  // where each item of the view on screen goes (laid out by layout())
  short x[MAX_ITEMS], y[MAX_ITEMS], w[MAX_ITEMS], h[MAX_ITEMS];
  unsigned char pg[MAX_ITEMS];
  // the sheet's rows (laid out by sheet_layout()): a view's index, or -1 for a dashboard's name
  short rx[MAX_ROWS], ry[MAX_ROWS], rw[MAX_ROWS];
  signed char rv[MAX_ROWS];
  int nrows;
} hass_state;

static unsigned lang_no(const sticky_api *api) {  // its place in LANGS; English for one that isn't there
  const char *l = api->language ? api->language() : 0;
  for (unsigned i = 0; l && i < sizeof LANGS / sizeof LANGS[0]; i++)
    if (l[0] == LANGS[i].code[0] && l[1] == LANGS[i].code[1] && !l[2]) return i;
  return 0;
}
static const words *W_(const sticky_api *api) { return LANGS[lang_no(api)].w; }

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
  if (cut) {
    int j = k;
    while (j > 0 && ((unsigned char)dst[j - 1] & 0xC0) == 0x80) j--;
    unsigned char c = j > 0 ? (unsigned char)dst[j - 1] : 0;
    if (k - j + 1 < (c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1)) k = j - 1;
    if (k < 0) k = 0;
  }
  dst[k] = 0;
  return p;
}
static const char *skip_field(const char *p) {
  while (*p && *p != '|' && *p != '\n' && *p != '\r') p++;
  return p;
}
static const char *next_line(const char *p) {
  while (*p && *p != '\n') p++;
  return *p ? p + 1 : p;
}
static uint32_t number(const char *s, int *ok) {
  uint32_t v = 0;
  int i = 0;
  for (; s[i] >= '0' && s[i] <= '9' && i < 10; i++) {
    if (v > 429496729u || (v == 429496729u && s[i] > '5')) return *ok = 0, 0;
    v = v * 10 + (uint32_t)(s[i] - '0');
  }
  *ok = i > 0 && !s[i];
  return v;
}

static void parse(view *v, const char *msg) {
  char num[16];
  int ok;
  v->n = v->skipped = v->alerts = v->dno = 0, v->title[0] = v->dash[0] = 0, v->index = 99, v->epoch = 0;
  for (const char *p = msg; *p; p = next_line(p)) {
    char t = p[0];
    if (p[1] != '|') continue;  // an empty line, or a kind of line this app doesn't know yet
    const char *q = p + 2;
    if (t == 'V') {
      q = field(q, v->title, sizeof v->title);
      if (*q == '|') {
        q = field(q + 1, num, sizeof num);
        uint32_t i = number(num, &ok);
        if (ok && i < 99) v->index = (int)i;
      }
      if (*q == '|') q = skip_field(q + 1);  // how many views: the channels say
      if (*q == '|') {
        q = field(q + 1, num, sizeof num);
        uint32_t e = number(num, &ok);
        v->epoch = ok ? e : 0;
      }
      if (*q == '|') q = field(q + 1, v->dash, sizeof v->dash);
      if (*q == '|') {
        field(q + 1, num, sizeof num);
        uint32_t d = number(num, &ok);
        if (ok && d < 99) v->dno = (int)d;
      }
      continue;
    }
    if (t == 'N') {
      field(q, num, sizeof num);
      uint32_t k = number(num, &ok);
      if (ok) v->skipped += k > 999 ? 999 : (int)k;
      continue;
    }
    if (v->n >= MAX_ITEMS) {
      if (t == 'E' || t == 'G') v->skipped++;
      continue;
    }
    item *it = &v->it[v->n];
    it->name[0] = it->state[0] = it->unit[0] = 0, it->kind = K_PLAIN, it->pct = 0, it->at = 0;
    if (t == 'H') it->type = IT_HEAD, field(q, it->name, sizeof it->name);
    else if (t == 'M') it->type = IT_TEXT, field(q, it->name, sizeof it->name);
    else if (t == 'E' || t == 'G') {
      it->type = t == 'E' ? IT_ENTITY : IT_GAUGE;
      q = field(q, it->name, sizeof it->name);
      if (*q == '|') q = field(q + 1, it->state, sizeof it->state);
      if (*q == '|') q = field(q + 1, it->unit, sizeof it->unit);
      if (*q == '|') {
        field(q + 1, num, sizeof num);
        if (t == 'E') {
          it->kind = same(num, "alert") ? K_ALERT : same(num, "on") ? K_ON : K_PLAIN;
          if (it->kind == K_ALERT) v->alerts++;
          if (same(num, "time")) {
            uint32_t at = number(it->state, &ok);
            if (ok) it->at = at;
          }
        }
        else {
          uint32_t pct = number(num, &ok);
          it->pct = ok ? (unsigned char)(pct > 100 ? 100 : pct) : 0;
        }
      }
    } else continue;
    v->n++;
  }
}

static int take(hass_state *s, const char *chan, const char *msg) {
  int i = 0;
  while (i < s->nv && !same(s->v[i].chan, chan)) i++;
  if (i == s->nv) {
    if (s->nv >= MAX_VIEWS) return -1;
    s->nv++;
  }
  copy(s->v[i].chan, chan, CHAN);
  parse(&s->v[i], msg);
  return i;
}

static int has_hass(const sticky_api *api) {
  return api->size >= __builtin_offsetof(sticky_api, hass_state) + sizeof(api->hass_state) && api->hass_send && api->hass_state;
}
static int send_cb(void *ctx, const char *json) {
  const sticky_api *api = (const sticky_api *)ctx;
  return has_hass(api) ? api->hass_send(json) : -1;
}
static uint32_t fnv(const char *p) {
  uint32_t x = 2166136261u;
  while (*p) x = (x ^ (unsigned char)*p++) * 16777619u;
  return x;
}
// What the title line and the sheet show of every view.
static uint32_t outline(const hass_state *s) {
  uint32_t x = 2166136261u ^ (uint32_t)s->nv;
  for (int i = 0; i < s->nv; i++)
    x = (x ^ fnv(s->v[i].title) ^ fnv(s->v[i].dash) * 31u ^ (uint32_t)(s->v[i].alerts * 7 + s->v[i].skipped * 131 + s->v[i].dno)) * 16777619u;
  return x;
}

static int restore(hass_state *s);
static int alerts_of(const char *t) {
  int n = 0;
  for (const char *p = t; (p = strstr(p, "|alert\n")); p++) n++;
  return n;
}
static int alerts_shown(const hass_state *s) {
  int n = 0;
  for (int i = 0; i < s->nv; i++) n += s->v[i].alerts;
  return n;
}
// hass.redraw: how long changes may wait (ms); 0: none.
static uint32_t hold_ms(const sticky_api *api) {
  int has = api->size >= __builtin_offsetof(sticky_api, hass_redraw) + sizeof(api->hass_redraw) && api->hass_redraw;
  int s = has ? api->hass_redraw() : 60;
  return s > 0 ? (uint32_t)s * 1000u : 0;
}
// The states changed: may this wait? Not when something needs looking at appeared or went.
static int may_wait(hass_state *s, const sticky_api *api) {
  uint32_t hold = hold_ms(api);
  if (!hold || !s->nv || api->millis() - s->applied_at >= hold) return 0;
  int n = 0, views = ha_views(&s->ha);
  char chan[CHAN];
  for (int i = 0; i < views && i < MAX_VIEWS; i++)
    if (ha_render(&s->ha, i, s->lost_at, W_(api)->overview, s->buf, sizeof s->buf, chan, CHAN)) n += alerts_of(s->buf);
  return n == alerts_shown(s);
}
// The views again from what ha.c knows; 1 when what's on screen changed.
static int rebuild(hass_state *s, const sticky_api *api) {
  if (!s->ha.ready || !s->ha.have_states) return 0;  // drawn once, with the states, not before
  s->pending = 0, s->applied_at = api->millis();
  char shown[CHAN];
  int had = s->nv > 0, sel_was = had ? (int)s->sig[s->sel] : 0;
  uint32_t out_was = outline(s);
  if (had) copy(shown, s->v[s->sel].chan, CHAN);
  int n = ha_views(&s->ha);
  s->nv = 0;
  char chan[CHAN];
  for (int i = 0; i < n && i < MAX_VIEWS; i++) {
    if (!ha_render(&s->ha, i, s->lost_at, W_(api)->overview, s->buf, sizeof s->buf, chan, CHAN)) break;
    int k = take(s, chan, s->buf);
    if (k >= 0) s->sig[k] = fnv(s->buf);
  }
  s->sel = 0;
  if (had && s->chosen)
    for (int i = 0; i < s->nv; i++)
      if (same(s->v[i].chan, shown)) s->sel = i;
  int restored = restore(s);
  if (s->hl >= s->nv) s->hl = s->sel;
  if (!s->nv) s->sheet = 0;
  int moved = had && s->nv && !same(s->v[s->sel].chan, shown);
  return !had || restored || moved || !s->nv || (int)s->sig[s->sel] != sel_was || outline(s) != out_was;
}

// The connection changed (or the app opened): logged in again, ask for everything.
static int connection(hass_state *s, const sticky_api *api) {
  int was = s->conn;
  s->conn = has_hass(api) ? api->hass_state(s->why, sizeof s->why) : STICKY_HASS_FAILED;
  if (!has_hass(api)) copy(s->why, EN.too_old, sizeof s->why);
  if (s->conn == STICKY_HASS_READY && was != STICKY_HASS_READY) {
    s->lost_at = 0;
    const char *l = api->language ? api->language() : 0;
    ha_start(&s->ha, l && *l ? l : "en");
  }
  if (s->conn != STICKY_HASS_READY && was == STICKY_HASS_READY) {
    int64_t u = api->utc ? api->utc() : 0;
    s->lost_at = u > 0 ? (uint32_t)u : 0;
    if (s->nv) return rebuild(s, api) || 1;
  }
  return !s->nv || s->conn != was;
}

// The view from before, once it has come (its message may come after the app opened).
static int restore(hass_state *s) {
  if (s->chosen || !s->want[0]) return 0;
  for (int i = 0; i < s->nv; i++)
    if (same(s->v[i].chan, s->want)) return s->sel = i, s->chosen = 1, s->page = 0, 1;
  return 0;
}

static void *hass_open(const sticky_api *api) {
  hass_state *s = (hass_state *)api->alloc(sizeof(hass_state));
  if (!s) return 0;
  s->nv = s->sel = s->page = s->chosen = s->sheet = s->hl = s->nrows = 0, s->pages = 1, s->why[0] = s->want[0] = 0;
  s->conn = STICKY_HASS_OFF, s->lost_at = 0, s->api = api, s->pending = 0, s->applied_at = 0;
  if (!ha_init(&s->ha, api->alloc, api->free, send_cb, (void *)api)) {
    ha_free(&s->ha);
    api->free(s);
    return 0;
  }
  int n = api->load ? api->load("view", s->want, CHAN - 1) : -1;
  s->want[n > 0 ? n : 0] = 0;
  connection(s, api);
  return s;
}

// The views of the dashboard view i is on: [*first, *first + count). Views are in order, so a
// dashboard's views are side by side.
static int dash_views(const hass_state *s, int i, int *first) {
  int a = i, b = i;
  while (a > 0 && s->v[a - 1].dno == s->v[i].dno) a--;
  while (b + 1 < s->nv && s->v[b + 1].dno == s->v[i].dno) b++;
  *first = a;
  return b - a + 1;
}
static int dash_count(const hass_state *s) {
  int n = s->nv > 0;
  for (int i = 1; i < s->nv; i++) n += s->v[i].dno != s->v[i - 1].dno;
  return n;
}

// ---------------------------------------------------------------- drawing

static void right(const sticky_api *api, int x, int y, int font, int colour, const char *t) {
  api->text(x - api->text_width(font, t), y, font, colour, t);
}
static void centre_at(const sticky_api *api, int cx, int y, int font, const char *t) {
  api->text(cx - api->text_width(font, t) / 2, y, font, STICKY_INK, t);
}
static void fit(const sticky_api *api, int font, const char *src, int maxw, char *dst, int cap) {
  copy(dst, src, cap);
  if (api->text_width(font, dst) <= maxw) return;
  int k = len(dst);
  if (k > cap - 3) k = cap - 3;
  while (k > 0) {
    k--;
    while (k > 0 && ((unsigned char)dst[k] & 0xC0) == 0x80) k--;
    dst[k] = '.', dst[k + 1] = '.', dst[k + 2] = 0;
    if (api->text_width(font, dst) <= maxw) return;
  }
  dst[0] = 0;
}

// Places the view's items: tiles in columns, a heading or a line of text across the row; an item
// that doesn't fit under the last one starts a page. Sets s->pages.
static void layout(hass_state *s, const sticky_api *api) {
  const view *v = &s->v[s->sel];
  int w = api->width, cols = w > api->height ? 3 : 2;
  int tw = (w - 2 * MARGIN - (cols - 1) * GAP) / cols;
  int top = api->top + HEAD + 4, bottom = api->height - FOOT;
  int page = 0, y = top, col = 0;
  for (int i = 0; i < v->n; i++) {
    const item *it = &v->it[i];
    int full = it->type == IT_HEAD || it->type == IT_TEXT;
    int ih = it->type == IT_HEAD ? HEAD_H : it->type == IT_TEXT ? TEXT_H : TILE_H;
    if (full && col) y += TILE_H + GAP, col = 0;  // a new row
    if (y + ih > bottom && y > top) page++, y = top, col = 0;
    // A heading never ends a page: it goes over with its tiles.
    int nh = i + 1 < v->n ? (v->it[i + 1].type == IT_TEXT ? TEXT_H : TILE_H) : 0;  // what comes under it
    if (it->type == IT_HEAD && i + 1 < v->n && v->it[i + 1].type != IT_HEAD && y + ih + 2 + nh > bottom && y > top)
      page++, y = top, col = 0;
    s->pg[i] = (unsigned char)(page > 255 ? 255 : page);
    s->x[i] = (short)(full ? MARGIN : MARGIN + col * (tw + GAP));
    s->y[i] = (short)y, s->w[i] = (short)(full ? w - 2 * MARGIN : tw), s->h[i] = (short)ih;
    if (full) y += ih + (it->type == IT_HEAD ? 2 : 0);
    else if (++col == cols) y += TILE_H + GAP, col = 0;
  }
  s->pages = page + 1;
  if (s->page >= s->pages) s->page = s->pages - 1;
}

// Which of a unit's three forms goes with n (> 0) in LANGS[lang].
static int plural(unsigned lang, int n) {
  char a = LANGS[lang].code[0], b = LANGS[lang].code[1];
  int ten = n % 10, hundred = n % 100;
  if (a == 'r' && b == 'o') return n == 1 ? 0 : hundred >= 1 && hundred <= 19 ? 1 : 2;
  int slavic = (a == 'r' && b == 'u') || (a == 'u' && b == 'k');
  if (slavic ? ten == 1 && hundred != 11 : n == 1) return 0;
  return ten >= 2 && ten <= 4 && (hundred < 12 || hundred > 14) ? 1 : 2;  // the same word where there's no "a few"
}
// A moment as Home Assistant's own dashboards say it: "9 minutes ago", "In 3 hours". The units change where
// they do there (45 minutes are an hour, 22 hours a day); seconds aren't counted: the board draws once a minute.
static void ago(const sticky_api *api, uint32_t at, char *out, int cap) {
  int64_t u = api->utc ? api->utc() : 0;
  if (u <= 0) return copy(out, "—", cap);  // the board doesn't know the time yet
  int64_t d = u - (int64_t)at;
  int past = d >= 0;
  int s = (int)(past ? d : -d);  // both are within 32-bit seconds, the board's clock before 2038
  unsigned lang = lang_no(api);
  const ages *A = &AGES[lang];
  if (s < 45) return copy(out, A->now, cap);
  int mins = (s + 30) / 60, hours = (s + 1800) / 3600, days = (s + 43200) / 86400;
  int unit, n;
  if (mins < 45) unit = 0, n = mins;
  else if (hours < 22) unit = 1, n = hours;
  else if (days < 7) unit = 2, n = days;
  else if (days < 32) unit = 3, n = (days + 3) / 7;
  else if (days < 350) unit = 4, n = (days * 10 + 152) / 304;
  else unit = 5, n = (days + 182) / 365;
  char t[40];
  api->format(t, sizeof t, "%d %s", n, A->unit[unit][plural(lang, n)]);
  api->format(out, (uint32_t)cap, past ? A->ago : A->in, t);
}

static void tile(const sticky_api *api, const item *it, int x, int y, int w, int h) {
  int ink = it->kind == K_ALERT ? STICKY_PAPER : STICKY_INK;
  api->round_rect(x, y, w, h, 10, STICKY_INK, it->kind == K_ALERT);
  if (it->kind == K_ON)  // a heavy edge: on, but nothing to look at
    for (int k = 1; k <= 2; k++) api->round_rect(x + k, y + k, w - 2 * k, h - 2 * k, 10 - k, STICKY_INK, 0);
  char t[48], age[48];
  const char *state = it->state;
  if (it->at) ago(api, it->at, age, sizeof age), state = age;
  fit(api, STICKY_FONT_SMALL, it->name, w - 24, t, sizeof t);
  api->text(x + 12, y + 24, STICKY_FONT_SMALL, ink, t);
  int uw = it->unit[0] ? api->text_width(STICKY_FONT_BODY, it->unit) + 6 : 0;
  int room = w - 24 - uw;
  // The biggest type the state fits in: a number big, a sentence ("8.0 °C, Partly cloudy") smaller.
  int f = api->text_width(STICKY_FONT_TITLE, state) <= room ? STICKY_FONT_TITLE
          : api->text_width(STICKY_FONT_BOLD, state) <= room ? STICKY_FONT_BOLD : STICKY_FONT_BODY;
  if (it->at && api->text_width(f, state) > room) f = STICKY_FONT_SMALL;  // an age is read whole, not cut
  fit(api, f, state, room, t, sizeof t);
  int base = it->type == IT_GAUGE ? y + 52 : y + 60;
  api->text(x + 12, base, f, ink, t);
  if (uw) api->text(x + 12 + api->text_width(f, t) + 6, base, STICKY_FONT_BODY, ink, it->unit);
  if (it->type == IT_GAUGE) {
    int bx = x + 12, bw = w - 24, by = y + h - 20;
    api->round_rect(bx, by, bw, 12, 4, ink, 0);
    int fill = (bw - 4) * it->pct / 100;
    if (fill > 0) api->fill_rect(bx + 2, by + 2, fill, 8, ink);
  }
}

// When the view was sent, as the board's owner reads a time; 1 when that's long enough ago to say so.
static int when(const sticky_api *api, const view *v, char *out, int cap) {
  out[0] = 0;
  int64_t u = api->utc ? api->utc() : 0;
  if (!v->epoch || u <= 0 || !api->local_time) return 0;
  int hh = 0, mm = 0, ss = 0, wd = 0;
  if (!api->local_time(&hh, &mm, &ss, &wd)) return 0;
  int64_t age = u - (int64_t)v->epoch;
  if (age < -300) return 0;  // the board's clock or the sender's is wrong: say nothing
  int t = (int)(((int64_t)v->epoch - u) % 86400) + hh * 3600 + mm * 60 + ss;
  t = ((t % 86400) + 86400) % 86400;
  const words *L = W_(api);
  if (age < STALE) return api->format(out, (uint32_t)cap, "%02d:%02d", t / 3600, t % 3600 / 60), 0;
  if (age < 86400) api->format(out, (uint32_t)cap, L->since, t / 3600, t % 3600 / 60);
  else api->format(out, (uint32_t)cap, L->days, (int)(age / 86400));
  return 1;
}

// The dashboards sheet: each dashboard's name, its views under it; in two columns when one is too
// short (landscape, many views).
static void sheet_layout(hass_state *s, const sticky_api *api) {
  int top = api->top + HEAD + 6, bottom = api->height - 8;
  int cols = api->width > api->height ? 2 : 1, total = 0;
  for (int i = 0; i < s->nv; i++) total += ROW_H + (i == 0 || s->v[i].dno != s->v[i - 1].dno ? DASH_H : 0);
  if (total <= bottom - top) cols = 1;
  int cw = (api->width - 2 * MARGIN - (cols - 1) * 24) / cols, col = 0, y = top;
  s->nrows = 0;
  for (int i = 0; i < s->nv && s->nrows < MAX_ROWS; i++) {
    int newdash = i == 0 || s->v[i].dno != s->v[i - 1].dno;
    if (y + (newdash ? DASH_H : 0) + ROW_H > bottom && y > top) {
      if (++col >= cols) break;
      y = top, newdash = 1;  // a column starts with whose views they are
    }
    if (newdash) {
      s->rv[s->nrows] = -1, s->rx[s->nrows] = (short)(MARGIN + col * (cw + 24)), s->ry[s->nrows] = (short)y, s->rw[s->nrows] = (short)cw;
      s->nrows++, y += DASH_H;
    }
    s->rv[s->nrows] = (signed char)i, s->rx[s->nrows] = (short)(MARGIN + col * (cw + 24)), s->ry[s->nrows] = (short)y, s->rw[s->nrows] = (short)cw;
    s->nrows++, y += ROW_H;
  }
}

static void draw_sheet(hass_state *s, const sticky_api *api) {
  const words *L = W_(api);
  int w = api->width, top = api->top, m = MARGIN;
  char t[64], r[48];
  api->text(m, top + 38, STICKY_FONT_TITLE, STICKY_INK, L->dashboards);
  right(api, w - m, top + 34, STICKY_FONT_BODY, STICKY_INK, L->close);
  api->line(m, top + 52, w - m, top + 52, STICKY_INK);
  sheet_layout(s, api);
  for (int k = 0; k < s->nrows; k++) {
    int x = s->rx[k], y = s->ry[k], rw = s->rw[k], i = s->rv[k];
    if (i < 0) {
      int vi = s->rv[k + 1 < s->nrows ? k + 1 : k];
      const char *dn = vi >= 0 && s->v[vi].dash[0] ? s->v[vi].dash : "Home Assistant";
      fit(api, STICKY_FONT_SMALL_BOLD, dn, rw, t, sizeof t);
      api->text(x, y + 26, STICKY_FONT_SMALL_BOLD, STICKY_INK, t);
      continue;
    }
    const view *v = &s->v[i];
    int on = i == s->sel, ink = on ? STICKY_PAPER : STICKY_INK;
    if (on) api->round_rect(x, y, rw, ROW_H - 6, 8, STICKY_INK, 1);
    else if (i == s->hl) api->round_rect(x, y, rw, ROW_H - 6, 8, STICKY_INK, 0);
    r[0] = 0;
    if (v->alerts) api->format(r, sizeof r, L->to_check, v->alerts);
    else if (v->skipped == 1) copy(r, L->one_left_out, sizeof r);
    else if (v->skipped) api->format(r, sizeof r, L->left_out, v->skipped);
    int rwid = r[0] ? api->text_width(v->alerts ? STICKY_FONT_SMALL_BOLD : STICKY_FONT_SMALL, r) : 0;
    if (rwid > rw / 2) rwid = 0, r[0] = 0;
    fit(api, STICKY_FONT_BODY, v->title[0] ? v->title : "—", rw - 24 - (rwid ? rwid + 12 : 0), t, sizeof t);
    api->text(x + 12, y + 26, STICKY_FONT_BODY, ink, t);
    if (r[0]) right(api, x + rw - 12, y + 25, v->alerts ? STICKY_FONT_SMALL_BOLD : STICKY_FONT_SMALL, ink, r);
  }
}

static int starts(const char *s, const char *p) {
  while (*p && *s == *p) s++, p++;
  return !*p;
}
// The firmware's reason (in English) in the board's language, when it's one the app knows.
static const char *said(const char *why, const words *L, const sticky_api *api, char *out, int cap) {
  if (!why || !why[0] || L == &EN) return why;
  if (same(why, EN.no_wifi)) return L->no_wifi;
  if (starts(why, "Home Assistant refused the token")) return L->token;
  if (same(why, EN.closed)) return L->closed;
  if (same(why, EN.silent)) return L->silent;
  if (same(why, EN.too_old)) return L->too_old;
  if (same(why, EN.cert)) return L->cert;
  if (starts(why, "Can't reach ")) return api->format(out, (uint32_t)cap, L->reach, why + 12), out;
  return why;
}

static void hass_draw(void *state, const sticky_api *api) {
  hass_state *s = (hass_state *)state;
  if (s && s->pending && (!hold_ms(api) || api->millis() - s->applied_at >= hold_ms(api))) rebuild(s, api);
  int w = api->width, h = api->height, top = api->top, m = MARGIN;
  const words *L = W_(api);
  if (!s || !s->nv) {
    int y = top + (h - top) / 3;
    char l[128], tr[128];
    const char *head = L->connecting, *lines[4] = {0, 0, 0, 0};
    int st = s ? s->conn : STICKY_HASS_FAILED;
    if (st == STICKY_HASS_OFF) head = L->not_set, lines[0] = L->setup[0], lines[1] = L->setup[1], lines[2] = L->setup[2], lines[3] = L->setup[3];
    else if (st == STICKY_HASS_FAILED) head = L->cant, lines[0] = s ? said(s->why, L, api, tr, sizeof tr) : 0, lines[2] = L->setup[0], lines[3] = L->setup[1];
    else if (st == STICKY_HASS_CONNECTING) lines[0] = s->why[0] ? said(s->why, L, api, tr, sizeof tr) : 0;
    else if (!s->ha.ready || !s->ha.have_states) head = L->loading;
    else {
      head = L->no_dash, lines[0] = L->no_dash_why[0], lines[1] = L->no_dash_why[1];
      if (s->ha.error[0]) lines[3] = s->ha.error;
    }
    centre_at(api, w / 2, y, STICKY_FONT_TITLE, "Home Assistant");
    fit(api, STICKY_FONT_BODY, head, w - 2 * m, l, sizeof l);
    centre_at(api, w / 2, y + 50, STICKY_FONT_BODY, l);
    int ly = y + 96;
    for (int k = 0; k < 4; k++) {
      if (k == 2) ly += 6;
      if (!lines[k] || !lines[k][0]) continue;
      // wrapped at spaces, not cut: the setup steps are read in full, in every language
      const char *p = lines[k];
      for (int part = 0; *p && part < 3; part++, ly += 24) {
        int n = 0, best = 0;
        while (p[n]) {
          int e = n;
          while (p[e] && p[e] != ' ') e++;
          if (e >= (int)sizeof l) break;
          copy(l, p, e + 1);
          if (api->text_width(STICKY_FONT_SMALL, l) > w - 2 * m) break;
          best = e, n = p[e] ? e + 1 : e;
        }
        if (!best || part == 2) {  // one word too long for the line, or the last line: cut as before
          fit(api, STICKY_FONT_SMALL, p, w - 2 * m, l, sizeof l);
          centre_at(api, w / 2, ly, STICKY_FONT_SMALL, l);
          ly += 24;
          break;
        }
        copy(l, p, best + 1);
        centre_at(api, w / 2, ly, STICKY_FONT_SMALL, l);
        p += best;
        while (*p == ' ') p++;
      }
    }
    return;
  }
  if (s->sheet) return draw_sheet(s, api);
  view *v = &s->v[s->sel];
  layout(s, api);
  // The title line: the view's name (with a mark when it opens the sheet), the dashboard's name and
  // when it was sent, and < 2/3 > with several views on this dashboard.
  char t[64], wt[48], ws[48], dn[48];
  int first, count = dash_views(s, s->sel, &first);
  int endx = w - m - (count > 1 ? PAGER - m + 8 : 0);
  int stale = when(api, v, wt, sizeof wt);  // "Not updated since...": said in the foot, where there's room for it
  fit(api, STICKY_FONT_SMALL, stale ? "" : wt, (endx - m) / 3, ws, sizeof ws);
  int sw = api->text_width(STICKY_FONT_SMALL, ws);
  dn[0] = 0;
  if (dash_count(s) > 1 && v->dash[0]) fit(api, STICKY_FONT_SMALL_BOLD, v->dash, (endx - m) / 3, dn, sizeof dn);
  int dw = dn[0] ? api->text_width(STICKY_FONT_SMALL_BOLD, dn) : 0;
  int mark = s->nv > 1 ? 22 : 0;
  int room = endx - m - sw - (dw ? dw + 14 : 0) - 12 - mark;
  const char *name = v->title[0] ? v->title : "Home Assistant";
  int tf = api->text_width(STICKY_FONT_TITLE, name) <= room ? STICKY_FONT_TITLE : STICKY_FONT_BOLD;
  fit(api, tf, name, room, t, sizeof t);
  api->text(m, top + 38, tf, STICKY_INK, t);
  if (mark && api->triangle) {  // tap the title for the sheet
    int tx = m + api->text_width(tf, t) + 8;
    api->triangle(tx, top + 22, tx + 14, top + 22, tx + 7, top + 30, STICKY_INK, 1);
  }
  right(api, endx, top + 34, STICKY_FONT_SMALL, STICKY_INK, ws);
  if (dw) right(api, endx - (sw ? sw + 14 : 0), top + 34, STICKY_FONT_SMALL_BOLD, STICKY_INK, dn);
  if (count > 1) {
    int y = top + 36, at = s->sel - first;
    api->format(t, sizeof t, "%d/%d", at + 1, count);
    if (at > 0) centre_at(api, w - PAGER + 28, y, STICKY_FONT_BOLD, "<");
    centre_at(api, w - PAGER / 2, y, STICKY_FONT_BODY, t);
    if (at < count - 1) centre_at(api, w - 28, y, STICKY_FONT_BOLD, ">");
  }
  api->line(m, top + 52, w - m, top + 52, STICKY_INK);
  if (!v->n) {
    fit(api, STICKY_FONT_BODY, L->nothing, w - 2 * m, t, sizeof t);
    centre_at(api, w / 2, top + (h - top) / 2, STICKY_FONT_BODY, t);
  }
  for (int i = 0; i < v->n; i++) {
    if (s->pg[i] != s->page) continue;
    const item *it = &v->it[i];
    int x = s->x[i], y = s->y[i], iw = s->w[i], ih = s->h[i];
    char line[160];
    if (it->type == IT_HEAD) {
      fit(api, STICKY_FONT_BOLD, it->name, iw, line, sizeof line);
      api->text(x, y + 28, STICKY_FONT_BOLD, STICKY_INK, line);
    } else if (it->type == IT_TEXT) {
      fit(api, STICKY_FONT_BODY, it->name, iw, line, sizeof line);
      api->text(x, y + 22, STICKY_FONT_BODY, STICKY_INK, line);
    } else {
      tile(api, it, x, y, iw, ih);
    }
  }
  // The foot: that it's out of date, this view's pages, and the cards left out.
  char foot[96];
  foot[0] = 0;
  int fx = m;
  if (stale) {
    fit(api, STICKY_FONT_SMALL_BOLD, wt, (w - 2 * m) / 2, foot, sizeof foot);
    api->text(fx, h - 8, STICKY_FONT_SMALL_BOLD, STICKY_INK, foot);
    fx += api->text_width(STICKY_FONT_SMALL_BOLD, foot) + 16;
  }
  if (s->pages > 1) {
    api->format(foot, sizeof foot, L->page, s->page + 1, s->pages);
    api->text(fx, h - 8, STICKY_FONT_SMALL, STICKY_INK, foot);
  }
  if (v->skipped) {
    if (v->skipped == 1) copy(foot, L->one_left_out, sizeof foot);
    else api->format(foot, sizeof foot, L->left_out, v->skipped);
    right(api, w - m, h - 8, STICKY_FONT_SMALL, STICKY_INK, foot);
  }
}

// ---------------------------------------------------------------- taps and events

static int pick(hass_state *s, const sticky_api *api, int to, int last_page) {
  if (to < 0 || to >= s->nv) return 0;
  s->sel = to, s->page = last_page ? 99 : 0, s->chosen = 1, s->sheet = 0;  // 99: layout() clamps it
  copy(s->want, s->v[to].chan, CHAN);
  if (api->save) api->save("view", s->v[to].chan, (uint32_t)len(s->v[to].chan));
  return 1;
}

// The next or last view on this dashboard; going back by UP lands on that view's last page.
static int to_view(hass_state *s, const sticky_api *api, int d, int last_page) {
  int first, count = dash_views(s, s->sel, &first), to = s->sel + d;
  if (to < first || to >= first + count) return 0;
  return pick(s, api, to, last_page && d < 0);
}

// UP / DOWN and swipes up and down: the view's pages, then the next or last view.
static int step(hass_state *s, const sticky_api *api, int d) {
  if (!s->nv) return 0;
  layout(s, api);
  int p = s->page + d;
  if (p >= 0 && p < s->pages) return s->page = p, 1;
  return to_view(s, api, d, 1);
}

static int open_sheet(hass_state *s) {
  if (s->nv < 2) return 0;
  return s->sheet = 1, s->hl = s->sel, 1;
}

static int hass_tap(void *state, const sticky_api *api, int x, int y) {
  hass_state *s = (hass_state *)state;
  if (s && s->pending) rebuild(s, api);  // being looked at: what's new, now
  if (!s || !s->nv) return 0;
  if (s->sheet) {
    sheet_layout(s, api);
    for (int k = 0; k < s->nrows; k++)
      if (s->rv[k] >= 0 && x >= s->rx[k] && x < s->rx[k] + s->rw[k] && y >= s->ry[k] && y < s->ry[k] + ROW_H)
        return pick(s, api, s->rv[k], 0);
    s->sheet = 0;  // anywhere else, "Close" among it
    return 1;
  }
  if (y >= api->top + HEAD) return 0;
  int first, count = dash_views(s, s->sel, &first);
  if (count > 1 && x >= api->width - PAGER) return to_view(s, api, x < api->width - PAGER / 2 ? -1 : 1, 0);
  return open_sheet(s);
}

static int hass_event(void *state, const sticky_api *api, const sticky_event *e) {
  hass_state *s = (hass_state *)state;
  if (!s || !e) return STICKY_IGNORED;
  if (s->pending && e->type != STICKY_EV_HASS) rebuild(s, api);  // being looked at: what's new, now
  if (s->sheet && (e->type == STICKY_EV_MOVE || e->type == STICKY_EV_OK || e->type == STICKY_EV_SWIPE)) {
    if (e->type == STICKY_EV_OK) return pick(s, api, s->hl, 0), STICKY_REDRAW;
    if (e->type == STICKY_EV_SWIPE) return s->sheet = 0, STICKY_REDRAW;
    int to = s->hl + (e->a < 0 ? -1 : 1);
    if (to < 0 || to >= s->nv) return STICKY_IGNORED;
    return s->hl = to, STICKY_REDRAW;
  }
  if (e->type == STICKY_EV_OK) return open_sheet(s) ? STICKY_REDRAW : STICKY_IGNORED;
  if (e->type == STICKY_EV_MOVE) return step(s, api, e->a < 0 ? -1 : 1) ? STICKY_REDRAW : STICKY_IGNORED;
  if (e->type == STICKY_EV_SWIPE) {
    int dx = e->a < 0 ? -e->a : e->a, dy = e->b < 0 ? -e->b : e->b;
    if (dx > dy && dx >= 60) return to_view(s, api, e->a < 0 ? 1 : -1, 0) ? STICKY_REDRAW : STICKY_IGNORED;
    if (dy > dx && dy >= 60) return step(s, api, e->b < 0 ? 1 : -1) ? STICKY_REDRAW : STICKY_IGNORED;
    return STICKY_IGNORED;
  }
  if (e->type != STICKY_EV_HASS) return STICKY_IGNORED;
  if (e->a == -1) return connection(s, api) ? STICKY_REDRAW : STICKY_HANDLED;
  if (e->a != 0 || !e->text) return STICKY_IGNORED;
  int was_ready = s->ha.ready && s->ha.have_states;
  int r = ha_message(&s->ha, e->text, e->b > 0 ? (uint32_t)e->b : (uint32_t)len(e->text));
  if (!r && was_ready == (s->ha.ready && s->ha.have_states)) return STICKY_HANDLED;
  if (r == HA_STATES && was_ready && may_wait(s, api)) return s->pending = 1, STICKY_HANDLED;  // the next draw (the clock's minute) takes them in
  int changed = rebuild(s, api);
  if (!s->nv && s->ha.ready && s->ha.have_states && !was_ready) changed = 1;  // "no dashboard" instead of "loading"
  return changed ? STICKY_REDRAW : STICKY_HANDLED;
}

static void hass_close(void *state, const sticky_api *api) {
  hass_state *s = (hass_state *)state;
  if (!s) return;
  ha_free(&s->ha);
  api->free(s);
}

static const sticky_app hass = {5, sizeof(sticky_app), hass_open, hass_draw, hass_tap, hass_close, hass_event};
STICKY_APP(hass)
