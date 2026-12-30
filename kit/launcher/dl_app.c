// The program around the game: settings file, window and fullscreen, the main loop (one game frame
// at the game's rate), sound output, keyboard and controller, the picture with its filters, menu
// sounds and the command line (--ui-audit DIR, --gpu-check DIR, --nomouse, --ini FILE).
#include "dl_int.h"
#include <math.h>
#include <mmsystem.h>
#include <dwmapi.h>
#include <time.h>
#ifndef _WIN32
#include <sys/utsname.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <fcntl.h>
#include <errno.h>
#include <unistd.h>
#include <dlfcn.h>
#include <dirent.h>
#include <fnmatch.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
extern char **environ;
#endif

DlCfg dl_cfg = {.ui_lang = 2, .volume = 10, .menu_sound = 1, .gpu = 1, .turbo = 0, .pause_menu = 1, .bg_pause = 1, .rumble = 1};
HWND dl_hwnd;
char dl_base_dir[MAX_PATH];
const DlGame *dl_game;
u32 *dl_pic;
int dl_pic_w, dl_pic_h, dl_pic_scale = 1;
double dl_pic_aspect;
bool dl_started, dl_running = true, dl_no_mouse;
const char *dl_audit_dir;
static const char *gpu_check_dir;
static int bench_secs; // --bench N: N seconds of play, then the frame rate and the sound's gaps
bool dl_start_done;
static bool play_now;  // --play: straight into the game, without the setup screen
static bool direct;    // --direct (3.11, the game's second program, launcher/direct/): as "Play" at once, the
                       // session first; a game outside DarkLauncher played, then the program closed
static bool relaunch;  // dl_relaunch: started again once closed
static void game_quit(bool check);
static void rec_begin(const DlInput *in); // (3.20, recording play)
static void rec_end(void);
static void rec_close(const char *why);
static bool rec_start(void);
static void rec_mouse(bool inside, double x, double y, unsigned buttons, int wheel);
static bool dl_mouse_now(double *x, double *y, unsigned *buttons, int *wheel);
static const char *rec_path, *replay_path, *hashes_path; // --record, --replay, --frame-hashes (3.20)
static long long monkey_seed = -1;                       // --monkey
static bool rec_open, rec_header, rec_ahead; // recording; its header written; frames ran ahead (the picture kept is one of them)
static int monkey_secs = 60, monkey_still = 30;
typedef struct {
  DlInput in[2];
  float mx, my;           // the mouse as dl_mouse answered (DlGame.mouse_in_game)
  uint32_t mbuttons;
  int32_t mwheel;
  uint8_t minside, digit; // dl_mouse said true; a digit key given before the frame (0 none)
  uint8_t pad[2];
} RecFrame;
static const RecFrame *rec_given; // replaying (or the monkey): this frame's mouse
bool dl_over;          // the menus over the game (dl_over_start): the window, the picture and the loop are the game's
bool dl_no_fade;        // --gpu-check: no soft change of page
bool dl_present_latest; // DlGame.pace_by_game in play: the swap chain shows the newest picture without waiting (dl_gpu.c)
// where the program started again goes ("<settings file>.relaunch"): "play", the setup screen's place
// (dl_menu_where), or "" (as any start)
static char relaunch_where[256];

void dl_relaunch(void) {
  if (!relaunch) dl_menu_where(relaunch_where, sizeof relaunch_where);
  relaunch = true;
  dl_running = false;
}

static bool first_start; // no settings file yet: the first start's pages

// Started again after the game file was chosen (Android): to the first start's pages if they were not
// shown yet (the settings file is written when this run ends), or as an ordinary start.
void dl_relaunch_start(void) {
  snprintf(relaunch_where, sizeof relaunch_where, "%s", first_start ? "welcome" : "");
  relaunch = true;
  dl_running = false;
}

// ---- the player's files through the system's picker (dl.h: Android only)
#ifdef __ANDROID__
static void (*pick_done)(int result, const char *dest);
static char pick_dest[MAX_PATH];
#endif

bool dl_pick_files(int kind, const char *dest, void (*done)(int result, const char *dest)) {
#ifdef __ANDROID__
  if (pick_done || kind < DL_PICK_FILE || kind > DL_PICK_SAVE || !dest) return false; // (DL_PICK_SAVE: DarkLauncher's own, 3.10)
  char dir[MAX_PATH];
  GetModuleFileNameA(NULL, dir, MAX_PATH);
  char *cut = strrchr(dir, DL_SEPC);
  if (cut) cut[1] = 0;
  else dir[0] = 0;
  snprintf(pick_dest, sizeof pick_dest, "%s%s", dir, dest);
  if (!dl_win32_pick(kind, pick_dest)) return false;
  pick_done = done;
  return true;
#else
  (void)kind, (void)dest, (void)done;
  return false;
#endif
}

void dl_pick_follow(void) {
#ifdef __ANDROID__
  static int told_mb = -1;
  if (!pick_done) return;
  long long bytes;
  int s = dl_win32_pick_state(&bytes);
  int mb = (int)(bytes >> 20);
  if (s == 2) { // the picker, then the copy: how much, once a megabyte more is there
    if (bytes > 0 && mb != told_mb) { told_mb = mb; dl_notef(TX(T_PICK_COPYING), mb); }
    return;
  }
  void (*done)(int, const char *) = pick_done;
  pick_done = NULL;
  told_mb = -1;
  if (s == DL_PICK_FAILED) dl_note(TX(T_PICK_FAIL));
  if (done) done(s == 3 ? DL_PICK_FAILED : s, pick_dest);
#endif
}

// ---------------------------------------------------------------- settings file
// Each value: its name in the file, its limits, its default, and what "Defaults" does with it
// (0: kept, as the language and the window's place; 1: a picture setting; 2: any other).
typedef struct { const char *name; int *value; int lo, hi, def, group; } Setting;
static Setting settings[160];
static int setting_n;
static char ini_path[MAX_PATH];

static void add_setting(const char *name, int *value, int lo, int hi, int group) {
  if (setting_n >= (int)(sizeof settings / sizeof settings[0])) return;
  settings[setting_n++] = (Setting){name, value, lo, hi, *value, group};
}

void dl_setting(const char *name, int *value, int lo, int hi, bool keep) { add_setting(name, value, lo, hi, keep ? 0 : 2); }

static void settings_load(void) {
  FILE *f = fopen(ini_path, "r");
  first_start = !f;
  if (!f) return;
  char line[160], name[96];
  int v;
  while (fgets(line, sizeof line, f)) {
    if (sscanf(line, " %95[^= ] = %d", name, &v) != 2) continue;
    for (int k = 0; k < setting_n; k++)
      if (!strcmp(name, settings[k].name) && v >= settings[k].lo && v <= settings[k].hi) *settings[k].value = v;
  }
  fclose(f);
}

static int saved[160]; // the values as last written

// Safe mode: the values the player had when the run started, and the ones safe mode put instead.
// A value still the forced one is written as the player's.
bool dl_safe;
static int safe_orig[160], safe_forced[160];

static bool full_forced; // full screen by console mode, not by the player: written as off
static void settings_save(void) {
  FILE *f = fopen(ini_path, "w");
  if (!f) return;
  for (int k = 0; k < setting_n; k++) {
    int v = *settings[k].value;
    int put = dl_safe && v == safe_forced[k] ? safe_orig[k] : v;
    if (settings[k].value == &dl_cfg.fullscreen && full_forced) put = 0; // full screen by console mode only
    fprintf(f, "%s=%d\n", settings[k].name, put);
    saved[k] = v;
  }
  fclose(f);
}

// Once a second while the program runs: a setting that changed is written at once, so that nothing
// is lost if the program does not close normally.
static void settings_follow(void) {
  static DWORD at;
  DWORD t = GetTickCount();
  if (t - at < 1000) return;
  at = t;
  for (int k = 0; k < setting_n; k++)
    if (saved[k] != *settings[k].value) { settings_save(); return; }
}

// ---------------------------------------------------------------- time played (3.10)
// Counted by DarkLauncher while the game is played (not in the menus nor the pause menu, not while it waits
// behind another window), in seconds in the settings file ("play_time"), moved there once a minute of play
// and when play stops, so that the file is not written every second. A game that counts its own
// (DlGame.play_seconds) is told instead.
static int play_time, play_ms;

static void play_time_follow(bool playing) {
  static DWORD last;
  DWORD t = GetTickCount();
  if (playing && last && t - last < 1000) play_ms += (int)(t - last);
  last = t;
  if (play_ms >= 60000 || (!playing && play_ms >= 1000)) {
    if (play_time < 0x7FFFFFFF - play_ms / 1000) play_time += play_ms / 1000;
    play_ms %= 1000;
  }
}

void dl_play_time_set(int secs) { play_time = secs < 0 ? 0 : secs, play_ms = 0; }

int dl_play_total(void) {
  if (dl_game->play_seconds) return dl_game->play_seconds();
  return play_time + play_ms / 1000;
}

// ---------------------------------------------------------------- safe mode
// While the program runs, "<settings file>.running" holds its process id; it is removed when the
// program closes normally. Found at start while no such program runs, it says the last run ended
// otherwise (a crash, a driver, the power...): this run starts in safe mode.
static char run_mark[MAX_PATH];

static bool same_program_runs(DWORD pid) {
  HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!h) return false;
  wchar_t a[MAX_PATH], b[MAX_PATH];
  DWORD n = MAX_PATH, code = 0;
  bool same = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE && QueryFullProcessImageNameW(h, 0, a, &n) &&
              GetModuleFileNameW(NULL, b, MAX_PATH) && !lstrcmpiW(a, b);
  CloseHandle(h);
  return same;
}

static bool last_run_failed(void) {
  snprintf(run_mark, sizeof run_mark, "%s.running", ini_path);
  FILE *f = fopen(run_mark, "r");
  if (!f) return false;
  unsigned long pid = 0;
  int got = fscanf(f, "%lu", &pid);
  fclose(f);
  return !(got == 1 && pid != GetCurrentProcessId() && same_program_runs((DWORD)pid)); // another copy running: no crash
}

// The marker also says, every ten seconds, where the player is (and the game's line, DlGame.report);
// an error that ends the program adds itself to it. The next run writes the crash report from it.
static time_t run_started;

static void now_text(char *out, int n, time_t t) {
  struct tm tm;
#ifdef _WIN32
  localtime_s(&tm, &t);
#else
  localtime_r(&t, &tm);
#endif
  strftime(out, (size_t)n, "%Y-%m-%d %H:%M:%S", &tm);
}

static void run_mark_write(void) {
  FILE *f = fopen(run_mark, "w");
  if (!f) return;
  if (!run_started) run_started = time(NULL);
  char started[32], seen[32], game_line[200] = "";
  now_text(started, sizeof started, run_started);
  now_text(seen, sizeof seen, time(NULL));
  if (dl_game->report && dl_start_done) dl_game->report(game_line, sizeof game_line - 1);
  game_line[sizeof game_line - 1] = 0;
  for (char *c = game_line; *c; c++)
    if (*c == '\n' || *c == '\r') *c = ' ';
  const char *where = dl_mode == M_GAME ? "playing" : dl_mode == M_PAUSE ? "pause menu" : dl_mode == M_PAGE ? "setup screen, a page" : "setup screen";
  char page[24] = "";
  if (dl_mode == M_PAGE) snprintf(page, sizeof page, " %d", dl_cur);
  fprintf(f, "%lu\nstarted %s\nlast seen %s\nwhere %s%s%s\nplayed this run %ld s\ngame %s\n", (unsigned long)GetCurrentProcessId(), started, seen,
          where, page, dl_started ? "" : ", game not started yet", (long)(time(NULL) - run_started), game_line);
  fclose(f);
}

// An error that ends the program: what and where, added to the marker; then the filter that was there
// before (the game's, if it set one), or what Windows does as usual. The line is written without the C
// library's heap or its FILE locks: the error may have come from inside them.
static LPTOP_LEVEL_EXCEPTION_FILTER crash_before;
static LONG WINAPI crash_filter(EXCEPTION_POINTERS *ep) {
  if (ep && ep->ExceptionRecord) {
    void *at = ep->ExceptionRecord->ExceptionAddress;
    HMODULE m = NULL;
    char mod[MAX_PATH] = "?", line[MAX_PATH + 64];
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (const char *)at, &m) && m)
      GetModuleFileNameA(m, mod, sizeof mod);
    const char *leaf = strrchr(mod, DL_SEPC);
#ifdef _WIN32
    const char *eol = "\r\n"; // as the rest of the marker, written as text
#else
    const char *eol = "\n";
#endif
    int n = snprintf(line, sizeof line, "error 0x%08lX at %s+0x%llX%s", (unsigned long)ep->ExceptionRecord->ExceptionCode, leaf ? leaf + 1 : mod,
                     (unsigned long long)((uintptr_t)at - (uintptr_t)m), eol);
    if (n >= (int)sizeof line) n = (int)sizeof line - 1;
#ifdef _WIN32
    HANDLE h = CreateFileA(run_mark, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) {
      DWORD done;
      if (n > 0) WriteFile(h, line, (DWORD)n, &done, NULL);
      CloseHandle(h);
    }
#else
    int fd = open(run_mark, O_WRONLY | O_APPEND);
    if (fd >= 0) {
      if (n > 0 && write(fd, line, (size_t)n) < 0) {}
      close(fd);
    }
#endif
  }
  return crash_before ? crash_before(ep) : EXCEPTION_CONTINUE_SEARCH;
}

// ---- the crash report: "<settings file>.crash.txt", written at the start of the run after one that
// did not close normally, from the marker it left
static char report_path[MAX_PATH], *report_text;

const char *dl_report_file(void) { return report_path; }

static const char *error_name(unsigned long code) {
  switch (code) {
    case 0xC0000005: return "access violation";
    case 0xC000001D: return "illegal instruction";
    case 0xC0000094: return "integer division by zero";
    case 0xC00000FD: return "stack overflow";
    case 0xC0000409: return "stack buffer overrun";
    case 0x40000015: return "aborted";
    default: return "";
  }
}

