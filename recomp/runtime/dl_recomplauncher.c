// What RecompLauncher needs of DarkLauncher and dl.h has no field for, done here so that kit/launcher
// stays as it comes from the DarkLauncher kit. In C, as DarkLauncher, since it reads DarkLauncher's own
// header: if a later one renames or drops what is used here, the build stops with an error.
// The first two are called by Setup (darklauncher.cpp), once DarkLauncher has made its pages.
#include "dl_int.h"

_Static_assert(sizeof dl_base_dir == MAX_PATH, "DarkLauncher's folder is no longer a char[MAX_PATH]");

// The folder DarkLauncher keeps its files in (captures, achievements): this one, not the program's.
void CdSetLauncherFolder(const char *folder) { snprintf(dl_base_dir, sizeof dl_base_dir, "%s" DL_SEP, folder); }

// Takes the Internet page out of the Settings page, while the look for a new version is all it holds.
// False if there was nothing to take out.
bool CdHideUpdatePage(void) {
  DlPage *p = &dl_pages[PG_SETTINGS];
  for (int k = 0; k < p->n && dl_pages[PG_NET].n == 1; k++)
    if (p->rows[k]->kind == DL_PAGE && p->rows[k]->page == PG_NET) {
      p->n--;
      memmove(&p->rows[k], &p->rows[k + 1], sizeof p->rows[0] * (size_t)(p->n - k));
      return true;
    }
  return false;
}

// RecompLauncher's Close Game ends the program at once, as a crash would, and DarkLauncher would answer
// with safe mode at the next start. Its mark of a run that did not close ("<settings file>.running") is
// taken away here before it looks, unless an error is noted in it (crash_filter in dl_app.c), or another
// copy of the program, whose number is its first line, still runs. True if it was taken away.
bool CdForgetForcedClose(const char *mark) {
  FILE *f = fopen(mark, "r");
  if (!f) return false;
  char line[512];
  unsigned long pid = 0;
  bool keep = false;
  for (int k = 0; fgets(line, sizeof line, f); k++) {
    if (k == 0) pid = strtoul(line, NULL, 10);
    keep = keep || !strncmp(line, "error 0x", 8);
  }
  fclose(f);
  HANDLE h = pid && pid != GetCurrentProcessId() ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid) : NULL;
  if (h) { // the same test as same_program_runs in dl_app.c
    wchar_t a[MAX_PATH], b[MAX_PATH];
    DWORD n = MAX_PATH, code = 0;
    keep = keep || (GetExitCodeProcess(h, &code) && code == STILL_ACTIVE && QueryFullProcessImageNameW(h, 0, a, &n) &&
                    GetModuleFileNameW(NULL, b, MAX_PATH) && !lstrcmpiW(a, b));
    CloseHandle(h);
  }
  return !keep && DeleteFileA(mark);
}