static void report_write(void) {
  size_t cap = 65536, n = 0;
  char *out = malloc(cap);
  if (!out) return;
  #define ADD(...) do { int w_ = snprintf(out + n, cap - n, __VA_ARGS__); if (w_ > 0) n += (size_t)w_ < cap - n ? (size_t)w_ : cap - n - 1; } while (0)
  char now[32], line[512];
  now_text(now, sizeof now, time(NULL));
  ADD("%s (%s): crash report\nDarkLauncher " DL_VERSION "\nWritten %s\n", PROJECT_NAME, GAME_NAME, now);
#ifdef _WIN32
  typedef LONG(WINAPI * RtlGetVersionFn)(OSVERSIONINFOW *);
  RtlGetVersionFn rtl = (RtlGetVersionFn)(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
  OSVERSIONINFOW v = {sizeof v};
  if (rtl && !rtl(&v)) ADD("Windows %lu.%lu build %lu\n", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
#else
  struct utsname u;
  if (!uname(&u)) ADD("%s %s %s\n", u.sysname, u.release, u.machine);
#endif
  ADD("\nThe last run:\n");
  bool error = false;
  FILE *f = fopen(run_mark, "r");
  if (f) {
    bool first = true;
    while (fgets(line, sizeof line, f)) {
      if (first) { first = false; continue; } // its process id
      unsigned long code;
      if (sscanf(line, "error 0x%lX", &code) == 1) {
        error = true;
        line[strcspn(line, "\r\n")] = 0;
        ADD("  %s (%s)\n", line, error_name(code));
      } else ADD("  %s", line);
    }
    fclose(f);
  }
  if (!error)
    ADD("  no error was recorded: the program was ended from outside (the system, a driver, the power, closed by force...),\n"
        "  or by the game's own error handler, which did not hand the error on to DarkLauncher\n");
  ADD("\nSettings (%s):\n", ini_path);
  f = fopen(ini_path, "r");
  if (f) {
    while (fgets(line, sizeof line, f)) ADD("  %s", line);
    fclose(f);
  }
  #undef ADD
  snprintf(report_path, sizeof report_path, "%s.crash.txt", ini_path);
  f = fopen(report_path, "wb");
  if (f) { fwrite(out, 1, n, f); fclose(f); }
  free(report_text);
  report_text = out;
}

// "Copy the crash report": into the clipboard, as text.
void dl_report_copy(void) {
  if (!report_text) return;
  int wn = MultiByteToWideChar(CP_UTF8, 0, report_text, -1, NULL, 0);
  HANDLE h = wn > 0 ? GlobalAlloc(GMEM_MOVEABLE, (size_t)wn * sizeof(wchar_t)) : NULL;
  wchar_t *w = h ? GlobalLock(h) : NULL;
  if (!w) return;
  MultiByteToWideChar(CP_UTF8, 0, report_text, -1, w, wn);
  GlobalUnlock(h);
  if (OpenClipboard(dl_hwnd)) {
    EmptyClipboard();
    SetClipboardData(CF_UNICODETEXT, h);
    CloseClipboard();
    dl_note(TX(T_M_REPORT));
  }
}

static void run_mark_clear(void) { if (run_mark[0]) DeleteFileA(run_mark); }

static void safe_start(void) {
  for (int k = 0; k < setting_n; k++) safe_orig[k] = *settings[k].value;
  dl_cfg.gpu = 0;
  dl_cfg.hdr = 0;
  dl_cfg.crt = 0;
  dl_cfg.vsync = 0;
  dl_cfg.fullscreen = 0;
  if (dl_game->safe_mode) dl_game->safe_mode();
  for (int k = 0; k < setting_n; k++) safe_forced[k] = *settings[k].value;
  dl_safe = true;
}

void dl_settings_sibling(char *out, const char *ext) {
  snprintf(out, MAX_PATH, "%s", ini_path);
  char *dot = strrchr(out, '.'), *slash = strrchr(out, DL_SEPC);
  if (dot && (!slash || dot > slash)) *dot = 0;
  size_t n = strlen(out);
  snprintf(out + n, MAX_PATH - n, "%s", ext);
}

void dl_safe_restart(void) {
  for (int k = 0; k < setting_n; k++) *settings[k].value = safe_orig[k];
  dl_safe = false;
  dl_relaunch();
  relaunch_where[0] = 0; // a normal start, not back to this page
}

void dl_defaults(bool picture_only) {
  int gpu = dl_cfg.gpu;
  for (int k = 0; k < setting_n; k++)
    if (settings[k].group == 1 || (!picture_only && settings[k].group == 2)) *settings[k].value = settings[k].def;
  if (dl_cfg.gpu != gpu) dl_gpu_restart();
  dl_gpu_follow(true);
  dl_dirty = true;
}

// The languages of the game's texts (DlGame.langs; 0: the six before Italian).
bool dl_lang_ok(int lang) {
  unsigned langs = dl_game ? dl_game->langs & DL_LANGS_ALL : 0;
  if (!langs) langs = (1u << DL_LANG_IT) - 1;
  return lang >= 0 && lang < DL_LANGS && (langs >> lang & 1);
}

// The language of Windows, until the settings file says otherwise.
int dl_lang_default(void) {
  int lang;
  switch (GetUserDefaultUILanguage() & 0x3FF) {
    case 0x11: lang = DL_LANG_JP; break;
    case 0x0C: lang = DL_LANG_FR; break;
    case 0x0A: lang = DL_LANG_ES; break;
    case 0x16: lang = DL_LANG_BR; break;
    case 0x07: lang = DL_LANG_DE; break;
    case 0x10: lang = DL_LANG_IT; break;
    case 0x04: lang = DL_LANG_ZH; break; // Traditional Chinese too: closer than English
    case 0x12: lang = DL_LANG_KO; break;
    default: lang = DL_LANG_EN; break;
  }
  if (!dl_lang_ok(lang)) lang = DL_LANG_EN;
  for (int k = 0; !dl_lang_ok(lang) && k < DL_LANGS; k++) lang = k; // a game without English
  return lang;
}

// The face of the setup screen's texts in a language that Verdana and the theme's faces do not write
// (NULL in the others): Windows' own for it (on Linux, dl_gdi.c's Noto Sans CJK).
const wchar_t *dl_lang_face(void) {
  switch (dl_cfg.ui_lang) {
    case DL_LANG_JP: return L"Yu Gothic UI";
    case DL_LANG_ZH: return L"Microsoft YaHei UI";
    case DL_LANG_KO: return L"Malgun Gothic";
  }
  return NULL;
}

// ---------------------------------------------------------------- picture
static u32 *scan_buf, *cvd_buf;

// The colour-blind filter (dl_cfg.cvd; the same as cvd_fix in dl_gpu.c): what the eye sees is worked
// out (Machado's matrices), and what it misses is moved into the colours it does see.
static void cvd_apply(const u32 *src, u32 *dst, size_t n, int kind) {
  static const double sim[3][9] = {
      {0.152286, 1.052583, -0.204868, 0.114503, 0.786281, 0.099216, -0.003882, -0.048116, 1.051998},
      {0.367322, 0.860646, -0.227968, 0.280085, 0.672501, 0.047413, -0.011820, 0.042940, 0.968881},
      {1.255528, -0.076749, -0.178779, -0.078411, 0.930809, 0.147602, 0.004733, 0.691367, 0.303900}};
  const double *m = sim[kind - 1];
  for (size_t i = 0; i < n; i++) {
    u32 p = src[i];
    double c[3] = {(p >> 16 & 255) / 255.0, (p >> 8 & 255) / 255.0, (p & 255) / 255.0}, e[3], o[3];
    for (int k = 0; k < 3; k++) e[k] = c[k] - (m[k * 3] * c[0] + m[k * 3 + 1] * c[1] + m[k * 3 + 2] * c[2]);
    if (kind < 3) { o[0] = c[0]; o[1] = c[1] + 0.7 * e[0] + e[1]; o[2] = c[2] + 0.7 * e[0] + e[2]; }
    else { o[0] = c[0] + e[0] + 0.7 * e[2]; o[1] = c[1] + e[1] + 0.7 * e[2]; o[2] = c[2]; }
    u32 q = 0;
    for (int k = 0; k < 3; k++) { int v = (int)(o[k] * 255 + 0.5); q = q << 8 | (u32)(v < 0 ? 0 : v > 255 ? 255 : v); }
    dst[i] = q;
  }
}
int dl_fps_shown;

void dl_fit(int cw, int ch, bool integer, int *w, int *h) {
  int gh = dl_pic_h;
  double a = dl_pic_aspect;
  int sw = cw, sh = (int)(cw / a);
  if (sh > ch) { sh = ch; sw = (int)(ch * a); }
  if (integer && sh >= gh) {
    sh = sh / gh * gh;
    sw = (int)(sh * a);
  }
  *w = sw;
  *h = sh;
}

unsigned dl_hides(void) {
  if (!dl_game) return 0;
  return dl_game->hide | (dl_game->look == DL_LOOK_MODERN ? DL_HIDE_CRT | DL_HIDE_SCANLINES : 0) | (dl_game->pace_by_game ? DL_HIDE_TURBO : 0); // a game's own pace: no fast forward
}
int dl_crt(void) { return dl_hides() & DL_HIDE_CRT ? 0 : dl_cfg.crt; }
int dl_scanlines(void) { return dl_hides() & DL_HIDE_SCANLINES ? 0 : dl_cfg.scanlines; }
int dl_filter(void) { return dl_cfg.smooth == 3 && dl_game && dl_game->xbr_mask ? 4 : dl_cfg.smooth; }

// The game's picture into a rectangle, with the filter and the scanlines; the frame rate on top.
void dl_blit(HDC dc, int x, int y, int w, int h) {
  if (w <= 0 || h <= 0 || !dl_pic) return;
  int gw = dl_pic_w, gh = dl_pic_h, sh = gh;
  const u32 *src = dl_pic;
  if (dl_scanlines()) {
    // each line three times, the third one darker
    u32 keep = (u32)(256 - dl_scanlines() * 48);
    for (int yy = 0; yy < gh; yy++) {
      const u32 *row = &dl_pic[(size_t)yy * gw];
      u32 *o = &scan_buf[(size_t)yy * 3 * gw];
      memcpy(o, row, (size_t)gw * 4);
      memcpy(o + gw, row, (size_t)gw * 4);
      for (int xx = 0; xx < gw; xx++) {
        u32 c = row[xx];
        o[2 * gw + xx] = ((((c >> 16) & 255) * keep >> 8) << 16) | ((((c >> 8) & 255) * keep >> 8) << 8) | ((c & 255) * keep >> 8);
      }
    }
    src = scan_buf;
    sh = gh * 3;
  }
  if (dl_cfg.cvd > 0 && dl_cfg.cvd < 4 && cvd_buf) {
    cvd_apply(src, cvd_buf, (size_t)gw * sh, dl_cfg.cvd);
    src = cvd_buf;
  }
  BITMAPINFO bi = {0};
  bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bi.bmiHeader.biWidth = gw;
  bi.bmiHeader.biHeight = -sh;
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 32;
  if (dl_cfg.smooth) { SetStretchBltMode(dc, HALFTONE); SetBrushOrgEx(dc, 0, 0, NULL); }
  else SetStretchBltMode(dc, COLORONCOLOR);
  StretchDIBits(dc, x, y, w, h, 0, 0, gw, sh, src, &bi, DIB_RGB_COLORS, SRCCOPY);
  if (dl_cfg.show_fps) dl_draw_fps(dc, x, y, h);
}

// The frame rate over the game (show_fps 1), or the detailed counter (2, 3.10): the frame rate, the
// slowest picture of the last second and the sound waiting, made again once a second (dl_fps_serial).
int dl_fps_serial, dl_perf_worst, dl_perf_sound = -1;
static int perf_worst_now;

static HFONT fps_font(int h, int *fh_out) {
  static HFONT f;
  static int fh, lang = -1;
  int want = h / 24 < 10 ? 10 : h / 24;
  if (want != fh || lang != dl_cfg.ui_lang) { if (f) DeleteObject(f); fh = want; lang = dl_cfg.ui_lang; f = CreateFontW(-fh, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, dl_lang_face() ? dl_lang_face() : L"Verdana"); }
  *fh_out = fh;
  return f;
}

static int fps_lines(wchar_t t[3][64]) {
  wsprintfW(t[0], L"%d FPS", dl_fps_shown);
  if (dl_cfg.show_fps < 2) return 1;
  _snwprintf(t[1], 63, TX(T_PERF_WORST), dl_perf_worst);
  t[1][63] = 0;
  if (dl_perf_sound < 0) return 2;
  _snwprintf(t[2], 63, TX(T_PERF_SOUND), dl_perf_sound);
  t[2][63] = 0;
  return 3;
}

void dl_fps_box(HDC dc, int h, int *w, int *bh) {
  int fh;
  HFONT f = fps_font(h, &fh);
  if (dl_cfg.show_fps < 2) { *w = fh * 6, *bh = fh * 2; return; } // as before 3.10
  wchar_t t[3][64];
  int n = fps_lines(t), wide = 0;
  HGDIOBJ of = SelectObject(dc, f);
  for (int k = 0; k < n; k++) {
    SIZE sz;
    GetTextExtentPoint32W(dc, t[k], lstrlenW(t[k]), &sz);
    if (sz.cx > wide) wide = sz.cx;
  }
  SelectObject(dc, of);
  *w = wide + fh * 2;
  *bh = fh * (n * 5 + 2) / 4 + fh / 2;
}

void dl_draw_fps(HDC dc, int x, int y, int h) {
  int fh;
  HFONT f = fps_font(h, &fh);
  wchar_t t[3][64];
  int n = fps_lines(t);
  HGDIOBJ of = SelectObject(dc, f);
  SetBkMode(dc, TRANSPARENT);
  SetTextAlign(dc, TA_LEFT | TA_TOP);
  for (int k = 0; k < n; k++) {
    int ty = y + fh / 3 + k * fh * 5 / 4;
    SetTextColor(dc, RGB(0, 0, 0));
    TextOutW(dc, x + fh / 2 + 1, ty + 1, t[k], lstrlenW(t[k]));
    SetTextColor(dc, RGB(255, 255, 120));
    TextOutW(dc, x + fh / 2, ty, t[k], lstrlenW(t[k]));
  }
  SelectObject(dc, of);
}

void dl_picture_size(int w, int h, double aspect) {
  if (w < 1 || h < 1 || w > dl_game->width || h > dl_game->height) return;
  if (aspect <= 0) aspect = (double)w / h;
  if (w != dl_pic_w || h != dl_pic_h || aspect != dl_pic_aspect) dl_dirty = true; // the preview's place changes
  dl_pic_w = w;
  dl_pic_h = h;
  dl_pic_aspect = aspect;
}

// The game's pictures over its own (DlGame.overlays), colours multiplied by their opacity. Each one's
// bitmap is kept while its DlOverlay.serial (3.41) says its pixels are the same.
static DlOverlay ov_drawn[DL_MAX_OVERLAYS]; // the last ones drawn
static int overlays_drawn;                  // how many
static HBITMAP ov_bmp[DL_MAX_OVERLAYS];     // and their bitmaps, kept
static int overlays_get(int x, int y, int w, int h, DlOverlay *ov) {
  memset(ov, 0, DL_MAX_OVERLAYS * sizeof *ov);
  int n = dl_game->overlays ? dl_game->overlays(x, y, w, h, ov, DL_MAX_OVERLAYS) : 0;
  return n < 0 ? 0 : n > DL_MAX_OVERLAYS ? DL_MAX_OVERLAYS : n;
}
void dl_draw_overlays(HDC dc, int x, int y, int w, int h) {
  DlOverlay ov[DL_MAX_OVERLAYS];
  int n = overlays_get(x, y, w, h, ov);
  for (int k = 0; k < n; k++) {
    const DlOverlay *o = &ov[k], *was = &ov_drawn[k];
    if (!o->pixels || o->w <= 0 || o->h <= 0) continue;
    bool same = o->serial && was->serial == o->serial && was->pixels == o->pixels && was->w == o->w && was->h == o->h && k < overlays_drawn && ov_bmp[k];
    if (!same) {
      if (ov_bmp[k]) DeleteObject(ov_bmp[k]);
      BITMAPINFO bi = {{sizeof(BITMAPINFOHEADER), o->w, -o->h, 1, 32}};
      void *bits = NULL;
      ov_bmp[k] = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
      if (ov_bmp[k] && bits) memcpy(bits, o->pixels, (size_t)o->w * o->h * 4);
      else if (ov_bmp[k]) DeleteObject(ov_bmp[k]), ov_bmp[k] = NULL;
    }
    if (!ov_bmp[k]) continue;
    HDC src = CreateCompatibleDC(dc);
    HGDIOBJ old = SelectObject(src, ov_bmp[k]);
    BLENDFUNCTION bf = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    AlphaBlend(dc, o->x, o->y, o->w, o->h, src, 0, 0, o->w, o->h, bf);
    SelectObject(src, old);
    DeleteDC(src);
  }
  memcpy(ov_drawn, ov, sizeof ov_drawn);
  overlays_drawn = n;
}

// The overlays the game would give now are the ones drawn last, each with a serial (3.41): the window
// need not be drawn again for them.
static bool overlays_same(int x, int y, int w, int h) {
  if (!overlays_drawn) return true;
  for (int k = 0; k < overlays_drawn; k++)
    if (ov_drawn[k].pixels && !ov_drawn[k].serial) return false;
  DlOverlay ov[DL_MAX_OVERLAYS];
  if (overlays_get(x, y, w, h, ov) != overlays_drawn) return false;
  for (int k = 0; k < overlays_drawn; k++) {
    const DlOverlay *a = &ov[k], *b = &ov_drawn[k];
    if (a->pixels != b->pixels || a->x != b->x || a->y != b->y || a->w != b->w || a->h != b->h || a->serial != b->serial) return false;
  }
  return true;
}

int dl_screen_hz(void) {
  static DWORD at;
  static int hz;
  DWORD t = GetTickCount();
  if (hz && t - at < 2000) return hz;
  at = t;
  hz = 60;
  MONITORINFOEXW mi = {.cbSize = sizeof mi};
  DEVMODEW dm = {.dmSize = sizeof dm};
  if (GetMonitorInfoW(MonitorFromWindow(dl_hwnd, MONITOR_DEFAULTTOPRIMARY), (MONITORINFO *)&mi) &&
      EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1)
    hz = (int)dm.dmDisplayFrequency;
  return hz;
}

void dl_picture_scale(int s) { dl_pic_scale = s < 1 ? 1 : s; }

// The game alone in the window, black around it.
static void present(HDC dc) {
  RECT rc;
  GetClientRect(dl_hwnd, &rc);
  int cw = rc.right, ch = rc.bottom, w, h;
  dl_fit(cw, ch, dl_cfg.integer_scale, &w, &h);
  int ox = (cw - w) / 2, oy = (ch - h) / 2;
  dl_blit(dc, ox, oy, w, h);
  dl_draw_overlays(dc, ox, oy, w, h);
  int fh = h / 22 < 14 ? 14 : h / 22;
  dl_draw_note(dc, ox + fh, oy + h - fh * 5 / 2, h);
  if (dl_toast_now()) { // an achievement just unlocked, at the top right
    int tw, tb, m = h / 30;
    dl_toast_size(dc, h, &tw, &tb);
    dl_draw_toast(dc, ox + w - tw - m, oy + m, h);
  }
  HBRUSH black = GetStockObject(BLACK_BRUSH);
  if (ox > 0) { RECT l = {0, 0, ox, ch}, r = {ox + w, 0, cw, ch}; FillRect(dc, &l, black); FillRect(dc, &r, black); }
  if (oy > 0) { RECT t = {0, 0, cw, oy}, b = {0, oy + h, cw, ch}; FillRect(dc, &t, black); FillRect(dc, &b, black); }
#ifdef __ANDROID__
  if (dl_touch_pad_shown()) dl_touch_pad_draw(dc, cw, ch); // the pad on the touch screen (3.10)
#endif
}

// In play through GDI: false when the window already shows what present() would draw (the same picture,
// dl_picture_same, at the same size, nothing over it that changes), so that it is not drawn again (2.98:
// on a weak computer the stretched copy is DarkLauncher's largest cost). The window's own repaints go
// through WM_PAINT; present_stale: something else was shown since (the menus, the graphics card).
static bool present_stale = true;
static bool present_needed(void) {
  static u32 serial;
  static int fps = -1, cw, ch;
  static bool over;
  static double aspect;
  RECT rc;
  GetClientRect(dl_hwnd, &rc);
  int fw, fh;
  dl_fit(rc.right, rc.bottom, dl_cfg.integer_scale, &fw, &fh);
  bool now_over = dl_note_now() || dl_toast_now() || !overlays_same((rc.right - fw) / 2, (rc.bottom - fh) / 2, fw, fh); // (and once more when they go)
  bool need = present_stale || serial != dl_pic_serial || rc.right != cw || rc.bottom != ch || aspect != dl_pic_aspect || over || now_over || (dl_cfg.show_fps && fps != dl_fps_serial);
  serial = dl_pic_serial, fps = dl_fps_serial, cw = rc.right, ch = rc.bottom, over = now_over, aspect = dl_pic_aspect;
  present_stale = false;
#ifdef __ANDROID__
  if (dl_touch_pad_shown()) need = true; // (its buttons lit as the fingers press them)
#endif
  return need;
}

// ---------------------------------------------------------------- console mode (2.56)
// Started by Steam's interfaces for a television or a handheld: Big Picture (Steam sets SteamTenfoot=1
// for the games it starts there), the Game Mode of SteamOS and of systems like Bazzite (SteamGamepadUI,
// SteamDeck; on Linux also gamescope, which draws that mode). DarkLauncher then starts full screen
// (not saved: the desktop keeps the player's choice), hides the pointer until the mouse moves, and its
// footer shows a controller's buttons from the start. DL_CONSOLE=1 or 0 says it instead (tests).
bool dl_console;
static const char *console_why;
static void console_detect(void) {
  const char *f = getenv("DL_CONSOLE");
  if (f && *f) {
    dl_console = *f == '1';
    console_why = "DL_CONSOLE";
    return;
  }
  static const char *const vars[] = {"SteamTenfoot", "SteamGamepadUI", "SteamDeck"};
  for (int k = 0; k < 3; k++) {
    const char *v = getenv(vars[k]);
    if (v && !strcmp(v, "1")) {
      dl_console = true;
      console_why = vars[k];
      return;
    }
  }
#ifdef __ANDROID__
  if (dl_win32_has_pad()) { // a handheld with its controller (the AYN Thor): its buttons in the footer
    dl_console = true;
    console_why = "a controller";
  }
#elif !defined _WIN32
  const char *d = getenv("XDG_CURRENT_DESKTOP");
  if ((d && strstr(d, "gamescope")) || getenv("GAMESCOPE_WAYLAND_DISPLAY")) {
    dl_console = true;
    console_why = "gamescope";
  }
#endif
}

#ifdef _WIN32
// The pointer hidden over the window (console mode), or shown again; Linux: dl_win32.c, through SDL.
static bool pointer_hidden;
void dl_pointer_hide(bool hide) {
  if (hide == pointer_hidden) return;
  pointer_hidden = hide;
  POINT p;
  RECT rc;
  if (GetCursorPos(&p) && ScreenToClient(dl_hwnd, &p) && GetClientRect(dl_hwnd, &rc) && PtInRect(&rc, p))
    SetCursor(hide ? NULL : LoadCursorW(NULL, (LPCWSTR)IDC_ARROW));
}
#endif

// ---- the mouse in play (dl_mouse, 2.74): followed through the window's messages, the same on both
// systems: where the pointer last moved in the window (until it leaves it), the buttons held, the notches
static int mouse_x, mouse_y;
static bool mouse_inside;
static unsigned mouse_buttons;
static unsigned mouse_tapped; // pressed since dl_mouse last answered (a tap on a touch screen may be let go before the game's next picture)
static int mouse_wheel, mouse_wheel_part; // whole notches; what is left of a smooth wheel's delta (120 a notch)
static DWORD mouse_moved;                 // GetTickCount() of the last real move (DlGame.mouse_in_game hides the pointer after 3 s)

bool dl_mouse(double *x, double *y, unsigned *buttons, int *wheel) {
  if (buttons) *buttons = 0;
  if (wheel) *wheel = 0;
  if (rec_given) { // (3.20) a replay or the monkey: the mouse of the record (the wheel once a frame)
    static const RecFrame *told;
    if (!rec_given->minside) return false;
    if (x) *x = rec_given->mx;
    if (y) *y = rec_given->my;
    if (buttons) *buttons = rec_given->mbuttons;
    if (wheel) *wheel = told == rec_given ? 0 : rec_given->mwheel;
    told = rec_given;
    return true;
  }
  bool got = dl_mouse_now(x, y, buttons, wheel);
  rec_mouse(got, x ? *x : 0, y ? *y : 0, buttons ? *buttons : 0, wheel ? *wheel : 0);
  return got;
}

// dl_mouse for the player's own mouse
static bool dl_mouse_now(double *x, double *y, unsigned *buttons, int *wheel) {
  bool ahead = dl_running_ahead();
  int notches = ahead ? 0 : mouse_wheel;
  unsigned tapped = mouse_tapped;
  if (!ahead) mouse_wheel = 0, mouse_tapped = 0;
  if (dl_mode != M_GAME || !mouse_inside || !dl_in_front() || dl_pic_w <= 0 || dl_pic_h <= 0) return false;
  RECT rc;
  GetClientRect(dl_hwnd, &rc);
  int w, h;
  dl_fit(rc.right, rc.bottom, dl_cfg.integer_scale, &w, &h);
  int ox = (rc.right - w) / 2, oy = (rc.bottom - h) / 2; // as present() and the graphics card place it
  if (w <= 0 || h <= 0 || mouse_x < ox || mouse_y < oy || mouse_x >= ox + w || mouse_y >= oy + h) return false;
  if (x) *x = (mouse_x - ox + 0.5) * dl_pic_w / w;
  if (y) *y = (mouse_y - oy + 0.5) * dl_pic_h / h;
  if (buttons) *buttons = mouse_buttons | tapped;
  if (wheel) *wheel = notches;
  return true;
}

// The window's inside, as the picture is fitted in it (dl_fit); the last one known while it has none
// (minimized).
double dl_view_aspect(void) {
  static double last = 16.0 / 9;
  RECT rc;
  if (dl_hwnd && GetClientRect(dl_hwnd, &rc) && rc.right > 0 && rc.bottom > 0) last = (double)rc.right / rc.bottom;
  return last;
}

// A button pressed or released (bit 0 left, 1 right, 2 middle, 3 back); in play the window keeps the mouse while
// one is held, so that its release outside is seen.
static void mouse_button(unsigned bit, bool down) {
  if (down) mouse_buttons |= bit, mouse_tapped |= bit;
  else mouse_buttons &= ~bit;
#ifdef _WIN32
  if (down && dl_mode == M_GAME) SetCapture(dl_hwnd);
  else if (!mouse_buttons && GetCapture() == dl_hwnd) ReleaseCapture();
#endif
}

// Each turn of the loop: a game played with the mouse hides the pointer after three seconds without a
// move, in play; and the buttons are let go when the window is no longer in front.
static void mouse_follow(void) {
  if (!dl_in_front()) mouse_buttons = 0, mouse_tapped = 0, mouse_wheel = 0;
  if (dl_game->mouse_in_game && dl_mode == M_GAME && GetTickCount() - mouse_moved > 3000) dl_pointer_hide(true);
}

// ---------------------------------------------------------------- window
static WINDOWPLACEMENT win_prev = {sizeof win_prev};
static bool is_fullscreen;

#ifdef _WIN32
// The window made again, in the same place, size and state (full screen or not, the foreground), for
// GDI to draw in: one that has shown a flip-model swap chain keeps showing its last picture over GDI
// (dl_gpu_window_stale). The old one goes once the new one is shown.
static void window_renew(void) {
  HWND old = dl_hwnd;
  present_stale = true;
  WINDOWPLACEMENT place = {sizeof place};
  RECT r;
  if (!GetWindowPlacement(old, &place) || !GetWindowRect(old, &r)) return;
  DWORD style = (DWORD)GetWindowLongW(old, GWL_STYLE), ex = (DWORD)GetWindowLongW(old, GWL_EXSTYLE);
  bool front = GetForegroundWindow() == old;
  HWND nw = CreateWindowExW(ex, L"" WINDOW_CLASS, L"" PROJECT_TITLE, WS_OVERLAPPEDWINDOW, r.left, r.top, r.right - r.left, r.bottom - r.top, NULL, NULL,
                            GetModuleHandleW(NULL), NULL);
  if (!nw) return; // (GDI's pictures stay hidden, but the program goes on)
  dl_hwnd = nw;
  if (is_fullscreen) { // made with a frame (a window without one gets a caption), then without, as dl_toggle_fullscreen does
    SetWindowLongW(nw, GWL_STYLE, (LONG)(style & ~(DWORD)WS_VISIBLE));
    SetWindowPos(nw, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
  } else SetWindowPlacement(nw, &place); // (maximized too)
  ui_window_icon();
  ShowWindow(nw, IsWindowVisible(old) ? (IsZoomed(old) ? SW_SHOWMAXIMIZED : SW_SHOW) : SW_HIDE);
  if (front) SetForegroundWindow(nw);
  DestroyWindow(old);
  dl_gpu_window_renewed();
  dl_dirty = true;
}
#endif

void dl_toggle_fullscreen(void) {
  full_forced = false; // the player's choice from now on
  DWORD style = (DWORD)GetWindowLongW(dl_hwnd, GWL_STYLE);
  if (style & WS_OVERLAPPEDWINDOW) {
    MONITORINFO mi = {sizeof mi};
    if (GetWindowPlacement(dl_hwnd, &win_prev) && GetMonitorInfoW(MonitorFromWindow(dl_hwnd, MONITOR_DEFAULTTOPRIMARY), &mi)) {
      SetWindowLongW(dl_hwnd, GWL_STYLE, (LONG)(style & ~(DWORD)WS_OVERLAPPEDWINDOW));
      SetWindowPos(dl_hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                   mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
      is_fullscreen = true;
    }
  } else {
    SetWindowLongW(dl_hwnd, GWL_STYLE, (LONG)(style | WS_OVERLAPPEDWINDOW));
    SetWindowPlacement(dl_hwnd, &win_prev);
    SetWindowPos(dl_hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    is_fullscreen = false;
  }
  dl_cfg.fullscreen = is_fullscreen;
  dl_dirty = true;
}

bool dl_in_game(void) { return dl_mode == M_GAME && dl_started; }

void dl_resume(void) {
  if (dl_started) dl_play();
}

void dl_stop(void) {
  dl_started = false;
  dl_state_taken = false;
  if (dl_mode == M_GAME || dl_mode == M_PAUSE || dl_mode == M_TRY) dl_menu_open();
  dl_dirty = true;
}
bool dl_gpu_on(void) { return dl_gpu_ready(); }

// The game outside DarkLauncher (DlGame.play): the settings written, the window hidden while it is
// played, then the setup screen again, with the settings file read again (the game may have changed it).
static bool outside_playing; // for Discord's status, while play() runs
static void discord_follow(bool now);
static void play_outside(void) {
  settings_save();
  PlaySoundA(NULL, NULL, 0); // a menu sound still playing
  ShowWindow(dl_hwnd, SW_HIDE);
  outside_playing = true;
  discord_follow(true);
  bool ok = dl_game->play();
  outside_playing = false;
  settings_load();
  for (int k = 0; k < setting_n; k++) saved[k] = *settings[k].value; // as read: nothing to write
  if (!dl_lang_ok(dl_cfg.ui_lang)) dl_cfg.ui_lang = dl_lang_default();
  bool full = dl_cfg.fullscreen;
  dl_cfg.fullscreen = is_fullscreen;
  if (full != is_fullscreen) dl_toggle_fullscreen();
  ShowWindow(dl_hwnd, SW_SHOW);
  SetForegroundWindow(dl_hwnd);
  discord_follow(true);
  dl_input_release();
  dl_menu_reread(); // the lists, as the game left their files
  if (!ok) dl_note(TX(T_M_PLAY_FAIL));
  else if (direct) dl_running = false; // started to play only: nothing else to show
  dl_dirty = true;
}

void dl_play(void) {
  if (DL_OUTSIDE) { play_outside(); return; }
  if (!bench_secs && !play_now && !dl_audit_dir && !gpu_check_dir && dl_rom_needed()) { dl_rom_page_open(); return; } // (Android: the game file first)
  if (dl_start_pending()) { // a row the game takes at start has changed: started again, then played
    snprintf(relaunch_where, sizeof relaunch_where, "play");
    relaunch = true;
    dl_relaunch();
    return;
  }
  // begin: a first start from the game as it runs behind the setup screen, not from a state just
  // loaded (the session, a slot)
  if (!dl_started && !dl_state_taken && dl_game->begin) dl_game->begin();
  dl_state_taken = false;
  dl_started = true;
  dl_mode = M_GAME;
  dl_input_release(); // the key or button that chose this does not reach the game
  InvalidateRect(dl_hwnd, NULL, FALSE);
}

void dl_menu_open(void) {
  dl_mode = M_SIDE;
  dl_side = 0;
  dl_menu_reread();
  dl_dirty = true;
}

void dl_restart(void) {
  dl_rec_break("Restart"); // (3.20) a recording ends: the game starts again
  if (dl_game->reset) dl_game->reset();
  if (dl_started) dl_play();
}

// Short sounds of the setup screen (made once per volume): a tick when moving, two notes when choosing,
// in the theme's kind (DL_BEEP_*).
void dl_beep(int kind) {
  static u8 wav[2][44 + 2 * 6000];
  static int made_for = -1;
  if (!dl_cfg.menu_sound || !dl_cfg.volume || dl_audit_dir) return;
  const void *own = ui_theme_sound(kind, dl_cfg.volume); // the game's own, if its theme has them
  if (own) { PlaySoundA(own, NULL, SND_MEMORY | SND_ASYNC | SND_NODEFAULT); return; }
  if (made_for != dl_cfg.volume) {
    made_for = dl_cfg.volume;
    int style = dl_game->theme ? dl_game->theme->beep : DL_BEEP_BELL;
    for (int w = 0; w < 2; w++) {
      const int rate = 22050;
      int n = style == DL_BEEP_CHIP ? (w ? 2400 : 900) : style == DL_BEEP_SOFT ? (w ? 1800 : 700) : style == DL_BEEP_CRYSTAL ? (w ? 6000 : 2600) : (w ? 1400 : 700);
      u32 hd[11] = {0x46464952, 36 + (u32)n * 2, 0x45564157, 0x20746D66, 16, 0x00010001, (u32)rate, (u32)rate * 2, 0x00100002, 0x61746164, (u32)n * 2};
      memcpy(wav[w], hd, 44);
      for (int k = 0; k < n; k++) {
        double env = 1.0 - (double)k / n, s;
        if (style == DL_BEEP_CHIP) { // square wave
          double f = w ? (k < n / 2 ? 784.0 : 1175.0) : 1568.0;
          s = (fmod(k * f / rate, 1.0) < 0.5 ? 0.6 : -0.6) * env;
        } else if (style == DL_BEEP_SOFT) { // low triangle, quickly gone
          double f = w ? (k < n / 2 ? 523.0 : 659.0) : 440.0, ph = fmod(k * f / rate, 1.0);
          s = (ph < 0.5 ? 4 * ph - 1 : 3 - 4 * ph) * env * env * env * 1.4;
        } else if (style == DL_BEEP_CRYSTAL) { // high chime with overtones, a long ring
          double f = w ? (k < n / 3 ? 1760.0 : 2637.0) : 2093.0, t = k * 6.283185307 * f / rate;
          s = (sin(t) + 0.3 * sin(2 * t) + 0.15 * sin(3.01 * t)) * exp(-5.0 * k / n) * 0.8;
        } else {
          double f = w ? (k < n / 2 ? 990.0 : 1320.0) : 880.0;
          s = sin(k * 6.283185307 * f / rate) * env * env;
        }
        s16 v = (s16)(s * 420 * dl_cfg.volume);
        memcpy(wav[w] + 44 + k * 2, &v, 2);
      }
    }
  }
  PlaySoundA((LPCSTR)wav[kind], NULL, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}

// ---------------------------------------------------------------- sound: the game's samples go into a
// ring, from which waveOut buffers are filled
#define ABUF_COUNT 24 // up to about 0.4 s handed to the sound device (in the menus, see menu_cushion)
#define ABUF_FRAMES 512
#define RING 32768 // sample frames
static HWAVEOUT wave_out;
static HANDLE audio_event; // set by the sound device whenever a buffer has been played (NULL: none, Linux)
static WAVEHDR wave_hdr[ABUF_COUNT];
static s16 wave_data[ABUF_COUNT][ABUF_FRAMES * 2];
static s16 ring[RING * 2];
static int audio_stretch; // sample frames added to each picture's (the screen sets the pace and the sound runs short)
// The sound waiting too long in play (3.02, seen in Cristalis: a game giving 2 % more sound than its
// time made it lag 0.9 s within a minute): each picture's sound a little shorter, per thousand of its
// sample frames, read by linear interpolation; 0 leaves it as it is, to the sample.
static int audio_trim;
static long long audio_trimmed; // sample frames left out so far (DlGame.log)
static int ring_rd, ring_n;

static void audio_init(void) {
  if (dl_game->audio_rate <= 0) return;
  WAVEFORMATEX fmt = {0};
  fmt.wFormatTag = WAVE_FORMAT_PCM;
  fmt.nChannels = 2;
  fmt.nSamplesPerSec = (DWORD)dl_game->audio_rate;
  fmt.wBitsPerSample = 16;
  fmt.nBlockAlign = 4;
  fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * 4;
  audio_event = CreateEventW(NULL, FALSE, FALSE, NULL);
  if (waveOutOpen(&wave_out, WAVE_MAPPER, &fmt, (DWORD_PTR)audio_event, 0, audio_event ? CALLBACK_EVENT : CALLBACK_NULL) != MMSYSERR_NOERROR) { wave_out = NULL; return; }
  for (int k = 0; k < ABUF_COUNT; k++) {
    wave_hdr[k].lpData = (LPSTR)wave_data[k];
    wave_hdr[k].dwBufferLength = ABUF_FRAMES * 4;
    waveOutPrepareHeader(wave_out, &wave_hdr[k], sizeof(WAVEHDR));
    wave_hdr[k].dwFlags |= WHDR_DONE;
  }
}

static void audio_put(int l, int r) {
  if (ring_n == RING) { ring_rd = (ring_rd + 1) % RING; ring_n--; } // too far ahead: the oldest goes
  int at = (ring_rd + ring_n) % RING;
  ring[at * 2] = (s16)l;
  ring[at * 2 + 1] = (s16)r;
  ring_n++;
}

static void audio_add(const s16 *s, int n) {
  if (audio_trim > 0 && n > 16) { // m of the n sample frames, each read between two of them
    static int rest; // the thousandths carried from one picture to the next
    int cut = (n * audio_trim + rest) / 1000;
    rest = (n * audio_trim + rest) % 1000;
    int m = n - cut;
    for (int j = 0; j < m; j++) {
      long long pos = (long long)j * (n - 1) * 1024 / (m - 1); // in 1/1024 of a sample frame
      int i = (int)(pos >> 10), f = (int)(pos & 1023), i2 = i + 1 < n ? i + 1 : i;
      audio_put((s[i * 2] * (1024 - f) + s[i2 * 2] * f) >> 10, (s[i * 2 + 1] * (1024 - f) + s[i2 * 2 + 1] * f) >> 10);
    }
    audio_trimmed += cut;
    return;
  }
  for (int k = 0; k < n + audio_stretch; k++) {
    int j = k < n ? k : n - 1; // stretched: the last sample frame again
    if (ring_n == RING) { ring_rd = (ring_rd + 1) % RING; ring_n--; } // too far ahead: the oldest goes
    int at = (ring_rd + ring_n) % RING;
    ring[at * 2] = s[j * 2];
    ring[at * 2 + 1] = s[j * 2 + 1];
    ring_n++;
  }
}

// Buffers handed to the sound device and not played yet.
static int audio_queued(void) {
  int n = 0;
  for (int k = 0; k < ABUF_COUNT; k++)
    if (!(wave_hdr[k].dwFlags & WHDR_DONE)) n++;
  return n;
}

// DlGame.log (3.01): once play starts, then once a minute in play, a line for the game's log about how
// the pictures and the sound go: a lag a player reports shows its cause (the sound waiting, the screen,
// the sync). Nothing drawn, nothing allocated; a few calls a minute. The first line 5 s into play (the
// graphics card and the sound settled), the gaps counted from 2 s (not the one as the sound starts).
static int ahead_use_now(void);
static void diag_follow(bool play, int queued, bool pace, bool by_game, int steps, int gaps) {
  static DWORD since, next;
  static bool was_play, counted, told;
  static int gaps_at;
  static long long trimmed_at;
  DWORD t = GetTickCount();
  if (!play) { was_play = false; return; }
  if (!was_play) { was_play = true; counted = false; since = t; next = t + 5000; }
  if (!counted && t - since >= 2000) { counted = true; gaps_at = gaps; }
  if ((int)(t - next) < 0) return;
  bool first = !told;
  told = true;
  next = t + 60000;
  int rate = dl_game->audio_rate > 0 ? dl_game->audio_rate : 48000;
  int sound_ms = wave_out ? (int)(((long long)queued * ABUF_FRAMES + ring_n) * 1000 / rate) : -1;
  char line[400];
  snprintf(line, sizeof line,
           "DarkLauncher %s: %s%d pictures a second, sound waiting %d ms (%s, %d gaps%s), screen %d Hz, sync %s, tearing %s, %s, "
           "smooth motion %d, pace by %s, run-ahead %d of %d, drawing %s, picture %dx%d%s, sound shortened by %d ms",
           DL_VERSION, first ? "play, " : "", dl_fps_shown, sound_ms, wave_out ? "device" : "no sound", gaps - gaps_at, " since the last line",
           dl_screen_hz(), dl_cfg.vsync ? "on" : "off", dl_gpu_tearing() ? "allowed" : "no", dl_cfg.fullscreen || dl_console ? "full screen" : "window",
           steps, by_game ? "the game" : pace ? "the sound" : steps > 1 ? "the screen" : "the clock", ahead_use_now(), dl_cfg.ahead,
           dl_gpu_ready() ? "graphics card" : "processor (GDI)", dl_pic_w, dl_pic_h, dl_pic_shared ? " (shared)" : "",
           (int)((audio_trimmed - trimmed_at) * 1000 / rate));
  gaps_at = gaps;
  trimmed_at = audio_trimmed;
  dl_log(line);
}

void dl_log(const char *line) {
  if (dl_game->log) dl_game->log(line);
  else fprintf(stderr, "%s\n", line);
}

// In the menus (the game runs behind them before it is started), the sound is kept further ahead than
// in play: drawing the setup screen again takes tens of milliseconds on a large screen (50 to 80 at 4K),
// more than the 50 ms waiting in play, and the music behind the menus ran dry at every move. About
// 0.2 s, in buffers.
static int menu_cushion(void) {
  int n = (int)(dl_game->audio_rate * 0.2 / ABUF_FRAMES) + 1;
  return n < ABUF_COUNT - 2 ? n : ABUF_COUNT - 2;
}

static void audio_pump(void) {
  if (!wave_out) return;
  for (int k = 0; k < ABUF_COUNT && ring_n >= ABUF_FRAMES; k++) {
    if (!(wave_hdr[k].dwFlags & WHDR_DONE)) continue;
    for (int i = 0; i < ABUF_FRAMES; i++) {
      wave_data[k][i * 2] = (s16)(ring[ring_rd * 2] * dl_cfg.volume / 10);
      wave_data[k][i * 2 + 1] = (s16)(ring[ring_rd * 2 + 1] * dl_cfg.volume / 10);
      ring_rd = (ring_rd + 1) % RING;
    }
    ring_n -= ABUF_FRAMES;
    wave_hdr[k].dwFlags &= ~(DWORD)WHDR_DONE;
    waveOutWrite(wave_out, &wave_hdr[k], sizeof(WAVEHDR));
  }
}

// ---------------------------------------------------------------- PNG (stored, no compression) for --ui-audit
static u32 crc_table[256];
static u32 crc_update(u32 c, const u8 *p, size_t n) {
  if (!crc_table[1])
    for (u32 i = 0; i < 256; i++) {
      u32 v = i;
      for (int k = 0; k < 8; k++) v = v & 1 ? 0xEDB88320u ^ (v >> 1) : v >> 1;
      crc_table[i] = v;
    }
  for (size_t i = 0; i < n; i++) c = crc_table[(c ^ p[i]) & 255] ^ (c >> 8);
  return c;
}
static void put32(u8 *p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static void png_chunk(FILE *f, const char *type, const u8 *data, u32 len) {
  u8 hdr[8];
  put32(hdr, len);
  memcpy(hdr + 4, type, 4);
  fwrite(hdr, 1, 8, f);
  if (len) fwrite(data, 1, len, f);
  u32 c = crc_update(0xFFFFFFFFu, hdr + 4, 4);
  c = crc_update(c, data, len) ^ 0xFFFFFFFFu;
  u8 crc[4];
  put32(crc, c);
  fwrite(crc, 1, 4, f);
}
bool dl_save_png(const char *path, const u32 *px, int w, int h) {
  FILE *f = fopen(path, "wb");
  if (!f) return false;
  size_t raw_len = (size_t)(w * 3 + 1) * (size_t)h;
  u8 *raw = malloc(raw_len), *z = malloc(raw_len + raw_len / 65535 * 5 + 16);
  if (!raw || !z) { free(raw); free(z); fclose(f); return false; }
  for (int y = 0; y < h; y++) {
    u8 *row = raw + (size_t)y * (size_t)(w * 3 + 1);
    *row++ = 0;
    for (int x = 0; x < w; x++) {
      u32 c = px[(size_t)y * w + x];
      *row++ = (u8)(c >> 16); *row++ = (u8)(c >> 8); *row++ = (u8)c;
    }
  }
  size_t zn = 0;
  z[zn++] = 0x78; z[zn++] = 0x01;
  u32 a1 = 1, a2 = 0;
  for (size_t off = 0; off < raw_len;) {
    size_t n = raw_len - off > 65535 ? 65535 : raw_len - off;
    z[zn++] = off + n == raw_len;
    z[zn++] = (u8)n; z[zn++] = (u8)(n >> 8); z[zn++] = (u8)~n; z[zn++] = (u8)(~n >> 8);
    memcpy(z + zn, raw + off, n);
    zn += n;
    for (size_t i = 0; i < n; i++) { a1 = (a1 + raw[off + i]) % 65521; a2 = (a2 + a1) % 65521; }
    off += n;
  }
  put32(z + zn, (a2 << 16) | a1);
  zn += 4;
  static const u8 sig[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
  fwrite(sig, 1, 8, f);
  u8 ihdr[13];
  put32(ihdr, (u32)w); put32(ihdr + 4, (u32)h);
  ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
  png_chunk(f, "IHDR", ihdr, 13);
  png_chunk(f, "IDAT", z, (u32)zn);
  png_chunk(f, "IEND", (const u8 *)"", 0);
  fclose(f);
  free(raw);
  free(z);
  return true;
}

// ---------------------------------------------------------------- window procedure
// Android (DL_WM_BACKGROUND): in the background the program may be ended without a word, so what a close
// keeps is kept at once (the session, the settings) and the running mark removed, as after a normal close
// (a crash would have left it); a game being played comes back paused. Back in front: the mark again.
static void background(bool away) {
  if (bench_secs || dl_audit_dir || gpu_check_dir) return;
  if (!away) { run_mark_write(); return; }
  dl_rumble_stop();
  if (dl_mode == M_GAME) dl_pause_open();
  dl_session_keep();
  settings_save();
  run_mark_clear();
}

static LRESULT CALLBACK wnd_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  if (dl_no_mouse && ((msg >= WM_MOUSEMOVE && msg <= WM_MBUTTONUP) || msg == WM_MOUSEWHEEL || msg == WM_XBUTTONDOWN || msg == WM_XBUTTONUP || msg == WM_MOUSELEAVE)) return 0;
  switch (msg) {
    case DL_WM_BACKGROUND: background(wp != 0); return 0;
    case WM_MOUSEMOVE: {
      static LPARAM last = -1; // (Windows also sends one when nothing moved: the window changed under it)
      if (lp != last && last != -1) {
        mouse_moved = GetTickCount();
        if (dl_console || dl_game->mouse_in_game) dl_pointer_hide(false);
        if (dl_mode == M_GAME && dl_game->mouse_in_game) dl_mouse_used(); // the game's prompts show the mouse (2.94)
      }
      last = lp;
      mouse_x = (short)LOWORD(lp), mouse_y = (short)HIWORD(lp);
#ifdef _WIN32
      if (!mouse_inside) { // told when it leaves the window (WM_MOUSELEAVE)
        TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, h, 0};
        TrackMouseEvent(&t);
      }
#endif
      mouse_inside = true;
      if (dl_mode != M_GAME && (wp & DL_MK_TOUCH)) dl_menu_touch(1, (short)LOWORD(lp), (short)HIWORD(lp));
      else if (dl_mode != M_GAME) dl_menu_mouse((short)LOWORD(lp), (short)HIWORD(lp), false);
      return 0;
    }
    case WM_MOUSELEAVE:
      if (!dl_test_front()) mouse_inside = false; // (the tests: the real pointer is elsewhere, Windows says it left)
      return 0;
    case WM_LBUTTONUP:
      mouse_button(1, false);
      if (dl_mode != M_GAME && (wp & DL_MK_TOUCH)) dl_menu_touch(2, (short)LOWORD(lp), (short)HIWORD(lp));
      return 0;
    case WM_RBUTTONUP: mouse_button(2, false); return 0;
    case WM_MBUTTONDOWN: mouse_button(4, true); return 0;
    case WM_MBUTTONUP: mouse_button(4, false); return 0;
    case WM_XBUTTONDOWN: // the "back" button, on the side (3.44): in the menus as the right one
      if (HIWORD(wp) != XBUTTON1) break;
      if (dl_mode == M_GAME && dl_game->mouse_in_game) dl_mouse_used();
      mouse_button(8, true);
      if (dl_mode != M_GAME) dl_key(VK_ESCAPE);
      return TRUE;
    case WM_XBUTTONUP:
      if (HIWORD(wp) != XBUTTON1) break;
      mouse_button(8, false);
      return TRUE;
#ifdef _WIN32
    case WM_SETCURSOR:
      if (pointer_hidden && LOWORD(lp) == HTCLIENT) {
        SetCursor(NULL);
        return TRUE;
      }
      break;
    case 0x02CC: // WM_TABLET_QUERYSYSTEMGESTURESTATUS: a finger held on a touch screen stays the left button held
      return 0x00010001; // (TABLET_DISABLE_PRESSANDHOLD: no right click at its release; TABLET_DISABLE_FLICKS)
#endif
    case WM_LBUTTONDOWN:
      if (wp & DL_MK_TOUCH) { // a finger: no key or controller, the footer without keys (dl_menu_touch)
        mouse_x = (short)LOWORD(lp), mouse_y = (short)HIWORD(lp), mouse_inside = true;
        mouse_button(1, true);
        if (dl_mode != M_GAME) dl_menu_touch(0, (short)LOWORD(lp), (short)HIWORD(lp));
        else dl_touch_used = true;
        return 0;
      }
      dl_input_used(DL_IN_KEYS);
      if (dl_mode == M_GAME && dl_game->mouse_in_game) dl_mouse_used();
      if (dl_console || dl_game->mouse_in_game) dl_pointer_hide(false), mouse_moved = GetTickCount(); // (the mouse in use: its pointer stays)
      mouse_x = (short)LOWORD(lp), mouse_y = (short)HIWORD(lp), mouse_inside = true;
      mouse_button(1, true);
      if (dl_mode != M_GAME) dl_menu_mouse((short)LOWORD(lp), (short)HIWORD(lp), true);
      return 0;
    case WM_RBUTTONDOWN:
      if (dl_mode == M_GAME && dl_game->mouse_in_game) dl_mouse_used();
      mouse_button(2, true);
      if (dl_mode != M_GAME) dl_key(VK_ESCAPE);
      return 0;
    case WM_MOUSEWHEEL:
      if (dl_mode != M_GAME) dl_key((short)HIWORD(wp) > 0 ? VK_UP : VK_DOWN);
      else { // the game's (dl_mouse), in whole notches
        mouse_wheel_part += (short)HIWORD(wp);
        mouse_wheel += mouse_wheel_part / 120;
        mouse_wheel_part %= 120;
      }
      return 0;
    case WM_KEYDOWN:
      dl_input_used(DL_IN_KEYS);
      if (dl_mode == M_GAME) {
        if (!(lp & (1 << 30))) dl_game_key((int)wp);
        return 0;
      }
      if (!dl_wait && !dl_over && (int)wp == dl_hot_vk[HK_FULL]) { dl_toggle_fullscreen(); return 0; } // over the game: its window
      if (!(lp & (1 << 30)) || wp == VK_UP || wp == VK_DOWN || wp == VK_LEFT || wp == VK_RIGHT) dl_key((int)wp);
      return 0;
    case WM_CHAR:
      if (dl_mode == M_PAGE && dl_cur == PG_SAVES) dl_saves_char((wchar_t)wp); // a slot's name being typed
      return 0;
    case WM_SYSKEYDOWN:
      if (wp == VK_RETURN) { dl_toggle_fullscreen(); return 0; }
      break;
    case WM_CLOSE: dl_running = false; return 0;
    case WM_DESTROY:
      if (h == dl_hwnd) PostQuitMessage(0); // (not the window window_renew replaced)
      return 0;
    case WM_SIZE: dl_dirty = true; break;
    case WM_DEVICECHANGE: dl_sony_rescan(); break; // a controller may have come
    case WM_PAINT: {
      PAINTSTRUCT ps;
      HDC dc = BeginPaint(h, &ps);
      if (dl_gpu_ready()) dl_dirty = true; // drawn by the main loop
      else if (dl_mode == M_GAME) present(dc);
      else dl_draw_menu(dc);
      EndPaint(h, &ps);
      return 0;
    }
    case WM_ERASEBKGND: return 1;
  }
  return DefWindowProcW(h, msg, wp, lp);
}

// ---------------------------------------------------------------- online, both off at first: the
// player's status on Discord (its local pipe; DISCORD_APP_ID), the look for a newer version at start
// (UPDATE_URL, through WinHTTP or libcurl, loaded when needed: nothing more to link)
static char *json_text(char *out, size_t cap, const char *s) { // s as a JSON string's content
  size_t n = 0;
  for (; *s && n + 7 < cap; s++) {
    unsigned char c = (unsigned char)*s;
    if (c == '"' || c == '\\') { out[n++] = '\\'; out[n++] = (char)c; }
    else if (c < 32) n += (size_t)snprintf(out + n, cap - n, "\\u%04x", c);
    else out[n++] = (char)c;
  }
  out[n] = 0;
  return out;
}

static void utf8_of(const wchar_t *w, char *out, int cap) {
  if (WideCharToMultiByte(CP_UTF8, 0, w, -1, out, cap, NULL, NULL) <= 0) out[0] = 0;
}

#ifdef _WIN32
static HANDLE ds_pipe = INVALID_HANDLE_VALUE;
static bool ds_up(void) { return ds_pipe != INVALID_HANDLE_VALUE; }
static void ds_close(void) { if (ds_up()) CloseHandle(ds_pipe); ds_pipe = INVALID_HANDLE_VALUE; }
static bool ds_connect(void) {
  for (int k = 0; k < 10 && !ds_up(); k++) {
    char name[MAX_PATH];
    const char *test = getenv("DL_DISCORD_PIPE"); // tests: another pipe than Discord's
    if (test) snprintf(name, sizeof name, "\\\\.\\pipe\\%s", test);
    else snprintf(name, sizeof name, "\\\\.\\pipe\\discord-ipc-%d", k);
    ds_pipe = CreateFileA(name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (test) break;
  }
  return ds_up();
}
static bool ds_write(const void *p, size_t n) {
  DWORD w = 0;
  if (WriteFile(ds_pipe, p, (DWORD)n, &w, NULL) && w == n) return true;
  ds_close();
  return false;
}
static void ds_drain(void) { // Discord's answers, read and left
  DWORD avail = 0;
  while (ds_up() && PeekNamedPipe(ds_pipe, NULL, 0, NULL, &avail, NULL) && avail) {
    char b[1024];
    DWORD got = 0;
    if (!ReadFile(ds_pipe, b, avail < sizeof b ? avail : sizeof b, &got, NULL)) ds_close();
  }
  if (ds_up() && !PeekNamedPipe(ds_pipe, NULL, 0, NULL, &avail, NULL)) ds_close(); // Discord has gone
}
#else
static int ds_fd = -1;
static bool ds_up(void) { return ds_fd >= 0; }
static void ds_close(void) { if (ds_fd >= 0) close(ds_fd); ds_fd = -1; }
static bool ds_connect(void) {
  const char *dir = getenv("XDG_RUNTIME_DIR"), *test = getenv("DL_DISCORD_PIPE");
  for (int k = 0; k < 10 && !ds_up(); k++) {
    struct sockaddr_un a = {.sun_family = AF_UNIX};
    if (test) snprintf(a.sun_path, sizeof a.sun_path, "%s", test);
    else snprintf(a.sun_path, sizeof a.sun_path, "%s/discord-ipc-%d", dir ? dir : "/tmp", k);
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return false;
    if (connect(fd, (struct sockaddr *)&a, sizeof a)) { close(fd); if (test) break; continue; }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    ds_fd = fd;
  }
  return ds_up();
}
static bool ds_write(const void *p, size_t n) {
  if (send(ds_fd, p, n, MSG_NOSIGNAL) == (ssize_t)n) return true;
  ds_close();
  return false;
}
static void ds_drain(void) {
  char b[1024];
  for (;;) {
    ssize_t got = recv(ds_fd, b, sizeof b, 0);
    if (got > 0) continue;
    if (got == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) ds_close();
    return;
  }
}
#endif

static bool ds_frame(int op, const char *json) { // Discord's frames: an opcode, a length, the JSON
  size_t n = strlen(json);
  char *buf = malloc(n + 8);
  if (!buf) return false;
  uint32_t head[2] = {(uint32_t)op, (uint32_t)n};
  memcpy(buf, head, 8);
  memcpy(buf + 8, json, n);
  bool ok = ds_write(buf, n + 8);
  free(buf);
  return ok;
}

static time_t online_started;

static void discord_follow(bool now) {
  static DWORD last;
  static int last_mode = -1;
  if (!DISCORD_APP_ID[0]) return;
  if (!dl_cfg.discord) { ds_close(); return; }
  if (!now && GetTickCount() - last < 15000 && dl_mode == last_mode) return; // Discord takes a status every 15 s at most
  if (!now && GetTickCount() - last < 4000) return;
  last = GetTickCount();
  last_mode = dl_mode;
  if (!ds_up()) {
    if (!ds_connect()) return;
    char hello[160];
    snprintf(hello, sizeof hello, "{\"v\":1,\"client_id\":\"%s\"}", DISCORD_APP_ID);
    if (!ds_frame(0, hello)) return;
  }
  ds_drain();
  if (!ds_up()) return;
  if (!online_started) online_started = time(NULL);
  char status[256] = "", where[96], a[600], b[256], json[1400];
  if (dl_game->status && dl_start_done) dl_game->status(status, sizeof status - 1);
  status[sizeof status - 1] = 0;
  utf8_of(TX(dl_mode == M_GAME || outside_playing ? T_DS_PLAYING : T_DS_MENUS), where, sizeof where);
  static unsigned nonce;
  snprintf(json, sizeof json,
           "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":%lu,\"activity\":{\"details\":\"%s\",\"state\":\"%s\",\"timestamps\":{\"start\":%lld}}},\"nonce\":\"%u\"}",
           (unsigned long)GetCurrentProcessId(), json_text(a, sizeof a, status[0] ? status : where), json_text(b, sizeof b, status[0] ? where : PROJECT_NAME),
           (long long)online_started, ++nonce);
  ds_frame(1, json);
}

void dl_discord_changed(void) { discord_follow(true); }

// ---- a newer version: UPDATE_URL, or the newest release on GitHub (UPDATE_GITHUB), read on a thread of
// its own once at start; with UPDATE_ASSET, "Update" downloads the release's file, checks its size and
// its SHA-256 (as GitHub gives them) and installs it
static volatile LONG upd_state; // 0 nothing yet, 1 looking, 2 a newer version, 3 none newer, 4 no answer (a private repository, no network)
static char upd_version[32], upd_page[512];
static char upd_asset_url[1024];      // the release's file for this system (UPDATE_ASSET), if it may be installed
static long long upd_asset_size;
static unsigned char upd_asset_sha[32];
static volatile LONG upd_get; // 0 not asked, 1 under way, 2 checked (and on Linux put in place), 3 failed
static volatile LONG upd_pct;

// A GET: the body to sink (false from it stops), true when it all came with "200 OK". The User-Agent
// is the project's name (GitHub refuses a request without one). long_wait: a download, limited only
// when the connection stalls.
typedef bool (*HttpSink)(void *ctx, const char *data, int n);
#ifndef _WIN32
typedef struct { HttpSink sink; void *ctx; } CurlSink;
static size_t http_take(char *p, size_t size, size_t n, void *ctx) { // libcurl's write callback
  CurlSink *c = ctx;
  return c->sink(c->ctx, p, (int)(size * n)) ? size * n : 0;
}
#endif
static bool http_fetch(const char *url, HttpSink sink, void *ctx, bool long_wait) {
  bool ok = false;
#ifdef _WIN32
  typedef void *HI;
  typedef HI(WINAPI * OpenFn)(LPCWSTR, DWORD, LPCWSTR, LPCWSTR, DWORD);
  typedef BOOL(WINAPI * CrackFn)(LPCWSTR, DWORD, DWORD, void *);
  typedef HI(WINAPI * ConnectFn)(HI, LPCWSTR, WORD, DWORD);
  typedef HI(WINAPI * RequestFn)(HI, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR *, DWORD);
  typedef BOOL(WINAPI * SendFn)(HI, LPCWSTR, DWORD, void *, DWORD, DWORD, DWORD_PTR);
  typedef BOOL(WINAPI * ReceiveFn)(HI, void *);
  typedef BOOL(WINAPI * QueryFn)(HI, DWORD, LPCWSTR, void *, DWORD *, DWORD *);
  typedef BOOL(WINAPI * ReadFn)(HI, void *, DWORD, DWORD *);
  typedef BOOL(WINAPI * CloseFn)(HI);
  typedef BOOL(WINAPI * TimeoutsFn)(HI, int, int, int, int);
  HMODULE w = LoadLibraryA("winhttp.dll");
  if (!w) return false;
  OpenFn h_open = (OpenFn)(void *)GetProcAddress(w, "WinHttpOpen");
  CrackFn h_crack = (CrackFn)(void *)GetProcAddress(w, "WinHttpCrackUrl");
  ConnectFn h_connect = (ConnectFn)(void *)GetProcAddress(w, "WinHttpConnect");
  RequestFn h_request = (RequestFn)(void *)GetProcAddress(w, "WinHttpOpenRequest");
  SendFn h_send = (SendFn)(void *)GetProcAddress(w, "WinHttpSendRequest");
  ReceiveFn h_receive = (ReceiveFn)(void *)GetProcAddress(w, "WinHttpReceiveResponse");
  QueryFn h_query = (QueryFn)(void *)GetProcAddress(w, "WinHttpQueryHeaders");
  ReadFn h_read = (ReadFn)(void *)GetProcAddress(w, "WinHttpReadData");
  CloseFn h_close = (CloseFn)(void *)GetProcAddress(w, "WinHttpCloseHandle");
  TimeoutsFn h_timeouts = (TimeoutsFn)(void *)GetProcAddress(w, "WinHttpSetTimeouts");
  if (!h_open || !h_crack || !h_connect || !h_request || !h_send || !h_receive || !h_query || !h_read || !h_close) return false;
  wchar_t wurl[1024], host[256], path[2048], extra[1024];
  MultiByteToWideChar(CP_UTF8, 0, url, -1, wurl, 1024);
  struct { DWORD size; LPWSTR scheme; DWORD scheme_n; int scheme_kind; LPWSTR host; DWORD host_n; WORD port; LPWSTR user; DWORD user_n; LPWSTR pass;
           DWORD pass_n; LPWSTR path; DWORD path_n; LPWSTR extra; DWORD extra_n; } uc = {sizeof uc};
  uc.host = host, uc.host_n = 256, uc.path = path, uc.path_n = 1024, uc.scheme_n = (DWORD)-1, uc.extra = extra, uc.extra_n = 1024;
  if (!h_crack(wurl, 0, 0, &uc)) return false;
  wcsncat(path, extra, 2047 - wcslen(path)); // "?..." after the path
  HI s = h_open(L"" PROJECT_NAME, 0, NULL, NULL, 0), c = NULL, r = NULL;
  if (s && h_timeouts) h_timeouts(s, 5000, 5000, 5000, long_wait ? 30000 : 5000);
  if (s) c = h_connect(s, host, uc.port, 0);
  if (c) r = h_request(c, L"GET", path, NULL, NULL, NULL, uc.scheme_kind == 2 ? 0x00800000 /* WINHTTP_FLAG_SECURE */ : 0);
  DWORD code = 0, code_n = sizeof code;
  if (r && h_send(r, L"Accept: application/vnd.github+json\r\n", (DWORD)-1, NULL, 0, 0, 0) && h_receive(r, NULL) &&
      h_query(r, 19 | 0x20000000 /* WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER */, NULL, &code, &code_n, NULL) && code == 200) {
    static char buf[1 << 16];
    DWORD got;
    ok = true;
    while (ok && h_read(r, buf, sizeof buf, &got) && got) ok = sink(ctx, buf, (int)got);
  }
  if (r) h_close(r);
  if (c) h_close(c);
  if (s) h_close(s);
#else
  typedef void CURL;
  void *lib = dlopen("libcurl.so.4", RTLD_NOW);
  if (!lib) return false;
  CURL *(*easy_init)(void) = (CURL * (*)(void)) dlsym(lib, "curl_easy_init");
  int (*easy_setopt)(CURL *, int, ...) = (int (*)(CURL *, int, ...))dlsym(lib, "curl_easy_setopt");
  int (*easy_perform)(CURL *) = (int (*)(CURL *))dlsym(lib, "curl_easy_perform");
  void (*easy_cleanup)(CURL *) = (void (*)(CURL *))dlsym(lib, "curl_easy_cleanup");
  CURL *h = easy_init && easy_setopt && easy_perform && easy_cleanup ? easy_init() : NULL;
  if (h) {
    CurlSink cs = {sink, ctx};
    size_t (*take)(char *, size_t, size_t, void *) = http_take;
    easy_setopt(h, 10002 /* CURLOPT_URL */, url);
    easy_setopt(h, 10018 /* CURLOPT_USERAGENT */, PROJECT_NAME);
    easy_setopt(h, 20011 /* CURLOPT_WRITEFUNCTION */, take);
    easy_setopt(h, 10001 /* CURLOPT_WRITEDATA */, &cs);
    easy_setopt(h, 45 /* CURLOPT_FAILONERROR */, 1L);
    if (long_wait) {
      easy_setopt(h, 19 /* CURLOPT_LOW_SPEED_LIMIT */, 1L);
      easy_setopt(h, 20 /* CURLOPT_LOW_SPEED_TIME */, 30L);
    } else easy_setopt(h, 13 /* CURLOPT_TIMEOUT */, 10L);
    easy_setopt(h, 52 /* CURLOPT_FOLLOWLOCATION */, 1L);
    easy_setopt(h, 99 /* CURLOPT_NOSIGNAL */, 1L);
    ok = !easy_perform(h);
    easy_cleanup(h);
  }
#endif
  return ok;
}

typedef struct { char *out; int cap, n; } MemSink;
static bool mem_sink(void *ctx, const char *d, int n) { // as much as fits
  MemSink *m = ctx;
  int room = m->cap - m->n;
  memcpy(m->out + m->n, d, (size_t)(n < room ? n : room));
  m->n += n < room ? n : room;
  return true;
}
static int http_get(const char *url, char *out, int cap) { // the body, or -1
  MemSink m = {out, cap, 0};
  return http_fetch(url, mem_sink, &m, false) ? m.n : -1;
}
int dl_http_get(const char *url, char *out, int cap) { return http_get(url, out, cap); } // (the other games on line, dl_menu.c)

// ---- SHA-256 (FIPS 180-4), for the release's file
typedef struct { uint32_t h[8]; uint64_t len; unsigned char buf[64]; int n; } Sha256;
static const uint32_t sha_k[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
    0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
#define SHA_ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
static void sha_block(Sha256 *s, const unsigned char *p) {
  uint32_t w[64], v[8];
  for (int k = 0; k < 16; k++) w[k] = (uint32_t)p[4 * k] << 24 | (uint32_t)p[4 * k + 1] << 16 | (uint32_t)p[4 * k + 2] << 8 | p[4 * k + 3];
  for (int k = 16; k < 64; k++) {
    uint32_t s0 = SHA_ROR(w[k - 15], 7) ^ SHA_ROR(w[k - 15], 18) ^ (w[k - 15] >> 3), s1 = SHA_ROR(w[k - 2], 17) ^ SHA_ROR(w[k - 2], 19) ^ (w[k - 2] >> 10);
    w[k] = w[k - 16] + s0 + w[k - 7] + s1;
  }
  memcpy(v, s->h, sizeof v);
  for (int k = 0; k < 64; k++) {
    uint32_t t1 = v[7] + (SHA_ROR(v[4], 6) ^ SHA_ROR(v[4], 11) ^ SHA_ROR(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + sha_k[k] + w[k];
    uint32_t t2 = (SHA_ROR(v[0], 2) ^ SHA_ROR(v[0], 13) ^ SHA_ROR(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
    memmove(v + 1, v, 7 * sizeof v[0]);
    v[4] += t1;
    v[0] = t1 + t2;
  }
  for (int k = 0; k < 8; k++) s->h[k] += v[k];
}
static void sha_init(Sha256 *s) {
  static const uint32_t h0[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  memcpy(s->h, h0, sizeof h0);
  s->len = 0;
  s->n = 0;
}
static void sha_add(Sha256 *s, const void *data, size_t n) {
  const unsigned char *p = data;
  s->len += n;
  while (n) {
    size_t take = 64 - (size_t)s->n < n ? 64 - (size_t)s->n : n;
    memcpy(s->buf + s->n, p, take);
    s->n += (int)take, p += take, n -= take;
    if (s->n == 64) { sha_block(s, s->buf); s->n = 0; }
  }
}
static void sha_end(Sha256 *s, unsigned char out[32]) {
  uint64_t bits = s->len * 8;
  unsigned char pad = 0x80, zero = 0, len[8];
  sha_add(s, &pad, 1);
  while (s->n != 56) sha_add(s, &zero, 1);
  for (int k = 0; k < 8; k++) len[k] = (unsigned char)(bits >> (56 - 8 * k));
  sha_add(s, len, 8);
  for (int k = 0; k < 8; k++) out[4 * k] = (unsigned char)(s->h[k] >> 24), out[4 * k + 1] = (unsigned char)(s->h[k] >> 16),
                               out[4 * k + 2] = (unsigned char)(s->h[k] >> 8), out[4 * k + 3] = (unsigned char)s->h[k];
}

// ---- the little JSON GitHub's answer needs: the members of an object, one level down
static const char *json_ws(const char *p) { while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++; return p; }
static const char *json_skip(const char *p) { // past one value
  p = json_ws(p);
  if (*p == '"') {
    for (p++; *p && *p != '"'; p++)
      if (*p == '\\' && p[1]) p++;
    return *p ? p + 1 : p;
  }
  if (*p == '{' || *p == '[') {
    int depth = 0;
    for (; *p; p++) {
      if (*p == '"') { p = json_skip(p) - 1; continue; }
      if (*p == '{' || *p == '[') depth++;
      else if ((*p == '}' || *p == ']') && --depth == 0) return p + 1;
    }
    return p;
  }
  while (*p && *p != ',' && *p != '}' && *p != ']') p++;
  return p;
}
static void json_str(const char *v, char *out, int cap) { // a string value, its escapes undone (\uXXXX: ASCII only)
  int n = 0;
  v = json_ws(v);
  if (*v++ != '"') { out[0] = 0; return; }
  for (; *v && *v != '"' && n < cap - 1; v++) {
    char c = *v;
    if (c == '\\' && v[1]) {
      c = *++v;
      if (c == 'n') c = '\n';
      else if (c == 't') c = '\t';
      else if (c == 'u' && v[1] && v[2] && v[3] && v[4]) { c = (char)strtol((char[]){v[1], v[2], v[3], v[4], 0}, NULL, 16); v += 4; }
    }
    out[n++] = c;
  }
  out[n] = 0;
}
// Calls found(key, value) for each member of the object at p ('{'); returns past it.
static const char *json_members(const char *p, void (*found)(const char *key, const char *value, void *ctx), void *ctx) {
  p = json_ws(p);
  if (*p != '{') return json_skip(p);
  p++;
  for (;;) {
    p = json_ws(p);
    if (*p != '"') break;
    char key[64];
    json_str(p, key, sizeof key);
    p = json_ws(json_skip(p));
    if (*p++ != ':') break;
    const char *v = json_ws(p);
    found(key, v, ctx);
    p = json_ws(json_skip(v));
    if (*p == ',') p++;
    else break;
  }
  p = json_ws(p);
  return *p == '}' ? p + 1 : p;
}

typedef struct { char name[256], url[1024], digest[96]; long long size; } Asset;
typedef struct { char tag[64], page[512]; Asset pick; bool picked; } Release;
static void asset_member(const char *key, const char *v, void *ctx) {
  Asset *a = ctx;
  if (!strcmp(key, "name")) json_str(v, a->name, sizeof a->name);
  else if (!strcmp(key, "browser_download_url")) json_str(v, a->url, sizeof a->url);
  else if (!strcmp(key, "digest")) json_str(v, a->digest, sizeof a->digest);
  else if (!strcmp(key, "size")) a->size = strtoll(v, NULL, 10);
}
static void release_member(const char *key, const char *v, void *ctx) {
  Release *r = ctx;
  if (!strcmp(key, "tag_name")) json_str(v, r->tag, sizeof r->tag);
  else if (!strcmp(key, "html_url")) json_str(v, r->page, sizeof r->page);
  else if (!strcmp(key, "assets") && *v == '[') { // the release's files: the one of this system
    const char *p = json_ws(v + 1);
    while (*p == '{') {
      Asset a = {0};
      p = json_ws(json_members(p, asset_member, &a));
      if (UPDATE_ASSET[0] && !strcmp(a.name, UPDATE_ASSET)) { r->pick = a; r->picked = true; }
      if (*p == ',') p = json_ws(p + 1);
    }
  }
}
static int hex_digit(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

// "1.10" > "1.9": the numbers compared one by one
static int version_cmp(const char *a, const char *b) {
  while (*a || *b) {
    long x = strtol(a, (char **)&a, 10), y = strtol(b, (char **)&b, 10);
    if (x != y) return x < y ? -1 : 1;
    if (*a == '.') a++;
    if (*b == '.') b++;
    if ((*a && (*a < '0' || *a > '9')) || (*b && (*b < '0' || *b > '9'))) break;
  }
  return 0;
}

// The release's file may be installed: a name, a size, a SHA-256 from GitHub, and https (or the local
// server of the tests, when UPDATE_GITHUB_API is one)
static bool asset_ok(const Asset *a) {
  if (a->size <= 0 || a->size > (2LL << 30) || strncmp(a->digest, "sha256:", 7) || strlen(a->digest) != 7 + 64) return false;
  for (int k = 0; k < 32; k++) {
    int hi = hex_digit(a->digest[7 + 2 * k]), lo = hex_digit(a->digest[8 + 2 * k]);
    if (hi < 0 || lo < 0) return false;
    upd_asset_sha[k] = (unsigned char)(hi << 4 | lo);
  }
  bool local = !strncmp(UPDATE_GITHUB_API, "http://127.0.0.1:", 17);
  return !strncmp(a->url, "https://", 8) || (local && !strncmp(a->url, "http://127.0.0.1:", 17));
}

static DWORD WINAPI update_thread(void *arg) {
  (void)arg;
  LONG result = 4;
  if (UPDATE_GITHUB[0]) { // GitHub's newest release (not the drafts nor the pre-releases)
    int cap = 1 << 19;
    char *body = malloc((size_t)cap + 1);
    int n = body ? http_get(UPDATE_GITHUB_API "/repos/" UPDATE_GITHUB "/releases/latest", body, cap) : -1;
    if (n > 0) {
      body[n] = 0;
      static Release r;
      memset(&r, 0, sizeof r);
      json_members(body, release_member, &r);
      const char *v = r.tag[0] == 'v' || r.tag[0] == 'V' ? r.tag + 1 : r.tag;
      snprintf(upd_version, sizeof upd_version, "%s", *v >= '0' && *v <= '9' ? v : "");
      snprintf(upd_page, sizeof upd_page, "%s", !strncmp(r.page, "http", 4) ? r.page : "");
      if (upd_version[0]) result = 3; // an answer, with a version
      if (r.picked && asset_ok(&r.pick)) {
        snprintf(upd_asset_url, sizeof upd_asset_url, "%s", r.pick.url);
        upd_asset_size = r.pick.size;
      }
      if (upd_version[0] && dl_game->version && version_cmp(upd_version, dl_game->version) > 0) result = 2;
    }
    free(body);
  } else {
    char body[2048];
    int n = http_get(UPDATE_URL, body, sizeof body - 1);
    if (n > 0) {
      body[n] = 0;
      char *nl = strpbrk(body, "\r\n");
      char *page = nl ? nl + strspn(nl, "\r\n") : NULL;
      if (nl) *nl = 0;
      if (page) page[strcspn(page, "\r\n")] = 0;
      snprintf(upd_version, sizeof upd_version, "%s", body[0] >= '0' && body[0] <= '9' ? body : ""); // an error's page is no version
      snprintf(upd_page, sizeof upd_page, "%s", page && !strncmp(page, "http", 4) ? page : "");
      if (upd_version[0]) result = 3;
      if (upd_version[0] && dl_game->version && version_cmp(upd_version, dl_game->version) > 0) result = 2;
    }
  }
  InterlockedExchange(&upd_state, result);
  return 0;
}

void dl_online_start(void) {
#ifdef _WIN32
  static bool cleaned; // the installer of an update done before, left in the temporary folder
  if (!cleaned && UPDATE_ASSET[0] != 0 && upd_get == 0) {
    cleaned = true;
    char dir[MAX_PATH], file[MAX_PATH];
    GetTempPathA(MAX_PATH, dir);
    snprintf(file, sizeof file, "%s%s-update\\%s", dir, FILE_STEM, UPDATE_ASSET);
    DeleteFileA(file);
    snprintf(file, sizeof file, "%s%s-update", dir, FILE_STEM);
    RemoveDirectoryA(file);
  }
#endif
  if (DL_UPDATE_ON && dl_cfg.updates) dl_others_online(); // the other games' list on line, with the same leave
  if (!DL_UPDATE_ON || !dl_cfg.updates || upd_state == 1) return;
  InterlockedExchange(&upd_state, 1);
  HANDLE t = CreateThread(NULL, 0, update_thread, NULL, 0, NULL);
  if (t) CloseHandle(t);
  else upd_state = 4;
}

const wchar_t *dl_update_text(void) {
  static wchar_t out[96];
  if (!dl_cfg.updates) return NULL;
  if (upd_state == 2) _snwprintf(out, 95, TX(T_UPD_NEW), upd_version);
  else if (upd_state == 3 && dl_cfg.updates) lstrcpynW(out, TX(T_UPD_NONE), 96);
  else return NULL;
  out[95] = 0;
  return upd_state == 2 || dl_mode == M_PAGE ? out : NULL; // "the newest" only on the Internet page
}

void dl_update_open(void) {
  if (upd_state == 2 && upd_page[0]) ShellExecuteA(dl_hwnd, "open", upd_page, NULL, NULL, SW_SHOWNORMAL);
}

// ---- "Update": the release's file downloaded and checked on a thread, then installed
static char upd_file[MAX_PATH];
#ifdef _WIN32
static bool update_run; // Windows: the installer is started once this program has closed
#endif

typedef struct { FILE *f; Sha256 sha; long long got; } FileSink;
static bool file_sink(void *ctx, const char *d, int n) {
  FileSink *s = ctx;
  if (s->got + n > upd_asset_size || fwrite(d, 1, (size_t)n, s->f) != (size_t)n) return false; // more than GitHub said: refused
  sha_add(&s->sha, d, (size_t)n);
  s->got += n;
  InterlockedExchange(&upd_pct, (LONG)(s->got * 100 / upd_asset_size));
  return true;
}

#ifndef _WIN32
// Linux: the archive's files put in place of the program's, never over the player's own (project.h's
// personal folders and files); each file is renamed in, so that a running program is not cut short
static int run_wait(char *const argv[]) {
  pid_t pid;
  if (posix_spawnp(&pid, argv[0], NULL, NULL, argv, environ)) return -1;
  int status = 0;
  return waitpid(pid, &status, 0) == pid && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}
static char apply_top[MAX_PATH];
static int apply_failed;
static bool personal(const char *rel) {
  static const char *const folders[] = {SETUP_PERSONAL_FOLDERS, NULL}, *const files[] = {SETUP_PERSONAL_FILES, NULL};
  size_t first = strcspn(rel, "/");
  if (!strncmp(rel, ".update", 7) && first == 7) return true;
  for (int k = 0; folders[k]; k++)
    if (strlen(folders[k]) == first && !strncmp(rel, folders[k], first)) return true;
  if (!rel[first]) // a file next to the program
    for (int k = 0; files[k]; k++)
      if (!fnmatch(files[k], rel, 0)) return true;
  return false;
}
static void apply_dir(const char *dir) { // each file under dir, put in its place beside the program
  DIR *d = opendir(dir);
  struct dirent *e;
  while (d && (e = readdir(d))) {
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
    char path[MAX_PATH * 2];
    snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
    struct stat st;
    if (lstat(path, &st)) { apply_failed++; continue; }
    const char *rel = path + strlen(apply_top) + 1;
    if (personal(rel)) continue;
    if (S_ISDIR(st.st_mode)) { apply_dir(path); continue; }
    char to[MAX_PATH * 3];
    snprintf(to, sizeof to, "%s%s", dl_base_dir, rel);
    for (char *c = strchr(to + strlen(dl_base_dir), '/'); c; c = strchr(c + 1, '/')) { *c = 0; mkdir(to, 0755); *c = '/'; }
    if (rename(path, to)) apply_failed++;
  }
  if (d) closedir(d);
}
static bool update_apply(const char *archive) {
  char dir[MAX_PATH];
  snprintf(dir, sizeof dir, "%s.update" DL_SEP "new", dl_base_dir);
  char *rm[] = {"rm", "-rf", dir, NULL};
  run_wait(rm);
  char *mk[] = {"mkdir", "-p", dir, NULL};
  char *tar[] = {"tar", "-xzf", (char *)archive, "-C", dir, NULL};
  if (run_wait(mk) || run_wait(tar)) return false; // nothing is replaced before the archive is all out
  // the archive's one folder (Game-linux-x86_64/), or its files themselves
  snprintf(apply_top, sizeof apply_top, "%s", dir);
  DIR *d = opendir(dir);
  int entries = 0;
  char only[256] = "";
  struct dirent *e;
  while (d && (e = readdir(d)))
    if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) { entries++; snprintf(only, sizeof only, "%s", e->d_name); }
  if (d) closedir(d);
  struct stat st;
  char inner[MAX_PATH * 2];
  snprintf(inner, sizeof inner, "%s/%s", dir, only);
  if (entries == 1 && !stat(inner, &st) && S_ISDIR(st.st_mode)) snprintf(apply_top, sizeof apply_top, "%s", inner);
  apply_failed = 0;
  apply_dir(apply_top);
  run_wait(rm);
  return !apply_failed;
}
#endif

static DWORD WINAPI install_thread(void *arg) {
  (void)arg;
#ifdef _WIN32
  char dir[MAX_PATH];
  GetTempPathA(MAX_PATH, dir);
  snprintf(upd_file, sizeof upd_file, "%s%s-update", dir, FILE_STEM);
  CreateDirectoryA(upd_file, NULL);
  snprintf(upd_file, sizeof upd_file, "%s%s-update\\%s", dir, FILE_STEM, UPDATE_ASSET);
#else
  snprintf(upd_file, sizeof upd_file, "%s.update", dl_base_dir);
  mkdir(upd_file, 0755);
  snprintf(upd_file, sizeof upd_file, "%s.update/%s", dl_base_dir, UPDATE_ASSET);
#endif
  FileSink s = {fopen(upd_file, "wb")};
  sha_init(&s.sha);
  bool ok = s.f && http_fetch(upd_asset_url, file_sink, &s, true);
  if (s.f) fclose(s.f);
  unsigned char got[32];
  sha_end(&s.sha, got);
  ok = ok && s.got == upd_asset_size && !memcmp(got, upd_asset_sha, 32); // the file GitHub described, to the byte
#ifndef _WIN32
  ok = ok && update_apply(upd_file);
  remove(upd_file); // put in place: the archive is no longer needed
#endif
  if (!ok) remove(upd_file);
  InterlockedExchange(&upd_get, ok ? 2 : 3);
  return 0;
}

void dl_update_install(void) {
  if (upd_get == 1 || upd_get == 2) return;
  if (upd_state != 2) { if (upd_state == 3) dl_note(TX(T_UPD_NONE)); return; } // no answer (a private repository...): nothing to say
  if (!upd_asset_url[0]) { dl_update_open(); return; } // no file to install: its page
  InterlockedExchange(&upd_pct, 0);
  InterlockedExchange(&upd_get, 1);
  HANDLE t = CreateThread(NULL, 0, install_thread, NULL, 0, NULL);
  if (t) CloseHandle(t);
  else upd_get = 3;
  dl_dirty = true;
}

bool dl_update_installable(void) { return upd_asset_url[0] != 0; }

void dl_update_sample(void) {
  snprintf(upd_version, sizeof upd_version, "9.9");
  snprintf(upd_asset_url, sizeof upd_asset_url, "http://127.0.0.1/sample");
  upd_state = 2;
}

const wchar_t *dl_update_install_show(int v) {
  (void)v;
  static wchar_t out[32];
  if (upd_state != 2) return upd_state == 3 ? TX(T_UPD_ST_NONE) : L"";
  if (!upd_asset_url[0]) return TX(T_UPD_ST_PAGE);
  if (upd_get == 1) { _snwprintf(out, 31, L"%ld %%", upd_pct); out[31] = 0; return out; }
  if (upd_get == 2) return TX(T_UPD_ST_READY);
  if (upd_get == 3) return TX(T_UPD_ST_FAIL);
  _snwprintf(out, 31, L"%hs", upd_version);
  out[31] = 0;
  return out;
}

static void update_follow(void) {
  static LONG shown_pct = -1, told;
  static DWORD ready_at;
  if (upd_get == 1 && upd_pct != shown_pct) { shown_pct = upd_pct; dl_dirty = true; }
  if (upd_get == 3 && !told) { told = 1; dl_note(TX(T_UPD_FAIL_NOTE)); dl_dirty = true; }
  if (upd_get == 2) {
    if (!ready_at) { ready_at = GetTickCount() | 1; dl_note(TX(T_UPD_RESTART)); dl_dirty = true; }
    else if (GetTickCount() - ready_at > 1500) { // the note seen, then the program closes as usual
#ifdef _WIN32
      update_run = true; // the installer, once this window is gone
      dl_running = false;
#else
      dl_relaunch(); // its new files are in place: started again
#endif
    }
  }
}

void dl_online_follow(void) {
  static LONG told;
  if (upd_state == 2 && dl_cfg.updates) dl_net_newer(); // "the new version's page" and "Update" only now
  update_follow();
  static bool test_once; // DL_TEST_UPDATE (tests): "Update" chosen by itself once a file to install is found
  if (!test_once && upd_state == 2 && upd_asset_url[0] && getenv("DL_TEST_UPDATE")) {
    test_once = true;
#ifdef _WIN32
    SetEnvironmentVariableA("DL_TEST_UPDATE", NULL); // not for the program started again afterwards
#else
    unsetenv("DL_TEST_UPDATE");
#endif
    dl_update_install();
  }
  if (upd_state == 2 && !told && dl_cfg.updates && dl_mode != M_GAME) { // once, in the menus: a note, and "Play" says it
    told = 1;
    dl_note(dl_update_text());
    dl_dirty = true;
  }
  discord_follow(false);
}

// ---------------------------------------------------------------- run-ahead
// The picture one or two frames ahead of the input (DlGame.run_ahead): the frame is played for good
// (its sound is heard), its state kept, then the frames ahead are played with the same buttons (their
// picture is shown, their sound is not), and the state put back.
static bool ahead_now, pic_unused;
static void *ahead_state;
static size_t ahead_cap;

bool dl_running_ahead(void) { return ahead_now; }
bool dl_picture_unused(void) { return pic_unused; }

// On a slow computer (2.97, asked for Kahna, which should play on very weak machines) run-ahead
// lowers itself rather than slow the game: play_frame's time (the frame, the frames ahead and the two
// copies of the state) is added up over a second of the game's pictures (or of the clock, when they come
// slower); over 70 % of a picture's time, one frame ahead less for now (down to none); with the next
// level's cost guessed under 45 % for three such seconds in a row, one more again, never above the
// player's setting, which is not changed. A lone picture that took over four times its time (a state
// loaded, the window moved) is not counted.
static int ahead_level = -1, ahead_want = -1, ahead_n, ahead_calm, ahead_lowered, ahead_raised;
static double ahead_sum;

static int ahead_use_now(void) { return ahead_want > 0 ? ahead_level : 0; }

static int ahead_use(int want) {
  if (want != ahead_want) { ahead_want = want; ahead_level = want; ahead_n = 0; ahead_sum = 0; ahead_calm = 0; }
  return ahead_level;
}

static void ahead_cost(double ms) {
  double fps = dl_game->fps > 0 ? dl_game->fps : 60.0, budget = 1000.0 / fps;
  static bool spike;
  if (ms > budget * 4 && !spike) { spike = true; return; }
  spike = false;
  ahead_sum += ms;
  if (++ahead_n < (int)fps && (ahead_sum < 1000 || ahead_n < 4)) return;
  double avg = ahead_sum / ahead_n;
  ahead_n = 0;
  ahead_sum = 0;
  if (avg > budget * 0.7 && ahead_level > 0) {
    ahead_level--;
    ahead_lowered++;
    ahead_calm = 0;
  } else if (ahead_level < ahead_want && avg * (ahead_level + 2) / (ahead_level + 1) < budget * 0.45) {
    if (++ahead_calm >= 3) { ahead_level++; ahead_raised++; ahead_calm = 0; }
  } else ahead_calm = 0;
}
bool dl_ahead_ok(void) { return dl_game->frame && !dl_game->pace_by_game && dl_game->run_ahead && dl_game->state_size && dl_game->state_to_mem && dl_game->state_from_mem; }

// dl_picture_same: the frame taken for good gave the picture of last time again (the frames run ahead
// do not count)
static bool pic_same, frame_same; // (frame_same: this frame() gave no new picture, run ahead or not)
void dl_picture_same(void) {
  if (!ahead_now) pic_same = true;
  frame_same = true;
}

// The game has not given a real picture yet since it started: only the same one again, or black ones
// (a console still starting, a BIOS screen); the preview says so instead of staying black (2.55). Over
// at the first picture with something in it (or in a shared texture), and after a minute at most.
bool dl_pic_waiting = true;
static void pic_wait_check(void) {
  static DWORD first;
  static bool timed;
  if (!timed) { first = GetTickCount(); timed = true; }
  bool real = dl_pic_shared;
  if (!real && !frame_same && dl_pic_w > 0 && dl_pic_h > 0) {
    size_t n = (size_t)dl_pic_w * (size_t)dl_pic_h;
    for (size_t k = 0; k < n && !real; k++) real = (dl_pic[k] & 0xFFFFFF) != 0;
  }
  if (real || GetTickCount() - first > 60000) {
    dl_pic_waiting = false;
    dl_dirty = true; // the preview shown in its place
  }
}

// The game's frame(): its picture is in dl_pic, unless it says the picture is in its shared texture.
bool dl_pic_shared;
u32 dl_pic_serial;
int dl_frame(const DlInput *in, s16 *audio, int audio_max) {
  dl_pic_release(); // the game may write its texture again
  dl_pic_shared = false;
  frame_same = false;
  int n = dl_game->frame(in, dl_pic, audio, audio_max);
  if (!frame_same) dl_pic_serial++;
  if (dl_pic_waiting && !pic_unused) pic_wait_check(); // (a picture not shown may be left undrawn)
  return n;
}

// want: the frames ahead the player asked for (0 outside play at the normal speed); fewer on a slow
// computer (ahead_use). dl_picture_unused() is true for the frames whose picture is not shown: the one
// taken for good and the middle ones, when frames run ahead.
static int play_frame(const DlInput *in, s16 *audio, int audio_max, int want) {
  pic_same = false;
  bool can = want > 0 && dl_ahead_ok();
  size_t size = can ? dl_game->state_size() : 0;
  if (size > ahead_cap) {
    void *more = realloc(ahead_state, size);
    if (more) ahead_state = more, ahead_cap = size;
    else size = 0;
  }
  bool rec = dl_mode == M_GAME && dl_started; // (3.20) the frames taken for good in play, with --record
  if (!size) {
    if (rec) rec_begin(in);
    int n = dl_frame(in, audio, audio_max);
    if (rec) rec_end();
    return n;
  }
  int ahead = ahead_use(want);
  LARGE_INTEGER t0, t1, f;
  QueryPerformanceCounter(&t0);
  pic_unused = ahead > 0;
  if (rec) rec_begin(in);
  int n = dl_frame(in, audio, audio_max);
  if (rec) rec_end();
  if (ahead > 0 && rec && rec_open) rec_ahead = true;
  if (ahead > 0) {
    static s16 silent[8192];
    dl_game->state_to_mem(ahead_state);
    ahead_now = true;
    for (int k = 0; k < ahead; k++) {
      pic_unused = k < ahead - 1;
      dl_frame(in, silent, audio_max < 4096 ? audio_max : 4096);
    }
    ahead_now = false;
    dl_game->state_from_mem(ahead_state);
  }
  pic_unused = false;
  QueryPerformanceCounter(&t1);
  QueryPerformanceFrequency(&f);
  ahead_cost((double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart);
  return n;
}

// ---------------------------------------------------------------- recording and replaying play (3.20)
// --record <file>: straight into play (no session taken up), each frame taken for good written: the
// players' input, the mouse as dl_mouse answered the game, a digit key (dl_digits) given before it; at
// the start the game's state if it can copy it (DlGame.state_to_mem), so that a replay starts from the
// same point. Loading a state, rewinding or "Restart" ends the recording (the game's state then comes
// from elsewhere). At the close: "record: frames N, picture P, state S".
// --replay <file>: no window, as fast as the computer goes, the frames given again, then "replay:
// frames N, picture P, state S"; the same P and S as the record's when the game depends only on its
// input. --frame-hashes <file>: each frame's picture's fingerprint, one a line, to find the first that
// differs. --monkey <seed> [--monkey-secs N] [--monkey-still S]: N seconds of play (60) at random, no
// window, as fast as the computer goes, to find crashes and freezes; "frozen" when the picture stays the
// same S seconds (30); with --record, the run is kept to be replayed. Nothing of the player's is saved by
// DarkLauncher in a replay or a monkey's run (dl_checking), and no achievement unlocks.
static FILE *rec_file;
static long long rec_frames;
static RecFrame rec_now;          // the frame being recorded
static int rec_digit;             // a digit key given since the last frame
static bool rec_mouse_taken;      // dl_mouse answered once this frame (what the record keeps)

// a fingerprint of n bytes, eight at a time (a 4K picture in a few milliseconds)
static uint64_t bytes_hash(const void *data, size_t n) {
  uint64_t h = 1469598103934665603ULL, w;
  const u8 *p = data;
  size_t k = 0;
  for (; k + 8 <= n; k += 8) { memcpy(&w, p + k, 8); h = (h ^ w) * 0x100000001B3ULL; h ^= h >> 29; }
  for (; k < n; k++) h = (h ^ p[k]) * 0x100000001B3ULL;
  return h ^ n;
}

static uint64_t pic_hash(void) {
  if (dl_pic_shared) dl_pic_fetch();
  return bytes_hash(dl_pic, (size_t)dl_pic_w * dl_pic_h * 4) ^ (uint64_t)dl_pic_w << 32 ^ (uint64_t)dl_pic_h;
}

// the game's state's fingerprint, as text ("none" when it cannot copy it)
static void state_hash(char *out, size_t max) {
  size_t size = dl_game->state_size && dl_game->state_to_mem ? dl_game->state_size() : 0;
  u8 *buf = size ? malloc(size) : NULL;
  if (!buf) { snprintf(out, max, "none"); return; }
  dl_game->state_to_mem(buf);
  uint64_t h = bytes_hash(buf, size);
  free(buf);
  snprintf(out, max, "%016llx", (unsigned long long)h);
}

void dl_rec_digit(int digit) { if (rec_open) rec_digit = digit; }

// a frame taken for good begins (its input) and ends (written, with what dl_mouse answered)
static void rec_begin(const DlInput *in) {
  if (!rec_open) return;
  if (!rec_header) { // the header and the state at the first frame
    size_t size = dl_game->state_size && dl_game->state_to_mem ? dl_game->state_size() : 0;
    u8 *buf = size ? malloc(size) : NULL;
    if (!buf) size = 0;
    else dl_game->state_to_mem(buf);
    static char enh_values[2048]; // (3.31) the enhancements' values: a replay gives them back
    int enh_count = dl_enh_line(enh_values, sizeof enh_values);
    fprintf(rec_file, "DLREC 1 %s %s %s players=%d frame=%u state=%zu enh=%d\n", FILE_STEM, DL_VERSION,
            dl_game->version ? dl_game->version : "-", dl_game->players == 2 ? 2 : 1, (unsigned)sizeof(RecFrame), size, enh_count > 0);
    if (enh_count > 0) fprintf(rec_file, "ENH %s\n", enh_values);
    if (size) fwrite(buf, 1, size, rec_file);
    free(buf);
    rec_header = true;
  }
  memset(&rec_now, 0, sizeof rec_now);
  rec_now.in[0] = in[0];
  if (dl_game->players == 2) rec_now.in[1] = in[1];
  rec_now.digit = (uint8_t)rec_digit;
  rec_digit = 0;
  rec_mouse_taken = false;
}
static void rec_end(void) {
  if (!rec_open) return;
  fwrite(&rec_now, sizeof rec_now, 1, rec_file);
  rec_frames++;
}

// what dl_mouse answered the game this frame (the first answer; a recording keeps it)
static void rec_mouse(bool inside, double x, double y, unsigned buttons, int wheel) {
  if (!rec_open || rec_mouse_taken) return;
  rec_mouse_taken = true;
  rec_now.minside = inside;
  rec_now.mx = (float)x, rec_now.my = (float)y;
  rec_now.mbuttons = buttons;
  rec_now.mwheel = wheel;
}

// the recording ends: why (NULL: the program closes), and its summary
static void rec_close(const char *why) {
  if (!rec_open) return;
  rec_open = false;
  fclose(rec_file);
  rec_file = NULL;
  char st[32], pic[40];
  state_hash(st, sizeof st);
  if (rec_ahead) snprintf(pic, sizeof pic, "(run ahead)"); // the state is the proof then
  else snprintf(pic, sizeof pic, "%016llx", (unsigned long long)pic_hash());
  printf("record: frames %lld, picture %s, state %s%s%s\n", rec_frames, pic, st, why ? "; stopped: " : "", why ? why : "");
  fflush(stdout);
}
void dl_rec_break(const char *why) { if (rec_open && rec_header) rec_close(why); }

static bool rec_start(void) {
  rec_file = fopen(rec_path, "wb");
  if (!rec_file) { printf("record: cannot write %s\n", rec_path); fflush(stdout); return false; }
  rec_open = true;
  return true;
}

// The monkey's buttons: a direction held a while, buttons tapped (A most, Start and Select seldom), the
// sticks with the direction (DlGame.analog), the second player the same way; the mouse and the digits
// now and then for a game that takes them.
static uint64_t mk_s = 88172645463325252ULL;
static u32 mk_rand(void) { mk_s ^= mk_s << 13; mk_s ^= mk_s >> 7; mk_s ^= mk_s << 17; return (u32)(mk_s >> 16); }
static void monkey_input(DlInput *in, int player) {
  static u32 dir[2], held[2];
  static int dir_left[2], btn_left[2];
  static const u32 dirs[] = {0, DL_UP, DL_DOWN, DL_LEFT, DL_RIGHT, DL_UP | DL_LEFT, DL_UP | DL_RIGHT, DL_DOWN | DL_LEFT, DL_DOWN | DL_RIGHT};
  if (dir_left[player]-- <= 0) { dir[player] = dirs[mk_rand() % 9]; dir_left[player] = 10 + (int)(mk_rand() % 50); }
  if (btn_left[player]-- <= 0) {
    if (held[player]) held[player] = 0; // let go a while after each press
    else {
      u32 r = mk_rand() % 1000;
      held[player] = r < 400 ? DL_A : r < 650 ? DL_B : r < 730 ? DL_X : r < 810 ? DL_Y : r < 870 ? DL_L : r < 930 ? DL_R
                   : r < 950 ? DL_START : r < 960 ? DL_SELECT : r < 975 && dl_game->extra_buttons ? (DL_L2 << (mk_rand() % 4)) & dl_game->extra_buttons : 0;
    }
    btn_left[player] = 2 + (int)(mk_rand() % 7);
  }
  in->buttons = dir[player] | held[player];
  if (dl_game->analog) {
    in->lx = (int16_t)(dir[player] & DL_LEFT ? -24000 : dir[player] & DL_RIGHT ? 24000 : 0);
    in->ly = (int16_t)(dir[player] & DL_DOWN ? -24000 : dir[player] & DL_UP ? 24000 : 0);
    in->rx = in->ry = 0;
  }
}

// --replay and --monkey: the frames one after the other without the window, then the summary. 0 when
// it went through (a monkey's run without a freeze), 3 frozen, 1 a file that cannot be used.
static int replay_run(void) {
  static s16 audio[1 << 16];
  FILE *f = NULL;
  u8 *state = NULL;
  size_t state_n = 0;
  if (replay_path) {
    f = fopen(replay_path, "rb");
    char line[512], stem[128], dlv[32], gv[64];
    int players = 0;
    unsigned fsize = 0;
    if (!f || !fgets(line, sizeof line, f) ||
        sscanf(line, "DLREC 1 %127s %31s %63s players=%d frame=%u state=%zu", stem, dlv, gv, &players, &fsize, &state_n) != 6) {
      printf("replay: %s is not a recording\n", replay_path);
      if (f) fclose(f);
      return 1;
    }
    const char *has_enh = strstr(line, " enh=");
    if (has_enh && atoi(has_enh + 5) > 0) { // (3.31) the enhancements as they were recorded
      static char enh_line[2048];
      if (!fgets(enh_line, sizeof enh_line, f) || strncmp(enh_line, "ENH ", 4)) { printf("replay: %s is not a recording\n", replay_path); fclose(f); return 1; }
      dl_enh_apply(enh_line + 4);
    }
    if (strcmp(stem, FILE_STEM) || fsize != sizeof(RecFrame)) {
      printf("replay: %s was recorded by %s (DarkLauncher %s), not by this program\n", replay_path, stem, dlv);
      fclose(f);
      return 1;
    }
    size_t have = dl_game->state_size && dl_game->state_from_mem ? dl_game->state_size() : 0;
    if (state_n && state_n != have) { printf("replay: its state has %zu bytes, the game's %zu\n", state_n, have); fclose(f); return 1; }
    state = state_n ? malloc(state_n) : NULL;
    if (state_n && (!state || fread(state, 1, state_n, f) != state_n)) { printf("replay: its state cannot be read\n"); free(state); fclose(f); return 1; }
  }
  if (monkey_seed >= 0) mk_s = (uint64_t)monkey_seed * 0x9E3779B97F4A7C15ULL + 1;
  if (rec_path && !rec_start()) { if (f) fclose(f); free(state); return 1; }
  if (!dl_state_taken && dl_game->begin) dl_game->begin();
  dl_started = true;
  dl_mode = M_GAME;
  if (state) dl_game->state_from_mem(state);
  free(state);
  FILE *hf = hashes_path ? fopen(hashes_path, "w") : NULL;
  double fps = dl_game->fps > 0 ? dl_game->fps : 60;
  long long total = monkey_seed >= 0 ? (long long)(monkey_secs * fps) : -1, n = 0, still = 0, longest = 0, longest_at = 0;
  uint64_t last = 0;
  RecFrame r;
  for (;;) {
    if (f) { if (fread(&r, sizeof r, 1, f) != 1) break; }
    else {
      if (n >= total) break;
      memset(&r, 0, sizeof r);
      monkey_input(&r.in[0], 0);
      if (dl_game->players == 2) monkey_input(&r.in[1], 1);
      if (dl_game->mouse_in_game) {
        r.minside = 1;
        r.mx = (float)(mk_rand() % (unsigned)(dl_pic_w > 0 ? dl_pic_w : 1)), r.my = (float)(mk_rand() % (unsigned)(dl_pic_h > 0 ? dl_pic_h : 1));
        r.mbuttons = mk_rand() % 20 == 0 ? 1u << (mk_rand() % 2) : 0;
      }
      r.digit = (uint8_t)(mk_rand() % 200 == 0 ? 1 + mk_rand() % 9 : 0);
    }
    rec_given = &r;
    if (r.digit) dl_digit_fire(r.digit);
    rec_digit = r.digit;
    rec_begin(r.in);
    if (rec_open) rec_now = r; // (the monkey's mouse and digit too: dl_mouse answers from r, not the player's)
    dl_frame(r.in, audio, (int)(sizeof audio / sizeof audio[0] / 2));
    rec_end();
    n++;
    uint64_t h = pic_hash();
    if (hf) fprintf(hf, "%lld %016llx\n", n, (unsigned long long)h);
    if (n > 1 && h == last) { if (++still > longest) longest = still, longest_at = n - still; }
    else still = 0;
    last = h;
  }
  rec_given = NULL;
  if (f) fclose(f);
  if (hf) fclose(hf);
  char st[32];
  state_hash(st, sizeof st);
  bool frozen = monkey_seed >= 0 && longest / fps >= monkey_still;
  if (monkey_seed >= 0)
    printf("monkey: frames %lld (%.0f s of play), picture %016llx, state %s, longest still picture %.1f s from frame %lld%s\n",
           n, n / fps, (unsigned long long)last, st, longest / fps, longest_at, frozen ? ": frozen" : "");
  else printf("replay: frames %lld, picture %016llx, state %s\n", n, (unsigned long long)last, st);
  fflush(stdout);
  rec_close(NULL);
  return frozen ? 3 : 0;
}

// ---------------------------------------------------------------- using the computer lightly
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

// The waits of the main loop: a high resolution timer (Windows 10 1803 and later), so that the
// program sleeps until the next picture instead of waking every millisecond; without one, the
// system's clock at 1 ms (timeBeginPeriod). A message (a key, the mouse, the window) ends a wait.
static HANDLE wait_timer;

static void wait_start(void) {
  wait_timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
  if (!wait_timer) timeBeginPeriod(1);
}
static void wait_stop(void) {
  if (wait_timer) CloseHandle(wait_timer);
  else timeEndPeriod(1);
  wait_timer = NULL;
}

// Waits until about ms milliseconds from now, or a message. To the moment (the game's pictures), the
// last quarter of a millisecond is left to the loop, which checks the clock itself: a timer may wake
// a little late. Otherwise (the menus) the whole time is slept.
static void wait_ms(double ms, bool to_the_moment) {
  if (wait_timer) {
    double margin = to_the_moment ? 0.25 : 0;
    if (ms <= margin + 0.05) return;
    LARGE_INTEGER due = {.QuadPart = -(LONGLONG)((ms - margin) * 10000)}; // in 100 ns, from now
    if (SetWaitableTimer(wait_timer, &due, 0, NULL, NULL, FALSE)) {
      MsgWaitForMultipleObjects(1, &wait_timer, FALSE, INFINITE, QS_ALLINPUT);
      return;
    }
  }
  if (ms > 1.5) MsgWaitForMultipleObjects(0, NULL, FALSE, (DWORD)(ms - 1), QS_ALLINPUT);
}

// ---------------------------------------------------------------- --gpu-check DIR
// The graphics card path drawn into its back buffer and read back into PNG files (nothing is taken
// from the screen): the setup screen, the Picture page, the game with each filter, "Try it full
// size". Returns 0 when every picture was made, 3 when the graphics card could not be used.
// Before the checks draw (--gpu-check, --ui-audit): on Android the window is the whole screen, which
// Android gives it once a first picture has been shown, so pictures until its size has settled (five
// seconds at most). Elsewhere the window has its size at once.
void dl_window_settle(void) {
#ifdef __ANDROID__
  DWORD until = GetTickCount() + 5000;
  for (RECT was = {0}, now; GetTickCount() < until; was = now) {
    MSG msg;
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
    if (dl_gpu_ready()) dl_gpu_show(true, false);
    else ReleaseDC(dl_hwnd, GetDC(dl_hwnd)); // (the window's own picture shown)
    Sleep(250);
    GetClientRect(dl_hwnd, &now);
    if (now.right == was.right && now.bottom == was.bottom) break;
  }
#endif
}

static int gpu_check(void) {
  dl_no_fade = true; // the pictures as they are at once
  static s16 tmp[8192];
  SetWindowPos(dl_hwnd, NULL, 0, 0, 1280 + 16, 800 + 39, SWP_NOMOVE | SWP_NOZORDER);
  ShowWindow(dl_hwnd, SW_SHOWNOACTIVATE);
  dl_cfg.gpu = 1;
  dl_gpu_prepare();
  DWORD until = GetTickCount() + 15000;
  while (!dl_gpu_ready() && GetTickCount() < until) {
    MSG msg;
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
    Sleep(20);
  }
  if (!dl_gpu_ready()) { printf("gpu check: the graphics card cannot be used\n"); return 3; }
  dl_window_settle();
  int fresh = 0;
  for (int k = 0; k < 90 && dl_game->frame; k++) {
    pic_same = false;
    dl_frame((DlInput[2]){{k > 30 ? DL_LEFT | DL_UP : 0}}, tmp, 4096); // (two players: in[1] too)
    if (!pic_same) fresh++;
  }
  if (DL_OUTSIDE) printf("gpu check: the game runs outside DarkLauncher: the setup screen only\n");
  else printf("gpu check: the game gave 90 pictures, %d new%s\n", fresh, fresh ? "" : " (it makes none: the pictures below show its last one)");
  dl_toast_sample(); // over the game's pictures, when it has achievements
  static const struct { const char *name; int mode, page, smooth, scan, crt, fps; } shots[] = {
      {"menu", M_SIDE, -1, 0, 0, 0, 0},     {"image_page", M_PAGE, DL_PAGE_IMAGE, 0, 0, 0, 0}, {"game_sharp", M_GAME, -1, 0, 0, 0, 1},
      {"game_smooth", M_GAME, -1, 1, 0, 0, 2}, {"game_edges", M_GAME, -1, 2, 0, 0, 0},       {"game_xbr", M_GAME, -1, 3, 0, 0, 0},
      {"game_scanlines", M_GAME, -1, 0, 3, 0, 0},
      {"game_crt_flat", M_GAME, -1, 0, 0, 1, 0}, {"game_crt_curved", M_GAME, -1, 0, 0, 2, 0}, {"try", M_TRY, -1, 0, 0, 0, 1},
      {"pause", M_PAUSE, -1, 0, 0, 0, 0},
  };
  int failed = 0;
  for (size_t k = 0; k < sizeof shots / sizeof shots[0]; k++) {
    if (DL_OUTSIDE && k > 0) break; // no game, no Picture page: the setup screen alone
    dl_cfg.pause_menu = 1;
    if (shots[k].mode == M_PAUSE) dl_pause_open();
    dl_mode = shots[k].mode;
    dl_side = 0;
    if (shots[k].page >= 0) { dl_cur = shots[k].page; dl_sel = 2; }
    dl_cfg.smooth = shots[k].smooth;
    dl_cfg.scanlines = shots[k].scan;
    dl_cfg.crt = shots[k].crt;
    dl_cfg.show_fps = shots[k].fps;
    dl_fps_shown = 60, dl_perf_worst = 17, dl_perf_sound = 45, dl_fps_serial++; // (game_smooth: the detailed counter, 3.10)
    snprintf(dl_shot_path, sizeof dl_shot_path, "%s" DL_SEP "gpu_%s.png", gpu_check_dir, shots[k].name);
    dl_shot_ok = false;
    bool shown = dl_gpu_show(true, false);
    printf("gpu check: %-16s %s\n", shots[k].name, shown && dl_shot_ok ? "ok" : "FAILED");
    if (!shown || !dl_shot_ok) failed++;
    dl_shot_path[0] = 0;
  }
  dl_gpu_stop();
  return failed ? 2 : 0;
}

// ---------------------------------------------------------------- main
static char start_back[256]; // started again by dl_relaunch: where to go
static bool start_crashed;   // the last run did not close normally: safe mode

// The start dl_run and dl_over_start share: the command line, the settings, the pages, safe mode, where
// a relaunch goes. -1: go on; otherwise the exit code to end with at once.
static int prepare(const DlGame *game, int argc, char **argv) {
  dl_game = game;
  GetModuleFileNameA(NULL, dl_base_dir, MAX_PATH);
  char *slash = strrchr(dl_base_dir, DL_SEPC);
  if (slash) slash[1] = 0;
  snprintf(ini_path, sizeof ini_path, "%s" FILE_STEM ".ini", dl_base_dir);
  bool version = false;
  const char *export_to = NULL, *import_from = NULL;
  for (int k = 1; k < argc; k++) {
    if (!strcmp(argv[k], "--ui-audit") && k + 1 < argc) dl_audit_dir = argv[++k];
    else if (!strcmp(argv[k], "--gpu-check") && k + 1 < argc) gpu_check_dir = argv[++k];
    else if (!strcmp(argv[k], "--bench") && k + 1 < argc) bench_secs = atoi(argv[++k]);
    else if (!strcmp(argv[k], "--all-games")) dl_all_games = true;
    else if (!strcmp(argv[k], "--play")) play_now = true;
    else if (!strcmp(argv[k], "--direct")) play_now = direct = true;
    else if (!strcmp(argv[k], "--record") && k + 1 < argc) rec_path = argv[++k], play_now = true; // (3.20) straight into play, recorded
    else if (!strcmp(argv[k], "--replay") && k + 1 < argc) replay_path = argv[++k];               // (3.20) a recording played again, no window
    else if (!strcmp(argv[k], "--frame-hashes") && k + 1 < argc) hashes_path = argv[++k];
    else if (!strcmp(argv[k], "--monkey") && k + 1 < argc) monkey_seed = atoll(argv[++k]);         // (3.20) play at random, no window
    else if (!strcmp(argv[k], "--monkey-secs") && k + 1 < argc) monkey_secs = atoi(argv[++k]);
    else if (!strcmp(argv[k], "--monkey-still") && k + 1 < argc) monkey_still = atoi(argv[++k]);
    else if (!strcmp(argv[k], "--nomouse")) dl_no_mouse = true;
    else if (!strcmp(argv[k], "--version")) version = true;
    else if (!strcmp(argv[k], "--export-saves") && k + 1 < argc) export_to = argv[++k];   // (3.10) the saves into that .zip, then nothing else
    else if (!strcmp(argv[k], "--import-saves") && k + 1 < argc) import_from = argv[++k]; // (3.10) that .zip's saves here, then nothing else
    else if (!strcmp(argv[k], "--ini") && k + 1 < argc) snprintf(ini_path, sizeof ini_path, "%s", argv[++k]);
  }
  // the folders of the reports made when missing (the folder itself only, not its parents)
  if (dl_audit_dir) CreateDirectoryA(dl_audit_dir, NULL);
  if (gpu_check_dir) CreateDirectoryA(gpu_check_dir, NULL);
  { // started from a terminal: print there (--ui-audit reports)
    HANDLE ho = GetStdHandle(STD_OUTPUT_HANDLE);
    if ((!ho || ho == INVALID_HANDLE_VALUE || GetFileType(ho) == FILE_TYPE_UNKNOWN) && AttachConsole(ATTACH_PARENT_PROCESS)) {
      freopen("CONOUT$", "w", stdout);
      freopen("CONOUT$", "w", stderr);
    }
  }
  if (version) { // --version: DarkLauncher's, then nothing else
    printf("DarkLauncher " DL_VERSION "\n");
    fflush(stdout);
    return 0;
  }
  console_detect();
  if (dl_console) {
    printf("console mode (%s)\n", console_why);
    fflush(stdout);
    dl_input_kind = DL_IN_XBOX; // the controller's buttons in the footer from the start
  }
  SetProcessDPIAware();
  int pw = game->width > 0 ? game->width : 1, ph = game->height > 0 ? game->height : 1; // a game outside DarkLauncher may give 0
  dl_pic = calloc((size_t)pw * ph, 4);
  dl_pic_w = pw;
  dl_pic_h = ph;
  dl_pic_aspect = game->aspect > 0 ? game->aspect : (double)pw / ph;
  scan_buf = malloc((size_t)pw * ph * 3 * 4);
  cvd_buf = malloc((size_t)pw * ph * 3 * 4);
  if (!dl_pic || !scan_buf) return 1;

  // settings: the kit's, then the game's
  dl_cfg.ui_lang = dl_lang_default();
  add_setting("ui_lang", &dl_cfg.ui_lang, 0, DL_LANGS - 1, 0);
  add_setting("fullscreen", &dl_cfg.fullscreen, 0, 1, 0);
  if (game->look == DL_LOOK_MODERN) dl_cfg.smooth = 1; // a high-definition picture: smoothed, also after "Defaults"
  add_setting("integer_scale", &dl_cfg.integer_scale, 0, 1, 1);
  add_setting("smooth", &dl_cfg.smooth, 0, 3, 1); // 3: xBR (2.65)
  add_setting("scanlines", &dl_cfg.scanlines, 0, 4, 1);
  add_setting("show_fps", &dl_cfg.show_fps, 0, 2, 1); // 2: detailed (3.10)
  add_setting("gpu", &dl_cfg.gpu, 0, 1, 1);
  add_setting("crt", &dl_cfg.crt, 0, 2, 1);
  add_setting("hdr", &dl_cfg.hdr, 0, 4, 1);
  add_setting("vsync", &dl_cfg.vsync, 0, 1, 1);
  add_setting("volume", &dl_cfg.volume, 0, 10, 2);
  add_setting("menu_sound", &dl_cfg.menu_sound, 0, 1, 2);
  if (game->turbo_default == 2 || game->turbo_default == 4) dl_cfg.turbo = game->turbo_default; // the game's (2.96), also after "Defaults"
  add_setting("turbo", &dl_cfg.turbo, 0, 4, 2);
  add_setting("pause_menu", &dl_cfg.pause_menu, 0, 1, 2);
  add_setting("bg_pause", &dl_cfg.bg_pause, 0, 1, 2);
  if (game->rumble) add_setting("rumble", &dl_cfg.rumble, 0, 1, 2);
  if (dl_ahead_ok()) add_setting("run_ahead", &dl_cfg.ahead, 0, 2, 2);
  if (DISCORD_APP_ID[0]) add_setting("discord", &dl_cfg.discord, 0, 1, 0); // kept by "Defaults": the player's choice
  dl_cfg.updates = UPDATE_DEFAULT_ON ? 1 : 0; // its value at first, which "Defaults" keeps as the player's choice
  if (DL_UPDATE_ON) add_setting("update_check", &dl_cfg.updates, 0, 1, 0);
  add_setting("state_slot", &dl_slot, 0, DL_SLOTS - 1, 0);
  add_setting("a11y_contrast", &dl_cfg.contrast, 0, 1, 0); // kept by "Defaults": a player who needs them keeps them
  add_setting("a11y_cvd", &dl_cfg.cvd, 0, 3, 0);
  add_setting("a11y_still", &dl_cfg.still, 0, 1, 0);
  add_setting("a11y_big_help", &dl_cfg.big_help, 0, 1, 0);
  add_setting("news_seen", &dl_news_seen, 0, 0x7FFFFFFF, 0);
  if (!game->play_seconds) add_setting("play_time", &play_time, 0, 0x7FFFFFFF, 0); // kept by "Defaults"
  add_setting("win_x", &dl_cfg.win_x, -32000, 32000, 0);
  add_setting("win_y", &dl_cfg.win_y, -32000, 32000, 0);
  add_setting("win_w", &dl_cfg.win_w, 0, 32000, 0);
  add_setting("win_h", &dl_cfg.win_h, 0, 32000, 0);
  dl_input_init();
  dl_menu_init();
  if (game->setup) game->setup();
  dl_menu_finish();
  settings_load();
  // what the game's look does not offer, as it leaves it (a settings file of another kind of game)
  if (game->look == DL_LOOK_MODERN) dl_cfg.integer_scale = 0, dl_cfg.smooth = 1;
  if (game->look == DL_LOOK_RETRO3D && dl_cfg.smooth > 1) dl_cfg.smooth = 1;
  dl_start_values();
  if (!dl_lang_ok(dl_cfg.ui_lang)) dl_cfg.ui_lang = dl_lang_default(); // a language this game's texts do not have
  for (int k = 0; k < setting_n; k++) saved[k] = *settings[k].value; // as read: nothing to write yet
  if (export_to || import_from) { // the saves taken elsewhere from the command line (3.10): done, then the end
    int code = export_to ? dl_saves_export_to(export_to) : dl_saves_import_from(import_from);
    if (import_from && !code) settings_save(); // (the time played that came with them)
    printf("%s saves: %s\n", export_to ? "export" : "import", code ? "failed" : "ok");
    fflush(stdout);
    return code;
  }
  start_crashed = !dl_audit_dir && !gpu_check_dir && !bench_secs && last_run_failed();
  if (start_crashed) { report_write(); safe_start(); }
  if (!dl_audit_dir && !gpu_check_dir && !bench_secs) {
    char p[MAX_PATH + 16];
    snprintf(p, sizeof p, "%s.relaunch", ini_path);
    FILE *f = fopen(p, "r");
    if (f) {
      if (!fgets(start_back, sizeof start_back, f)) start_back[0] = 0;
      fclose(f);
      DeleteFileA(p);
    }
  }
  return -1;
}

// The first page shown: safe mode after a crash, where a relaunch said, the first start's pages, the
// news of a new version; or straight into the game (--play, --bench).
static void first_page(void) {
  if (start_crashed) dl_safe_page_open();
  else if (!strncmp(start_back, "welcome", 7)) dl_welcome_open(); // the game file chosen (Android): on to the first start's pages
  else if (!bench_secs && !play_now && dl_rom_needed()) dl_rom_page_open();
  else if (!strncmp(start_back, "play", 4)) { if (!dl_session_resume()) dl_play(); } // as "Play": the session first
  else if (start_back[0] && dl_menu_back(start_back)) {}
  else if (first_start && !bench_secs && !play_now) dl_welcome_open();
  else if (!bench_secs && !play_now) dl_news_open();
  else if (direct) { if (!dl_session_resume()) dl_play(); } // as "Play": the session first
  else if (bench_secs || play_now) dl_play();
}

// Each turn: where the player is, in the running mark, every ten seconds (and at once when they go
// elsewhere), for a crash report; a note that has just ended goes away.
static void mark_follow(void) {
  static DWORD marked;
  static int marked_mode = -1;
  if (!bench_secs && (GetTickCount() - marked > 10000 || dl_mode != marked_mode)) {
    marked = GetTickCount();
    marked_mode = dl_mode;
    run_mark_write();
  }
  static bool noted;
  bool now_noted = dl_note_now() != NULL;
  if (noted && !now_noted) dl_dirty = true;
  noted = now_noted;
}

static int finish(void);

// DL_PROFILE (tests only): the time each part of dl_run's loop took, and the main thread's processor
// time in it, printed after --bench's line
static bool prof_on;
static double prof_ms[12], prof_cpu[12]; // the clock's time; the processor's (cycles on Windows, ns on Linux)
static LARGE_INTEGER prof_t;
static double prof_c;
static u32 prof_turns, prof_msgs; // the turns of the loop, the messages dispatched
static const char *const prof_name[12] = {"messages", "pads", "mouse", "gpu_follow", "follows", "game", "rewind", "sound", "show", "wait", "other"};
enum { PR_MSG, PR_PADS, PR_MOUSE, PR_GPU, PR_FOLLOW, PR_GAME, PR_REWIND, PR_SOUND, PR_SHOW, PR_WAIT, PR_OTHER };
static double prof_thread(void) { // the main thread's processor time so far, in ms (Linux) or cycles (Windows)
#ifdef _WIN32
  ULONG64 c = 0;
  QueryThreadCycleTime(GetCurrentThread(), &c);
  return (double)c;
#else
  struct timespec ts;
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
  return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
#endif
}
static double prof_thread_ms(void) { // the same in ms (GetThreadTimes: in steps of 15.6 ms, for the whole only)
#ifdef _WIN32
  FILETIME a, b, k, u;
  GetThreadTimes(GetCurrentThread(), &a, &b, &k, &u);
  return (((ULONG64)k.dwHighDateTime << 32 | k.dwLowDateTime) + ((ULONG64)u.dwHighDateTime << 32 | u.dwLowDateTime)) / 1e4;
#else
  return prof_thread();
#endif
}
static void prof(int part) { // the time since the last call, counted to part
  if (!prof_on) return;
  LARGE_INTEGER t, fq;
  QueryPerformanceCounter(&t);
  QueryPerformanceFrequency(&fq);
  double c = prof_thread();
  if (prof_t.QuadPart) prof_ms[part] += (double)(t.QuadPart - prof_t.QuadPart) * 1000.0 / (double)fq.QuadPart, prof_cpu[part] += c - prof_c;
  prof_t = t;
  prof_c = c;
}
static void prof_print(u32 frames, double cpu_ms) { // cpu_ms: the main thread's processor time during the bench
  double all = 0;
  for (int k = 0; k <= PR_OTHER; k++) all += prof_cpu[k];
  printf("profile: main thread %.0f ms of processor time, %.3f ms a picture; %.2f turns of the loop and %.2f messages a picture\n", cpu_ms, cpu_ms / (frames ? frames : 1),
         (double)prof_turns / (frames ? frames : 1), (double)prof_msgs / (frames ? frames : 1));
  for (int k = 0; k <= PR_OTHER; k++) {
    double ms = all > 0 ? prof_cpu[k] / all * cpu_ms : 0;
    printf("profile %-10s processor %7.1f ms (%.3f a picture), clock %7.1f ms\n", prof_name[k], ms, ms / (frames ? frames : 1), prof_ms[k]);
  }
}

int dl_run(const DlGame *game, int argc, char **argv) {
  int code = prepare(game, argc, argv);
  if (code >= 0) return code;

  // window: where it was last time, otherwise 1280 x 800 in the middle of the screen
  WNDCLASSW wc = {0};
  wc.lpfnWndProc = wnd_proc;
  wc.hInstance = GetModuleHandleW(NULL);
  wc.lpszClassName = L"" WINDOW_CLASS;
  wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
  wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));
  RegisterClassW(&wc);
  RECT r = {0, 0, 1280, 800};
  AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
  int ww = r.right - r.left, wh = r.bottom - r.top;
  int wx = (GetSystemMetrics(SM_CXSCREEN) - ww) / 2, wy = (GetSystemMetrics(SM_CYSCREEN) - wh) / 2;
  if (dl_cfg.win_w >= 400 && dl_cfg.win_h >= 300 && !dl_audit_dir && !gpu_check_dir) {
    RECT want = {dl_cfg.win_x, dl_cfg.win_y, dl_cfg.win_x + dl_cfg.win_w, dl_cfg.win_y + dl_cfg.win_h};
    if (MonitorFromRect(&want, MONITOR_DEFAULTTONULL)) { wx = dl_cfg.win_x; wy = dl_cfg.win_y; ww = dl_cfg.win_w; wh = dl_cfg.win_h; }
  }
  dl_hwnd = CreateWindowW(wc.lpszClassName, L"" PROJECT_TITLE, WS_OVERLAPPEDWINDOW, wx, wy, ww, wh, NULL, NULL, wc.hInstance, NULL);
  if (!dl_hwnd) return 1;
  if (dl_audit_dir) {
    // the picture of a first frame, then every page; nothing is saved
    if (game->start) game->start();
    dl_start_done = true;
    static s16 tmp[8192];
    if (game->frame) dl_frame((DlInput[2]){{0}}, tmp, 4096);
    ShowWindow(dl_hwnd, SW_SHOWNOACTIVATE);
    int issues = dl_audit();
    game_quit(true);
    return issues;
  }
  if (replay_path || monkey_seed >= 0) { // (3.20) the window never shown, nothing saved
    if (game->start && !game->start()) return 1;
    dl_start_done = true;
    int r = replay_run();
    game_quit(true);
    return r;
  }
  if (gpu_check_dir) { // nothing is saved
    if (game->start && !game->start()) return 1;
    dl_start_done = true;
    int failed = gpu_check();
    game_quit(true);
    return failed;
  }
  if (bench_secs && DL_OUTSIDE) { printf("bench: the game runs outside DarkLauncher: nothing to measure\n"); return 0; }
  if (!bench_secs) { run_mark_write(); crash_before = SetUnhandledExceptionFilter(crash_filter); } // the marker is removed when the program closes normally
  if (rec_path) rec_start(); // (3.20) --record: its header comes with the first frame of play
  if (dl_cfg.gpu) dl_gpu_prepare(); // the shaders, on a second thread; GDI shows the first pictures
  ShowWindow(dl_hwnd, SW_SHOW);
  bool want_full = dl_cfg.fullscreen || dl_console, forced = dl_console && !dl_cfg.fullscreen;
  dl_cfg.fullscreen = 0;
  if (want_full) dl_toggle_fullscreen();
  full_forced = forced;
  if (dl_console) dl_pointer_hide(true);
  if (game->start && !game->start()) { run_mark_clear(); return 1; } // the game said why: not a crash
  dl_start_done = true;
  ui_window_icon();
  audio_init();
  wait_start();

  LARGE_INTEGER fq, now, next, fps_t0;
  QueryPerformanceFrequency(&fq);
  QueryPerformanceCounter(&next);
  fps_t0 = next;
  int fps_frames = 0;
  // the pace set by the game (DlGame.pace_by_game): frame() again at once, fps only the most a second
  bool by_game = game->pace_by_game;
  double period = by_game ? (game->fps > 0 ? fq.QuadPart / game->fps : 0) : fq.QuadPart / (game->fps > 0 ? game->fps : 60.0);
  int audio_max = game->audio_rate > 0 ? (int)(game->audio_rate / (game->fps > 0 && !by_game ? game->fps : 20.0)) * 2 + 64 : 0;
  LARGE_INTEGER game_shown = {0}; // by the game's pace: when its picture was last shown
  bool unshown = false;            // and a newer one waits for the screen's next refresh
  u32 bench_shown = 0;
  s16 *audio = audio_max ? malloc((size_t)audio_max * 4) : NULL;
  u32 bench_frames = 0, bench_gaps = 0, bench_new = 0; // bench_new: the pictures that were not the last one again (dl_picture_same)
  int bench_worst = 0; // the longest time between two pictures, once started (ms)
  u32 bench_turbo = 0, bench_rewind = 0;                // pictures made in fast forward, rewind steps taken
  if (!bench_secs) dl_online_start();
  first_page();
  LARGE_INTEGER bench_t0, menu_next = {0}; // menu_next: when the sky behind the setup screen moves next
  bool paused_shown = false;               // the pause menu on screen as it is (drawn again only once it changes)
  u32 paused_serial = 0;                   // and the game's picture under it (dl_pic_serial)
  QueryPerformanceCounter(&bench_t0);
  prof_on = getenv("DL_PROFILE") != NULL;
  double prof_start = prof_thread_ms();
  while (dl_running) {
    if (bench_secs) {
      QueryPerformanceCounter(&now);
      double t = (double)(now.QuadPart - bench_t0.QuadPart) / (double)fq.QuadPart;
      if (t >= bench_secs) {
        printf("bench: %u pictures in %.1f s (%.2f per second), sound gaps %u, new pictures %u (%.2f per second)", bench_frames, t,
               bench_frames / t, bench_gaps, bench_new, bench_new / t);
        if (by_game) printf(", shown %u (%.2f per second, the screen %d Hz)", bench_shown, bench_shown / t, dl_screen_hz());
        if (ahead_want > 0) printf(", run-ahead %d of %d (lowered %d, raised %d)", ahead_level, ahead_want, ahead_lowered, ahead_raised);
        if (bench_turbo) printf(", fast forward %u pictures", bench_turbo);
        if (bench_rewind) printf(", rewind %u steps", bench_rewind);
        printf(", longest gap %d ms", bench_worst);
        printf("\n");
        if (prof_on) prof_print(bench_frames, prof_thread_ms() - prof_start);
        break;
      }
    }
    prof(PR_OTHER);
    prof_turns++;
    MSG msg;
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
      prof_msgs++;
    }
    if (!dl_running) break;
#ifdef _WIN32
    if (dl_gpu_window_stale()) window_renew(); // GDI from now on, in a window that showed the flip model
#endif
    prof(PR_MSG);
    dl_pad_poll();
    prof(PR_PADS);
    mouse_follow();
    prof(PR_MOUSE);
    dl_gpu_follow(false);
    prof(PR_GPU);
    if (!bench_secs) dl_online_follow();
    mark_follow();
    dl_others_follow();
    dl_pick_follow();
#ifdef __ANDROID__
    { // Android's keyboard while a slot's name is typed with it
      static bool typing;
      if (dl_saves_typing() != typing) dl_win32_text_input(typing = !typing);
    }
#endif
    dl_shows_follow();
    if (!bench_secs) settings_follow();
    prof(PR_FOLLOW);
    // rewind: its key held while playing goes back, a step every 90 ms
    if (dl_mode == M_GAME && dl_started && dl_rewind_ok() && dl_in_front() && dl_key_held(dl_hot_vk[HK_REWIND])) {
      bool stepped = dl_rewind_step();
      bench_rewind += stepped;
      if (stepped && !(dl_gpu_ready() && dl_gpu_show(false, false))) {
        HDC dc = GetDC(dl_hwnd);
        present(dc);
        ReleaseDC(dl_hwnd, dc);
      }
      audio_pump();
      Sleep(2);
      QueryPerformanceCounter(&next);
      continue;
    }
    dl_rewind_end();
    // the game runs while it is played, and, before it is started, behind the setup screen (its own
    // title or demo shows in the preview); once started, the setup screen pauses it, and so may
    // another window in front (not in a bench: it measures the game played, whatever window is in front)
    // (outside DarkLauncher, DlGame.play: no game here, only the setup screen)
    bool run = (dl_mode == M_GAME || !dl_started) && game->frame, bg_pause = dl_cfg.bg_pause && !bench_secs;
    if (dl_mode == M_GAME && bg_pause && !dl_in_front()) run = false;
    // a window put away in the taskbar: nothing is drawn, and with "Pause in background" the game
    // waits too (its title behind the setup screen as well)
    bool hidden = IsIconic(dl_hwnd);
    if (hidden && bg_pause) run = false;
    if (dl_mode != M_PAUSE || hidden) paused_shown = false;
    if (dl_mode != M_GAME || hidden || dl_gpu_ready()) present_stale = true;
    // fast forward: several pictures of the game for one, without their sound
    bool turbo = dl_mode == M_GAME && !(dl_hides() & DL_HIDE_TURBO) && (dl_turbo_held() || (dl_started && game->turbo && game->turbo()));
    int speed = !turbo ? 1 : dl_cfg.turbo == 2 ? 2 : dl_cfg.turbo == 4 ? 4 : 12;
    // the menus' cushion of sound (menu_cushion) is dropped once the game is played: it would be heard
    // late otherwise
    static bool cushioned;
    bool menus = dl_mode != M_GAME;
    if (!menus && cushioned) {
      waveOutReset(wave_out);
      cushioned = false;
    }
    // the wait for the screen refresh is skipped whenever the sound is running short: sound first
    int queued = wave_out ? audio_queued() : 0;
    bool sound_ok = !wave_out || queued >= 3;
    // paced by the sound: a picture whenever fewer than three buffers (about 50 ms) wait to be played,
    // in the menus fewer than their cushion
    bool pace = game->pace_by_sound && wave_out && !turbo && !by_game;
    int ahead = menus ? menu_cushion() : 3;
    // smooth motion: each picture takes several screen refreshes, so the screen sets the pace; the
    // sound, a little short then, is stretched by a few samples, which cannot be heard
    int steps = dl_mode == M_GAME && !turbo && !hidden && !by_game && dl_gpu_ready() ? dl_gpu_steps() : 1;
    if (steps > 1) pace = false;
    audio_stretch = steps > 1 && wave_out && queued < 3 ? 8 : 0;
    { // the sound waiting too long in play: shortened from 150 ms until it is under 120 ms again, by
      // 0.5 % to 4 % as it is longer (2 % at 170 ms); never in the menus (their cushion) nor in fast forward
      static bool trimming;
      int rate = game->audio_rate > 0 ? game->audio_rate : 48000;
      int wait = wave_out ? (int)(((long long)queued * ABUF_FRAMES + ring_n) * 1000 / rate) : 0;
      if (dl_mode != M_GAME || turbo || !wave_out) trimming = false;
      else if (wait > 150) trimming = true;
      else if (wait < 120) trimming = false;
      int per = (wait - 120) * 40 / 100;
      audio_trim = trimming ? (per < 5 ? 5 : per > 40 ? 40 : per) : 0;
    }
    if (bench_frames > 120 && wave_out && queued == 0 && run) bench_gaps++; // the sound card ran dry
    static int play_gaps; // (for DlGame.log: the sound card ran dry in play)
    if (wave_out && queued == 0 && run && dl_mode == M_GAME && dl_started) play_gaps++;
    if (!bench_secs) diag_follow(dl_mode == M_GAME && dl_started && run, queued, pace, by_game, steps, play_gaps);
    play_time_follow(dl_mode == M_GAME && dl_started && run);
    QueryPerformanceCounter(&now);
    if (run && (steps > 1 || (pace ? queued < ahead : now.QuadPart >= next.QuadPart))) {
      DlInput in[2] = {{0}}; // the players' (in[1]: DlGame.players 2)
      if (dl_mode == M_GAME) dl_game_input(in);
      prof(PR_OTHER);
      for (int k = 0; k < speed; k++) {
        // run-ahead only in play, at the normal speed
        int n = play_frame(in, audio, audio_max, dl_mode == M_GAME && dl_started && speed == 1 ? dl_cfg.ahead : 0);
        if (n > 0 && audio && !turbo) audio_add(audio, n);
        prof(PR_GAME);
        if (dl_mode == M_GAME && dl_started) dl_rewind_snap();
        fps_frames++;
        bench_frames++;
        bench_turbo += turbo;
        if (!pic_same) bench_new++;
      }
      next.QuadPart += (LONGLONG)period;
      if (now.QuadPart - next.QuadPart > (LONGLONG)(period * 4)) next = now; // far behind: no catching up
      // in the menus, more pictures of the game until the sound has its cushion again (after a turn
      // spent drawing the setup screen): the music and the preview keep their pace however long the
      // drawing takes; the game stays that much ahead of the clock
      for (int k = 0; menus && wave_out && !by_game && k < 12; k++) { // (a game at its own pace makes its sound in its own time)
        audio_pump();
        if (audio_queued() >= ahead) break;
        int n = play_frame(in, audio, audio_max, 0);
        if (n > 0 && audio) audio_add(audio, n);
        cushioned = true;
        fps_frames++;
        bench_frames++;
        if (!pic_same) bench_new++;
      }
      { // the slowest gap between two pictures this second, for the detailed counter (3.10)
        static LARGE_INTEGER last_pic;
        if (last_pic.QuadPart) {
          int gap = (int)((now.QuadPart - last_pic.QuadPart) * 1000 / fq.QuadPart);
          if (gap > perf_worst_now) perf_worst_now = gap;
          if (bench_frames > 120 && gap > bench_worst) bench_worst = gap;
        }
        last_pic = now;
      }
      if (now.QuadPart - fps_t0.QuadPart >= fq.QuadPart) {
        dl_fps_shown = fps_frames;
        fps_frames = 0;
        fps_t0 = now;
        dl_perf_worst = perf_worst_now;
        perf_worst_now = 0;
        int rate = dl_game->audio_rate > 0 ? dl_game->audio_rate : 48000;
        dl_perf_sound = wave_out ? (int)(((long long)audio_queued() * ABUF_FRAMES + ring_n) * 1000 / rate) : -1;
        dl_fps_serial++;
      }
      // whether the sound can wait for the screen's refresh (16 ms at most), counted with this picture's
      // sound: counted before it, a game paced by the sound (a picture made whenever fewer than three
      // buffers wait) never had the sync, and on Linux, where the sound is read in larger packets, its
      // pictures came unevenly and the screen showed some of them only (40 of 60 under Steam's gamescope)
      prof(PR_OTHER);
      if (wave_out) {
        audio_pump();
        sound_ok = audio_queued() >= 2;
      }
      prof(PR_SOUND);
      // a refresh the screen does not give (a window it does not show: on Linux the wait for the sync can
      // then last a second): without the sync for two seconds, so that neither the sound nor the game waits
      // In the menus (the game running behind them) always, as over a paused game: unsynced, the pictures
      // went out in bursts while the sound took its cushion, and Steam's gamescope showed 40 of them.
      static DWORD sync_back;
      bool vsync = (dl_mode == M_GAME ? dl_cfg.vsync : 1) && sound_ok && !turbo && (int)(GetTickCount() - sync_back) >= 0;
      LARGE_INTEGER shown_at;
      QueryPerformanceCounter(&shown_at);
      // by the game's pace, in play: the newest picture once a screen refresh; one that comes sooner
      // waits (unshown), and the one before it is never shown
      bool show = true;
      dl_present_latest = by_game && !menus;
      if (dl_present_latest) {
        show = shown_at.QuadPart - game_shown.QuadPart >= (LONGLONG)(fq.QuadPart / dl_screen_hz()) - fq.QuadPart / 1000;
        unshown = !show;
        if (show) game_shown = shown_at, bench_shown++;
      }
      if (hidden || !show) { // minimized: nothing drawn
      } else if (menus && dl_gpu_ready()) {
        // the menus over the game running behind them: at the screen's pace (60 at most), the game's last
        // picture in the preview, not once for each of its pictures (they come in bursts while the sound
        // takes its cushion: with the sky's between them Steam's gamescope counted 80 to 90, its sync not
        // holding them back); a change shows at once
        if (dl_dirty || shown_at.QuadPart >= menu_next.QuadPart) {
          menu_next.QuadPart = shown_at.QuadPart + (LONGLONG)(fq.QuadPart / 60.0) - fq.QuadPart / 1000;
          if (dl_gpu_show(dl_dirty, vsync)) dl_dirty = false;
        }
      } else if (dl_gpu_ready() && dl_gpu_show(dl_dirty, vsync)) {
        dl_dirty = false;
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        if (vsync && t.QuadPart - shown_at.QuadPart > fq.QuadPart / 10) sync_back = GetTickCount() + 2000;
      } else if (dl_mode != M_GAME || present_needed()) { // (Linux: ReleaseDC sends the window's picture)
        HDC dc = GetDC(dl_hwnd);
        if (dl_mode == M_GAME) present(dc);
        else if (dl_dirty) { dl_draw_menu(dc); dl_dirty = false; }
        else dl_draw_preview(dc);
        ReleaseDC(dl_hwnd, dc);
        if (vsync && !dl_present_latest) DwmFlush();
      } else if (vsync && !dl_present_latest) DwmFlush(); // the same picture: the screen's pace kept
    } else if (by_game && unshown && !menus && !hidden &&
               now.QuadPart - game_shown.QuadPart >= (LONGLONG)(fq.QuadPart / dl_screen_hz()) - fq.QuadPart / 1000) {
      // the game's newest picture, which waited for this refresh
      game_shown = now, unshown = false, bench_shown++;
      dl_present_latest = true;
      if (dl_gpu_ready() && dl_gpu_show(dl_dirty, dl_cfg.vsync)) dl_dirty = false;
      else {
        HDC dc = GetDC(dl_hwnd);
        present(dc);
        ReleaseDC(dl_hwnd, dc);
      }
    } else if (hidden) { // minimized: nothing drawn
    } else if ((!run || menus) && dl_gpu_ready()) {
      // the setup screen over a paused game: the sky moves at 60 pictures a second at most, however
      // fast the screen; a change shows at once. Over the game running behind it too, between its
      // pictures (its sound has its cushion: the game waits, the screen does not)
      // The pause menu has no sky and the game is paused: drawn again only when something changed, as
      // GDI does (2.98; before, 60 times a second, the game's picture sent to the graphics card each time)
      QueryPerformanceCounter(&now);
      bool still = dl_mode == M_PAUSE && paused_shown && !dl_dirty && paused_serial == dl_pic_serial;
      bool due = dl_dirty || now.QuadPart >= menu_next.QuadPart;
      if (due) menu_next.QuadPart = now.QuadPart + (LONGLONG)(fq.QuadPart / 60.0) - fq.QuadPart / 1000; // a little early: the refresh after it
      if (due && !still) {
        bool shown = dl_gpu_show(dl_dirty, true);
        if (shown) dl_dirty = false;
        paused_shown = shown && dl_mode == M_PAUSE;
        paused_serial = dl_pic_serial;
      }
    } else if (!run && dl_dirty) {
      HDC dc = GetDC(dl_hwnd);
      dl_draw_menu(dc);
      dl_dirty = false;
      ReleaseDC(dl_hwnd, dc);
    }
    prof(PR_SHOW);
    audio_pump();
    prof(PR_SOUND);
    QueryPerformanceCounter(&now);
    if (run && pace && audio_event && !menus) { // paced by the sound: until a buffer has been played (one lasts 10 to 16 ms)
      // (not while the sound is short already: on Linux it is read in packets of several buffers, whose
      // one signal left the game a picture behind each time)
      if (audio_queued() < ahead) continue;
      MsgWaitForMultipleObjects(1, &audio_event, FALSE, (DWORD)(ABUF_FRAMES * 1000 / dl_game->audio_rate + 2), QS_ALLINPUT);
      prof(PR_WAIT);
      continue;
    }
    // in the menus the screen's next picture sets the wait (the sound's signals come every 43 ms on
    // Linux with large packets: the menus were shown 40 times a second), the game's next one if sooner
    double to_frame = pace ? 2 : (next.QuadPart - now.QuadPart) * 1000.0 / fq.QuadPart, to_sky = (menu_next.QuadPart - now.QuadPart) * 1000.0 / fq.QuadPart;
    double to_show = (game_shown.QuadPart + fq.QuadPart / dl_screen_hz() - now.QuadPart) * 1000.0 / fq.QuadPart;
    if (by_game && unshown && !menus && to_show < to_frame) to_frame = to_show; // the waiting picture's refresh, if sooner
    double left_ms = run && !menus ? (steps > 1 ? 0 : to_frame)
                   : hidden ? 100
                   : dl_gpu_ready() ? (run && !pace && to_frame < to_sky ? to_frame : to_sky)
                   : run ? to_frame
                   : 10;
    prof(PR_OTHER);
    wait_ms(left_ms, run);
    prof(PR_WAIT);
  }
  wait_stop();
  if (bench_secs) { game_quit(true); dl_gpu_stop(); if (wave_out) { waveOutReset(wave_out); waveOutClose(wave_out); } return 0; } // nothing is saved
  return finish();
}

// The game's quit() when the program closes, and at the end of a check if the game asks for it
// (DlGame.quit_in_checks, 3.13: 3.12 always called it there, and Kahna's quit() saves its SRAM); over
// the game (dl_over) the end is the game's.
static void game_quit(bool check) {
  if (dl_game->quit && !dl_over && (!check || dl_game->quit_in_checks)) dl_game->quit();
}

bool dl_checking(void) { return dl_audit_dir || gpu_check_dir || bench_secs || replay_path || monkey_seed >= 0; }

// The end dl_run and dl_over_end share: the window's place, the session and the settings kept, the
// running mark removed, then an update's installer or the program again if asked for. Over the game
// (dl_over) the window and the end are the game's: neither its place, nor its quit(), nor destroyed here.
static int finish(void) {
  if (!is_fullscreen && !dl_over) {
    RECT wr;
    if (GetWindowRect(dl_hwnd, &wr)) { dl_cfg.win_x = wr.left; dl_cfg.win_y = wr.top; dl_cfg.win_w = wr.right - wr.left; dl_cfg.win_h = wr.bottom - wr.top; }
  }
  dl_rumble_stop();
  rec_close(NULL); // (3.20) the recording's summary, before the session and quit() change anything
  dl_session_keep();
  game_quit(false);
  play_time_follow(false); // the last seconds played into the settings file
  settings_save();
  if (!dl_over) dl_gpu_stop();
  if (wave_out) { waveOutReset(wave_out); waveOutClose(wave_out); }
  run_mark_clear(); // a normal close
#ifdef _WIN32
  if (update_run) { // the release's installer, silent, over this folder: it waits for this program to end, then starts it again
    if (!dl_over) DestroyWindow(dl_hwnd);
    wchar_t file[MAX_PATH], dir[MAX_PATH], cmd[3 * MAX_PATH];
    MultiByteToWideChar(CP_ACP, 0, upd_file, -1, file, MAX_PATH);
    MultiByteToWideChar(CP_ACP, 0, dl_base_dir, -1, dir, MAX_PATH);
    size_t dn = wcslen(dir);
    while (dn > 3 && dir[dn - 1] == L'\\') dir[--dn] = 0;
    _snwprintf(cmd, 3 * MAX_PATH - 1, L"\"%ls\" /S \"/D=%ls\" /NOSHORTCUTS /WAIT=%lu /RUN", file, dir, (unsigned long)GetCurrentProcessId());
    cmd[3 * MAX_PATH - 1] = 0;
    STARTUPINFOW si = {sizeof si};
    PROCESS_INFORMATION pi;
    // out of the job of the game's second program (launcher/direct/), which may then end and be written over
    if (CreateProcessW(file, cmd, NULL, NULL, FALSE, CREATE_BREAKAWAY_FROM_JOB, NULL, NULL, &si, &pi) ||
        CreateProcessW(file, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
      CloseHandle(pi.hThread);
      CloseHandle(pi.hProcess);
    }
    return 0;
  }
#endif
  if (relaunch) { // the same program with the same command line, once this window is gone
    if (!dl_over) DestroyWindow(dl_hwnd);
    wchar_t exe[MAX_PATH];
    STARTUPINFOW si = {sizeof si};
    PROCESS_INFORMATION pi;
    GetModuleFileNameW(NULL, exe, MAX_PATH);
    char back[MAX_PATH + 16];
    snprintf(back, sizeof back, "%s.relaunch", ini_path);
    FILE *f = relaunch_where[0] ? fopen(back, "w") : NULL;
    if (f) { fputs(relaunch_where, f); fclose(f); }
    if (CreateProcessW(exe, GetCommandLineW(), NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
      CloseHandle(pi.hThread);
      CloseHandle(pi.hProcess);
    } else if (f) DeleteFileA(back); // not started: the next start is an ordinary one
  }
  return 0;
}

// ---------------------------------------------------------------- the menus over the game (2.80)
// dl.h's dl_over_*: no window, loop or picture of DarkLauncher's; the game's loop calls it, and lays its
// menus, its notes and "Achievement unlocked" over its own picture, as a layer with opacity.

int dl_over_start(const DlGame *game, int argc, char **argv, void *window) {
  dl_over = true;
  for (int k = 1; k < argc; k++) // the audit in a window of its own, its pages as over the game
    if (!strcmp(argv[k], "--ui-audit")) return dl_run(game, argc, argv);
  int code = prepare(game, argc, argv);
  if (code >= 0) return code;
  if (gpu_check_dir || bench_secs) {
    printf("over the game: no picture of DarkLauncher's to check or measure\n");
    return 0;
  }
#ifdef _WIN32
  dl_hwnd = (HWND)window;
#else
  dl_hwnd = dl_win32_adopt(window); // the game's SDL window, or one of the stand-ins' (the demo's --over)
#endif
  if (!dl_hwnd) return 1;
  run_mark_write(); // removed by dl_over_end, as a normal close
  crash_before = SetUnhandledExceptionFilter(crash_filter);
  if (dl_console) dl_pointer_hide(true);
  if (game->start && !game->start()) { run_mark_clear(); return 1; } // the game said why: not a crash
  dl_start_done = true;
  dl_online_start();
  first_page();
  dl_dirty = true;
  return -1;
}

// The layer, and what it was made of (a change of one of them makes it again).
static u32 *over_buf, *over_black;
static size_t over_cap;
static int over_w, over_h, over_mode = -1;
static wchar_t over_note[160], over_toast[96];
static bool over_made;

static bool over_layer_stale(void) {
  RECT rc;
  GetClientRect(dl_hwnd, &rc);
  const wchar_t *n = dl_note_now(), *t = dl_toast_now();
  return !over_made || dl_dirty || rc.right != over_w || rc.bottom != over_h || dl_mode != over_mode ||
         lstrcmpW(n ? n : L"", over_note) || lstrcmpW(t ? t : L"", over_toast);
}

// Linux, the game's own SDL window: the messages waiting for DarkLauncher (from its events, or the
// test keys) given to dl_over_message; true when it took one.
static bool over_take(void) {
  bool took = false;
#ifndef _WIN32
  MSG m;
  while (dl_win32_take(&m, dl_mode != M_GAME)) took |= dl_over_message(m.hwnd, m.message, m.wParam, m.lParam);
#endif
  return took;
}

unsigned dl_over_turn(void) {
  if (!dl_over || !dl_hwnd) return DL_OVER_QUIT;
  over_take();
  dl_pad_poll();
  mouse_follow();
  dl_online_follow();
  mark_follow();
  dl_others_follow();
  dl_shows_follow();
  settings_follow();
  bool menus = dl_mode != M_GAME;
  unsigned f = menus ? DL_OVER_MENU : 0;
  if ((menus && dl_started) || (!menus && dl_cfg.bg_pause && !dl_in_front())) f |= DL_OVER_PAUSE;
  if (!dl_running) f |= DL_OVER_QUIT;
  play_time_follow(dl_started && !(f & (DL_OVER_MENU | DL_OVER_PAUSE)));
  if (over_layer_stale()) f |= DL_OVER_LAYER;
  return f;
}

// A pixel drawn once over black and once over white: its colour multiplied by its opacity, and that
// opacity (as layer_merge in dl_gpu.c).
static u32 over_merge(u32 b, u32 w) {
  int d = (int)((w >> 16) & 255) - (int)((b >> 16) & 255) + (int)((w >> 8) & 255) - (int)((b >> 8) & 255) + (int)(w & 255) - (int)(b & 255);
  int a = 255 - d / 3;
  return ((u32)(a < 0 ? 0 : a > 255 ? 255 : a) << 24) | (b & 0xFFFFFF);
}

// Something small (a note, "Achievement unlocked") drawn by draw(dc, 0, 0, h) in a bw x bh box, put
// into the layer at x, y.
static void over_box(HDC wdc, int x, int y, int bw, int bh, int h, void (*draw)(HDC dc, int x, int y, int h)) {
  if (bw <= 0 || bh <= 0) return;
  BITMAPINFO bi = {{sizeof(BITMAPINFOHEADER), bw, -bh, 1, 32}};
  u32 *bits = NULL, *black = malloc((size_t)bw * bh * 4);
  HDC mem = CreateCompatibleDC(wdc);
  HBITMAP bmp = CreateDIBSection(wdc, &bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
  if (mem && bmp && black && bits) {
    HGDIOBJ old = SelectObject(mem, bmp);
    RECT r = {0, 0, bw, bh};
    for (int pass = 0; pass < 2; pass++) {
      FillRect(mem, &r, GetStockObject(pass ? WHITE_BRUSH : BLACK_BRUSH));
      draw(mem, 0, 0, h);
      GdiFlush();
      if (!pass) memcpy(black, bits, (size_t)bw * bh * 4);
    }
    SelectObject(mem, old);
    for (int row = 0; row < bh; row++) {
      int yy = y + row;
      if (yy < 0 || yy >= over_h) continue;
      for (int col = 0; col < bw; col++) {
        int xx = x + col;
        if (xx >= 0 && xx < over_w) over_buf[(size_t)yy * over_w + xx] = over_merge(black[(size_t)row * bw + col], bits[(size_t)row * bw + col]);
      }
    }
  }
  if (bmp) DeleteObject(bmp);
  if (mem) DeleteDC(mem);
  free(black);
}

const uint32_t *dl_over_layer(int *w, int *h) {
  if (w) *w = 0;
  if (h) *h = 0;
  if (!dl_over || !dl_hwnd) return NULL;
  RECT rc;
  GetClientRect(dl_hwnd, &rc);
  int cw = rc.right, ch = rc.bottom;
  if (cw <= 0 || ch <= 0) return NULL;
  size_t n = (size_t)cw * ch;
  if (n > over_cap) {
    u32 *a = realloc(over_buf, n * 4), *b = a ? realloc(over_black, n * 4) : NULL;
    if (a) over_buf = a;
    if (b) over_black = b;
    if (!a || !b) return NULL;
    over_cap = n;
  }
  over_w = cw, over_h = ch, over_mode = dl_mode;
  HDC wdc = GetDC(dl_hwnd);
  if (dl_mode != M_GAME) { // the setup screen or the pause menu, over a dark veil
    dl_layer = 1;
    dl_draw_menu(wdc);
    if (dl_menu_bits) memcpy(over_black, dl_menu_bits, n * 4);
    dl_layer = 2;
    dl_draw_menu(wdc);
    dl_layer = 0;
    if (dl_menu_bits)
      for (size_t k = 0; k < n; k++) over_buf[k] = over_merge(over_black[k], dl_menu_bits[k]);
    else memset(over_buf, 0, n * 4);
  } else { // in play: clear, but for a note at the bottom left and "Achievement unlocked" at the top right
    memset(over_buf, 0, n * 4);
    int bw, bh, fh = ch / 22 < 14 ? 14 : ch / 22;
    if (dl_note_now()) {
      dl_note_size(wdc, ch, &bw, &bh);
      over_box(wdc, fh, ch - fh * 5 / 2, bw, bh, ch, dl_draw_note);
    }
    if (dl_toast_now()) {
      dl_toast_size(wdc, ch, &bw, &bh);
      over_box(wdc, cw - bw - ch / 30, ch / 30, bw, bh, ch, dl_draw_toast);
    }
  }
  ReleaseDC(dl_hwnd, wdc);
  const wchar_t *note = dl_note_now(), *toast = dl_toast_now();
  lstrcpynW(over_note, note ? note : L"", 160);
  lstrcpynW(over_toast, toast ? toast : L"", 96);
  dl_dirty = false;
  over_made = true;
  if (w) *w = cw;
  if (h) *h = ch;
  return over_buf;
}

bool dl_over_message(void *window, unsigned msg, uintptr_t wparam, intptr_t lparam) {
  if (!dl_over) return false;
  HWND h = (HWND)window;
  WPARAM wp = (WPARAM)wparam;
  LPARAM lp = (LPARAM)lparam;
  bool menus = dl_mode != M_GAME;
  switch (msg) {
#ifdef _WIN32
    case WM_SETCURSOR: // the pointer hidden (console mode, DlGame.mouse_in_game)
      if (pointer_hidden && LOWORD(lp) == HTCLIENT) {
        SetCursor(NULL);
        return true;
      }
      return false;
#endif
    case WM_SIZE: dl_dirty = true; return false;
    case WM_DEVICECHANGE: dl_sony_rescan(); return false;
    case WM_KEYDOWN:
      if (!menus) { // in play: DarkLauncher's shortcuts only (its pause key...)
        dl_input_used(DL_IN_KEYS);
        return !(lp & (1 << 30)) && dl_game_key((int)wp);
      }
      wnd_proc(h, msg, wp, lp);
      return true;
    case WM_CHAR:
      if (menus) wnd_proc(h, msg, wp, lp);
      return menus;
    case WM_KEYUP:
    case WM_SYSKEYDOWN:
    case WM_SYSKEYUP: return menus;
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
    case WM_MOUSEWHEEL:
    case WM_MOUSELEAVE: // followed in play too (dl_mouse), taken in the menus
      wnd_proc(h, msg, wp, lp);
      return menus;
  }
  return false;
}

bool dl_over_sdl_event(const void *event) {
#ifdef _WIN32
  (void)event;
  return false;
#else
  if (!dl_over || !dl_hwnd) return false;
  dl_win32_event(event);
  return over_take();
#endif
}

void dl_over_input(DlInput in[2]) {
  memset(in, 0, sizeof(DlInput) * 2);
  if (dl_over && dl_mode == M_GAME) dl_game_input(in);
}

int dl_over_end(void) {
  if (!dl_over) return 0;
  return finish();
}
